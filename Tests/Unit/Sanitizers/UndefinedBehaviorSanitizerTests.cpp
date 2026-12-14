#include "oxpch.h"

#include "Onyx/Platform/Process.h"
#include "Support/Testing.h"
#include "Unit/Support/ChildProcess.h"

#include <doctest/doctest.h>

#include <limits>

// UndefinedBehaviorSanitizer's self-test (Design/Testing.md §8.4, §18), compiled only where UndefinedBehaviorSanitizer
// instruments the build (the linux-clang-asan and linux-clang-fuzz presets), so no other preset registers the case.
// Clang has reported it through __has_feature(undefined_behavior_sanitizer) since 2018 (LLVM D52386). __has_feature is
// nested in its own #if because a compiler without it (GCC 13, MSVC) cannot parse its use.
#if defined(__has_feature)
#if __has_feature(undefined_behavior_sanitizer)

namespace Onyx {

	namespace {

		// Adds 1 to the largest int. The addend is volatile, so the optimizer can neither fold the overflow nor remove
		// it.
		OX_TEST_HELPER(UndefinedBehaviorSanitizerSignedOverflow)
		{
			const volatile int addend = 1;
			return std::numeric_limits<int>::max() + addend;
		}

	}

	TEST_SUITE("Sanitizers")
	{
		TEST_CASE("Sanitizers: UBSan reports a seeded signed overflow")
		{
			const ProcessResult run = Testing::RunHelperChild("UndefinedBehaviorSanitizerSignedOverflow");
			CAPTURE(run.Stderr);
			// -fno-sanitize-recover=all: the report ends the child with the sanitizer runtime's exit code, 1
			CHECK(run.Exit.Kind == ProcessExitKind::Exited);
			CHECK(run.Exit.Code == 1);
			CHECK(Testing::Contains(run.Stderr,
				"runtime error: signed integer overflow: 2147483647 + 1 cannot be represented in type 'int'"));
		}
	}

}

#endif
#endif
