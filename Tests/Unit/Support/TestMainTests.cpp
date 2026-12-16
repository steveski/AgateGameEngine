#include "oxpch.h"

#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/Paths.h"
#include "Onyx/Platform/Process.h"
#include "Onyx/Platform/TestWriteGuard.h"
#include "Support/LogCapture.h"
#include "Support/TempDirectory.h"
#include "Support/Testing.h"
#include "Unit/Support/ChildProcess.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <crtdbg.h>
#include <windows.h>
#else
#include <sys/resource.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/prctl.h>
#endif
#endif

namespace Onyx::Testing {

	namespace {

#if defined(_WIN32) && defined(_DEBUG)
		// True when the debug CRT writes the reports of reportType to this process's standard error and never shows
		// them in a dialog: file mode without window mode, and stderr as the report file. TestMain passes
		// _CRTDBG_FILE_STDERR, and the documentation of _CrtSetReportFile leaves open whether _CRTDBG_REPORT_FILE gives
		// that value back or the handle that it stands for. CI run 49466186827 showed that the debug UCRT does not give
		// the value back; as far as is known, it keeps the handle that GetStdHandle(STD_ERROR_HANDLE) returned at the
		// call (docs/Decisions.md, 2.amend-6), so both forms count. The processes that check this never replace their
		// standard-error handle, which would leave the CRT's copy behind.
		bool IsReportToStandardErrorWithoutDialog(int reportType)
		{
			const int mode = _CrtSetReportMode(reportType, _CRTDBG_REPORT_MODE);
			const HANDLE standardError = ::GetStdHandle(STD_ERROR_HANDLE);
			const _HFILE file = _CrtSetReportFile(reportType, _CRTDBG_REPORT_FILE);
			return (mode & _CRTDBG_MODE_WNDW) == 0 && (mode & _CRTDBG_MODE_FILE) != 0 && standardError != nullptr
				&& standardError != INVALID_HANDLE_VALUE && (file == _CRTDBG_FILE_STDERR || file == standardError);
		}

		// "mode <bits> file <file>" for the reports of reportType, the file as a signed number: _CRTDBG_FILE_STDERR is
		// -5, _CRTDBG_INVALID_HFILE -1 and a handle a positive number
		std::string DescribeReportSettings(int reportType)
		{
			return fmt::format("mode {:#x} file {}", _CrtSetReportMode(reportType, _CRTDBG_REPORT_MODE),
				reinterpret_cast<intptr_t>(_CrtSetReportFile(reportType, _CRTDBG_REPORT_FILE)));
		}
#endif

