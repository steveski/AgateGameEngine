#include "oxpch.h"

#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Platform/Paths.h"
#include "Onyx/Platform/Process.h"
#include "Onyx/Platform/TestWriteGuard.h"
#include "Support/LogCapture.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <crtdbg.h>
#include <windows.h>
#else
#include <sys/resource.h>
#if defined(__linux__)
#include <sys/prctl.h>
#endif
#endif

// Tests/CMakeLists.txt compiles these absolute paths into OnyxTestSupport and every test executable (Testing.md §3)
#if !defined(OX_TEST_OUTPUT_DIRECTORY) || !defined(OX_TEST_REPOSITORY_DIRECTORY) || !defined(OX_TEST_BINARY_DIRECTORY)
#error "OX_TEST_OUTPUT_DIRECTORY, OX_TEST_REPOSITORY_DIRECTORY and OX_TEST_BINARY_DIRECTORY must be defined"
#endif

// The main function of every test executable (Design/Testing.md §3, T6, T17; Arch §16.1), compiled into each of them
// (cmake/OnyxTesting.cmake) next to doctest's implementation in OnyxTestSupport (Vendor/Integration/DoctestImpl.cpp).
// It runs doctest, or a helper registered with OX_TEST_HELPER when the first argument is "--onyx-helper", and fails
// the process for every Error or Critical log entry that no LogCapture expected. Before either, it turns off core
// files and crash dialogs, so a test that crashes on purpose leaves no core file and never waits for a click.
namespace Onyx::Testing {

	namespace {

		// The state of the test process. MainThread is written once, before anything reads it; the flags are atomic
		// because ReportFailure and the assert handler run on any thread; Mutex guards the current test's name and
		// location, which the doctest listener writes on the main thread.
		struct TestProcessState
		{
			std::thread::id MainThread = {}; // doctest runs every case on it
			bool IsTestRun = false;          // doctest started a test run, not a listing or another query; main thread
			std::atomic<bool> IsCaseRunning = false; // Between doctest's test_case_start and test_case_end
			std::atomic<bool> HasCurrentTestFailed = false;
			std::atomic<bool> HasProcessFailed = false; // The process exits 1 after the run
			std::mutex Mutex = {};
			std::string CurrentTestName = {}; // The case or helper; "" between cases
			std::string CurrentTestFile = {}; // The case's TEST_CASE location, where ReportFailure points
			int CurrentTestLine = 0;
		};

		TestProcessState& GetState()
		{
			static TestProcessState s_State;
			return s_State;
		}

		std::map<std::string, HelperFunction, std::less<>>& GetHelpers()
		{
			static std::map<std::string, HelperFunction, std::less<>> s_Helpers;
			return s_Helpers;
		}

		// Writes "[Onyx] <text>" as one line to stderr. stdout carries doctest's report and the test list that CMake's
		// discovery parses, so TestMain never writes there. One fputs call: stdio locks the stream per call, so lines
		// of concurrent threads do not interleave.
		void PrintLine(std::string_view text)
		{
			const std::string line = fmt::format("[Onyx] {}\n", text);
			std::fputs(line.c_str(), stderr);
		}

		void FlushProcessOutput()
		{
			Log::Flush();
			std::fflush(stdout);
			std::fflush(stderr);
		}

