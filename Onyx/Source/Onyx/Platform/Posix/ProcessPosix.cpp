#include "oxpch.h"

#include "Onyx/Platform/Internal/ProcessPosix.h"

#include "Onyx/Platform/Internal/NativeFileSystem.h"
#include "Onyx/Platform/Internal/ProcessOutput.h"
#include "Onyx/Platform/Process.h"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// Process.h on Linux and macOS (Design/Core.md §3.3, C12, §6): posix_spawn without a shell or PATH search, three
// close-on-exec pipes that the calling thread drains with poll, the child leading its own process group, and SIGKILL to
// that group. Where Linux and macOS differ, Internal/ProcessPosix.h decides.
namespace Onyx {

	namespace {

		using SteadyClock = std::chrono::steady_clock;

		// Output pipes are read in chunks of this size, and one Pump reads at most MaxBytesPerPump bytes per stream
		// before it returns, so a child that writes without pause cannot keep its caller past a timeout
		constexpr size_t ReadChunkBytes = size_t{ 64 } * 1024;
		constexpr size_t MaxBytesPerPump = size_t{ 4 } * 1024 * 1024;
		// poll wakes at least this often while output pipes are open, so the exit of a killed child whose pipes an
		// escaped descendant still holds is noticed
		constexpr int MaxPollSliceMs = 100;
		// POSIX cannot poll for a child's exit, so once both output pipes have ended Pump checks for it after 1 ms,
		// then backs off to this interval
		constexpr int MaxExitPollMs = 20;

		std::string DescribeError(int error)
		{
			return std::generic_category().message(error);
		}

		// The milliseconds left until deadline, rounded up and at least 0
		int GetRemainingMs(SteadyClock::time_point deadline)
		{
			const SteadyClock::duration remaining = deadline - SteadyClock::now();
			if (remaining <= SteadyClock::duration::zero())
				return 0;
			const auto milliseconds = std::chrono::ceil<std::chrono::milliseconds>(remaining).count();
			return static_cast<int>(std::min<decltype(milliseconds)>(milliseconds, std::numeric_limits<int>::max()));
		}

		// One owned file descriptor, closed by the destructor
		class FileDescriptor
		{
		public:
			FileDescriptor() = default;
			explicit FileDescriptor(int descriptor)
				: m_Descriptor(descriptor)
			{}
			~FileDescriptor() { Close(); }

			FileDescriptor(FileDescriptor&& other) noexcept
				: m_Descriptor(std::exchange(other.m_Descriptor, -1))
			{}
			FileDescriptor& operator=(FileDescriptor&& other) noexcept
			{
				if (this != &other)
				{
					Close();
					m_Descriptor = std::exchange(other.m_Descriptor, -1);
				}
				return *this;
			}
			FileDescriptor(const FileDescriptor&) = delete;
			FileDescriptor& operator=(const FileDescriptor&) = delete;

			int Get() const { return m_Descriptor; }
			bool IsOpen() const { return m_Descriptor >= 0; }

			// Closes the descriptor; close(2) frees it also when interrupted, so it is never retried
			void Close()
			{
				if (m_Descriptor >= 0)
					::close(m_Descriptor);
				m_Descriptor = -1;
			}
		private:
			int m_Descriptor = -1;
		};

		// The two ends of one pipe
		struct Pipe
		{
			FileDescriptor Read = {};
			FileDescriptor Write = {};
		};

