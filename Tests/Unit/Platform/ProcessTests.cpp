#include "oxpch.h"

#include "Onyx/Core/Result.h"
#include "Onyx/Platform/Paths.h"
#include "Onyx/Platform/Process.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include "Onyx/Platform/Windows/UTF16.h"

#include <direct.h>
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <climits>
#include <cstring>
#include <fstream>
#if defined(__linux__)
#include <gnu/libc-version.h>
#elif defined(__APPLE__)
#include <sys/proc.h>
#include <sys/sysctl.h>
#endif
#endif

// Platform's Process.h (Design/Core.md §3.3, C12, §9): helper children of this test executable started through
// Process::Start and RunProcess. The helpers write their output in binary mode, so Windows' text streams add no '\r'.
namespace Onyx {

	namespace {

		// A child that cannot end in time fails its case with its output instead of CTest killing the parent at the
		// unit label's 60 s
		constexpr uint32_t ChildTimeoutMs = 30000;
		// A RunProcess timeout that leaves a child time to start and print a line, also under a sanitizer
		constexpr uint32_t StartupTimeoutMs = 5000;
		// A child that should sleep until it is killed sleeps this long at most
		constexpr uint32_t LongSleepMs = 60000;
		// StartLateWriterAndExit's grandchild writes this long after the child's exit, which Pump sees within 100 ms
		constexpr uint32_t LateWriteMs = 300;
		// Pump calls of 100 ms that end without output before a case gives up on a child: 30 s of silence. Pump returns
		// early when output arrives, so only the calls without output count.
		constexpr int MaxIdlePumps = 300;

		// The uint64_t that text spells in 1 to 20 decimal digits, leading zeros included; nullopt for any other text:
		// empty, a sign, a space or another non-digit, 21 digits or more, or a value above 18446744073709551615. Every
		// uint64_t, since CheckInheritance passes 64-bit identities: on macOS st_ino is a 64-bit value (a pipe's comes
		// from a kernel address, so it needs 20 digits whenever it is 10^19 or more), and a negative 32-bit dev_t
		// sign-extends when it is cast to uint64_t; on Windows a handle value is pointer-sized.
		std::optional<uint64_t> ParseNumber(std::string_view text)
		{
			constexpr size_t MaxDigits = 20; // The digits of 18446744073709551615
			if (text.empty() || text.size() > MaxDigits)
				return std::nullopt;
			uint64_t number = 0;
			for (const char character : text)
			{
				if (character < '0' || character > '9')
					return std::nullopt;
				const auto digit = static_cast<uint64_t>(character - '0');
				// number * 10 + digit fits exactly when number <= (max - digit) / 10, which nothing can overflow
				if (number > (std::numeric_limits<uint64_t>::max() - digit) / 10)
					return std::nullopt;
				number = number * 10 + digit;
			}
			return number;
		}

		// The number of times fragment occurs in text, without overlaps
		size_t CountOccurrences(std::string_view text, std::string_view fragment)
		{
			size_t count = 0;
			for (size_t position = text.find(fragment); position != std::string_view::npos;
				position = text.find(fragment, position + fragment.size()))
				++count;
			return count;
		}

		// The argument at index of a helper as a number, failing the helper when it is none
		uint64_t GetNumberArgument(std::span<const std::string_view> arguments, size_t index)
		{
			const std::optional<uint64_t> number =
				index < arguments.size() ? ParseNumber(arguments[index]) : std::nullopt;
			if (!number.has_value())
				Testing::Detail::ReportFailure(fmt::format("Argument {} of the helper is no number", index + 1));
			return number.value_or(0);
		}

		// Binary standard streams: Windows' text mode would turn "\n" into "\r\n" and stop reading at Ctrl+Z
		void UseBinaryStreams()
		{
#if defined(_WIN32)
			::_setmode(::_fileno(stdin), _O_BINARY);
			::_setmode(::_fileno(stdout), _O_BINARY);
			::_setmode(::_fileno(stderr), _O_BINARY);
#endif
		}

		void WriteText(std::FILE* stream, std::string_view text)
		{
			std::fwrite(text.data(), 1, text.size(), stream);
			std::fflush(stream);
		}

		// The byte at offset of the stream that Spam writes: letters, lower case on stdout and upper case on stderr
		char GetSpamByte(bool isStdout, uint64_t offset)
		{
			return static_cast<char>((isStdout ? 'a' : 'A') + static_cast<int>(offset % 26));
		}

		// "Exit <code>": ends with the exit code
		OX_TEST_HELPER(Exit)
		{
			return static_cast<int>(GetNumberArgument(arguments, 0));
		}

		// "Echo": copies stdin to stdout line by line until stdin ends
		OX_TEST_HELPER(Echo)
		{
			UseBinaryStreams();
			std::string line;
			while (std::getline(std::cin, line))
			{
				std::cout << line << '\n';
				std::cout.flush();
			}
			return 0;
		}

		// "Spam <bytes>": writes bytes to stdout and as many to stderr, in alternating chunks, so both pipes fill
		OX_TEST_HELPER(Spam)
		{
			UseBinaryStreams();
			const uint64_t total = GetNumberArgument(arguments, 0);
			constexpr uint64_t ChunkBytes = uint64_t{ 64 } * 1024;
			std::string chunk;
			for (uint64_t offset = 0; offset < total; offset += ChunkBytes)
			{
				const uint64_t size = std::min(ChunkBytes, total - offset);
				for (const bool isStdout : { true, false })
				{
					chunk.resize(static_cast<size_t>(size));
					for (uint64_t index = 0; index < size; ++index)
						chunk[static_cast<size_t>(index)] = GetSpamByte(isStdout, offset + index);
					std::fwrite(chunk.data(), 1, chunk.size(), isStdout ? stdout : stderr);
				}
			}
			std::fflush(stdout);
			std::fflush(stderr);
			return 0;
		}

		// "Sleep <ms> [PrintProcessID]": sleeps, then ends with 0; with PrintProcessID it first prints its process ID
		OX_TEST_HELPER(Sleep)
		{
			if (arguments.size() > 1 && arguments[1] == "PrintProcessID")
			{
				UseBinaryStreams();
				WriteText(stdout, fmt::format("{}\n", GetCurrentProcessID()));
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(GetNumberArgument(arguments, 0)));
			return 0;
		}

