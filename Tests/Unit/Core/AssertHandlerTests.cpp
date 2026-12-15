#include "oxpch.h"

#include "Onyx/Core/Assert.h"
#include "Onyx/Platform/Paths.h"
#include "Onyx/Platform/Process.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <csignal>
#include <cstdint>
#include <string>

namespace Onyx {

	namespace {

		// A child that cannot end in time, such as one waiting for a dialog, fails the case with its output instead of
		// CTest killing the parent at the unit label's 60 s
		constexpr uint32_t ChildTimeoutMs = 30000;

		// A helper process keeps Core's default assert handler (Testing.h), so this assertion logs and aborts
		OX_TEST_HELPER(FailCoreAssertion)
		{
			const int limit = 3;
			OX_CORE_ASSERT(limit > 5, "Limit is {}", limit);
			return 0;
		}

	}

	TEST_SUITE("Core")
	{
		// The child process runs through Platform's RunProcess and GetExecutablePath (Roadmap Phase 2's cross-WP tests)
		TEST_CASE("AssertHandler: the default handler logs the failure at Critical and aborts")
		{
			const Result<std::string> executable = Paths::GetExecutablePath();
			REQUIRE(executable.IsOk());
			const Result<ProcessResult> result =
				RunProcess(ProcessSpecification{ .Executable = executable.GetValue(),
							   .Arguments = { std::string(Testing::HelperOption), "FailCoreAssertion" } },
					ChildTimeoutMs);
			REQUIRE(result.IsOk());
			const ProcessResult& run = result.GetValue();
			CAPTURE(run.Stderr);
#if defined(_WIN32)
			// TestMain turns off abort()'s message and fault report, and no SIGABRT handler is set (doctest sets one
			// only inside a case), so abort() ends the process with _exit(3)
			CHECK(run.Exit.Kind == ProcessExitKind::Exited);
			CHECK(run.Exit.Code == 3);
#else
			CHECK(run.Exit.Kind == ProcessExitKind::Signaled);
			CHECK(run.Exit.Code == static_cast<uint32_t>(SIGABRT));
#endif
			CHECK(run.Stderr.find("[Onyx] [critical] Assertion 'limit > 5' failed at ") != std::string::npos);
			CHECK(run.Stderr.find(": Limit is 3") != std::string::npos);
		}
	}

}
