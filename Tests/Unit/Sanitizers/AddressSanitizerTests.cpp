#include "oxpch.h"

#include "Onyx/Platform/Process.h"
#include "Support/Testing.h"
#include "Unit/Support/ChildProcess.h"

#include <doctest/doctest.h>

#include <cstddef>
#include <vector>

// AddressSanitizer's self-test (Design/Testing.md §8.4, §18), compiled only where AddressSanitizer instruments the
// build (the linux-clang-asan and linux-clang-fuzz presets), so no other preset registers the case. __has_feature is
// nested in its own #if because a compiler without it (GCC 13, MSVC) cannot parse its use.
#if defined(__has_feature)
#if __has_feature(address_sanitizer)

namespace Onyx {

	namespace {

		// Reads the byte just past a 16-byte heap block. The index is volatile, so the optimizer can neither prove the
		// read out of bounds nor remove it; the byte read becomes the exit code.
		OX_TEST_HELPER(AddressSanitizerHeapOverflow)
		{
			constexpr size_t BlockSize = 16;
			const std::vector<unsigned char> block(BlockSize, 0x5A);
			const volatile size_t index = BlockSize;
			return block.data()[index];
		}

	}

	TEST_SUITE("Sanitizers")
	{
		TEST_CASE("Sanitizers: ASan reports a seeded heap overflow")
		{
			const ProcessResult run = Testing::RunHelperChild("AddressSanitizerHeapOverflow");
			CAPTURE(run.Stderr);
			// halt_on_error=1: the report ends the child with AddressSanitizer's exit code, 1
			CHECK(run.Exit.Kind == ProcessExitKind::Exited);
			CHECK(run.Exit.Code == 1);
			CHECK(Testing::Contains(run.Stderr, "ERROR: AddressSanitizer: heap-buffer-overflow"));
			CHECK(Testing::Contains(run.Stderr, "READ of size 1"));
		}
	}

}

#endif
#endif
