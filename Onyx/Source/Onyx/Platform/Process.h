#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// This process's environment and identity, other processes' liveness, and child processes (Core.md §3.3, C12, §6).
// Lua and RPC never reach any of it (Core.md §1). Strings are UTF-8 on every OS.
namespace Onyx {

	// The value of the environment variable name (UTF-8; Windows reads UTF-16 and converts), nullopt when it is not
	// set. Never named GetEnvironmentVariable: <windows.h> defines that name as a macro (Arch D62). Thread-safe while
	// no thread writes the environment.
	std::optional<std::string> ReadEnvironmentVariable(std::string_view name);
	// Sets name to value in this process's environment, or removes it when value is nullopt; processes started later
	// inherit it. name is non-empty and has no '=' or U+0000 (asserted). InvalidArgument for a value that holds U+0000
	// (on Windows also for a name or value that is not well-formed UTF-8); IOError when the C library or the OS refuses
	// the change. The environment is process-wide and unsynchronized (POSIX setenv), so call it on the main thread
	// before other threads start (Tests/Support's TestMain sets ONYX_SETTINGS_DIR, Testing.md §2.3).
	Result<void> WriteEnvironmentVariable(std::string_view name, std::optional<std::string_view> value);

	// This process's ID: CoverageDump and session-file Pid fields, per-process TestOutput names (Testing.md §3)
	uint32_t GetCurrentProcessID();
	// True while a process with ID pid exists, a child that exited but is not reaped yet included (session-file
	// liveness, Automation.md §10.3): kill(pid, 0) with EPERM counting as alive; OpenProcess and STILL_ACTIVE on
	// Windows
	bool IsProcessAlive(uint32_t pid);
	// The C math library the process runs on, the last part of a recorded StateHash environment (Arch D94): Linux
	// "glibc <gnu_get_libc_version()>", macOS "macOS <kern.osproductversion>" (libSystem ships with the OS), Windows
	// "UCRT <Windows SDK version>" (the static UCRT of the SDK the build used, Arch D20, recorded by CMake at configure
	// time)
	std::string GetMathLibraryVersion();

	// One change to a child's environment
	struct EnvironmentVariable
	{
		std::string Name = {};                 // Non-empty, without '='
		std::optional<std::string> Value = {}; // nullopt removes the variable
	};

	// What Process::Start runs
	struct ProcessSpecification
	{
		std::string Executable = {};             // Absolute path (asserted); no PATH search
		std::vector<std::string> Arguments = {}; // Passed verbatim; Windows quotes them for CommandLineToArgvW
		std::string WorkingDirectory = {};       // Absolute; empty runs the child in this process's working directory
		std::vector<EnvironmentVariable> Environment = {}; // Applied in order over this process's environment
		// Per stream, of the output buffered and not yet taken; bytes beyond it are discarded (truncated)
		uint64_t MaxOutputBytes = 64ull * 1024 * 1024;
	};

	// How a child process ended
	enum class ProcessExitKind : uint8_t
	{
		Exited = 0, // It returned from main or called exit
		Signaled,   // A signal ended it (POSIX), or an NTSTATUS of at least 0xC0000000 (Windows: a crash)
		TimedOut,   // RunProcess killed it when its timeout passed
		Killed      // Kill or the Process destructor ended it
	};

	// The end of a child process: data for the caller, never an Error
	struct ProcessExit
	{
		ProcessExitKind Kind = ProcessExitKind::Exited;
		uint32_t Code = 0; // Exited: the exit code; Signaled: the signal number or the NTSTATUS; else 0
	};

	// One child process with its standard streams on pipes (Core.md C12). Pump moves the output into buffers on the
	// calling thread (poll; overlapped named pipes on Windows), so no thread is created and draining both pipes while
	// waiting prevents deadlock. Only the three pipes are inherited (O_CLOEXEC everywhere else; a STARTUPINFOEX handle
	// list). The child runs in its own process group (POSIX: SIGKILL to the group) or a Job object with
	// KILL_ON_JOB_CLOSE (Windows), so Kill and the destructor end its whole tree until the child is reaped; afterwards
	// Kill does nothing, the Windows destructor still ends what is left by closing the job, and POSIX leaves running
	// the descendants that no longer hold the pipes, as it leaves those that left the group (KI-2.4-2). Pump reaps the
	// child when it returns true; on Windows, which reaps nothing, the child counts as reaped once its exit is seen
	// with both output pipes closed, whether Pump or a WriteStdin sees it. One owning thread.
	class Process
	{
	public:
		// Starts the child (posix_spawn; CreateProcessW). IOError only when it cannot be created, a missing executable
		// included; anything later reaches GetExit. On POSIX it restores the default action of an inherited ignored
		// SIGCHLD (or clears SA_NOCLDWAIT), process-wide, so children wait to be reaped.
		static Result<Scope<Process>> Start(const ProcessSpecification& specification);
		// Kills the tree unless the child is reaped, then reaps it; on Windows closing the job also ends what is left
		// of the tree
		~Process();

		Process(const Process&) = delete;
		Process& operator=(const Process&) = delete;

		// Writes data to the child's stdin, pumping its output meanwhile, so a child that writes while it reads cannot
		// deadlock; IOError when the child has closed stdin or exited
		Result<void> WriteStdin(std::span<const std::byte> data);
		// Closes stdin, so the child reads the end of the file; later calls do nothing
		void CloseStdin();
		// Waits at most timeoutMs (0 = only what is ready) for output or the exit and moves available output into the
		// buffers. True once the child has exited, both output pipes have reached their end and the child is reaped, so
		// GetExit has a value; after Kill, once the child itself has ended, Pump reads what the pipes hold and closes
		// them instead of waiting for their end.
		bool Pump(uint32_t timeoutMs);
		// The next complete line of the buffered stdout without its "\n" (or "\r\n"), nullopt when no complete line is
		// buffered (NDJSON clients)
		std::optional<std::string> TakeStdoutLine();
		// Everything buffered from stdout, a partial last line included
		std::string TakeStdout();
		// Everything buffered from stderr
		std::string TakeStderr();
		// Kills the whole tree, also descendants that still hold the output pipes after the child itself exited, and
		// does nothing once the child is reaped. The exit that Pump then reports is Killed, unless an earlier Pump or
		// WriteStdin had already seen the child's own exit, which it keeps.
		void Kill();

		// The exit once the child is reaped, else nullopt
		std::optional<ProcessExit> GetExit() const;
		// The child's process ID
		uint32_t GetPid() const;
		// True when a stream exceeded MaxOutputBytes and output was discarded
		bool IsOutputTruncated() const;
	private:
		struct Implementation; // Pipes, buffers and OS handles, defined by the implementation

		Process();
	private:
		Scope<Implementation> m_Implementation;
	};

	// The result of RunProcess
	struct ProcessResult
	{
		ProcessExit Exit = {};
		std::string Stdout = {};
		std::string Stderr = {};
		bool OutputTruncated = false; // As Process::IsOutputTruncated
	};

	// Starts specification, closes its stdin and pumps until it exits; when timeoutMs passes first (0 = no timeout) it
	// kills the tree and reports TimedOut. IOError only when the child cannot be created. One thread.
	Result<ProcessResult> RunProcess(const ProcessSpecification& specification, uint32_t timeoutMs);

}
