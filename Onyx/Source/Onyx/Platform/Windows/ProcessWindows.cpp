#include "oxpch.h"

#include "Onyx/Platform/Internal/NativeFileSystem.h"
#include "Onyx/Platform/Internal/ProcessOutput.h"
#include "Onyx/Platform/Process.h"
#include "Onyx/Platform/Windows/UTF16.h"

#include <stdlib.h>
#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The Windows SDK version that CMake recorded at configure time (Design/Core.md §3.3, Arch D94)
#if !defined(OX_WINDOWS_SDK_VERSION)
#error "OX_WINDOWS_SDK_VERSION must name the Windows SDK of the build, which GetMathLibraryVersion reports"
#endif

// Process.h on Windows (Design/Core.md §3.3, C12, §6): CreateProcessW with a STARTUPINFOEX handle list, so the child
// inherits its three pipe ends and nothing else; overlapped named pipes that the calling thread pumps with
// WaitForMultipleObjects; a Job object with JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE, so Kill and the destructor end the
// whole tree. An exit code of 0xC0000000 or more is an NTSTATUS error, a crash, reported as Signaled.
namespace Onyx {

	namespace {

		using SteadyClock = std::chrono::steady_clock;

		// Output pipes are read in chunks of this size, and one Pump reads at most MaxBytesPerPump bytes per stream
		// before it returns, so a child that writes without pause cannot keep its caller past a timeout
		constexpr DWORD ReadChunkBytes = DWORD{ 64 } * 1024;
		constexpr size_t MaxBytesPerPump = size_t{ 4 } * 1024 * 1024;
		constexpr DWORD PipeBufferBytes = DWORD{ 64 } * 1024;
		constexpr size_t MaxWriteChunkBytes = size_t{ 1024 } * 1024;
		// Waits end at least this often, so a caller's deadline is checked while nothing happens
		constexpr int MaxWaitSliceMs = 100;
		// The exit code that Kill gives every process of the job
		constexpr UINT KilledExitCode = 1;
		// The first NTSTATUS error (severity bits 11): exit codes from here on are crashes
		constexpr DWORD FirstErrorStatus = 0xC0000000;
		// CreateProcessW's limit for the command line, its terminator included
		constexpr size_t MaxCommandLineLength = 32767;

		// The milliseconds left until deadline, rounded up and at least 0
		int GetRemainingMs(SteadyClock::time_point deadline)
		{
			const SteadyClock::duration remaining = deadline - SteadyClock::now();
			if (remaining <= SteadyClock::duration::zero())
				return 0;
			const auto milliseconds = std::chrono::ceil<std::chrono::milliseconds>(remaining).count();
			return static_cast<int>(std::min<decltype(milliseconds)>(milliseconds, std::numeric_limits<int>::max()));
		}

		// One owned handle, closed by the destructor; nullptr is none
		class UniqueHandle
		{
		public:
			UniqueHandle() = default;
			explicit UniqueHandle(HANDLE handle)
				: m_Handle(handle == INVALID_HANDLE_VALUE ? nullptr : handle)
			{}
			~UniqueHandle() { Close(); }

			UniqueHandle(UniqueHandle&& other) noexcept
				: m_Handle(std::exchange(other.m_Handle, nullptr))
			{}
			UniqueHandle& operator=(UniqueHandle&& other) noexcept
			{
				if (this != &other)
				{
					Close();
					m_Handle = std::exchange(other.m_Handle, nullptr);
				}
				return *this;
			}
			UniqueHandle(const UniqueHandle&) = delete;
			UniqueHandle& operator=(const UniqueHandle&) = delete;

			HANDLE Get() const { return m_Handle; }
			bool IsOpen() const { return m_Handle != nullptr; }

			void Close()
			{
				if (m_Handle != nullptr)
					::CloseHandle(m_Handle);
				m_Handle = nullptr;
			}
		private:
			HANDLE m_Handle = nullptr;
		};

		// The reading end of an output pipe with its overlapped read; it stays at one address while a read is pending
		struct OutputPipe
		{
			UniqueHandle Handle = {};
			UniqueHandle Event = {}; // Manual-reset; signaled when the pending read completes
			OVERLAPPED Overlapped = {};
			std::vector<char> Buffer = std::vector<char>(ReadChunkBytes);
			bool IsReadPending = false;
		};