		// "Env <name>...": one line per name, "<name>=<value>" or "<name> is unset", from ReadEnvironmentVariable
		OX_TEST_HELPER(Env)
		{
			UseBinaryStreams();
			for (const std::string_view name : arguments)
			{
				const std::optional<std::string> value = ReadEnvironmentVariable(name);
				WriteText(stdout,
					value.has_value() ? fmt::format("{}={}\n", name, value.value())
									  : fmt::format("{} is unset\n", name));
			}
			return 0;
		}

		// "Crash": ends the way a crash does: SIGABRT on POSIX, which no sanitizer turns into an exit code, and an
		// access violation on Windows, whose abort() exits with 3 instead
		OX_TEST_HELPER(Crash)
		{
#if defined(_WIN32)
			::RaiseException(EXCEPTION_ACCESS_VIOLATION, EXCEPTION_NONCONTINUABLE, 0, nullptr);
#else
			std::abort();
#endif
			return 0;
		}

		// "PrintProcessID": prints GetCurrentProcessID()
		OX_TEST_HELPER(PrintProcessID)
		{
			UseBinaryStreams();
			WriteText(stdout, fmt::format("{}\n", GetCurrentProcessID()));
			return 0;
		}

		// "PrintWorkingDirectory": prints the working directory with '/' separators
		OX_TEST_HELPER(PrintWorkingDirectory)
		{
			UseBinaryStreams();
#if defined(_WIN32)
			std::array<wchar_t, 32768> directory = {};
			if (::_wgetcwd(directory.data(), static_cast<int>(directory.size())) == nullptr)
				return 1;
			WriteText(stdout, Utils::ToUTF8Path(directory.data()) + "\n");
#else
			std::array<char, PATH_MAX> directory = {};
			if (::getcwd(directory.data(), directory.size()) == nullptr)
				return 1;
			WriteText(stdout, std::string(directory.data()) + "\n");
#endif
			return 0;
		}

		// "CheckInheritance <handle> <identity>...": whether this child holds the parent's probe handle, and the kind
		// of its standard streams, which must be the three pipes. POSIX: a descriptor with the device and inode of its
		// pipe; Windows: a handle value and the path of its file.
		OX_TEST_HELPER(CheckInheritance)
		{
			UseBinaryStreams();
			std::string report;
#if defined(_WIN32)
			for (const DWORD standard : { STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE })
				report += ::GetFileType(::GetStdHandle(standard)) == FILE_TYPE_PIPE ? "pipe\n" : "other\n";
			// The same file: the same volume serial number and file index. The order matters: the parent's handle value
			// is read before this child opens the probe by its path, because each process numbers its handles on its
			// own, so the child's own handle could otherwise take that value and pass for an inherited one.
			const uint64_t value = GetNumberArgument(arguments, 0);
			BY_HANDLE_FILE_INFORMATION found = {};
			const bool isOpen =
				::GetFileInformationByHandle(reinterpret_cast<HANDLE>(static_cast<uintptr_t>(value)), &found) != FALSE;
			const std::optional<std::wstring> path =
				arguments.size() > 1 ? Utils::ToUTF16(arguments[1]) : std::optional<std::wstring>();
			const HANDLE opened = isOpen && path.has_value()
				? ::CreateFileW(path->c_str(), FILE_READ_ATTRIBUTES,
					  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
					  FILE_ATTRIBUTE_NORMAL, nullptr)
				: INVALID_HANDLE_VALUE;
			BY_HANDLE_FILE_INFORMATION expected = {};
			const bool isInherited = opened != INVALID_HANDLE_VALUE
				&& ::GetFileInformationByHandle(opened, &expected) != FALSE
				&& found.dwVolumeSerialNumber == expected.dwVolumeSerialNumber
				&& found.nFileIndexHigh == expected.nFileIndexHigh && found.nFileIndexLow == expected.nFileIndexLow;
			if (opened != INVALID_HANDLE_VALUE)
				::CloseHandle(opened);
#else
			for (const int standard : { STDIN_FILENO, STDOUT_FILENO, STDERR_FILENO })
			{
				struct stat information = {};
				report += ::fstat(standard, &information) == 0 && S_ISFIFO(information.st_mode) ? "pipe\n" : "other\n";
			}
			const auto descriptor = static_cast<int>(GetNumberArgument(arguments, 0));
			const uint64_t device = GetNumberArgument(arguments, 1);
			const uint64_t inode = GetNumberArgument(arguments, 2);
			struct stat information = {};
			const bool isInherited = ::fstat(descriptor, &information) == 0
				&& static_cast<uint64_t>(information.st_dev) == device
				&& static_cast<uint64_t>(information.st_ino) == inode;
#endif
			report += isInherited ? "inherited\n" : "not inherited\n";
			WriteText(stdout, report);
			return 0;
		}

		// "SleepThenPrint <ms> <text>": sleeps, then prints text on a line of its own and ends with 0
		OX_TEST_HELPER(SleepThenPrint)
		{
			UseBinaryStreams();
			std::this_thread::sleep_for(std::chrono::milliseconds(GetNumberArgument(arguments, 0)));
			WriteText(stdout, fmt::format("{}\n", arguments.size() > 1 ? arguments[1] : std::string_view()));
			return 0;
		}

