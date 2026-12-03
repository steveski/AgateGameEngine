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
		// The child process needs Platform's RunProcess and GetExecutablePath, which WP 2.4 implements. doctest builds
		// the decorated case's registration in a static initializer, where a failure ends the process before any test.
		// NOLINTNEXTLINE(bugprone-throwing-static-initialization): doctest's registration, see above
		TEST_CASE("AssertHandler: the default handler logs the failure at Critical and aborts" * OX_TEST_PENDING("2.4"))
		{
			const Result<std::string> executable = Paths::GetExecutablePath();
			REQUIRE(executable.IsOk());
			const Result<ProcessResult> result =
				RunProcess(ProcessSpecification{ .Executable = executable.GetValue(),
							   .Arguments = { std::string(Testing::HelperOption), "FailCoreAssertion" } },
					60000);
			REQUIRE(result.IsOk());
			const ProcessResult& run = result.GetValue();
#if defined(_WIN32)
			// The CRT's abort() raises SIGABRT, whose default action ends the process with exit code 3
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