		// One pipe between this process and a child: this process's end overlapped and not inheritable, the child's
		// end synchronous and inheritable, which only the handle list passes on
		struct PipePair
		{
			UniqueHandle Parent = {};
			UniqueHandle Child = {};
		};

		Error MakeStartError(std::string_view executable, std::string_view reason)
		{
			return Error{ .Code = ErrorCode::IOError,
				.Message = fmt::format("Cannot start the process \"{}\": {}", executable, reason) };
		}

		// The UTF-16 form of text for the child, or nullopt when it is not well-formed UTF-8 or holds U+0000, which a
		// command line, an environment block or a path cannot carry
		std::optional<std::wstring> ToChildText(std::string_view text)
		{
			std::optional<std::wstring> wide = Utils::ToUTF16(text);
			if (!wide.has_value() || wide->find(L'\0') != std::wstring::npos)
				return std::nullopt;
			return wide;
		}

		// A Windows path: '\' separators
		std::wstring ToBackslashes(std::wstring path)
		{
			std::replace(path.begin(), path.end(), L'/', L'\\');
			return path;
		}

		// Creates a pipe; childWrites: the child writes (stdout, stderr) and this process reads, else the reverse
		// (stdin). A uniquely named pipe instance, because anonymous pipes cannot do overlapped I/O.
		Result<PipePair> CreatePipePair(bool childWrites, std::string_view executable)
		{
			static std::atomic<uint32_t> s_PipeCounter = 0;
			const std::wstring name = L"\\\\.\\pipe\\Onyx.Process." + std::to_wstring(::GetCurrentProcessId()) + L"."
				+ std::to_wstring(s_PipeCounter.fetch_add(1));
			const DWORD openMode = (childWrites ? PIPE_ACCESS_INBOUND : PIPE_ACCESS_OUTBOUND) | FILE_FLAG_OVERLAPPED
				| FILE_FLAG_FIRST_PIPE_INSTANCE;
			PipePair pair;
			pair.Parent = UniqueHandle(::CreateNamedPipeW(name.c_str(), openMode,
				PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, PipeBufferBytes,
				PipeBufferBytes, 0, nullptr));
			if (!pair.Parent.IsOpen())
			{
				return MakeStartError(executable,
					fmt::format("cannot create a pipe: {}", Utils::GetWindowsErrorMessage(::GetLastError())));
			}
			SECURITY_ATTRIBUTES inheritable = {};
			inheritable.nLength = sizeof(inheritable);
			inheritable.bInheritHandle = TRUE;
			// The attribute rights let the child query and set the pipe's state (GetFileType, SetNamedPipeHandleState)
			const DWORD access =
				childWrites ? GENERIC_WRITE | FILE_READ_ATTRIBUTES : GENERIC_READ | FILE_WRITE_ATTRIBUTES;
			pair.Child = UniqueHandle(
				::CreateFileW(name.c_str(), access, 0, &inheritable, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
			if (!pair.Child.IsOpen())
			{
				return MakeStartError(
					executable, fmt::format("cannot open a pipe: {}", Utils::GetWindowsErrorMessage(::GetLastError())));
			}
			return pair;
		}

		// Appends argument as CommandLineToArgvW and the C runtime split it: verbatim when it holds no space, tab,
		// newline or quote; else in quotes, with the backslashes before a quote and before the closing quote doubled
		void AppendQuotedArgument(std::wstring& commandLine, std::wstring_view argument)
		{
			if (!argument.empty() && argument.find_first_of(L" \t\n\v\"") == std::wstring_view::npos)
			{
				commandLine.append(argument);
				return;
			}
			commandLine.push_back(L'"');
			size_t backslashes = 0;
			for (const wchar_t character : argument)
			{
				if (character == L'\\')
				{
					++backslashes;
					continue;
				}
				commandLine.append(character == L'"' ? backslashes * 2 + 1 : backslashes, L'\\');
				backslashes = 0;
				commandLine.push_back(character);
			}
			commandLine.append(backslashes * 2, L'\\');
			commandLine.push_back(L'"');
		}

		// The name of an environment entry "NAME=VALUE"; the hidden per-drive entries have names that start with '='
		// ("=C:=C:\x")
		std::wstring_view GetEntryName(std::wstring_view entry)
		{
			return entry.substr(0, entry.find(L'=', 1));
		}

		// Windows compares variable names ordinally and without case
		int CompareNames(std::wstring_view left, std::wstring_view right)
		{
			return ::CompareStringOrdinal(
				left.data(), static_cast<int>(left.size()), right.data(), static_cast<int>(right.size()), TRUE);
		}

		// The child's environment block: this process's environment with changes applied in order, sorted by name as
		// Windows keeps it, each entry ending with U+0000 and the block with one more
		Result<std::wstring> BuildEnvironmentBlock(
			std::span<const EnvironmentVariable> changes, std::string_view executable)
		{
			std::vector<std::wstring> entries;
			if (LPWCH strings = ::GetEnvironmentStringsW(); strings != nullptr)
			{
				for (const wchar_t* entry = strings; *entry != L'\0'; entry += std::wcslen(entry) + 1)
					entries.emplace_back(entry);
				::FreeEnvironmentStringsW(strings);
			}
			for (const EnvironmentVariable& change : changes)
			{
				const std::optional<std::wstring> name = ToChildText(change.Name);
				std::optional<std::wstring> value;
				if (change.Value.has_value())
					value = ToChildText(change.Value.value());
				if (!name.has_value() || (change.Value.has_value() && !value.has_value()))
				{
					return MakeStartError(executable,
						fmt::format(
							"the environment variable \"{}\" is not well-formed UTF-8 without U+0000", change.Name));
				}
				std::erase_if(entries, [&](const std::wstring& entry) {
					return CompareNames(GetEntryName(entry), name.value()) == CSTR_EQUAL;
				});
				if (value.has_value())
					entries.push_back(name.value() + L"=" + value.value());
			}
			std::stable_sort(entries.begin(), entries.end(), [](const std::wstring& left, const std::wstring& right) {
				return CompareNames(GetEntryName(left), GetEntryName(right)) == CSTR_LESS_THAN;
			});
			std::wstring block;
			for (const std::wstring& entry : entries)
			{
				block.append(entry);
				block.push_back(L'\0');
			}
			if (entries.empty())
				block.push_back(L'\0');
			block.push_back(L'\0');
			return block;
		}

		// True when this process has a console, which a console child then shares; without one a console child gets
		// CREATE_NO_WINDOW, so no console window flashes up for it
		bool HasConsole()
		{
			std::array<DWORD, 1> processes = {};
			return ::GetConsoleProcessList(processes.data(), static_cast<DWORD>(processes.size())) != 0;
		}

		// Deletes a STARTUPINFOEX attribute list with the scope
		class AttributeList
		{
		public:
			explicit AttributeList(DWORD attributeCount)
			{
				SIZE_T size = 0;
				::InitializeProcThreadAttributeList(nullptr, attributeCount, 0, &size);
				m_Storage.resize(size);
				m_List = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(m_Storage.data());
				m_IsInitialized = ::InitializeProcThreadAttributeList(m_List, attributeCount, 0, &size) != FALSE;
			}
			~AttributeList()
			{
				if (m_IsInitialized)
					::DeleteProcThreadAttributeList(m_List);
			}

			AttributeList(const AttributeList&) = delete;
			AttributeList& operator=(const AttributeList&) = delete;

			LPPROC_THREAD_ATTRIBUTE_LIST Get() const { return m_List; }
			bool IsInitialized() const { return m_IsInitialized; }
		private:
			std::vector<std::byte> m_Storage; // operator new's alignment suffices for the opaque list
			LPPROC_THREAD_ATTRIBUTE_LIST m_List = nullptr;
			bool m_IsInitialized = false;
		};

		// Ends a pending read and waits until the system no longer writes into its buffer
		void CancelPendingRead(OutputPipe& pipe)
		{
			if (!pipe.IsReadPending)
				return;
			DWORD count = 0;
			::CancelIoEx(pipe.Handle.Get(), &pipe.Overlapped);
			::GetOverlappedResult(pipe.Handle.Get(), &pipe.Overlapped, &count, TRUE);
			pipe.IsReadPending = false;
		}

		// Collects the pipe's completed reads and starts new ones until a read is pending, the pipe ends or
		// MaxBytesPerPump bytes arrived. True when bytes arrived or the pipe ended.
		bool ReadStream(OutputPipe& pipe, Utils::ProcessOutput& output)
		{
			if (!pipe.Handle.IsOpen())
				return false;
			bool hasProgressed = false;
			size_t total = 0;
			while (total < MaxBytesPerPump)
			{
				if (pipe.IsReadPending)
				{
					DWORD count = 0;
					if (::GetOverlappedResult(pipe.Handle.Get(), &pipe.Overlapped, &count, FALSE) == FALSE)
					{
						if (::GetLastError() == ERROR_IO_INCOMPLETE)
							return hasProgressed;
						// ERROR_BROKEN_PIPE: every writer has closed its end; any other error ends the stream as well
						pipe.IsReadPending = false;
						pipe.Handle.Close();
						return true;
					}
					pipe.IsReadPending = false;
					output.Append(std::string_view(pipe.Buffer.data(), count));
					total += count;
					hasProgressed = true;
					continue;
				}
				pipe.Overlapped = {};
				pipe.Overlapped.hEvent = pipe.Event.Get();
				// A read that completes at once is collected like a pending one, through GetOverlappedResult
				if (::ReadFile(pipe.Handle.Get(), pipe.Buffer.data(), ReadChunkBytes, nullptr, &pipe.Overlapped)
						!= FALSE
					|| ::GetLastError() == ERROR_IO_PENDING)
				{
					pipe.IsReadPending = true;
					continue;
				}
				pipe.Handle.Close();
				return true;
			}
			return hasProgressed;
		}

	}

	struct Process::Implementation
	{
		explicit Implementation(const ProcessSpecification& specification)
			: Executable(specification.Executable),
			  StdoutBuffer(specification.MaxOutputBytes),
			  StderrBuffer(specification.MaxOutputBytes)
		{}
		// Pending reads write into StdoutPipe and StderrPipe, so they end before the members go
		~Implementation()
		{
			CancelPendingRead(StdoutPipe);
			CancelPendingRead(StderrPipe);
		}

		Implementation(const Implementation&) = delete;
		Implementation& operator=(const Implementation&) = delete;

		// Moves completed reads into the buffers. True when bytes arrived or a pipe ended.
		bool ReadOutput()
		{
			const bool readStdout = ReadStream(StdoutPipe, StdoutBuffer);
			const bool readStderr = ReadStream(StderrPipe, StderrBuffer);
			return readStdout || readStderr;
		}

		// Records the exit once the process has ended; the handle stays open, so the pid is not reused meanwhile
		void CheckExit()
		{
			if (Exit.has_value() || ::WaitForSingleObject(ProcessHandle.Get(), 0) != WAIT_OBJECT_0)
				return;
			DWORD code = 0;
			::GetExitCodeProcess(ProcessHandle.Get(), &code);
			if (IsKillRequested)
				Exit = ProcessExit{ .Kind = ProcessExitKind::Killed };
			else if (code >= FirstErrorStatus)
				Exit = ProcessExit{ .Kind = ProcessExitKind::Signaled, .Code = code };
			else
				Exit = ProcessExit{ .Kind = ProcessExitKind::Exited, .Code = code };
		}

		// After a killed tree ended nothing writes anymore: completed reads are collected and the pipes closed, so a
		// process that broke away from the job and keeps them open cannot hold Pump
		void EndKilledOutput()
		{
			ReadOutput();
			for (OutputPipe* pipe : { &StdoutPipe, &StderrPipe })
			{
				CancelPendingRead(*pipe);
				pipe->Handle.Close();
			}
		}

		bool IsFinished() const
		{
			return Exit.has_value() && !StdoutPipe.Handle.IsOpen() && !StderrPipe.Handle.IsOpen();
		}

		// Waits at most timeoutMs for a pending read, the exit or, when given, the stdin write's event
		void Wait(int timeoutMs, HANDLE writeEvent)
		{
			std::array<HANDLE, 4> handles = {};
			DWORD count = 0;
			if (writeEvent != nullptr)
				handles[count++] = writeEvent;
			for (const OutputPipe* pipe : { &StdoutPipe, &StderrPipe })
			{
				if (pipe->IsReadPending)
					handles[count++] = pipe->Event.Get();
			}
			if (!Exit.has_value())
				handles[count++] = ProcessHandle.Get();
			if (count != 0)
				::WaitForMultipleObjects(count, handles.data(), FALSE, static_cast<DWORD>(timeoutMs));
		}

		std::string Executable; // For messages
		DWORD Pid = 0;
		UniqueHandle ProcessHandle = {};
		UniqueHandle Job = {}; // KILL_ON_JOB_CLOSE: closing it ends whatever is left of the tree
		UniqueHandle Stdin = {};
		UniqueHandle StdinEvent = {}; // Manual-reset; signaled when a pending stdin write completes
		OutputPipe StdoutPipe = {};
		OutputPipe StderrPipe = {};
		Utils::ProcessOutput StdoutBuffer;
		Utils::ProcessOutput StderrBuffer;
		std::optional<ProcessExit> Exit = {}; // Set once the process has ended
		bool IsKillRequested = false;
	};

	std::optional<std::string> ReadEnvironmentVariable(std::string_view name)
	{
		if (name.empty() || name.find('=') != std::string_view::npos)
			return std::nullopt;
		const std::optional<std::wstring> wideName = ToChildText(name);
		if (!wideName.has_value())
			return std::nullopt;
		std::wstring value(256, L'\0');
		while (true)
		{
			::SetLastError(ERROR_SUCCESS);
			const DWORD length =
				::GetEnvironmentVariableW(wideName->c_str(), value.data(), static_cast<DWORD>(value.size()));
			if (length == 0)
			{
				// 0 is an empty value or no variable at all, which only the last error tells apart
				if (::GetLastError() == ERROR_ENVVAR_NOT_FOUND)
					return std::nullopt;
				return std::string();
			}
			if (length < value.size())
			{
				value.resize(length);
				return Utils::ToUTF8(value);
			}
			// The buffer was too small: length counts the terminator too
			value.resize(length);
		}
	}

	Result<void> WriteEnvironmentVariable(std::string_view name, std::optional<std::string_view> value)
	{
		OX_CORE_ASSERT(
			!name.empty() && name.find('=') == std::string_view::npos && name.find('\0') == std::string_view::npos,
			"The environment variable name \"{}\" is empty or holds '=' or a NUL byte", name);
		const std::optional<std::wstring> wideName = ToChildText(name);
		std::optional<std::wstring> wideValue;
		if (value.has_value())
			wideValue = ToChildText(value.value());
		if (!wideName.has_value() || (value.has_value() && !wideValue.has_value()))
		{
			return Error{ .Code = ErrorCode::InvalidArgument,
				.Message = fmt::format(
					"The environment variable {} or its value is not well-formed UTF-8 without U+0000", name) };
		}
		// The C runtime keeps its own copy of the environment for getenv, which _wputenv_s updates together with the
		// process environment; it cannot hold an empty value ("" removes the variable there), so
		// SetEnvironmentVariableW then sets the exact value in the process environment, which children inherit
		if (::_wputenv_s(wideName->c_str(), wideValue.has_value() ? wideValue->c_str() : L"") != 0)
		{
			return Error{ .Code = ErrorCode::IOError,
				.Message = fmt::format("Cannot update the C runtime's environment variable {}", name) };
		}
		if (::SetEnvironmentVariableW(wideName->c_str(), wideValue.has_value() ? wideValue->c_str() : nullptr) == FALSE)
		{
			const DWORD error = ::GetLastError();
			// Removing a variable that is not there changes nothing
			if (wideValue.has_value() || error != ERROR_ENVVAR_NOT_FOUND)
			{
				return Error{ .Code = ErrorCode::IOError,
					.Message = fmt::format(
						"Cannot set the environment variable {}: {}", name, Utils::GetWindowsErrorMessage(error)) };
			}
		}
		return {};
	}

	uint32_t GetCurrentProcessID()
	{
		return static_cast<uint32_t>(::GetCurrentProcessId());
	}

	bool IsProcessAlive(uint32_t pid)
	{
		const HANDLE handle = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
		if (handle == nullptr)
		{
			// A process that exists but is not this user's (or is protected) refuses access, as POSIX's EPERM
			return ::GetLastError() == ERROR_ACCESS_DENIED;
		}
		// STILL_ACTIVE (259) can be a real exit code, so the wait decides
		DWORD code = 0;
		const bool isActive = ::GetExitCodeProcess(handle, &code) != FALSE && code == STILL_ACTIVE
			&& ::WaitForSingleObject(handle, 0) == WAIT_TIMEOUT;
		::CloseHandle(handle);
		return isActive;
	}

	std::string GetMathLibraryVersion()
	{
		// With /MT[d] (Arch D20) the math functions come from the static UCRT, libucrt.lib, of the Windows SDK that the
		// build used, not from the compiler or the running system (Arch D94)
		return "UCRT " OX_WINDOWS_SDK_VERSION;
	}

	Result<Scope<Process>> Process::Start(const ProcessSpecification& specification)
	{
		OX_CORE_ASSERT(NativeFileSystem::IsAbsolutePath(specification.Executable),
			"Process::Start needs an absolute executable path, not \"{}\"", specification.Executable);
		OX_CORE_ASSERT(
			specification.WorkingDirectory.empty() || NativeFileSystem::IsAbsolutePath(specification.WorkingDirectory),
			"Process::Start needs an absolute working directory, not \"{}\"", specification.WorkingDirectory);
		for ([[maybe_unused]] const EnvironmentVariable& variable : specification.Environment)
		{
			OX_CORE_ASSERT(!variable.Name.empty() && variable.Name.find('=') == std::string::npos,
				"The environment variable name \"{}\" is empty or holds '='", variable.Name);
		}
		const std::string_view executable = specification.Executable;

		const std::optional<std::wstring> application = ToChildText(executable);
		if (!application.has_value())
			return MakeStartError(executable, "the path is not well-formed UTF-8 without U+0000");
		const std::wstring applicationPath = ToBackslashes(application.value());
		// argv[0] is split by other rules than the arguments: a path, which holds no quote, is simply quoted
		std::wstring commandLine = L"\"" + applicationPath + L"\"";
		for (size_t index = 0; index < specification.Arguments.size(); ++index)
		{
			const std::optional<std::wstring> argument = ToChildText(specification.Arguments[index]);
			if (!argument.has_value())
			{
				return MakeStartError(
					executable, fmt::format("argument {} is not well-formed UTF-8 without U+0000", index + 1));
			}
			commandLine.push_back(L' ');
			AppendQuotedArgument(commandLine, argument.value());
		}
		if (commandLine.size() >= MaxCommandLineLength)
		{
			return MakeStartError(executable,
				fmt::format("its command line has {} characters, more than Windows allows ({})", commandLine.size(),
					MaxCommandLineLength - 1));
		}
		std::optional<std::wstring> workingDirectory;
		if (!specification.WorkingDirectory.empty())
		{
			workingDirectory = ToChildText(specification.WorkingDirectory);
			if (!workingDirectory.has_value())
				return MakeStartError(executable, "the working directory is not well-formed UTF-8 without U+0000");
			workingDirectory = ToBackslashes(workingDirectory.value());
		}
		std::optional<std::wstring> environmentBlock;
		if (!specification.Environment.empty())
		{
			Result<std::wstring> block = BuildEnvironmentBlock(specification.Environment, executable);
			if (!block.IsOk())
				return block.GetError();
			environmentBlock = std::move(block).GetValue();
		}

		Result<PipePair> input = CreatePipePair(false, executable);
		if (!input.IsOk())
			return input.GetError();
		Result<PipePair> output = CreatePipePair(true, executable);
		if (!output.IsOk())
			return output.GetError();
		Result<PipePair> error = CreatePipePair(true, executable);
		if (!error.IsOk())
			return error.GetError();
		std::array<UniqueHandle, 3> events;
		for (UniqueHandle& event : events)
		{
			event = UniqueHandle(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
			if (!event.IsOpen())
			{
				return MakeStartError(executable,
					fmt::format("cannot create an event: {}", Utils::GetWindowsErrorMessage(::GetLastError())));
			}
		}

		UniqueHandle job(::CreateJobObjectW(nullptr, nullptr));
		JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {};
		limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
		if (!job.IsOpen()
			|| ::SetInformationJobObject(job.Get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits))
				== FALSE)
		{
			return MakeStartError(executable,
				fmt::format("cannot create its job object: {}", Utils::GetWindowsErrorMessage(::GetLastError())));
		}

		// The handle list: the child inherits exactly its three pipe ends, whatever else is inheritable here. The array
		// must outlive the attribute list, which points into it.
		std::array<HANDLE, 3> inherited = { input.GetValue().Child.Get(), output.GetValue().Child.Get(),
			error.GetValue().Child.Get() };
		AttributeList attributes(1);
		if (!attributes.IsInitialized()
			|| ::UpdateProcThreadAttribute(attributes.Get(), 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited.data(),
				   sizeof(HANDLE) * inherited.size(), nullptr, nullptr)
				== FALSE)
		{
			return MakeStartError(executable,
				fmt::format("cannot list its handles: {}", Utils::GetWindowsErrorMessage(::GetLastError())));
		}
		STARTUPINFOEXW startup = {};
		startup.StartupInfo.cb = sizeof(startup);
		startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
		startup.StartupInfo.hStdInput = inherited[0];
		startup.StartupInfo.hStdOutput = inherited[1];
		startup.StartupInfo.hStdError = inherited[2];
		startup.lpAttributeList = attributes.Get();

		// Suspended until it is in the job, so nothing it starts escapes; its own process group, so a console control
		// event can target it (GenerateConsoleCtrlEvent with its pid) as POSIX signals its group
		DWORD flags =
			CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED | CREATE_NEW_PROCESS_GROUP;
		if (!HasConsole())
			flags |= CREATE_NO_WINDOW;
		PROCESS_INFORMATION information = {};
		if (::CreateProcessW(applicationPath.c_str(), commandLine.data(), nullptr, nullptr, TRUE, flags,
				environmentBlock.has_value() ? environmentBlock->data() : nullptr,
				workingDirectory.has_value() ? workingDirectory->c_str() : nullptr, &startup.StartupInfo, &information)
			== FALSE)
		{
			return MakeStartError(executable, Utils::GetWindowsErrorMessage(::GetLastError()));
		}
		UniqueHandle processHandle(information.hProcess);
		const UniqueHandle thread(information.hThread);
		if (::AssignProcessToJobObject(job.Get(), processHandle.Get()) == FALSE)
		{
			const DWORD assignError = ::GetLastError();
			::TerminateProcess(processHandle.Get(), KilledExitCode);
			::WaitForSingleObject(processHandle.Get(), INFINITE);
			return MakeStartError(
				executable, fmt::format("cannot put it into its job: {}", Utils::GetWindowsErrorMessage(assignError)));
		}
		if (::ResumeThread(thread.Get()) == static_cast<DWORD>(-1))
		{
			const DWORD resumeError = ::GetLastError();
			::TerminateJobObject(job.Get(), KilledExitCode);
			::WaitForSingleObject(processHandle.Get(), INFINITE);
			return MakeStartError(
				executable, fmt::format("cannot resume it: {}", Utils::GetWindowsErrorMessage(resumeError)));
		}

		Scope<Process> process(new Process());
		process->m_Implementation = CreateScope<Implementation>(specification);
		Implementation& implementation = *process->m_Implementation;
		implementation.Pid = information.dwProcessId;
		implementation.ProcessHandle = std::move(processHandle);
		implementation.Job = std::move(job);
		implementation.Stdin = std::move(input.GetValue().Parent);
		implementation.StdinEvent = std::move(events[0]);
		implementation.StdoutPipe.Handle = std::move(output.GetValue().Parent);
		implementation.StdoutPipe.Event = std::move(events[1]);
		implementation.StderrPipe.Handle = std::move(error.GetValue().Parent);
		implementation.StderrPipe.Event = std::move(events[2]);
		// The child's pipe ends close with input, output and error here, so the pipes end when its tree is done
		return process;
	}

	Process::~Process()
	{
		// Closing the job (KILL_ON_JOB_CLOSE) ends whatever is left of the tree anyway; Kill does it first, so the
		// child has ended before its handles close
		if (m_Implementation == nullptr || m_Implementation->IsFinished())
			return;
		Kill();
		::WaitForSingleObject(m_Implementation->ProcessHandle.Get(), INFINITE);
	}

	Result<void> Process::WriteStdin(std::span<const std::byte> data)
	{
		Implementation& implementation = *m_Implementation;
		const auto makeError = [&](std::string_view reason) {
			return Error{ .Code = ErrorCode::IOError,
				.Message = fmt::format("Cannot write to the standard input of \"{}\" (process {}): {}",
					implementation.Executable, implementation.Pid, reason) };
		};
		if (!implementation.Stdin.IsOpen())
			return makeError("it is closed");

		size_t written = 0;
		while (written < data.size())
		{
			const auto chunk = static_cast<DWORD>(std::min(data.size() - written, MaxWriteChunkBytes));
			OVERLAPPED overlapped = {};
			overlapped.hEvent = implementation.StdinEvent.Get();
			if (::WriteFile(implementation.Stdin.Get(), data.data() + written, chunk, nullptr, &overlapped) == FALSE
				&& ::GetLastError() != ERROR_IO_PENDING)
			{
				const DWORD writeError = ::GetLastError();
				implementation.Stdin.Close();
				return makeError(writeError == ERROR_NO_DATA || writeError == ERROR_BROKEN_PIPE
						? std::string("the child closed it")
						: Utils::GetWindowsErrorMessage(writeError));
			}
			// Drain the output while the child reads, so a child that writes before it reads on cannot block on a
			// full output pipe
			DWORD count = 0;
			while (::GetOverlappedResult(implementation.Stdin.Get(), &overlapped, &count, FALSE) == FALSE)
			{
				const DWORD resultError = ::GetLastError();
				if (resultError != ERROR_IO_INCOMPLETE)
				{
					implementation.Stdin.Close();
					return makeError(resultError == ERROR_NO_DATA || resultError == ERROR_BROKEN_PIPE
							? std::string("the child closed it")
							: Utils::GetWindowsErrorMessage(resultError));
				}
				implementation.ReadOutput();
				implementation.CheckExit();
				if (implementation.Exit.has_value())
				{
					::CancelIoEx(implementation.Stdin.Get(), &overlapped);
					::GetOverlappedResult(implementation.Stdin.Get(), &overlapped, &count, TRUE);
					implementation.Stdin.Close();
					return makeError("the child has exited");
				}
				implementation.Wait(MaxWaitSliceMs, implementation.StdinEvent.Get());
			}
			written += count;
		}
		return {};
	}

	void Process::CloseStdin()
	{
		m_Implementation->Stdin.Close();
	}

	bool Process::Pump(uint32_t timeoutMs)
	{
		Implementation& implementation = *m_Implementation;
		const SteadyClock::time_point deadline = SteadyClock::now() + std::chrono::milliseconds(timeoutMs);
		while (true)
		{
			const bool hasProgressed = implementation.ReadOutput();
			implementation.CheckExit();
			if (implementation.Exit.has_value() && implementation.IsKillRequested)
				implementation.EndKilledOutput();
			if (implementation.IsFinished())
				return true;
			if (hasProgressed)
				return false;
			const int remainingMs = GetRemainingMs(deadline);
			if (remainingMs == 0)
				return false;
			implementation.Wait(std::min(remainingMs, MaxWaitSliceMs), nullptr);
		}
	}

	std::optional<std::string> Process::TakeStdoutLine()
	{
		return m_Implementation->StdoutBuffer.TakeLine();
	}

	std::string Process::TakeStdout()
	{
		return m_Implementation->StdoutBuffer.TakeAll();
	}

	std::string Process::TakeStderr()
	{
		return m_Implementation->StderrBuffer.TakeAll();
	}

	void Process::Kill()
	{
		Implementation& implementation = *m_Implementation;
		if (implementation.IsFinished())
			return;
		// The job holds the child and everything it started, also after the child's own exit, when a descendant may
		// still hold the output pipes; the next Pump then ends them (EndKilledOutput)
		::TerminateJobObject(implementation.Job.Get(), KilledExitCode);
		implementation.IsKillRequested = true;
	}

	std::optional<ProcessExit> Process::GetExit() const
	{
		// Exit is known once the child has ended, but its output may still arrive while a descendant holds the pipes:
		// the caller sees it only once Pump has finished, as Pump's true does
		return m_Implementation->IsFinished() ? m_Implementation->Exit : std::nullopt;
	}

	uint32_t Process::GetPid() const
	{
		return m_Implementation->Pid;
	}

	bool Process::IsOutputTruncated() const
	{
		return m_Implementation->StdoutBuffer.IsTruncated() || m_Implementation->StderrBuffer.IsTruncated();
	}

	Process::Process() = default;

}