		// Starts "--onyx-helper <arguments>" in this child's process group (POSIX) or job (Windows), as a program that
		// Onyx does not control would, with this child's standard streams, so the grandchild holds the pipes of its
		// Process too. No argument holds a space or a quote. Its process ID, nullopt when it cannot start.
		std::optional<uint32_t> StartHelperGrandchild(std::initializer_list<std::string_view> arguments)
		{
			const Result<std::string> executable = Paths::GetExecutablePath();
			if (!executable.IsOk())
				return std::nullopt;
#if defined(_WIN32)
			std::string commandLine = fmt::format("\"{}\" {}", executable.GetValue(), Testing::HelperOption);
			for (const std::string_view argument : arguments)
				commandLine += fmt::format(" {}", argument);
			const std::optional<std::wstring> path = Utils::ToUTF16(executable.GetValue());
			std::optional<std::wstring> wideCommandLine = Utils::ToUTF16(commandLine);
			if (!path.has_value() || !wideCommandLine.has_value())
				return std::nullopt;
			// The standard handles that this child inherited are inheritable, and the only handles that are
			STARTUPINFOW startup = {};
			startup.cb = sizeof(startup);
			startup.dwFlags = STARTF_USESTDHANDLES;
			startup.hStdInput = ::GetStdHandle(STD_INPUT_HANDLE);
			startup.hStdOutput = ::GetStdHandle(STD_OUTPUT_HANDLE);
			startup.hStdError = ::GetStdHandle(STD_ERROR_HANDLE);
			PROCESS_INFORMATION information = {};
			if (::CreateProcessW(path->c_str(), wideCommandLine->data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr,
					&startup, &information)
				== FALSE)
				return std::nullopt;
			::CloseHandle(information.hThread);
			::CloseHandle(information.hProcess);
			return static_cast<uint32_t>(information.dwProcessId);
#else
			std::vector<std::string> argumentTexts = { executable.GetValue(), std::string(Testing::HelperOption) };
			for (const std::string_view argument : arguments)
				argumentTexts.emplace_back(argument);
			std::vector<char*> argumentPointers;
			argumentPointers.reserve(argumentTexts.size() + 1);
			for (std::string& text : argumentTexts)
				argumentPointers.push_back(text.data());
			argumentPointers.push_back(nullptr);
			// An empty environment, which the helper needs nothing of
			std::array<char*, 1> environment = { nullptr };
			pid_t child = -1;
			// No attributes or file actions: the grandchild stays in this child's process group and inherits its
			// standard streams
			if (::posix_spawn(
					&child, argumentTexts[0].c_str(), nullptr, nullptr, argumentPointers.data(), environment.data())
				!= 0)
				return std::nullopt;
			return static_cast<uint32_t>(child);
#endif
		}

		// A grandchild that sleeps for LongSleepMs (StartHelperGrandchild)
		std::optional<uint32_t> StartSleepingGrandchild()
		{
			const std::string sleepMs = std::to_string(LongSleepMs);
			return StartHelperGrandchild({ "Sleep", sleepMs });
		}

		// "StartGrandchild": starts a sleeping grandchild (StartSleepingGrandchild), prints its process ID and sleeps
		// until it is killed
		OX_TEST_HELPER(StartGrandchild)
		{
			UseBinaryStreams();
			const std::optional<uint32_t> pid = StartSleepingGrandchild();
			if (!pid.has_value())
				return 1;
			WriteText(stdout, fmt::format("{}\n", pid.value()));
			std::this_thread::sleep_for(std::chrono::milliseconds(LongSleepMs));
			return 0;
		}

		// "StartGrandchildAndExit": starts a sleeping grandchild that holds this child's pipes, prints its process ID
		// and ends with 0 at once, as a program that leaves a server running in the background does
		OX_TEST_HELPER(StartGrandchildAndExit)
		{
			UseBinaryStreams();
			const std::optional<uint32_t> pid = StartSleepingGrandchild();
			if (!pid.has_value())
				return 1;
			WriteText(stdout, fmt::format("{}\n", pid.value()));
			return 0;
		}

		// "StartLateWriterAndExit": prints "early", starts a grandchild that holds this child's pipes and prints "late"
		// LateWriteMs later, and ends with 0 at once, so output arrives after this child's own exit
		OX_TEST_HELPER(StartLateWriterAndExit)
		{
			UseBinaryStreams();
			WriteText(stdout, "early\n");
			const std::string delayMs = std::to_string(LateWriteMs);
			return StartHelperGrandchild({ "SleepThenPrint", delayMs, "late" }).has_value() ? 0 : 1;
		}

#if !defined(_WIN32)
		// "RunWithIgnoredChildSignal": sets SIGCHLD to SIG_IGN, runs "Exit 4" through RunProcess and returns the
		// grandchild's exit code; prints "SIGCHLD restored" when Start put back the default action
		OX_TEST_HELPER(RunWithIgnoredChildSignal)
		{
			UseBinaryStreams();
			struct sigaction ignored = {};
			ignored.sa_handler = SIG_IGN;
			if (::sigaction(SIGCHLD, &ignored, nullptr) != 0)
				return 1;
			const Result<std::string> executable = Paths::GetExecutablePath();
			if (!executable.IsOk())
				return 1;
			const Result<ProcessResult> run =
				RunProcess(ProcessSpecification{ .Executable = executable.GetValue(),
							   .Arguments = { std::string(Testing::HelperOption), "Exit", "4" } },
					ChildTimeoutMs);
			if (!run.IsOk() || run.GetValue().Exit.Kind != ProcessExitKind::Exited)
				return 1;
			struct sigaction current = {};
			if (::sigaction(SIGCHLD, nullptr, &current) == 0 && current.sa_handler == SIG_DFL)
				WriteText(stdout, "SIGCHLD restored\n");
			return static_cast<int>(run.GetValue().Exit.Code);
		}
#endif

		// The first line of text without its "\n"
		std::string_view SplitFirstLine(std::string_view text)
		{
			return text.substr(0, text.find('\n'));
		}

		// The error of result as text, "" for a success: a REQUIRE_MESSAGE argument
		template<typename T>
		std::string DescribeError(const Result<T>& result)
		{
			return result.IsOk() ? std::string() : result.GetError().ToString();
		}

		// The running test executable
		std::string GetTestExecutable()
		{
			Result<std::string> executable = Paths::GetExecutablePath();
			REQUIRE_MESSAGE(executable.IsOk(), DescribeError(executable));
			return std::move(executable).GetValue();
		}

		// "<this executable> --onyx-helper <helper> [arguments]"
		ProcessSpecification MakeHelperSpecification(std::string_view helper, std::vector<std::string> arguments = {})
		{
			arguments.insert(arguments.begin(), { std::string(Testing::HelperOption), std::string(helper) });
			return ProcessSpecification{ .Executable = GetTestExecutable(), .Arguments = std::move(arguments) };
		}

		// Runs specification to its end; a child that cannot start or outlives ChildTimeoutMs fails the case
		ProcessResult RunToEnd(const ProcessSpecification& specification)
		{
			Result<ProcessResult> result = RunProcess(specification, ChildTimeoutMs);
			REQUIRE_MESSAGE(result.IsOk(), DescribeError(result));
			ProcessResult run = std::move(result).GetValue();
			REQUIRE_MESSAGE(
				run.Exit.Kind != ProcessExitKind::TimedOut, "The child timed out; its stderr: ", run.Stderr);
			return run;
		}