		// Gives end a number of 3 or above, so the dup2 actions that place the child's ends on 0, 1 and 2 never meet
		// a descriptor that already has the number of another target (a parent that closed its own standard streams)
		int MoveAboveStandardStreams(FileDescriptor& end)
		{
			if (end.Get() > STDERR_FILENO)
				return 0;
			const int moved = ::fcntl(end.Get(), F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
			if (moved < 0)
				return errno;
			end = FileDescriptor(moved);
			return 0;
		}

		// A pipe whose ends are close-on-exec and numbered 3 or above; 0 or the errno value of the failure
		int CreatePipe(Pipe& pipe)
		{
			std::array<int, 2> ends = { -1, -1 };
			if (const int error = Utils::CreateCloseOnExecPipe(ends); error != 0)
				return error;
			pipe.Read = FileDescriptor(ends[0]);
			pipe.Write = FileDescriptor(ends[1]);
			if (const int error = MoveAboveStandardStreams(pipe.Read); error != 0)
				return error;
			return MoveAboveStandardStreams(pipe.Write);
		}

		// Makes reads and writes of descriptor fail with EAGAIN instead of blocking: Pump and WriteStdin wait in poll
		int SetNonBlocking(const FileDescriptor& descriptor)
		{
			const int flags = ::fcntl(descriptor.Get(), F_GETFL);
			if (flags < 0)
				return errno;
			// The status flags are bits, which fcntl takes as an int
			const auto nonBlocking =
				static_cast<int>(static_cast<unsigned int>(flags) | static_cast<unsigned int>(O_NONBLOCK));
			if (::fcntl(descriptor.Get(), F_SETFL, nonBlocking) < 0)
				return errno;
			return 0;
		}

		// posix_spawn's file actions and attributes, destroyed with the scope
		class SpawnConfiguration
		{
		public:
			SpawnConfiguration()
			{
				m_ActionsError = ::posix_spawn_file_actions_init(&m_Actions);
				m_AttributesError = ::posix_spawnattr_init(&m_Attributes);
			}
			~SpawnConfiguration()
			{
				if (m_ActionsError == 0)
					::posix_spawn_file_actions_destroy(&m_Actions);
				if (m_AttributesError == 0)
					::posix_spawnattr_destroy(&m_Attributes);
			}

			SpawnConfiguration(const SpawnConfiguration&) = delete;
			SpawnConfiguration& operator=(const SpawnConfiguration&) = delete;

			// Configures the child: the pipe ends on 0, 1 and 2 and no other descriptor, the working directory, its own
			// process group, no blocked signal and every signal at its default action (an ignored SIGPIPE or SIGINT of
			// this process never reaches the child). 0 or the errno value of the failure.
			int Configure(const Pipe& input, const Pipe& output, const Pipe& error, const std::string& workingDirectory)
			{
				if (m_ActionsError != 0)
					return m_ActionsError;
				if (m_AttributesError != 0)
					return m_AttributesError;
				// The flags are bits, which posix_spawnattr_setflags takes as a short
				unsigned int flags = static_cast<unsigned int>(POSIX_SPAWN_SETPGROUP)
					| static_cast<unsigned int>(POSIX_SPAWN_SETSIGMASK)
					| static_cast<unsigned int>(POSIX_SPAWN_SETSIGDEF);
				int result = ::posix_spawn_file_actions_adddup2(&m_Actions, input.Read.Get(), STDIN_FILENO);
				if (result == 0)
					result = ::posix_spawn_file_actions_adddup2(&m_Actions, output.Write.Get(), STDOUT_FILENO);
				if (result == 0)
					result = ::posix_spawn_file_actions_adddup2(&m_Actions, error.Write.Get(), STDERR_FILENO);
				if (result == 0)
					result = Utils::RestrictInheritance(m_Actions, flags);
				if (result == 0 && !workingDirectory.empty())
					result = ::posix_spawn_file_actions_addchdir_np(&m_Actions, workingDirectory.c_str());
				if (result == 0)
					result = ::posix_spawnattr_setpgroup(&m_Attributes, 0);
				// Unqualified: macOS's <signal.h> also defines the sigset functions as macros, which "::" would break
				sigset_t signals;
				static_cast<void>(sigemptyset(&signals));
				if (result == 0)
					result = ::posix_spawnattr_setsigmask(&m_Attributes, &signals);
				static_cast<void>(sigfillset(&signals));
				if (result == 0)
					result = ::posix_spawnattr_setsigdefault(&m_Attributes, &signals);
				if (result == 0)
					result = ::posix_spawnattr_setflags(&m_Attributes, static_cast<short>(flags));
				return result;
			}

			const posix_spawn_file_actions_t* GetActions() const { return &m_Actions; }
			const posix_spawnattr_t* GetAttributes() const { return &m_Attributes; }
		private:
			posix_spawn_file_actions_t m_Actions = {};
			posix_spawnattr_t m_Attributes = {};
			int m_ActionsError = 0;
			int m_AttributesError = 0;
		};

		// The pointers that posix_spawn takes: one per string, then nullptr. Valid while strings is unchanged.
		std::vector<char*> MakePointerArray(std::vector<std::string>& strings)
		{
			std::vector<char*> pointers;
			pointers.reserve(strings.size() + 1);
			for (std::string& text : strings)
				pointers.push_back(text.data());
			pointers.push_back(nullptr);
			return pointers;
		}

		// The name of an environment entry "NAME=VALUE"
		std::string_view GetEntryName(std::string_view entry)
		{
			return entry.substr(0, entry.find('='));
		}

		// The child's environment: this process's, with changes applied in order; names compare byte for byte
		std::vector<std::string> BuildEnvironment(std::span<const EnvironmentVariable> changes)
		{
			std::vector<std::string> entries;
			for (char** entry = Utils::GetProcessEnvironment(); entry != nullptr && *entry != nullptr; ++entry)
				entries.emplace_back(*entry);
			for (const EnvironmentVariable& change : changes)
			{
				std::erase_if(entries, [&](const std::string& entry) { return GetEntryName(entry) == change.Name; });
				if (change.Value.has_value())
					entries.push_back(fmt::format("{}={}", change.Name, change.Value.value()));
			}
			return entries;
		}

		// The first part of specification that a C string cannot carry, because it holds a NUL byte; nullopt when
		// there is none
		std::optional<std::string> FindNulByte(const ProcessSpecification& specification)
		{
			constexpr char Nul = '\0';
			if (specification.Executable.find(Nul) != std::string::npos)
				return std::string("the executable path holds a NUL byte");
			for (size_t index = 0; index < specification.Arguments.size(); ++index)
			{
				if (specification.Arguments[index].find(Nul) != std::string::npos)
					return fmt::format("argument {} holds a NUL byte", index + 1);
			}
			if (specification.WorkingDirectory.find(Nul) != std::string::npos)
				return std::string("the working directory holds a NUL byte");
			for (const EnvironmentVariable& variable : specification.Environment)
			{
				if (variable.Name.find(Nul) != std::string::npos
					|| (variable.Value.has_value() && variable.Value->find(Nul) != std::string::npos))
					return fmt::format("the environment variable \"{}\" holds a NUL byte", variable.Name);
			}
			return std::nullopt;
		}

		// A SIGCHLD disposition of SIG_IGN, or the SA_NOCLDWAIT flag, makes the kernel reap every child at once, so
		// Process could neither learn its exit nor keep its pid reserved for Kill. A process inherits an ignored
		// SIGCHLD across execve from a parent that ignores it (a Python wrapper, a daemon), which is the environment's
		// choice, not a programmer error, so Start puts back the default action, under which SIGCHLD is ignored as well
		// but children wait to be reaped, and keeps a handler that someone installed. 0, or the errno value of the
		// failure.
		int RestoreChildReaping()
		{
			struct sigaction current = {};
			if (::sigaction(SIGCHLD, nullptr, &current) != 0)
				return errno;
			const bool isIgnored =
				(static_cast<unsigned int>(current.sa_flags) & static_cast<unsigned int>(SA_SIGINFO)) == 0
				&& current.sa_handler == SIG_IGN;
			const bool isNoWait =
				(static_cast<unsigned int>(current.sa_flags) & static_cast<unsigned int>(SA_NOCLDWAIT)) != 0;
			if (!isIgnored && !isNoWait)
				return 0;
			if (isIgnored)
				current.sa_handler = SIG_DFL;
			current.sa_flags = static_cast<int>(
				static_cast<unsigned int>(current.sa_flags) & ~static_cast<unsigned int>(SA_NOCLDWAIT));
			if (::sigaction(SIGCHLD, &current, nullptr) != 0)
				return errno;
			return 0;
		}

		Error MakeStartError(std::string_view executable, std::string_view reason)
		{
			return Error{ .Code = ErrorCode::IOError,
				.Message = fmt::format("Cannot start the process \"{}\": {}", executable, reason) };
		}

		// Reads what the output pipe holds into output, at most MaxBytesPerPump bytes, and closes the pipe at its end
		// or on a read error. True when bytes arrived or the pipe ended.
		bool ReadStream(FileDescriptor& pipe, Utils::ProcessOutput& output, std::vector<char>& chunk)
		{
			if (!pipe.IsOpen())
				return false;
			bool hasProgressed = false;
			size_t total = 0;
			while (total < MaxBytesPerPump)
			{
				const ssize_t count = ::read(pipe.Get(), chunk.data(), chunk.size());
				if (count > 0)
				{
					output.Append(std::string_view(chunk.data(), static_cast<size_t>(count)));
					total += static_cast<size_t>(count);
					hasProgressed = true;
					continue;
				}
				if (count < 0 && errno == EINTR)
					continue;
				if (count < 0 && errno == EAGAIN)
					return hasProgressed;
				// End of file, or a read error, which ends the stream as well
				pipe.Close();
				return true;
			}
			return hasProgressed;
		}

	}