		// Tests crash on purpose (the Crash helper, sanitizer reports, Core's default assert handler), so every test
		// process turns off what a crash would leave or wait for before any case or helper runs (docs/Decisions.md,
		// WP 2.4, G-a), so no crash leaves a core dump in the system's crash store, outside the repository (AGENTS.md
		// hard rule 1).
		// - Linux: the soft core-file limit becomes 1 (or a hard limit of 0) and the process non-dumpable
		//   (PR_SET_DUMPABLE 0). A limit below a page writes no core file, and 1 is the value at which the kernel also
		//   drops a dump that core_pattern pipes to a program (systemd-coredump, apport, ABRT), which ignores every
		//   other limit (core(5)); the sanitizer runtimes set 1 for the same reason. A non-dumpable process produces
		//   no core dump at all, piped or not (PR_SET_DUMPABLE(2const)), which also covers a hard limit of 0;
		//   a debugger can then no longer attach to the running process, while one that starts it still works.
		//   Children inherit the limit; execve makes every program dumpable again, so each test process sets it.
		// - macOS: a soft core-file limit of 0; macOS writes core files only to /cores, never to a program.
		// - Windows: a crash, abort() and a CRT error or assertion report end the process with the report on stderr
		//   instead of a dialog that waits for a click; children inherit the error mode.
		// False when a setting cannot be made, which fails the process.
		bool DisableCrashDumpsAndDialogs()
		{
#if defined(_WIN32)
			static_cast<void>(::SetErrorMode(::GetErrorMode() | SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX));
			static_cast<void>(_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT));
#if defined(_DEBUG)
			// Only debug CRTs report errors and assertions through dialogs
			static_cast<void>(_CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE));
			static_cast<void>(_CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR));
			static_cast<void>(_CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE));
			static_cast<void>(_CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR));
#endif
			return true;
#else
#if defined(__linux__)
			constexpr rlim_t CoreFileLimit = 1;
#else
			constexpr rlim_t CoreFileLimit = 0;
#endif
			rlimit coreLimit = {};
			if (::getrlimit(RLIMIT_CORE, &coreLimit) != 0)
			{
				PrintLine(fmt::format("Cannot disable core dumps: {}", std::generic_category().message(errno)));
				return false;
			}
			coreLimit.rlim_cur = std::min(CoreFileLimit, coreLimit.rlim_max);
			if (::setrlimit(RLIMIT_CORE, &coreLimit) != 0)
			{
				PrintLine(fmt::format("Cannot disable core dumps: {}", std::generic_category().message(errno)));
				return false;
			}
#if defined(__linux__)
			if (::prctl(PR_SET_DUMPABLE, 0, 0, 0, 0) != 0)
			{
				PrintLine(
					fmt::format("Cannot make the process non-dumpable: {}", std::generic_category().message(errno)));
				return false;
			}
#endif
			return true;