		// This process's crash settings in one line, the same in every test process (docs/Decisions.md, WP 2.4, G-a).
		// Inside a doctest case on Windows, doctest's per-case FatalConditionHandler changes these settings too (it
		// adds _CRTDBG_MODE_DEBUG to the assertion reports), so a report counts as off by what it does, never by its
		// exact mode, and only the helper child, which runs no doctest handler, proves TestMain's own settings. On
		// Windows a line with a setting that is on ends with the raw values in parentheses, so a failed comparison
		// with GetExpectedCrashSettings shows them; the POSIX line consists of raw values.
		std::string DescribeCrashSettings()
		{
#if defined(_WIN32)
			constexpr UINT DialogModes = SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX;
			constexpr unsigned int AbortReports = _WRITE_ABORT_MSG | _CALL_REPORTFAULT;
			const UINT errorMode = ::GetErrorMode();
			const unsigned int abortBehavior = _set_abort_behavior(0, 0);
			const bool isFaultDialogOff = (errorMode & DialogModes) == DialogModes;
			const bool isAbortReportOff = (abortBehavior & AbortReports) == 0;
			std::string text = fmt::format(
				"FaultDialogs {} AbortReports {}", isFaultDialogOff ? "off" : "on", isAbortReportOff ? "off" : "on");
			std::string values = fmt::format("GetErrorMode {:#x}, _set_abort_behavior {:#x}", errorMode, abortBehavior);
			bool isAllOff = isFaultDialogOff && isAbortReportOff;
#if defined(_DEBUG)
			const bool isReportDialogOff =
				IsReportToStandardErrorWithoutDialog(_CRT_ERROR) && IsReportToStandardErrorWithoutDialog(_CRT_ASSERT);
			text += fmt::format(" ReportDialogs {}", isReportDialogOff ? "off" : "on");
			values +=
				fmt::format(", _CRT_ERROR {}, _CRT_ASSERT {}, STD_ERROR_HANDLE {}", DescribeReportSettings(_CRT_ERROR),
					DescribeReportSettings(_CRT_ASSERT), reinterpret_cast<intptr_t>(::GetStdHandle(STD_ERROR_HANDLE)));
			isAllOff = isAllOff && isReportDialogOff;
#endif
			if (!isAllOff)
				text += fmt::format(" ({})", values);
			return text;
#else
			rlimit coreLimit = {};
			if (::getrlimit(RLIMIT_CORE, &coreLimit) != 0)
				return "CoreFileLimit unknown";
			std::string text = fmt::format("CoreFileLimit {}", coreLimit.rlim_cur);
#if defined(__linux__)
			text += fmt::format(" Dumpable {}", ::prctl(PR_GET_DUMPABLE, 0, 0, 0, 0));
#endif
			return text;
#endif
		}

#if !defined(_WIN32)
		// The soft core-file limit that TestMain sets: 1 on Linux, at which the kernel drops piped dumps too, 0 on
		// macOS; never above the hard limit
		rlim_t GetDisabledCoreFileLimit()
		{
#if defined(__linux__)
			constexpr rlim_t CoreFileLimit = 1;
#else
			constexpr rlim_t CoreFileLimit = 0;
#endif
			rlimit coreLimit = {};
			REQUIRE(::getrlimit(RLIMIT_CORE, &coreLimit) == 0);
			return std::min(CoreFileLimit, coreLimit.rlim_max);
		}
#endif

		// What DescribeCrashSettings gives in every test process
		std::string GetExpectedCrashSettings()
		{
#if defined(_WIN32) && defined(_DEBUG)
			return "FaultDialogs off AbortReports off ReportDialogs off";
#elif defined(_WIN32)
			return "FaultDialogs off AbortReports off";
#elif defined(__linux__)
			return fmt::format("CoreFileLimit {} Dumpable 0", GetDisabledCoreFileLimit());
#else
			return fmt::format("CoreFileLimit {}", GetDisabledCoreFileLimit());
#endif
		}

		// Puts back, for its lifetime, the inheritable crash settings that a process has before TestMain turns them
		// off: the soft core-file limit at the hard limit (POSIX) and the default error mode (Windows). A child started
		// meanwhile inherits them, so only its own TestMain can have turned them off. The process that holds it runs no
		// code that may crash. Main thread.
		class ScopedDefaultCrashSettings
		{
		public:
			ScopedDefaultCrashSettings()
			{
#if defined(_WIN32)
				m_ErrorMode = ::SetErrorMode(0);
#else
				rlimit coreLimit = {};
				REQUIRE(::getrlimit(RLIMIT_CORE, &coreLimit) == 0);
				coreLimit.rlim_cur = coreLimit.rlim_max;
				REQUIRE(::setrlimit(RLIMIT_CORE, &coreLimit) == 0);
#endif
			}

			~ScopedDefaultCrashSettings()
			{
#if defined(_WIN32)
				static_cast<void>(::SetErrorMode(m_ErrorMode));
#else
				rlimit coreLimit = {};
				if (::getrlimit(RLIMIT_CORE, &coreLimit) == 0)
				{
					coreLimit.rlim_cur = GetDisabledCoreFileLimit();
					if (::setrlimit(RLIMIT_CORE, &coreLimit) == 0)
						return;
				}
				// A test process that would keep its core files must not run on
				std::fputs("[Onyx] FAILED: the test cannot disable core dumps again\n", stderr);
				std::_Exit(1);
#endif
			}