	struct Process::Implementation
	{
		explicit Implementation(const ProcessSpecification& specification, pid_t pid)
			: Executable(specification.Executable),
			  Pid(pid),
			  StdoutBuffer(specification.MaxOutputBytes),
			  StderrBuffer(specification.MaxOutputBytes)
		{}

		// Reads what the output pipes hold. True when bytes arrived or a pipe ended.
		bool ReadOutput()
		{
			const bool readStdout = ReadStream(Stdout, StdoutBuffer, ReadChunk);
			const bool readStderr = ReadStream(Stderr, StderrBuffer, ReadChunk);
			return readStdout || readStderr;
		}

		// Records the exit once the child has ended, without reaping it (waitid with WNOWAIT): the unreaped child keeps
		// its pid and its process-group ID reserved, so Kill can still reach descendants that hold the output pipes
		void ObserveExit()
		{
			if (Exit.has_value())
				return;
			siginfo_t information = {};
			int result = 0;
			do
			{
				result = ::waitid(P_PID, static_cast<id_t>(Pid), &information, WEXITED | WNOHANG | WNOWAIT);
			} while (result < 0 && errno == EINTR);
			if (result < 0)
			{
				// ECHILD: something else reaped the child, which only a waitpid(-1) elsewhere in this process can do,
				// since Start resets an ignored SIGCHLD
				OX_CORE_ASSERT(false, "The child process {} of \"{}\" was reaped outside Process: {}", Pid, Executable,
					DescribeError(errno));
				Exit = ProcessExit{ .Kind = IsKillRequested ? ProcessExitKind::Killed : ProcessExitKind::Exited };
				IsReaped = true;
				return;
			}
			// WNOHANG with a child that still runs leaves si_pid 0
			if (information.si_pid == 0)
				return;
			if (IsKillRequested)
				Exit = ProcessExit{ .Kind = ProcessExitKind::Killed };
			else if (information.si_code == CLD_KILLED || information.si_code == CLD_DUMPED)
				Exit = ProcessExit{ .Kind = ProcessExitKind::Signaled,
					.Code = static_cast<uint32_t>(information.si_status) };
			else
				Exit = ProcessExit{ .Kind = ProcessExitKind::Exited,
					.Code = static_cast<uint32_t>(information.si_status) & 0xFFu };
		}