		Scope<Process> StartChild(const ProcessSpecification& specification)
		{
			Result<Scope<Process>> started = Process::Start(specification);
			REQUIRE_MESSAGE(started.IsOk(), DescribeError(started));
			return std::move(started).GetValue();
		}

		// The next line on the child's stdout; fails the case when the child ends first or the line is missing after
		// MaxIdlePumps Pump calls (30 s for a silent child; the children awaited here write nothing but the line)
		std::string WaitForLine(Process& process)
		{
			for (int idlePumps = 0; idlePumps < MaxIdlePumps; ++idlePumps)
			{
				if (std::optional<std::string> line = process.TakeStdoutLine(); line.has_value())
					return std::move(line).value();
				if (process.Pump(100))
				{
					std::optional<std::string> line = process.TakeStdoutLine();
					REQUIRE_MESSAGE(
						line.has_value(), "The child ended without the line; its stderr: ", process.TakeStderr());
					return line.value_or(std::string());
				}
			}
			FAIL("The child wrote no line for 30 s");
			return {};
		}

		// How a child ended, with the output that it wrote while WaitForExit waited
		struct ChildEnd
		{
			ProcessExit Exit = {};
			std::string Stdout = {};
			std::string Stderr = {};
		};

		// Pumps until the child is reaped, collecting its output; a child that neither writes nor ends for 30 s fails
		// the case
		ChildEnd WaitForExit(Process& process)
		{
			ChildEnd end;
			int idlePumps = 0;
			while (idlePumps < MaxIdlePumps)
			{
				const bool hasEnded = process.Pump(100);
				const std::string output = process.TakeStdout();
				const std::string errors = process.TakeStderr();
				idlePumps = output.empty() && errors.empty() ? idlePumps + 1 : 0;
				end.Stdout += output;
				end.Stderr += errors;
				if (hasEnded)
				{
					end.Exit = process.GetExit().value_or(ProcessExit{});
					return end;
				}
			}
			FAIL("The child neither wrote nor ended for 30 s; its stderr: ", end.Stderr);
			return end;
		}

		// True while process pid runs: it exists and is no zombie, so a killed process counts as ended before its
		// parent, or init, reaps it
		bool IsRunning(uint32_t pid)
		{
#if defined(_WIN32)
			const HANDLE handle = ::OpenProcess(SYNCHRONIZE, FALSE, pid);
			if (handle == nullptr)
				return false;
			const bool isRunning = ::WaitForSingleObject(handle, 0) == WAIT_TIMEOUT;
			::CloseHandle(handle);
			return isRunning;
#elif defined(__linux__)
			// "<pid> (<name>) <state> ...": the state follows the last ')', since the name may hold any character
			std::ifstream file(fmt::format("/proc/{}/stat", pid));
			std::string status;
			if (!std::getline(file, status))
				return false;
			const size_t nameEnd = status.rfind(')');
			return nameEnd != std::string::npos && nameEnd + 2 < status.size() && status[nameEnd + 2] != 'Z'
				&& status[nameEnd + 2] != 'X';
#else
			std::array<int, 4> query = { CTL_KERN, KERN_PROC, KERN_PROC_PID, static_cast<int>(pid) };
			kinfo_proc information = {};
			size_t size = sizeof(information);
			if (::sysctl(query.data(), static_cast<u_int>(query.size()), &information, &size, nullptr, 0) != 0
				|| size == 0)
				return false;
			return information.kp_proc.p_stat != SZOMB;
#endif
		}

		// True once process pid has ended, polled for up to 10 s: SIGKILL to a group and TerminateJobObject end their
		// processes asynchronously
		bool WaitUntilEnded(uint32_t pid)
		{
			for (int attempt = 0; attempt < 1000; ++attempt)
			{
				if (!IsRunning(pid))
					return true;
				std::this_thread::sleep_for(std::chrono::milliseconds(10));
			}
			return false;
		}

	}

