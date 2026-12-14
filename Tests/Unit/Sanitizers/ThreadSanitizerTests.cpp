#include "oxpch.h"

#include "Onyx/Platform/Process.h"
#include "Support/Testing.h"
#include "Unit/Support/ChildProcess.h"

#include <doctest/doctest.h>

#include <thread>

// ThreadSanitizer's self-test (Design/Testing.md §8.4, §18), compiled only where ThreadSanitizer instruments the
// build (the linux-clang-tsan preset), so no other preset registers the case. __has_feature is nested in its own #if
// because a compiler without it (GCC 13, MSVC) cannot parse its use.
#if defined(__has_feature)
#if __has_feature(thread_sanitizer)

namespace Onyx {

	namespace {

		// Increments one int on two threads without synchronization. Nothing orders the main thread's increment after
		// the writer's start with the writer's increment, so ThreadSanitizer reports a race whichever runs first.
		OX_TEST_HELPER(ThreadSanitizerDataRace)
		{
			int counter = 0;
			std::thread writer([&counter]() { ++counter; });
			++counter;
			writer.join();
			return counter == 2 ? 0 : 1;
		}

	}

	TEST_SUITE("Sanitizers")
	{
		TEST_CASE("Sanitizers: TSan reports a seeded data race")
		{
			const ProcessResult run = Testing::RunHelperChild("ThreadSanitizerDataRace");
			CAPTURE(run.Stderr);
			// halt_on_error=1: the first report ends the child with ThreadSanitizer's exit code, 66
			CHECK(run.Exit.Kind == ProcessExitKind::Exited);
			CHECK(run.Exit.Code == 66);
			CHECK(Testing::Contains(run.Stderr, "WARNING: ThreadSanitizer: data race"));
		}
	}

}

#endif
#endif