		// Reaps the child, waiting for it to end; from here on its pid and group ID may belong to other processes, so
		// nothing signals them afterwards
		void Reap()
		{
			if (IsReaped)
				return;
			int status = 0;
			pid_t result = 0;
			do
			{
				result = ::waitpid(Pid, &status, 0);
			} while (result < 0 && errno == EINTR);
			IsReaped = true;
			OX_CORE_ASSERT(result == Pid, "The child process {} of \"{}\" was reaped outside Process: {}", Pid,
				Executable, DescribeError(errno));
			if (Exit.has_value())
				return;
			if (IsKillRequested)
				Exit = ProcessExit{ .Kind = ProcessExitKind::Killed };
			else if (WIFSIGNALED(status))
				Exit =
					ProcessExit{ .Kind = ProcessExitKind::Signaled, .Code = static_cast<uint32_t>(WTERMSIG(status)) };
			else
				Exit =
					ProcessExit{ .Kind = ProcessExitKind::Exited, .Code = static_cast<uint32_t>(WEXITSTATUS(status)) };
		}

		// After a killed child has ended nothing of its tree writes anymore: what the pipes hold is read and they are
		// closed, so a descendant that left the process group and keeps them open cannot hold Pump
		void EndKilledOutput()
		{
			ReadOutput();
			Stdout.Close();
			Stderr.Close();
		}