	TEST_SUITE("Platform")
	{
		TEST_CASE("Process: exit codes 0, 1, 2, 3, 4 and 77 are reported")
		{
			for (const uint32_t code : { 0u, 1u, 2u, 3u, 4u, 77u })
			{
				CAPTURE(code);
				const ProcessResult run = RunToEnd(MakeHelperSpecification("Exit", { std::to_string(code) }));
				CHECK(run.Exit.Kind == ProcessExitKind::Exited);
				CHECK(run.Exit.Code == code);
			}
		}

		TEST_CASE("Process: a crashing child is Signaled")
		{
			const ProcessResult run = RunToEnd(MakeHelperSpecification("Crash"));
			CHECK(run.Exit.Kind == ProcessExitKind::Signaled);
#if defined(_WIN32)
			CHECK(run.Exit.Code == static_cast<uint32_t>(EXCEPTION_ACCESS_VIOLATION));
#else
			CHECK(run.Exit.Code == static_cast<uint32_t>(SIGABRT));
#endif
		}

		TEST_CASE("Process: a timeout kills the child")
		{
			// A timeout long enough for the child to print its process ID first, also under a sanitizer
			const Result<ProcessResult> result = RunProcess(
				MakeHelperSpecification("Sleep", { std::to_string(LongSleepMs), "PrintProcessID" }), StartupTimeoutMs);
			REQUIRE_MESSAGE(result.IsOk(), DescribeError(result));
			CHECK(result.GetValue().Exit.Kind == ProcessExitKind::TimedOut);
			CHECK(result.GetValue().Exit.Code == 0);
			CAPTURE(result.GetValue().Stderr);
			const std::optional<uint64_t> pid = ParseNumber(SplitFirstLine(result.GetValue().Stdout));
			REQUIRE(pid.has_value());
			CHECK(WaitUntilEnded(static_cast<uint32_t>(pid.value_or(0))));
		}

		TEST_CASE("Process: a timeout kills descendants that hold the pipes after the child has exited")
		{
			// The child exits at once, while its grandchild keeps the pipes open: RunProcess must still end at its
			// timeout, before the grandchild's 60 s sleep and CTest's timeout, and kill the grandchild
			const Result<ProcessResult> result =
				RunProcess(MakeHelperSpecification("StartGrandchildAndExit"), StartupTimeoutMs);
			REQUIRE_MESSAGE(result.IsOk(), DescribeError(result));
			CHECK(result.GetValue().Exit.Kind == ProcessExitKind::TimedOut);
			CAPTURE(result.GetValue().Stderr);
			const std::optional<uint64_t> grandchild = ParseNumber(SplitFirstLine(result.GetValue().Stdout));
			REQUIRE(grandchild.has_value());
			CHECK(WaitUntilEnded(static_cast<uint32_t>(grandchild.value_or(0))));
		}

		TEST_CASE("Process: Kill after the child's own exit ends descendants that hold the pipes")
		{
			Scope<Process> process = StartChild(MakeHelperSpecification("StartGrandchildAndExit"));
			const std::optional<uint64_t> grandchild = ParseNumber(WaitForLine(*process));
			REQUIRE(grandchild.has_value());
			const auto grandchildPid = static_cast<uint32_t>(grandchild.value_or(0));
			// The child ends while the grandchild still holds the pipes, so Pump cannot finish (IsRunning counts the
			// unreaped child as ended)
			for (int idlePumps = 0; idlePumps < MaxIdlePumps && IsRunning(process->GetPid()); ++idlePumps)
				CHECK_FALSE(process->Pump(100));
			REQUIRE_FALSE(IsRunning(process->GetPid()));
			// This Pump sees the child's own exit before Kill; GetExit reports nothing until Pump has reaped the child,
			// since output may still arrive
			CHECK_FALSE(process->Pump(0));
			CHECK_FALSE(process->GetExit().has_value());
			CHECK(IsRunning(grandchildPid));
			// Kill still reaches the grandchild, and Pump then ends the child's pipes and reaps it with its own exit
			process->Kill();
			const ProcessExit exit = WaitForExit(*process).Exit;
			CHECK(exit.Kind == ProcessExitKind::Exited);
			CHECK(exit.Code == 0);
			CHECK(WaitUntilEnded(grandchildPid));
		}

		TEST_CASE("Process: GetExit stays empty until Pump has reaped the child, so no late output is lost")
		{
			// The child prints "early" and exits at once, while its grandchild holds the pipes and prints "late" later:
			// pumping until GetExit has a value, as Process.h allows, collects both lines
			Scope<Process> process = StartChild(MakeHelperSpecification("StartLateWriterAndExit"));
			std::string output;
			std::string errors;
			for (int pumps = 0; pumps < MaxIdlePumps && !process->GetExit().has_value(); ++pumps)
			{
				process->Pump(100);
				output += process->TakeStdout();
				errors += process->TakeStderr();
			}
			CAPTURE(errors);
			const std::optional<ProcessExit> exit = process->GetExit();
			REQUIRE(exit.has_value());
			CHECK(exit.value_or(ProcessExit{}).Kind == ProcessExitKind::Exited);
			CHECK(exit.value_or(ProcessExit{}).Code == 0);
			CHECK(output == "early\nlate\n");
		}

		TEST_CASE("Process: an inherited SIGCHLD of SIG_IGN does not lose the child's exit")
		{
#if defined(_WIN32)
			// Windows has no SIGCHLD; its exits come from the process handle
			const ProcessResult run = RunToEnd(MakeHelperSpecification("Exit", { "4" }));
			CHECK(run.Exit.Code == 4);
#else
			// A helper child ignores SIGCHLD, as a process started by a parent that ignores it does, and then runs a
			// grandchild through RunProcess, whose exit code it returns
			const ProcessResult run = RunToEnd(MakeHelperSpecification("RunWithIgnoredChildSignal"));
			CAPTURE(run.Stderr);
			CHECK(run.Exit.Kind == ProcessExitKind::Exited);
			CHECK(run.Exit.Code == 4);
			CHECK(run.Stdout == "SIGCHLD restored\n");
#endif
		}

		TEST_CASE("Process: 16 MiB on stdout and stderr do not deadlock")
		{
			constexpr uint64_t StreamBytes = uint64_t{ 16 } * 1024 * 1024;
			const ProcessResult run = RunToEnd(MakeHelperSpecification("Spam", { std::to_string(StreamBytes) }));
			CHECK(run.Exit.Kind == ProcessExitKind::Exited);
			CHECK(run.Exit.Code == 0);
			CHECK_FALSE(run.OutputTruncated);
			REQUIRE(run.Stdout.size() == StreamBytes);
			REQUIRE(run.Stderr.size() == StreamBytes);
			size_t mismatches = 0;
			for (uint64_t offset = 0; offset < StreamBytes; ++offset)
			{
				const auto index = static_cast<size_t>(offset);
				if (run.Stdout[index] != GetSpamByte(true, offset) || run.Stderr[index] != GetSpamByte(false, offset))
					++mismatches;
			}
			CHECK(mismatches == 0);
		}

		TEST_CASE("Process: MaxOutputBytes discards the rest of each stream and reports the truncation")
		{
			ProcessSpecification specification = MakeHelperSpecification("Spam", { std::to_string(1024 * 1024) });
			specification.MaxOutputBytes = 1000;
			const ProcessResult run = RunToEnd(specification);
			CHECK(run.Exit.Kind == ProcessExitKind::Exited);
			CHECK(run.Exit.Code == 0);
			CHECK(run.OutputTruncated);
			REQUIRE(run.Stdout.size() == 1000);
			REQUIRE(run.Stderr.size() == 1000);
			CHECK(run.Stdout.substr(0, 3) == "abc");
			CHECK(run.Stderr.substr(0, 3) == "ABC");
		}

		TEST_CASE("Process: WriteStdin reaches the child while TakeStdoutLine splits its output into lines")
		{
			Scope<Process> process = StartChild(MakeHelperSpecification("Echo"));
			const auto write = [&](std::string_view text) {
				const Result<void> written = process->WriteStdin(std::as_bytes(std::span(text.data(), text.size())));
				REQUIRE_MESSAGE(written.IsOk(), DescribeError(written));
			};
			// WaitForLine stops the case when no line comes, so it runs as a statement, never inside a CHECK
			write("first line\n");
			const std::string first = WaitForLine(*process);
			CHECK(first == "first line");
			write("second\r\nthird\n");
			const std::string second = WaitForLine(*process);
			const std::string third = WaitForLine(*process);
			CHECK(second == "second");
			CHECK(third == "third");

			// 4 MiB in one call: the child echoes while it reads, so WriteStdin must drain stdout meanwhile
			std::string payload;
			for (int line = 0; line < 65536; ++line)
				payload += fmt::format("{:062}\n", line);
			REQUIRE(payload.size() == 4 * 1024 * 1024 - 65536);
			write(payload);
			process->CloseStdin();
			const ChildEnd end = WaitForExit(*process);
			CHECK(end.Exit.Kind == ProcessExitKind::Exited);
			CHECK(end.Exit.Code == 0);
			CHECK(end.Stdout == payload);
			CHECK_FALSE(process->TakeStdoutLine().has_value());
			CHECK_FALSE(process->IsOutputTruncated());

			// Its stdin is gone, and so is the child
			const Result<void> late = process->WriteStdin(std::as_bytes(std::span("late", 4)));
			REQUIRE_FALSE(late.IsOk());
			CHECK(late.GetError().Code == ErrorCode::IOError);
		}

		TEST_CASE("Process: ReadEnvironmentVariable returns UTF-8 values and nullopt for an unset name")
		{
			// Two-, three- and four-byte UTF-8 sequences; on Windows they pass through UTF-16 in both directions
			const std::string value = "Grüße, 世界 \U0001F642";
			ProcessSpecification specification =
				MakeHelperSpecification("Env", { "ONYX_TEST_UTF8", "ONYX_TEST_UNSET" });
			specification.Environment = { EnvironmentVariable{ .Name = "ONYX_TEST_UTF8", .Value = value },
				EnvironmentVariable{ .Name = "ONYX_TEST_UNSET", .Value = std::nullopt } };
			const ProcessResult run = RunToEnd(specification);
			CHECK(run.Exit.Kind == ProcessExitKind::Exited);
			CHECK(run.Exit.Code == 0);
			CHECK(run.Stdout == fmt::format("ONYX_TEST_UTF8={}\nONYX_TEST_UNSET is unset\n", value));

			// The same in this process
			REQUIRE(WriteEnvironmentVariable("ONYX_TEST_UTF8", value).IsOk());
			CHECK(ReadEnvironmentVariable("ONYX_TEST_UTF8") == value);
			REQUIRE(WriteEnvironmentVariable("ONYX_TEST_UTF8", std::nullopt).IsOk());
			CHECK_FALSE(ReadEnvironmentVariable("ONYX_TEST_UTF8").has_value());
			// Names that no variable can have
			CHECK_FALSE(ReadEnvironmentVariable("").has_value());
			CHECK_FALSE(ReadEnvironmentVariable("A=B").has_value());
		}

		TEST_CASE("Process: WriteEnvironmentVariable sets, replaces, empties and removes a variable")
		{
			constexpr std::string_view Name = "ONYX_TEST_WRITE";
			REQUIRE(WriteEnvironmentVariable(Name, std::nullopt).IsOk());
			CHECK_FALSE(ReadEnvironmentVariable(Name).has_value());
			REQUIRE(WriteEnvironmentVariable(Name, "one").IsOk());
			CHECK(ReadEnvironmentVariable(Name) == "one");
			REQUIRE(WriteEnvironmentVariable(Name, "two").IsOk());
			CHECK(ReadEnvironmentVariable(Name) == "two");
			// An empty value is a value
			REQUIRE(WriteEnvironmentVariable(Name, "").IsOk());
			CHECK(ReadEnvironmentVariable(Name) == "");
			REQUIRE(WriteEnvironmentVariable(Name, std::nullopt).IsOk());
			CHECK_FALSE(ReadEnvironmentVariable(Name).has_value());
			// Removing an absent variable changes nothing
			CHECK(WriteEnvironmentVariable(Name, std::nullopt).IsOk());
			// A value that holds U+0000 cannot be stored
			const Result<void> nul = WriteEnvironmentVariable(Name, std::string_view("a\0b", 3));
			REQUIRE_FALSE(nul.IsOk());
			CHECK(nul.GetError().Code == ErrorCode::InvalidArgument);
			CHECK_FALSE(ReadEnvironmentVariable(Name).has_value());
			// The name rules are asserted
			CHECK_THROWS_AS(static_cast<void>(WriteEnvironmentVariable("A=B", "x")), Testing::AssertionFailure);
			CHECK_THROWS_AS(static_cast<void>(WriteEnvironmentVariable("", "x")), Testing::AssertionFailure);
		}

		TEST_CASE("Process: environment changes reach the child")
		{
			REQUIRE(WriteEnvironmentVariable("ONYX_TEST_INHERITED", "from the parent").IsOk());
			REQUIRE(WriteEnvironmentVariable("ONYX_TEST_REMOVED", "removed for the child").IsOk());
			ProcessSpecification specification = MakeHelperSpecification("Env",
				{ "ONYX_TEST_INHERITED", "ONYX_TEST_ADDED", "ONYX_TEST_REMOVED", "ONYX_TEST_REPLACED",
					"ONYX_TEST_EMPTY" });
			// Applied in order: the later change of a name wins
			specification.Environment = { EnvironmentVariable{ .Name = "ONYX_TEST_ADDED", .Value = "added" },
				EnvironmentVariable{ .Name = "ONYX_TEST_REMOVED", .Value = std::nullopt },
				EnvironmentVariable{ .Name = "ONYX_TEST_REPLACED", .Value = "first" },
				EnvironmentVariable{ .Name = "ONYX_TEST_REPLACED", .Value = "second" },
				EnvironmentVariable{ .Name = "ONYX_TEST_EMPTY", .Value = "" } };
			const ProcessResult run = RunToEnd(specification);
			CHECK(run.Exit.Kind == ProcessExitKind::Exited);
			CHECK(run.Exit.Code == 0);
			CHECK(run.Stdout
				== "ONYX_TEST_INHERITED=from the parent\nONYX_TEST_ADDED=added\nONYX_TEST_REMOVED is unset\n"
				   "ONYX_TEST_REPLACED=second\nONYX_TEST_EMPTY=\n");
			// This process's environment is unchanged
			CHECK_FALSE(ReadEnvironmentVariable("ONYX_TEST_ADDED").has_value());
			CHECK(ReadEnvironmentVariable("ONYX_TEST_REMOVED") == "removed for the child");
		}

		TEST_CASE("Process: only the three pipes are inherited")
		{
#if defined(_WIN32)
			// An inheritable handle that a plain CreateProcessW with bInheritHandles would pass on: a temporary file,
			// deleted when the handle closes
			SECURITY_ATTRIBUTES inheritable = {};
			inheritable.nLength = sizeof(inheritable);
			inheritable.bInheritHandle = TRUE;
			const std::string path =
				fmt::format("{}/Tmp/InheritanceProbe.{}", Testing::GetTestOutputDirectory(), GetCurrentProcessID());
			const std::optional<std::wstring> widePath = Utils::ToUTF16(path);
			REQUIRE(widePath.has_value());
			const HANDLE probe =
				::CreateFileW(widePath->c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
					&inheritable, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
			REQUIRE(probe != INVALID_HANDLE_VALUE);
			const ProcessResult run = RunToEnd(MakeHelperSpecification(
				"CheckInheritance", { std::to_string(reinterpret_cast<uintptr_t>(probe)), path }));
			::CloseHandle(probe);
#else
			// A pipe without O_CLOEXEC, which a plain posix_spawn would pass on
			std::array<int, 2> probe = { -1, -1 };
			REQUIRE(::pipe(probe.data()) == 0);
			struct stat information = {};
			REQUIRE(::fstat(probe[1], &information) == 0);
			const ProcessResult run = RunToEnd(MakeHelperSpecification("CheckInheritance",
				{ std::to_string(probe[1]), std::to_string(static_cast<uint64_t>(information.st_dev)),
					std::to_string(static_cast<uint64_t>(information.st_ino)) }));
			::close(probe[0]);
			::close(probe[1]);
#endif
			// A failing child says why on its standard error, such as an argument that it could not read
			CAPTURE(run.Stderr);
			CHECK(run.Exit.Kind == ProcessExitKind::Exited);
			CHECK(run.Exit.Code == 0);
			CHECK(run.Stdout == "pipe\npipe\npipe\nnot inherited\n");
		}

		TEST_CASE("Process: CheckInheritance reads 20-digit numbers and refuses 21 digits and values above uint64_t")
		{
			// The parser: every uint64_t in 1 to 20 digits, leading zeros included, and no other text
			CHECK(ParseNumber("0") == uint64_t{ 0 });
			CHECK(ParseNumber("00000000000000000001") == uint64_t{ 1 });
			CHECK(ParseNumber("10000000000000000000") == uint64_t{ 10'000'000'000'000'000'000u });
			CHECK(ParseNumber("18446744073709551615") == std::numeric_limits<uint64_t>::max());
			const std::array<std::string_view, 11> notNumbers = { "", "18446744073709551616", "99999999999999999999",
				"100000000000000000000", "000000000000000000001", "+1", "-1", " 1", "1 ", "1a", "0x1" };
			for (const std::string_view text : notNumbers)
			{
				const std::string shown(text);
				CAPTURE(shown);
				CHECK_FALSE(ParseNumber(text).has_value());
			}

			// The helper in a child: 20-digit numbers give its report for an identity that it does not find, and a
			// value above uint64_t or a 21-digit one fails it with "Argument <n> of the helper is no number"
			constexpr std::string_view NoNumber = "of the helper is no number";
			struct Refusal
			{
				std::vector<std::string> Arguments = {};
				std::string Message = {};
			};
#if defined(_WIN32)
			// A handle value that no handle has, since user-mode handle values are small; the path is never opened
			const std::string path = fmt::format("{}/Tmp/NoInheritanceProbe", Testing::GetTestOutputDirectory());
			const std::vector<std::string> found = { "10000000000000000000", path };
			const std::array<Refusal, 2> refusals = {
				Refusal{ .Arguments = { "18446744073709551616", path },
					.Message = "CheckInheritance: Argument 1 of the helper is no number" },
				Refusal{ .Arguments = { "100000000000000000000", path },
					.Message = "CheckInheritance: Argument 1 of the helper is no number" }
			};
#else
			// Standard input, a pipe, against the largest inode and a device number that no file has: Linux reports
			// 32-bit device numbers, and macOS's 32-bit dev_t cast to uint64_t is below 2^31 or at least 2^64 - 2^31
			const std::vector<std::string> found = { "0", "10000000000000000000", "18446744073709551615" };
			const std::array<Refusal, 2> refusals = {
				Refusal{ .Arguments = { "0", "18446744073709551616", "18446744073709551615" },
					.Message = "CheckInheritance: Argument 2 of the helper is no number" },
				Refusal{ .Arguments = { "0", "10000000000000000000", "100000000000000000000" },
					.Message = "CheckInheritance: Argument 3 of the helper is no number" }
			};
#endif
			const ProcessResult run = RunToEnd(MakeHelperSpecification("CheckInheritance", found));
			CAPTURE(run.Stderr);
			CHECK(run.Exit.Kind == ProcessExitKind::Exited);
			CHECK(run.Exit.Code == 0);
			CHECK(run.Stdout == "pipe\npipe\npipe\nnot inherited\n");
			CHECK(CountOccurrences(run.Stderr, NoNumber) == 0);
			for (const Refusal& refusal : refusals)
			{
				CAPTURE(refusal.Message);
				const ProcessResult refused = RunToEnd(MakeHelperSpecification("CheckInheritance", refusal.Arguments));
				CAPTURE(refused.Stderr);
				CHECK(refused.Exit.Kind == ProcessExitKind::Exited);
				CHECK(refused.Exit.Code == 1);
				CHECK(CountOccurrences(refused.Stderr, refusal.Message) == 1);
				CHECK(CountOccurrences(refused.Stderr, NoNumber) == 1);
			}
		}

		TEST_CASE("Process: IsProcessAlive is true for a child until it is reaped")
		{
			CHECK(IsProcessAlive(GetCurrentProcessID()));
			CHECK_FALSE(IsProcessAlive(0));
#if defined(_WIN32)
			// Windows has no zombies: a child is alive while it runs (STILL_ACTIVE), and gone once Pump saw it end
			Scope<Process> process = StartChild(MakeHelperSpecification("Sleep", { std::to_string(LongSleepMs) }));
			const uint32_t pid = process->GetPid();
			CHECK(IsProcessAlive(pid));
			process->Kill();
			// WaitForExit stops the case when the child never ends, so it runs as a statement, never inside a CHECK
			const ChildEnd killed = WaitForExit(*process);
			CHECK(killed.Exit.Kind == ProcessExitKind::Killed);
			CHECK_FALSE(IsProcessAlive(pid));
#else
			Scope<Process> process = StartChild(MakeHelperSpecification("Exit", { "0" }));
			const uint32_t pid = process->GetPid();
			CHECK(IsProcessAlive(pid));
			// Waits until the child has ended without reaping it (WNOWAIT): an exited child is a zombie until reaped
			siginfo_t information = {};
			int waited = -1;
			do
			{
				waited = ::waitid(P_PID, static_cast<id_t>(pid), &information, WEXITED | WNOWAIT);
			} while (waited != 0 && errno == EINTR);
			REQUIRE(waited == 0);
			CHECK(IsProcessAlive(pid));
			const ProcessExit exit = WaitForExit(*process).Exit;
			CHECK(exit.Kind == ProcessExitKind::Exited);
			CHECK(exit.Code == 0);
			CHECK_FALSE(IsProcessAlive(pid));
#endif
		}

		TEST_CASE("Process: Kill ends the child with its descendants and reports Killed")
		{
			Scope<Process> process = StartChild(MakeHelperSpecification("StartGrandchild"));
			const std::optional<uint64_t> grandchild = ParseNumber(WaitForLine(*process));
			REQUIRE(grandchild.has_value());
			const auto grandchildPid = static_cast<uint32_t>(grandchild.value_or(0));
			CHECK(IsRunning(grandchildPid));
			process->Kill();
			const ProcessExit exit = WaitForExit(*process).Exit;
			CHECK(exit.Kind == ProcessExitKind::Killed);
			CHECK(exit.Code == 0);
			// The grandchild's end is asynchronous (SIGKILL to the group, TerminateJobObject): up to 10 s
			bool isGrandchildRunning = true;
			for (int attempt = 0; attempt < 1000 && isGrandchildRunning; ++attempt)
			{
				isGrandchildRunning = IsRunning(grandchildPid);
				if (isGrandchildRunning)
					std::this_thread::sleep_for(std::chrono::milliseconds(10));
			}
			CHECK_FALSE(isGrandchildRunning);
			// Kill after the end does nothing
			process->Kill();
			CHECK(process->GetExit().has_value());
		}

		TEST_CASE("Process: the destructor kills a running child and reaps it")
		{
			uint32_t pid = 0;
			{
				const Scope<Process> process =
					StartChild(MakeHelperSpecification("Sleep", { std::to_string(LongSleepMs) }));
				pid = process->GetPid();
				CHECK(IsProcessAlive(pid));
			}
			CHECK_FALSE(IsProcessAlive(pid));
		}

		TEST_CASE("Process: GetPid is the child's GetCurrentProcessID")
		{
			Scope<Process> process = StartChild(MakeHelperSpecification("PrintProcessID"));
			const std::string line = WaitForLine(*process);
			CHECK(line == std::to_string(process->GetPid()));
			const ChildEnd end = WaitForExit(*process);
			CHECK(end.Exit.Code == 0);
#if defined(_WIN32)
			CHECK(GetCurrentProcessID() == ::GetCurrentProcessId());
#else
			CHECK(GetCurrentProcessID() == static_cast<uint32_t>(::getpid()));
#endif
		}

		TEST_CASE("Process: a working directory is used, and an empty one keeps this process's")
		{
			// The physical path that the child reports for the compiled-in TestOutput directory
#if defined(_WIN32)
			const std::string expected = Testing::GetTestOutputDirectory();
			std::array<wchar_t, 32768> current = {};
			REQUIRE(::_wgetcwd(current.data(), static_cast<int>(current.size())) != nullptr);
			const std::string currentDirectory = Utils::ToUTF8Path(current.data());
#else
			std::array<char, PATH_MAX> resolved = {};
			REQUIRE(::realpath(Testing::GetTestOutputDirectory().c_str(), resolved.data()) != nullptr);
			const std::string expected = resolved.data();
			std::array<char, PATH_MAX> current = {};
			REQUIRE(::getcwd(current.data(), current.size()) != nullptr);
			const std::string currentDirectory = current.data();
#endif
			ProcessSpecification specification = MakeHelperSpecification("PrintWorkingDirectory");
			specification.WorkingDirectory = Testing::GetTestOutputDirectory();
			const ProcessResult given = RunToEnd(specification);
			CHECK(given.Exit.Code == 0);
			CHECK(given.Stdout == expected + "\n");
			const ProcessResult inherited = RunToEnd(MakeHelperSpecification("PrintWorkingDirectory"));
			CHECK(inherited.Exit.Code == 0);
			CHECK(inherited.Stdout == currentDirectory + "\n");
		}

		TEST_CASE("Process: a missing executable fails to start with IOError naming it")
		{
			const std::string missing = Testing::GetTestOutputDirectory() + "/NoSuchExecutable";
			const Result<Scope<Process>> started = Process::Start(ProcessSpecification{ .Executable = missing });
			REQUIRE_FALSE(started.IsOk());
			CHECK(started.GetError().Code == ErrorCode::IOError);
			CHECK(started.GetError().Message.find(missing) != std::string::npos);
			const Result<ProcessResult> run = RunProcess(ProcessSpecification{ .Executable = missing }, ChildTimeoutMs);
			REQUIRE_FALSE(run.IsOk());
			CHECK(run.GetError().Code == ErrorCode::IOError);
			// A relative path is a programmer error
			CHECK_THROWS_AS(static_cast<void>(Process::Start(ProcessSpecification{ .Executable = "NoSuchExecutable" })),
				Testing::AssertionFailure);
		}

#if defined(__linux__)
		TEST_CASE("Process: GetMathLibraryVersion names glibc and its version on Linux")
		{
			CHECK(GetMathLibraryVersion() == fmt::format("glibc {}", ::gnu_get_libc_version()));
		}
#elif defined(__APPLE__)
		TEST_CASE("Process: GetMathLibraryVersion names macOS and its version on macOS")
		{
			std::array<char, 64> version = {};
			size_t size = version.size();
			REQUIRE(::sysctlbyname("kern.osproductversion", version.data(), &size, nullptr, 0) == 0);
			CHECK(GetMathLibraryVersion() == fmt::format("macOS {}", version.data()));
		}
#elif defined(_WIN32)
		TEST_CASE("Process: GetMathLibraryVersion names the UCRT and the Windows SDK version on Windows")
		{
			const std::string version = GetMathLibraryVersion();
			CHECK(version.starts_with("UCRT 10.0."));
		}
#endif
	}

}
