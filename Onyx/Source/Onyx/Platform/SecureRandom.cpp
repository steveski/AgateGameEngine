#include "oxpch.h"

#include "Onyx/Platform/SecureRandom.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

// The OS-independent part of SecureRandom.h (Design/Core.md §3.3): Fill comes from
// Platform/{Linux,Windows,MacOS}/SecureRandom<OS>.cpp.
namespace Onyx::SecureRandom {

	Result<RandomState> GenerateRandomState()
	{
		// xoshiro256** never leaves the all-zero state, so such a draw (probability 2^-256) is drawn again
		RandomState state;
		do
		{
			OX_TRY(Fill(std::as_writable_bytes(std::span(state.Words))));
		} while (std::all_of(state.Words.begin(), state.Words.end(), [](uint64_t word) { return word == 0; }));
		return state;
	}

}