		bool IsFinished() const { return Exit.has_value() && !Stdout.IsOpen() && !Stderr.IsOpen(); }

		// Waits at most timeoutMs for output, the end of an output pipe or, with input, room in the stdin pipe
		void WaitForPipes(int timeoutMs, bool input)
		{
			std::array<pollfd, 3> descriptors = {};
			nfds_t count = 0;
			if (input && Stdin.IsOpen())
				descriptors[count++] = pollfd{ .fd = Stdin.Get(), .events = POLLOUT, .revents = 0 };
			for (const FileDescriptor* output : { &Stdout, &Stderr })
			{
				if (output->IsOpen())
					descriptors[count++] = pollfd{ .fd = output->Get(), .events = POLLIN, .revents = 0 };
			}
			// An interrupted poll returns early, which the callers' loops treat as a wake-up
			::poll(descriptors.data(), count, timeoutMs);
		}

		std::string Executable; // For messages
		pid_t Pid = -1;
		FileDescriptor Stdin = {};  // The write end of the child's stdin
		FileDescriptor Stdout = {}; // The read ends of its stdout and stderr, non-blocking
		FileDescriptor Stderr = {};
		Utils::ProcessOutput StdoutBuffer;
		Utils::ProcessOutput StderrBuffer;
		std::vector<char> ReadChunk = std::vector<char>(ReadChunkBytes);
		std::optional<ProcessExit> Exit = {}; // Set once the child has ended
		bool IsReaped = false;                // Pump reaps the child once both output pipes have ended as well
		bool IsKillRequested = false;
	};

	std::optional<std::string> ReadEnvironmentVariable(std::string_view name)
	{
		// No variable has such a name, and getenv would match the part before a '=' or a NUL byte
		if (name.empty() || name.find('=') != std::string_view::npos || name.find('\0') != std::string_view::npos)
			return std::nullopt;
		const std::string nameText(name);
		// Process.h requires that no thread writes the environment meanwhile
		const char* value = std::getenv(nameText.c_str());
		if (value == nullptr)
			return std::nullopt;
		return std::string(value);
	}

	Result<void> WriteEnvironmentVariable(std::string_view name, std::optional<std::string_view> value)
	{
		OX_CORE_ASSERT(
			!name.empty() && name.find('=') == std::string_view::npos && name.find('\0') == std::string_view::npos,
			"The environment variable name \"{}\" is empty or holds '=' or a NUL byte", name);
		const std::string nameText(name);
		if (!value.has_value())
		{
			if (::unsetenv(nameText.c_str()) != 0)
			{
				return Error{ .Code = ErrorCode::IOError,
					.Message =
						fmt::format("Cannot remove the environment variable {}: {}", name, DescribeError(errno)) };
			}
			return {};
		}
		if (value->find('\0') != std::string_view::npos)
		{
			return Error{ .Code = ErrorCode::InvalidArgument,
				.Message = fmt::format(
					"The value for the environment variable {} holds a NUL byte, which no environment can store",
					name) };
		}
		const std::string valueText(*value);
		if (::setenv(nameText.c_str(), valueText.c_str(), 1) != 0)
		{
			return Error{ .Code = ErrorCode::IOError,
				.Message = fmt::format("Cannot set the environment variable {}: {}", name, DescribeError(errno)) };
		}
		return {};
	}

