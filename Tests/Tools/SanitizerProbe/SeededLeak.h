#pragma once

#include <cstddef>
#include <cstdio>
#include <thread>

namespace Onyx::Testing {

	// The size of the seeded leak, unusual enough that a LeakSanitizer report names it unambiguously
	inline constexpr size_t SeededLeakBytes = 1234;

	// Leaks one SeededLeakBytes heap block on purpose (Design/Testing.md §8.4): OnyxSanitizerProbe and a helper child
	// of "Sanitizers: compiled-in defaults apply without the environment" both call it, so LeakSanitizer judges the
	// same allocation in a host tool and in a test executable. The block is made and dropped on a thread that has ended
	// before LeakSanitizer looks: a stale copy of its address in a live stack frame or a register would keep the block
	// reachable, while the stack of a joined thread is never scanned. Printing the address (flushed, since a leak
	// report ends the process without flushing stdio) shows the allocation happened and keeps the optimizer from
	// removing it.
	inline void LeakSeededAllocation()
	{
		std::thread([]() {
			// The one deliberately leaked block, which nothing owns
			std::byte* block = new std::byte[SeededLeakBytes]{};
			std::printf("Leaked %zu bytes at %p\n", SeededLeakBytes, static_cast<void*>(block));
			std::fflush(stdout);
		}).join();
	}

}