			ScopedDefaultCrashSettings(const ScopedDefaultCrashSettings&) = delete;
			ScopedDefaultCrashSettings& operator=(const ScopedDefaultCrashSettings&) = delete;
#if defined(_WIN32)
		private:
			UINT m_ErrorMode = 0;
#endif
		};

		// Writes each argument on its own line to stdout and returns 7, so its parent sees both pass through TestMain
		OX_TEST_HELPER(TestMainEcho)
		{
			std::string text;
			for (const std::string_view argument : arguments)
			{
				text += argument;
				text += '\n';
			}
			std::fwrite(text.data(), 1, text.size(), stdout);
			return 7;
		}

		// Fails its test in the way its argument names, then returns 0, which TestMain turns into exit code 1
		OX_TEST_HELPER(TestMainFailingHelper)
		{
			const std::string_view mode = GetHelperMode(arguments);
			if (mode == "ReportFailure")
				Detail::ReportFailure("TestMain probe: a reported failure");
			else if (mode == "Check")
				CHECK(mode == "a failed check");
			else if (mode == "Require")
				REQUIRE(mode == "a failed requirement");
			else if (mode == "Exception")
				throw std::runtime_error("TestMain probe: an escaped exception");
			return 0;
		}

		// Logs an Error or Critical entry that no LogCapture expects, on this thread or another one, then returns 0
		OX_TEST_HELPER(TestMainLogsError)
		{
			const std::string_view mode = GetHelperMode(arguments);
			if (mode == "Critical")
				OX_CRITICAL("TestMain probe: a critical entry that no capture expects");
			else if (mode == "Thread")
				std::thread([]() { OX_CORE_ERROR("TestMain probe: an error of another thread"); }).join();
			else
				OX_CORE_ERROR("TestMain probe: an error that no capture expects");
			return 0;
		}

		// Prints its crash settings, then aborts as a test that crashes does. With settings that are not all off it
		// returns 1 instead, so a broken TestMain fails its parent's case without leaving a core file or a dialog.
		OX_TEST_HELPER(TestMainAbort)
		{
			const std::string settings = DescribeCrashSettings();
			const std::string line = settings + "\n";
			std::fputs(line.c_str(), stdout);
			std::fflush(stdout);
			if (settings != GetExpectedCrashSettings())
				return 1;
			std::abort();
		}

#if defined(_WIN32) && defined(_DEBUG)
		// Makes one debug CRT error report and one assertion report, then prints what _CrtDbgReport returned for each:
		// 0 without an error, -1 after one and 1 only after a dialog's Retry. TestMain's settings send both reports to
		// stderr; one that opened a dialog would hold the helper until its parent's ChildTimeoutMs fails the case.
		OX_TEST_HELPER(TestMainDebugReports)
		{
			const int error = _CrtDbgReport(_CRT_ERROR, nullptr, 0, nullptr, "%s", "TestMain probe: an error report\n");
			const int assertion =
				_CrtDbgReport(_CRT_ASSERT, nullptr, 0, nullptr, "%s", "TestMain probe: an assertion report\n");
			const std::string line = fmt::format("ErrorReport {} AssertReport {}\n", error, assertion);
			std::fputs(line.c_str(), stdout);
			return 0;
		}
#endif

		// Prints the ONYX_SETTINGS_DIR that the helper inherited
		OX_TEST_HELPER(TestMainPrintSettingsDirectory)
		{
			const std::optional<std::string> directory = ReadEnvironmentVariable(Paths::SettingsDirectoryVariable);
			const std::string line = directory.value_or("<unset>") + "\n";
			std::fputs(line.c_str(), stdout);
			return 0;
		}

		// Prints "WriteRoots=<value>" for the ONYX_TEST_WRITE_ROOTS that the process runs under
		void PrintWriteRoots()
		{
			const std::optional<std::string> roots = ReadEnvironmentVariable(TestWriteGuard::RootsVariable);
			const std::string line = fmt::format("WriteRoots={}\n", roots.value_or("<unset>"));
			std::fputs(line.c_str(), stdout);
			std::fflush(stdout);
		}