	uint32_t GetCurrentProcessID()
	{
		return static_cast<uint32_t>(::getpid());
	}

	bool IsProcessAlive(uint32_t pid)
	{
		// kill() reads 0 as this process's group and a negative pid_t as a group, so neither names one process
		if (pid == 0 || pid > static_cast<uint32_t>(std::numeric_limits<pid_t>::max()))
			return false;
		// Signal 0 only checks: the process exists (a zombie that is not reaped yet included), and EPERM means it
		// exists but belongs to another user
		if (::kill(static_cast<pid_t>(pid), 0) == 0)
			return true;
		return errno == EPERM;
	}

	Result<Scope<Process>> Process::Start(const ProcessSpecification& specification)
	{
		OX_CORE_ASSERT(NativeFileSystem::IsAbsolutePath(specification.Executable),
			"Process::Start needs an absolute executable path, "
			"not \"{}\"",
			specification.Executable);
		OX_CORE_ASSERT(
			specification.WorkingDirectory.empty() || NativeFileSystem::IsAbsolutePath(specification.WorkingDirectory),
			"Process::Start needs an absolute working directory, not \"{}\"", specification.WorkingDirectory);
		for ([[maybe_unused]] const EnvironmentVariable& variable : specification.Environment)
		{
			OX_CORE_ASSERT(!variable.Name.empty() && variable.Name.find('=') == std::string::npos,
				"The environment variable name \"{}\" is empty or holds '='", variable.Name);
		}
		if (const std::optional<std::string> problem = FindNulByte(specification); problem.has_value())
			return MakeStartError(specification.Executable, problem.value());

		std::vector<std::string> arguments;
		arguments.reserve(specification.Arguments.size() + 1);
		arguments.push_back(specification.Executable);
		arguments.insert(arguments.end(), specification.Arguments.begin(), specification.Arguments.end());
		const std::vector<char*> argumentPointers = MakePointerArray(arguments);

		std::vector<std::string> environment;
		std::vector<char*> environmentPointers;
		char** childEnvironment = Utils::GetProcessEnvironment();
		if (!specification.Environment.empty())
		{
			environment = BuildEnvironment(specification.Environment);
			environmentPointers = MakePointerArray(environment);
			childEnvironment = environmentPointers.data();
		}

		Pipe input;
		Pipe output;
		Pipe error;
		for (Pipe* pipe : { &input, &output, &error })
		{
			if (const int result = CreatePipe(*pipe); result != 0)
				return MakeStartError(
					specification.Executable, fmt::format("cannot create a pipe: {}", DescribeError(result)));
		}
		for (const FileDescriptor* end : { &input.Write, &output.Read, &error.Read })
		{
			if (const int result = SetNonBlocking(*end); result != 0)
				return MakeStartError(
					specification.Executable, fmt::format("cannot configure a pipe: {}", DescribeError(result)));
		}

		SpawnConfiguration configuration;
		if (const int result = configuration.Configure(input, output, error, specification.WorkingDirectory);
			result != 0)
		{
			return MakeStartError(
				specification.Executable, fmt::format("cannot configure posix_spawn: {}", DescribeError(result)));
		}
		if (const int result = RestoreChildReaping(); result != 0)
		{
			return MakeStartError(specification.Executable,
				fmt::format("cannot restore the default action of SIGCHLD: {}", DescribeError(result)));
		}
		pid_t pid = -1;
		const int spawnResult = ::posix_spawn(&pid, specification.Executable.c_str(), configuration.GetActions(),
			configuration.GetAttributes(), argumentPointers.data(), childEnvironment);
		if (spawnResult != 0)
			return MakeStartError(specification.Executable, DescribeError(spawnResult));

		Scope<Process> process(new Process());
		process->m_Implementation = CreateScope<Implementation>(specification, pid);
		Implementation& implementation = *process->m_Implementation;
		implementation.Stdin = std::move(input.Write);
		implementation.Stdout = std::move(output.Read);
		implementation.Stderr = std::move(error.Read);
		// The child's ends close with input, output and error here, so the pipes end when the child's tree is done
		return process;
	}