#endif
		}

		// "Assertion '<condition>' failed at <file>:<line>[: <message>]", the default handler's text (Core.md §2.1)
		std::string FormatAssertion(const AssertInfo& info)
		{
			std::string text = fmt::format("Assertion '{}' failed at {}:{}", info.Condition, info.File, info.Line);
			if (!info.Message.empty())
				text += fmt::format(": {}", info.Message);
			return text;
		}

		// Core's assert handler in doctest processes (Core.md §2.1): on the doctest thread inside a case it throws
		// AssertionFailure, which fails the case or meets CHECK_THROWS_AS; elsewhere nothing can catch the failure, so
		// it logs it at Critical, flushes the log and aborts, which fails the process
		[[noreturn]] void HandleAssertion(const AssertInfo& info)
		{
			const TestProcessState& state = GetState();
			if (std::this_thread::get_id() == state.MainThread && state.IsCaseRunning)
				throw AssertionFailure(info);
			spdlog::logger& logger = info.Source == AssertSource::Core ? Log::GetCoreLogger() : Log::GetAppLogger();
			logger.critical("{}", FormatAssertion(info));
			Log::Flush();
			std::abort();
		}

		// doctest's handler for its assertions outside a running case, which helpers make: the failure fails the
		// helper process instead of aborting it
		void HandleDoctestAssertion(const doctest::AssertData& assertData)
		{
			std::string text = fmt::format("{}:{}: {}( {} ) failed", assertData.m_file, assertData.m_line,
				doctest::assertString(assertData.m_at), assertData.m_expr);
			if (assertData.m_threw)
				text += fmt::format(", throwing {}", assertData.m_exception.c_str());
			else if (assertData.m_decomp.size() > 0)
				text += fmt::format(" with {}", assertData.m_decomp.c_str());
			Detail::ReportFailure(text);
		}

		// Gives the doctest process its own user-settings directory, TestOutput/Settings/<pid> (Testing.md §2.3), which
		// its children inherit: CTest's TestOutput/Settings/CTest would be shared by parallel test processes. When the
		// variable cannot be set, no case may run, so the process ends with exit code 1.
		void IsolateUserSettings()
		{
			const std::string directory =
				fmt::format("{}/Settings/{}", GetTestOutputDirectory(), GetCurrentProcessID());
			const Result<void> written = WriteEnvironmentVariable(Paths::SettingsDirectoryVariable, directory);
			if (written.IsOk())
				return;
			PrintLine(
				fmt::format("Cannot set {}: {}", Paths::SettingsDirectoryVariable, written.GetError().ToString()));
			FlushProcessOutput();
			std::_Exit(1);
		}

		// Confines the tree changes of the test process and its children to TestOutput/ (Testing.md §2.3,
		// Platform/TestWriteGuard.h): an unset or empty ONYX_TEST_WRITE_ROOTS becomes GetTestOutputDirectory(), which
		// children inherit, and an inherited value must lie at or below it, both resolved as the guard resolves its
		// root, so a parent can only narrow it. Otherwise no case or helper may run, and the process ends with exit
		// code 1, naming why. A doctest run calls it at its start, a helper before it runs.
		void ConfineTreeChanges()
		{
			const std::string_view variable = TestWriteGuard::RootsVariable;
			const std::string& output = GetTestOutputDirectory();
			const std::optional<std::string> inherited = ReadEnvironmentVariable(variable);
			std::string problem;
			if (!inherited.has_value() || inherited->empty())
			{
				const Result<void> written = WriteEnvironmentVariable(variable, output);
				if (written.IsOk())
					return;
				problem = fmt::format("Cannot set {}: {}", variable, written.GetError().ToString());
			}
			else
			{
				const Result<std::string> root = TestWriteGuard::ResolveRoot(*inherited);
				const Result<std::string> outputRoot = TestWriteGuard::ResolveRoot(output);
				if (!root.IsOk())
					problem = fmt::format(
						"{} \"{}\" cannot be resolved: {}", variable, *inherited, root.GetError().ToString());
				else if (!outputRoot.IsOk())
					problem = fmt::format("The test output directory \"{}\" cannot be resolved: {}", output,
						outputRoot.GetError().ToString());
				else if (TestWriteGuard::IsAtOrBelow(root.GetValue(), outputRoot.GetValue()))
					return;
				else
					problem = fmt::format("{} \"{}\" (\"{}\") lies outside the test output directory \"{}\" (\"{}\"), "
										  "where tests may change the tree",
						variable, *inherited, root.GetValue(), output, outputRoot.GetValue());
			}
			PrintLine(fmt::format("{}; no test runs", problem));
			FlushProcessOutput();
			std::_Exit(1);
		}

		// Records the running case for ReportFailure, TempDirectory and the unexpected-error rule (T6)
		class TestMainListener final : public doctest::IReporter
		{
		public:
			explicit TestMainListener(const doctest::ContextOptions&) {}

			void report_query(const doctest::QueryData&) override {}

			// Only a test run, never a listing or another query (CMake's discovery runs --list-test-cases), starts
			// here, before its first case
			void test_run_start() override
			{
				GetState().IsTestRun = true;
				IsolateUserSettings();
				ConfineTreeChanges();
			}

			void test_run_end(const doctest::TestRunStats&) override {}

			void test_case_start(const doctest::TestCaseData& testCase) override
			{
				// Entries logged before the case (static initialization, threads of an earlier case) are not its own
				Detail::CheckUnexpectedLogErrors();
				TestProcessState& state = GetState();
				{
					const std::scoped_lock lock(state.Mutex);
					state.CurrentTestName = testCase.m_name;
					state.CurrentTestFile = testCase.m_file.c_str();
					state.CurrentTestLine = static_cast<int>(testCase.m_line);
				}
				state.HasCurrentTestFailed = false;
				state.IsCaseRunning = true;
			}

			void test_case_reenter(const doctest::TestCaseData&) override {}

			void test_case_end(const doctest::CurrentTestCaseStats&) override
			{
				TestProcessState& state = GetState();
				// doctest has decided the case's result, so what the check finds now fails the process
				state.IsCaseRunning = false;
				Detail::CheckUnexpectedLogErrors();
				const std::scoped_lock lock(state.Mutex);
				state.CurrentTestName.clear();
				state.CurrentTestFile.clear();
				state.CurrentTestLine = 0;
			}

			void test_case_exception(const doctest::TestCaseException&) override
			{
				GetState().HasCurrentTestFailed = true;
			}

			void subcase_start(const doctest::SubcaseSignature&) override {}
			void subcase_end() override {}

			void log_assert(const doctest::AssertData& assertData) override
			{
				if (assertData.m_failed)
					GetState().HasCurrentTestFailed = true;
			}

			void log_message(const doctest::MessageData& message) override
			{
				// MESSAGE and WARN only inform; FAIL_CHECK and FAIL fail the case
				if ((message.m_severity & doctest::assertType::is_warn) == 0)
					GetState().HasCurrentTestFailed = true;
			}

			void test_case_skipped(const doctest::TestCaseData&) override {}
		};

		DOCTEST_REGISTER_LISTENER("OnyxTestMain", 1, TestMainListener);

		std::string ListHelperNames()
		{
			std::string names;
			for (const auto& entry : GetHelpers())
				names += names.empty() ? entry.first : ", " + entry.first;
			return names.empty() ? std::string("none") : names;
		}

		// "<TestExecutable> --onyx-helper <name> [arguments]": runs the helper and exits with its return value, or with
		// 1 whatever it returned when it failed the test (ReportFailure, a failed doctest assertion, an unexpected
		// error entry, an exception), as T6 requires
		int RunHelper(std::span<char* const> arguments)
		{
			if (arguments.size() < 3)
			{
				PrintLine(fmt::format("Usage: {} {} <helper> [arguments...]; registered helpers: {}", arguments[0],
					HelperOption, ListHelperNames()));
				return HelperUsageExitCode;
			}
			const std::string_view name = arguments[2];
			const auto helper = GetHelpers().find(name);
			if (helper == GetHelpers().end())
			{
				PrintLine(fmt::format("Unknown helper '{}'; registered helpers: {}", name, ListHelperNames()));
				return HelperUsageExitCode;
			}

			ConfineTreeChanges();
			TestProcessState& state = GetState();
			{
				const std::scoped_lock lock(state.Mutex);
				state.CurrentTestName = name;
			}
			// doctest assertions in helper code run outside any case: their failures fail the helper
			doctest::Context context;
			context.setAsDefaultForAssertsOutOfTestCases();
			context.setAssertHandler(&HandleDoctestAssertion);

			const std::vector<std::string_view> helperArguments(arguments.begin() + 3, arguments.end());
			int exitCode = 1;
			try
			{
				exitCode = helper->second(helperArguments);
			}
			catch (const std::exception& exception)
			{
				Detail::ReportFailure(fmt::format("Helper '{}' ended with an exception: {}", name, exception.what()));
			}
			catch (...)
			{
				Detail::ReportFailure(fmt::format("Helper '{}' ended with an exception that is not a std::exception, "
												  "such as a failed REQUIRE",
					name));
			}
			Detail::FinishLogChecks();
			FlushProcessOutput();
			return state.HasProcessFailed ? 1 : exitCode;
		}

		// The doctest run: every command-line argument is doctest's (Testing.md §2.1 passes --test-case=<name>
		// --no-intro=true --no-version=true; discovery passes --list-test-cases)
		int RunDoctest(int argc, char** argv)
		{
			SetAssertHandler(&HandleAssertion);
			doctest::Context context(argc, argv);
			const int doctestExitCode = context.run();
			// --help, --version, --count, --no-run and the listings start no test run. doctest's shouldExit() cannot
			// tell: --exit sets it for a run that tests.
			if (!GetState().IsTestRun)
			{
				FlushProcessOutput();
				return doctestExitCode;
			}
			Detail::FinishLogChecks();
			FlushProcessOutput();
			if (doctestExitCode != 0)
				return doctestExitCode;
			return GetState().HasProcessFailed ? 1 : 0;
		}

		int RunTestProcess(int argc, char** argv)
		{
			if (!DisableCrashDumpsAndDialogs())
				return 1;
			GetState().MainThread = std::this_thread::get_id();
			Log::Init(LogSpecification{});

			const std::span<char* const> arguments(argv, static_cast<size_t>(argc));
			int exitCode = HelperUsageExitCode;
			if (arguments.size() >= 2 && std::string_view(arguments[1]) == HelperOption)
				exitCode = RunHelper(arguments);
			else if (std::find(arguments.begin(), arguments.end(), HelperOption) != arguments.end())
				PrintLine(fmt::format("{} must be the first argument", HelperOption));
			else
				exitCode = RunDoctest(argc, argv);
			Log::Shutdown();
			return exitCode;
		}

	}

	AssertionFailure::AssertionFailure(const AssertInfo& info)
		: std::runtime_error(FormatAssertion(info)), m_Source(info.Source)
	{}

	bool RegisterHelper(std::string_view name, HelperFunction helper) noexcept
	{
		// Static initialization cannot report an error, and a test executable without its helpers is unusable
		try
		{
			OX_ASSERT(helper != nullptr, "The test helper '{}' has no function", name);
			const bool isNew = GetHelpers().emplace(std::string(name), helper).second;
			OX_ASSERT(isNew, "Two test helpers are named '{}'", name);
		}
		catch (...)
		{
			std::fputs("[Onyx] A test helper could not be registered\n", stderr);
			std::abort();
		}
		return true;
	}

	const std::string& GetTestOutputDirectory()
	{
		static const std::string Directory = OX_TEST_OUTPUT_DIRECTORY;
		return Directory;
	}

	const std::string& GetRepositoryDirectory()
	{
		static const std::string Directory = OX_TEST_REPOSITORY_DIRECTORY;
		return Directory;
	}

	const std::string& GetBinaryDirectory()
	{
		static const std::string Directory = OX_TEST_BINARY_DIRECTORY;
		return Directory;
	}

	void SkipProcess(std::string_view reason)
	{
		PrintLine(fmt::format("Skipped: {}", reason));
		FlushProcessOutput();
		std::_Exit(SkipExitCode);
	}

	namespace Detail {

		void ReportFailure(std::string_view message) noexcept
		{
			TestProcessState& state = GetState();
			state.HasCurrentTestFailed = true;
			try
			{
				if (std::this_thread::get_id() == state.MainThread && state.IsCaseRunning)
				{
					// The main thread writes the location, so reading it here needs no lock. doctest prints a
					// std::string operand as text, but a const char* one as a bool.
					const std::string text(message);
					DOCTEST_ADD_FAIL_CHECK_AT(state.CurrentTestFile.c_str(), state.CurrentTestLine, text);
					return;
				}
				state.HasProcessFailed = true;
				std::string testName;
				{
					const std::scoped_lock lock(state.Mutex);
					testName = state.CurrentTestName;
				}
				if (testName.empty())
					PrintLine(fmt::format("FAILED: {}", message));
				else
					PrintLine(fmt::format("FAILED: {}: {}", testName, message));
			}
			catch (...)
			{
				// Reporting failed (out of memory): the failure still fails the process
				state.HasProcessFailed = true;
				std::fputs("[Onyx] FAILED: a test failure whose report could not be written\n", stderr);
			}
		}

		std::string GetCurrentTestName()
		{
			TestProcessState& state = GetState();
			const std::scoped_lock lock(state.Mutex);
			return state.CurrentTestName;
		}

		bool HasCurrentTestFailed()
		{
			return GetState().HasCurrentTestFailed;
		}

	}

}

int main(int argc, char** argv)
{
	try
	{
		return Onyx::Testing::RunTestProcess(argc, argv);
	}
	catch (const std::exception& exception)
	{
		std::fprintf(stderr, "[Onyx] The test process ended with an exception: %s\n", exception.what());
	}
	catch (...)
	{
		std::fputs("[Onyx] The test process ended with an exception that is not a std::exception\n", stderr);
	}
	return 1;
}
