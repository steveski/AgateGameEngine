#pragma once

#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Base.h"

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>

// The test process (Design/Testing.md §2.4, §3; Arch §16.1). Every test executable compiles Tests/Support/TestMain.cpp,
// which defines this header's functions and runs one of two modes:
// - doctest: TestMain installs a throwing assert handler (AssertionFailure), gives the process its own user-settings
//   directory (ONYX_SETTINGS_DIR = TestOutput/Settings/<pid>, Testing.md §2.3), runs doctest and fails any test that
//   logs an Error or Critical entry that no LogCapture expects (T6).
// - "<TestExecutable> --onyx-helper <Name> [arguments]": runs the helper registered under Name instead of doctest and
//   exits with its return value (child processes, sweeps, benchmarks; Core.md §9). The unexpected-error rule applies
//   too, and a helper that failed the test (Detail::ReportFailure, a failed doctest assertion, an unexpected Error or
//   Critical entry, an escaped exception) exits 1 whatever it returned (T6). Core's default assert handler stays
//   installed.
namespace Onyx::Testing {

	// CTest's SKIP_RETURN_CODE (Testing.md §2.1)
	inline constexpr int SkipExitCode = 77;
	// The exit code of a helper call that names no registered helper, or no helper at all
	inline constexpr int HelperUsageExitCode = 2;
	// The first argument of a helper call
	inline constexpr std::string_view HelperOption = "--onyx-helper";

	// Thrown by TestMain's assert handler when OX_CORE_ASSERT, OX_ASSERT or OX_CORE_VERIFY fails on the doctest thread
	// inside a running case (Core.md §2.1): the case fails with what(), or CHECK_THROWS_AS(expression,
	// Onyx::Testing::AssertionFailure) meets it. what() is "Assertion '<condition>' failed at <file>:<line>", followed
	// by ": <message>" when the assertion has one. Copying never throws.
	class AssertionFailure : public std::runtime_error
	{
	public:
		explicit AssertionFailure(const AssertInfo& info);

		// The macro family of the failed assertion
		AssertSource GetSource() const { return m_Source; }
	private:
		AssertSource m_Source = AssertSource::Core;
	};

	// A helper's entry point: arguments are the command-line arguments after "--onyx-helper <name>", and the return
	// value becomes the process's exit code
	using HelperFunction = int (*)(std::span<const std::string_view> arguments);

	// Registers helper under name for "<TestExecutable> --onyx-helper <name> [arguments]". Called during static
	// initialization (OX_TEST_HELPER); names are unique (asserted). Always returns true.
	bool RegisterHelper(std::string_view name, HelperFunction helper) noexcept;

	// Compiled-in absolute paths ('/'-separated, no trailing '/'): build/<preset>/TestOutput, the only place tests
	// write (Arch §16.1)
	const std::string& GetTestOutputDirectory();
	// The repository root, where the committed fixtures and goldens live
	const std::string& GetRepositoryDirectory();
	// build/<preset>/bin: OnyxEditor, OnyxPlayer, Resources/ and the test executables
	const std::string& GetBinaryDirectory();

	// Ends the process with SkipExitCode, which CTest reports as skipped, after printing reason to stderr, writing this
	// process's coverage dumps in a coverage-producer executable (CoverageRecorder::WriteProcessDumps, Testing.md §3,
	// from WP 4.1) and flushing the logs and the standard streams. Only for an absent host capability (lavapipe, a
	// display, a discrete GPU), never for a missing feature; --ci and every gate count a skip as a failure (Testing.md
	// §2.4, §15). Any thread.
	[[noreturn]] void SkipProcess(std::string_view reason);

	namespace Detail {

		// Fails the running test: a FAIL_CHECK of the running doctest case, at its TEST_CASE line, when called on the
		// doctest thread inside a case; otherwise (other threads, helpers, between cases) the message goes to stderr
		// and the process exits 1 after the run. Thread-safe.
		void ReportFailure(std::string_view message) noexcept;
		// The running doctest case's name, the helper's name in a helper process, or "" between cases. Thread-safe.
		std::string GetCurrentTestName();
		// True once the running case or helper has failed: a failed check, a FAIL, an escaped exception or
		// ReportFailure (TempDirectory keeps its directory then). Thread-safe.
		bool HasCurrentTestFailed();

		// The check behind OX_TEST_PENDING: true exactly when workPackage names a work package "N.k" (digits, '.',
		// digits). noexcept and free of throws, so the static initializer that registers a marked case calls nothing
		// that may throw (clang-tidy bugprone-throwing-static-initialization); OX_TEST_PENDING's static_assert turns
		// false into an error.
		consteval bool IsPendingWorkPackage(std::string_view workPackage) noexcept
		{
			size_t index = 0;
			const auto skipDigits = [&]() {
				const size_t start = index;
				while (index < workPackage.size() && workPackage[index] >= '0' && workPackage[index] <= '9')
					++index;
				return index > start;
			};
			const bool hasPhase = skipDigits();
			const bool hasPeriod = index < workPackage.size() && workPackage[index] == '.';
			if (hasPeriod)
				++index;
			const bool hasPackage = skipDigits();
			return hasPhase && hasPeriod && hasPackage && index == workPackage.size();
		}

	}

}

// Defines the helper function name and registers it under that name (RegisterHelper), so a test starts it as a child
// with "<TestExecutable> --onyx-helper <name> [arguments]". The body reads its arguments as
// std::span<const std::string_view> arguments and returns the exit code:
//   OX_TEST_HELPER(PrintArguments)
//   {
//       for (std::string_view argument : arguments)
//           std::printf("%.*s\n", static_cast<int>(argument.size()), argument.data());
//       return 0;
//   }
#define OX_TEST_HELPER(name)                                                                                           \
	static int name(std::span<const std::string_view> arguments);                                                      \
	[[maybe_unused]] static const bool OX_CONCAT(OnyxTestHelperRegistration, name) =                                   \
		::Onyx::Testing::RegisterHelper(#name, name);                                                                  \
	static int name([[maybe_unused]] std::span<const std::string_view> arguments)

// Marks a case that needs a work package which merges later (Testing.md §2.4, T17):
//   TEST_CASE("Log: SetFile appends and reopens" * OX_TEST_PENDING("2.4"))
// The case compiles but carries doctest's skip decorator, so test discovery ("--list-test-cases" without --no-skip)
// never registers it with CTest; RunTests.py lists the marker under Pending (CheckFiles F13) and fails the wp gate
// once N.k has merged and the phase gate on any marker. The argument is a string literal naming the work package,
// checked by a static_assert inside a noexcept lambda, so registering a marked case calls nothing that may throw and
// needs no clang-tidy suppression.
#define OX_TEST_PENDING(workPackage)                                                                                   \
	::doctest::skip([]() noexcept {                                                                                    \
		static_assert(::Onyx::Testing::Detail::IsPendingWorkPackage(workPackage),                                      \
			"OX_TEST_PENDING takes a work package such as \"2.4\"");                                                   \
		return true;                                                                                                   \
	}())