	Process::~Process()
	{
		// A child that Pump has not reaped may have descendants that still hold its pipes, which Kill ends as well
		if (m_Implementation == nullptr || m_Implementation->IsReaped)
			return;
		Kill();
		m_Implementation->Reap();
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

		const char* bytes = reinterpret_cast<const char*>(data.data());
		size_t written = 0;
		while (written < data.size())
		{
			const ssize_t count =
				Utils::WriteToPipe(implementation.Stdin.Get(), bytes + written, data.size() - written);
			if (count > 0)
			{
				written += static_cast<size_t>(count);
				continue;
			}
			const int writeError = count < 0 ? errno : EAGAIN;
			if (writeError == EINTR)
				continue;
			if (writeError != EAGAIN)
			{
				implementation.Stdin.Close();
				return makeError(writeError == EPIPE ? std::string("the child closed it") : DescribeError(writeError));
			}
			// The pipe is full: wait until the child reads, draining its output meanwhile, so a child that writes
			// before it reads on cannot block on a full output pipe
			implementation.ObserveExit();
			if (implementation.Exit.has_value())
			{
				implementation.Stdin.Close();
				return makeError("the child has exited");
			}
			implementation.WaitForPipes(MaxPollSliceMs, true);
			implementation.ReadOutput();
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
		int exitPollMs = 1;
		while (true)
		{
			const bool hasProgressed = implementation.ReadOutput();
			implementation.ObserveExit();
			if (implementation.Exit.has_value() && implementation.IsKillRequested)
				implementation.EndKilledOutput();
			if (implementation.IsFinished())
			{
				// The child has ended, so this wait returns at once
				implementation.Reap();
				return true;
			}
			if (hasProgressed)
				return false;
			const int remainingMs = GetRemainingMs(deadline);
			if (remainingMs == 0)
				return false;
			if (implementation.Stdout.IsOpen() || implementation.Stderr.IsOpen())
			{
				implementation.WaitForPipes(std::min(remainingMs, MaxPollSliceMs), false);
				continue;
			}
			// Both pipes have ended and only the exit is outstanding
			::poll(nullptr, 0, std::min(remainingMs, exitPollMs));
			exitPollMs = std::min(exitPollMs * 2, MaxExitPollMs);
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
		// Once reaped, the pid and the group ID may belong to other processes
		if (implementation.IsReaped)
			return;
		// The child leads its own process group (POSIX_SPAWN_SETPGROUP), which its descendants share unless they
		// left it (KI-2.4-2). The child stays unreaped until both output pipes have ended, also after its own exit, so
		// its pid and group ID stay reserved, and a descendant that still holds a pipe is reached; the second kill
		// reaches a child that left the group.
		::kill(-implementation.Pid, SIGKILL);
		::kill(implementation.Pid, SIGKILL);
		implementation.IsKillRequested = true;
	}

	std::optional<ProcessExit> Process::GetExit() const
	{
		// Exit is known once the child has ended, but its output may still arrive while a descendant holds the pipes:
		// the caller sees it only once Pump has reaped the child, as Pump's true does
		return m_Implementation->IsReaped ? m_Implementation->Exit : std::nullopt;
	}

	uint32_t Process::GetPid() const
	{
		return static_cast<uint32_t>(m_Implementation->Pid);
	}

	bool Process::IsOutputTruncated() const
	{
		return m_Implementation->StdoutBuffer.IsTruncated() || m_Implementation->StderrBuffer.IsTruncated();
	}

	Process::Process() = default;

}
