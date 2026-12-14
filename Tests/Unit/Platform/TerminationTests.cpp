#include "oxpch.h"

#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/Paths.h"
#include "Onyx/Platform/Process.h"
#include "Onyx/Platform/Termination.h"
#include "Support/TempDirectory.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <signal.h>
#include <sys/types.h>
#endif

// Platform's Termination.h (Design/Core.md §3.3, §9): a helper child installs the handlers and the case sends it a
// termination request, a signal on POSIX and a console control event (Ctrl+Break to its process group) on Windows.
namespace Onyx {

	namespace {

		// Pump calls of 100 ms that end without output before a case gives up on the child: 30 s of silence. Pump
		// returns early when output arrives, so only the calls without output count.
		constexpr int MaxIdlePumps = 300;

		template<typename T>
		std::string DescribeError(const Result<T>& result)
		{
			return result.IsOk() ? std::string() : result.GetError().ToString();
		}

		// "Signal <file> <code> [<file> <code>]...": installs the termination handlers once per pair, in order, so the
		// last pair is the one in force; prints "ready" and waits at most 60 s for a termination request
		OX_TEST_HELPER(Signal)
		{
			if (arguments.empty() || arguments.size() % 2 != 0)
			{
				Testing::Detail::ReportFailure("Signal takes pairs of a file and an exit code");
				return 1;
			}
			for (size_t index = 0; index < arguments.size(); index += 2)
			{
				const int exitCode = std::stoi(std::string(arguments[index + 1]));
				const Result<void> installed = Termination::Install({ std::string(arguments[index]) }, exitCode);
				if (!installed.IsOk())
				{
					Testing::Detail::ReportFailure(installed.GetError().ToString());
					return 1;
				}
			}
			std::fputs("ready\n", stdout);
			std::fflush(stdout);
			for (int wait = 0; wait < 600; ++wait)
				std::this_thread::sleep_for(std::chrono::milliseconds(100));
			Testing::Detail::ReportFailure("No termination request arrived within 60 s");
			return 1;
		}

		// A file that the child is to remove, inside the case's temporary directory
		std::string WriteSessionFile(const Testing::TempDirectory& directory, std::string_view name)
		{
			const std::string path = JoinPath(directory.GetPath(), name);
			const Buffer content = Buffer::Copy(std::string_view("{}\n"));
			const Result<void> written = FileSystem::WriteFileAtomic(path, content.GetBytes());
			REQUIRE_MESSAGE(written.IsOk(), DescribeError(written));
			return path;
		}

		// Starts the Signal helper with arguments and waits until its handlers are installed
		Scope<Process> StartSignalHelper(std::vector<std::string> arguments)
		{
			const Result<std::string> executable = Paths::GetExecutablePath();
			REQUIRE_MESSAGE(executable.IsOk(), DescribeError(executable));
			arguments.insert(arguments.begin(), { std::string(Testing::HelperOption), "Signal" });
			Result<Scope<Process>> started = Process::Start(
				ProcessSpecification{ .Executable = executable.GetValue(), .Arguments = std::move(arguments) });
			REQUIRE_MESSAGE(started.IsOk(), DescribeError(started));
			Scope<Process> process = std::move(started).GetValue();
			std::optional<std::string> line;
			for (int idlePumps = 0; idlePumps < MaxIdlePumps && !line.has_value(); ++idlePumps)
			{
				const bool hasEnded = process->Pump(100);
				line = process->TakeStdoutLine();
				REQUIRE_MESSAGE((line.has_value() || !hasEnded), "The helper ended early: ", process->TakeStderr());
			}
			REQUIRE(line == "ready");
			return process;
		}

		// Sends the child a termination request: SIGTERM, or Ctrl+Break to the process group that it leads
		void RequestTermination(const Process& process)
		{
#if defined(_WIN32)
			REQUIRE(::GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, process.GetPid()) != FALSE);
#else
			REQUIRE(::kill(static_cast<pid_t>(process.GetPid()), SIGTERM) == 0);
#endif
		}

		// Pumps until the child is reaped; a child that neither writes nor ends for 30 s fails the case
		ProcessExit WaitForExit(Process& process)
		{
			std::string errors;
			int idlePumps = 0;
			while (idlePumps < MaxIdlePumps)
			{
				const bool hasEnded = process.Pump(100);
				const std::string output = process.TakeStdout();
				const std::string newErrors = process.TakeStderr();
				idlePumps = output.empty() && newErrors.empty() ? idlePumps + 1 : 0;
				errors += newErrors;
				if (hasEnded)
					return process.GetExit().value_or(ProcessExit{});
			}
			FAIL("The child neither wrote nor ended for 30 s; its stderr: ", errors);
			return {};
		}

	}

	TEST_SUITE("Platform")
	{
		TEST_CASE("Termination: SIGTERM removes the listed file and exits with the given code")
		{
			const Testing::TempDirectory directory;
			const std::string session = WriteSessionFile(directory, "EditorSession.json");
			const std::string kept = WriteSessionFile(directory, "Kept.json");
			Scope<Process> process = StartSignalHelper({ session, "42" });
			RequestTermination(*process);
			const ProcessExit exit = WaitForExit(*process);
			CHECK(exit.Kind == ProcessExitKind::Exited);
			CHECK(exit.Code == 42);
			CHECK_FALSE(FileSystem::Exists(session));
			CHECK(FileSystem::Exists(kept));
		}

		TEST_CASE("Termination: a later Install replaces the files and the code")
		{
			const Testing::TempDirectory directory;
			const std::string first = WriteSessionFile(directory, "First.json");
			const std::string second = WriteSessionFile(directory, "Second.json");
			Scope<Process> process = StartSignalHelper({ first, "41", second, "43" });
			RequestTermination(*process);
			const ProcessExit exit = WaitForExit(*process);
			CHECK(exit.Kind == ProcessExitKind::Exited);
			CHECK(exit.Code == 43);
			CHECK(FileSystem::Exists(first));
			CHECK_FALSE(FileSystem::Exists(second));
		}

#if !defined(_WIN32)
		// POSIX only: Windows has no such signals, and its console control events all take the SIGTERM case's path
		TEST_CASE("Termination: SIGINT and SIGHUP end the process as SIGTERM does")
		{
			for (const int signalNumber : { SIGINT, SIGHUP })
			{
				CAPTURE(signalNumber);
				const Testing::TempDirectory directory;
				const std::string session = WriteSessionFile(directory, "EditorSession.json");
				Scope<Process> process = StartSignalHelper({ session, "7" });
				REQUIRE(::kill(static_cast<pid_t>(process->GetPid()), signalNumber) == 0);
				const ProcessExit exit = WaitForExit(*process);
				CHECK(exit.Kind == ProcessExitKind::Exited);
				CHECK(exit.Code == 7);
				CHECK_FALSE(FileSystem::Exists(session));
			}
		}
#endif
	}

}