		// The value that PrintWriteRoots printed in output, or "<none>"
		std::string FindPrintedWriteRoots(std::string_view output)
		{
			for (const std::string& line : SplitLines(output))
			{
				if (line.starts_with("WriteRoots="))
					return line.substr(std::string_view("WriteRoots=").size());
			}
			return "<none>";
		}

		// Prints the ONYX_TEST_WRITE_ROOTS that the helper runs under
		OX_TEST_HELPER(TestMainPrintWriteRoots)
		{
			PrintWriteRoots();
			return 0;
		}

		EnvironmentVariable MakeWriteRoots(std::optional<std::string> value)
		{
			return EnvironmentVariable{ .Name = std::string(TestWriteGuard::RootsVariable), .Value = std::move(value) };
		}

		// Skips its process for an absent host capability
		OX_TEST_HELPER(TestMainSkip)
		{
			SkipProcess("TestMain probe: no display");
		}

	}

	TEST_SUITE("Support")
	{
		// Doctest children (Unit/Support/ChildProcess.h): the parent of each runs it with --no-skip

		// NOLINTNEXTLINE(bugprone-throwing-static-initialization): doctest registers a decorated case statically
		TEST_CASE("TestMain: child that logs an error outside any capture" * doctest::skip())
		{
			OX_CORE_ERROR("TestMain probe: an error outside any capture");
		}

		// NOLINTNEXTLINE(bugprone-throwing-static-initialization): doctest registers a decorated case statically
		TEST_CASE("TestMain: child that logs an error inside a capture that does not expect it" * doctest::skip())
		{
			const LogCapture capture;
			OX_CORE_ERROR("TestMain probe: an error inside a capture");
		}

		// NOLINTNEXTLINE(bugprone-throwing-static-initialization): doctest registers a decorated case statically
		TEST_CASE("TestMain: child that fails an assertion off the doctest thread" * doctest::skip())
		{
			// Nothing can catch an AssertionFailure on this thread, so the handler logs, flushes and aborts
			std::thread thread([]() {
				const int limit = 3;
				OX_CORE_ASSERT(limit > 5, "TestMain probe: limit is {}", limit);
			});
			thread.join();
		}

		TEST_CASE("TestMain: an assertion off the doctest thread logs at Critical and fails the process")
		{
			// doctest's per-case crash handler allocates, which ThreadSanitizer reports as a signal-unsafe call and
			// turns into its exit code 66; that report is about doctest, not TestMain, so this child runs without it
			// (KI-2.4-8)
			std::string threadSanitizerOptions = ReadEnvironmentVariable("TSAN_OPTIONS").value_or("");
			if (!threadSanitizerOptions.empty())
				threadSanitizerOptions += ':';
			threadSanitizerOptions += "report_signal_unsafe=0";
			const ProcessResult run = RunDoctestChild("TestMain: child that fails an assertion off the doctest thread",
				{ EnvironmentVariable{ .Name = "TSAN_OPTIONS", .Value = threadSanitizerOptions } });
			CAPTURE(run.Stdout);
			CAPTURE(run.Stderr);
			CHECK(Contains(run.Stderr, "[critical] Assertion 'limit > 5' failed at "));
			CHECK(Contains(run.Stderr, ": TestMain probe: limit is 3"));
#if defined(_WIN32)
			// doctest's per-case SIGABRT handler reports the crash and exits with EXIT_FAILURE
			CHECK(run.Exit.Kind == ProcessExitKind::Exited);
			CHECK(run.Exit.Code == 1);
#else
			// doctest's per-case handler reports the crash and raises SIGABRT again at its default action
			CHECK(run.Exit.Kind == ProcessExitKind::Signaled);
			CHECK(run.Exit.Code == static_cast<uint32_t>(SIGABRT));
#endif
		}

		TEST_CASE("TestMain: an unexpected error log fails the process")
		{
			// A helper that logs an Error or Critical entry no capture expects, on any thread, exits 1 although it
			// returns 0, naming itself and the entry
			const ProcessResult error = RunHelperChild("TestMainLogsError", { "Error" });
			CAPTURE(error.Stderr);
			CHECK(error.Exit.Kind == ProcessExitKind::Exited);
			CHECK(error.Exit.Code == 1);
			CHECK(Contains(error.Stderr, "FAILED: TestMainLogsError: Unexpected Error entry "));
			CHECK(Contains(error.Stderr, "from the Onyx logger: \"TestMain probe: an error that no capture expects\""));

			const ProcessResult critical = RunHelperChild("TestMainLogsError", { "Critical" });
			CAPTURE(critical.Stderr);
			CHECK(critical.Exit.Code == 1);
			CHECK(Contains(critical.Stderr, "FAILED: TestMainLogsError: Unexpected Critical entry "));
			CHECK(Contains(critical.Stderr, "from the App logger: \"TestMain probe: a critical entry"));

			const ProcessResult thread = RunHelperChild("TestMainLogsError", { "Thread" });
			CAPTURE(thread.Stderr);
			CHECK(thread.Exit.Code == 1);
			CHECK(Contains(thread.Stderr, "\"TestMain probe: an error of another thread\""));

			// In a doctest process the case passes, as doctest has decided its result, and the check after the case
			// fails the process, naming the case (T6)
			const ProcessResult outside = RunDoctestChild("TestMain: child that logs an error outside any capture");
			CAPTURE(outside.Stdout);
			CAPTURE(outside.Stderr);
			CHECK(outside.Exit.Kind == ProcessExitKind::Exited);
			CHECK(outside.Exit.Code == 1);
			CHECK(Contains(outside.Stdout, "Status: SUCCESS!"));
			CHECK(Contains(outside.Stderr,
				"FAILED: TestMain: child that logs an error outside any capture: Unexpected Error entry "));

			// Inside a capture that does not expect it, the capture's end fails the case itself
			const ProcessResult inside =
				RunDoctestChild("TestMain: child that logs an error inside a capture that does not expect it");
			CAPTURE(inside.Stdout);
			CAPTURE(inside.Stderr);
			CHECK(inside.Exit.Kind == ProcessExitKind::Exited);
			CHECK(inside.Exit.Code == 1);
			CHECK(Contains(inside.Stdout, "Status: FAILURE!"));
			CHECK(Contains(inside.Stdout, "Unexpected Error entry "));
			CHECK(Contains(inside.Stdout, "\"TestMain probe: an error inside a capture\""));
		}

		TEST_CASE("TestMain: helpers dispatch by name, while an unknown helper exits 2")
		{
			// The named helper gets the arguments after its name, and its return value becomes the exit code
			const ProcessResult echo = RunHelperChild("TestMainEcho", { "first", "with space", "", "Ünïcødé" });
			CAPTURE(echo.Stderr);
			CHECK(echo.Exit.Kind == ProcessExitKind::Exited);
			CHECK(echo.Exit.Code == 7);
			const std::vector<std::string> lines = SplitLines(echo.Stdout);
			REQUIRE(lines.size() == 4);
			CHECK(lines[0] == "first");
			CHECK(lines[1] == "with space");
			CHECK(lines[2].empty());
			CHECK(lines[3] == "Ünïcødé");

			// An unknown name, no name and --onyx-helper after another argument run no helper and exit 2
			const ProcessResult unknown = RunHelperChild("TestMainNoSuchHelper");
			CAPTURE(unknown.Stderr);
			CHECK(unknown.Exit.Kind == ProcessExitKind::Exited);
			CHECK(unknown.Exit.Code == static_cast<uint32_t>(HelperUsageExitCode));
			CHECK(Contains(unknown.Stderr, "Unknown helper 'TestMainNoSuchHelper'; registered helpers: "));
			CHECK(Contains(unknown.Stderr, "TestMainEcho"));
			CHECK(unknown.Stdout.empty());

			const ProcessResult missing = RunTestExecutable({ std::string(HelperOption) });
			CAPTURE(missing.Stderr);
			CHECK(missing.Exit.Code == static_cast<uint32_t>(HelperUsageExitCode));
			CHECK(Contains(missing.Stderr, "--onyx-helper <helper> [arguments...]; registered helpers: "));

			const ProcessResult misplaced =
				RunTestExecutable({ "--no-version=true", std::string(HelperOption), "TestMainEcho" });
			CAPTURE(misplaced.Stderr);
			CHECK(misplaced.Exit.Code == static_cast<uint32_t>(HelperUsageExitCode));
			CHECK(Contains(misplaced.Stderr, "--onyx-helper must be the first argument"));
			CHECK(misplaced.Stdout.empty());
		}

		TEST_CASE("TestMain: a helper that fails its test exits 1 whatever it returned")
		{
			struct Failure
			{
				std::string Mode = {};
				std::string Report = {}; // On stderr
			};
			const std::array<Failure, 4> failures = { {
				{ .Mode = "ReportFailure",
					.Report = "FAILED: TestMainFailingHelper: TestMain probe: a reported failure" },
				{ .Mode = "Check", .Report = "CHECK( mode == \"a failed check\" ) failed" },
				{ .Mode = "Require",
					.Report = "Helper 'TestMainFailingHelper' ended with an exception that is not a std::exception" },
				{ .Mode = "Exception",
					.Report = "Helper 'TestMainFailingHelper' ended with an exception: TestMain probe: an escaped "
							  "exception" },
			} };
			for (const Failure& failure : failures)
			{
				CAPTURE(failure.Mode);
				const ProcessResult run = RunHelperChild("TestMainFailingHelper", { failure.Mode });
				CAPTURE(run.Stderr);
				CHECK(run.Exit.Kind == ProcessExitKind::Exited);
				CHECK(run.Exit.Code == 1);
				CHECK(Contains(run.Stderr, failure.Report));
			}
		}

		TEST_CASE("TestMain: test processes disable core dumps and crash dialogs")
		{
			// GetExpectedCrashSettings stops the case when getrlimit fails, so it runs as a statement
			const std::string expected = GetExpectedCrashSettings();
			CHECK(DescribeCrashSettings() == expected);

			// A helper child, started with the inheritable settings back at their defaults, turns them off itself and
			// then aborts as a crashing test does: it ends at once, leaving no core file (POSIX) and showing no dialog
			// (Windows), so it never runs into ChildTimeoutMs
			ProcessResult run;
			{
				const ScopedDefaultCrashSettings defaults;
				run = RunHelperChild("TestMainAbort");
			}
			CHECK(DescribeCrashSettings() == expected);
			CAPTURE(run.Stderr);
			const std::vector<std::string> lines = SplitLines(run.Stdout);
			REQUIRE(lines.size() == 1);
			CHECK(lines[0] == expected);
#if defined(_WIN32)
			// abort() without its message and fault report, and with no SIGABRT handler (doctest sets one only inside a
			// case), ends the process with _exit(3)
			CHECK(run.Exit.Kind == ProcessExitKind::Exited);
			CHECK(run.Exit.Code == 3);
#else
			CHECK(run.Exit.Kind == ProcessExitKind::Signaled);
			CHECK(run.Exit.Code == static_cast<uint32_t>(SIGABRT));
#endif
#if defined(_WIN32) && defined(_DEBUG)
			// What the report settings do, beyond the form in which the CRT keeps them: a helper child's CRT error and
			// assertion reports reach its stderr and return at once, without a dialog. The CRT keeps these settings per
			// process, so the child's are its own TestMain's.
			const ProcessResult reports = RunHelperChild("TestMainDebugReports");
			CAPTURE(reports.Stdout);
			CAPTURE(reports.Stderr);
			CHECK(reports.Exit.Kind == ProcessExitKind::Exited);
			CHECK(reports.Exit.Code == 0);
			const std::vector<std::string> reportLines = SplitLines(reports.Stdout);
			REQUIRE(reportLines.size() == 1);
			CHECK(reportLines[0] == "ErrorReport 0 AssertReport 0");
			CHECK(Contains(reports.Stderr, "TestMain probe: an error report"));
			CHECK(Contains(reports.Stderr, "TestMain probe: an assertion report"));
#endif
		}

		TEST_CASE("TestMain: each doctest process gets its own ONYX_SETTINGS_DIR")
		{
			// TestOutput/Settings/<pid> replaces CTest's shared TestOutput/Settings/CTest (Testing.md §2.3)
			const std::string expected = fmt::format("{}/Settings/{}", GetTestOutputDirectory(), GetCurrentProcessID());
			const std::optional<std::string> directory = ReadEnvironmentVariable(Paths::SettingsDirectoryVariable);
			CHECK(directory.value_or("<unset>") == expected);
			const Result<std::string> configuration = Paths::GetUserConfigDirectory("Onyx");
			REQUIRE_MESSAGE(configuration.IsOk(), DescribeError(configuration));
			CHECK(configuration.GetValue() == expected + "/Onyx");

			// Children inherit it
			const ProcessResult run = RunHelperChild("TestMainPrintSettingsDirectory");
			CAPTURE(run.Stderr);
			CHECK(run.Exit.Code == 0);
			const std::vector<std::string> lines = SplitLines(run.Stdout);
			REQUIRE(lines.size() == 1);
			CHECK(lines[0] == expected);
		}

		// NOLINTNEXTLINE(bugprone-throwing-static-initialization): doctest registers a decorated case statically
		TEST_CASE("TestMain: child that prints ONYX_TEST_WRITE_ROOTS" * doctest::skip())
		{
			PrintWriteRoots();
		}

		TEST_CASE("TestMain: each doctest process confines tree changes to TestOutput, while an inherited "
				  "ONYX_TEST_WRITE_ROOTS outside it ends the run with exit code 1")
		{
			const std::string& output = GetTestOutputDirectory();
			// This process runs under the test output directory, as CTest's environment or TestMain set it
			CHECK(ReadEnvironmentVariable(TestWriteGuard::RootsVariable).value_or("<unset>") == output);

			// A child keeps a value at or below it as given, and an unset or empty one becomes it
			const TempDirectory directory;
			const std::string narrower = JoinPath(directory.GetPath(), "Root");
			struct Expectation
			{
				std::optional<std::string> Value;
				std::string Printed;
			};
			const std::vector<Expectation> expectations = {
				{ narrower, narrower },
				{ JoinPath(directory.GetPath(), "Missing/Root"), JoinPath(directory.GetPath(), "Missing/Root") },
				{ output, output },
				{ std::string(), output },
				{ std::nullopt, output },
			};
			for (const Expectation& expectation : expectations)
			{
				const std::string shown = expectation.Value.value_or("<unset>");
				CAPTURE(shown);
				const ProcessResult doctestRun = RunDoctestChild(
					"TestMain: child that prints ONYX_TEST_WRITE_ROOTS", { MakeWriteRoots(expectation.Value) });
				const ProcessResult helperRun =
					RunHelperChild("TestMainPrintWriteRoots", {}, { MakeWriteRoots(expectation.Value) });
				for (const ProcessResult* run : { &doctestRun, &helperRun })
				{
					CAPTURE(run->Stdout);
					CAPTURE(run->Stderr);
					CHECK(run->Exit.Kind == ProcessExitKind::Exited);
					CHECK(run->Exit.Code == 0);
					CHECK(FindPrintedWriteRoots(run->Stdout) == expectation.Printed);
				}
			}
			CHECK_FALSE(FileSystem::Exists(narrower));

			// An inherited value outside the test output directory runs no case and no helper. The children only print,
			// so a TestMain that let them run would still change nothing.
			std::vector<std::string> outsideValues = { std::string(GetParentPath(output)), output + "Other",
				JoinPath(output, "Temp/../.."), "Relative/TestOutput" };
#if !defined(_WIN32)
			// A value below this case's TempDirectory that leaves the test output directory through a link counts by
			// its resolved form: Escape links to the directory above the test output directory. Windows needs a
			// privilege to create a link, which CI runners may lack.
			const std::string escape = JoinPath(directory.GetPath(), "Escape");
			REQUIRE(::symlink(std::string(GetParentPath(output)).c_str(), escape.c_str()) == 0);
			outsideValues.push_back(JoinPath(escape, "Sub"));
#endif
			for (const std::string& value : outsideValues)
			{
				CAPTURE(value);
				const ProcessResult doctestRun =
					RunDoctestChild("TestMain: child that prints ONYX_TEST_WRITE_ROOTS", { MakeWriteRoots(value) });
				const ProcessResult helperRun =
					RunHelperChild("TestMainPrintWriteRoots", {}, { MakeWriteRoots(value) });
				for (const ProcessResult* run : { &doctestRun, &helperRun })
				{
					CAPTURE(run->Stdout);
					CAPTURE(run->Stderr);
					CHECK(run->Exit.Kind == ProcessExitKind::Exited);
					CHECK(run->Exit.Code == 1);
					CHECK(FindPrintedWriteRoots(run->Stdout) == "<none>");
					CHECK(Contains(run->Stderr, fmt::format("[Onyx] ONYX_TEST_WRITE_ROOTS \"{}\"", value)));
					CHECK(Contains(run->Stderr, "; no test runs"));
				}
			}
		}

		TEST_CASE("TestMain: SkipProcess exits 77 with its reason")
		{
			const ProcessResult run = RunHelperChild("TestMainSkip");
			CAPTURE(run.Stderr);
			CHECK(run.Exit.Kind == ProcessExitKind::Exited);
			CHECK(run.Exit.Code == static_cast<uint32_t>(SkipExitCode));
			CHECK(Contains(run.Stderr, "[Onyx] Skipped: TestMain probe: no display"));
		}

		TEST_CASE("TestMain: the pending-marker check accepts exactly N.k")
		{
			// OX_TEST_PENDING's static_assert turns every false answer into a compile error, so only direct calls show
			// the check's answers; each one is evaluated at compile time into a constant
			constexpr bool PhaseAndPackage = Detail::IsPendingWorkPackage("2.4");
			constexpr bool MultiDigitParts = Detail::IsPendingWorkPackage("10.12");
			CHECK(PhaseAndPackage);
			CHECK(MultiDigitParts);

			// Anything else: no text, a phase without its period or package, a package without its phase, a trailing
			// letter, a third part, a leading space, another separator and the placeholder itself
			constexpr bool EmptyText = Detail::IsPendingWorkPackage("");
			constexpr bool PhaseOnly = Detail::IsPendingWorkPackage("3");
			constexpr bool PhaseAndPeriod = Detail::IsPendingWorkPackage("3.");
			constexpr bool PackageOnly = Detail::IsPendingWorkPackage(".1");
			constexpr bool TrailingLetter = Detail::IsPendingWorkPackage("3.1a");
			constexpr bool ThreeParts = Detail::IsPendingWorkPackage("3.1.2");
			constexpr bool LeadingSpace = Detail::IsPendingWorkPackage(" 3.1");
			constexpr bool CommaSeparator = Detail::IsPendingWorkPackage("3,1");
			constexpr bool Placeholder = Detail::IsPendingWorkPackage("N.k");
			CHECK_FALSE(EmptyText);
			CHECK_FALSE(PhaseOnly);
			CHECK_FALSE(PhaseAndPeriod);
			CHECK_FALSE(PackageOnly);
			CHECK_FALSE(TrailingLetter);
			CHECK_FALSE(ThreeParts);
			CHECK_FALSE(LeadingSpace);
			CHECK_FALSE(CommaSeparator);
			CHECK_FALSE(Placeholder);
		}
	}

}
