#pragma once

#include "Onyx/Core/Base.h"

#include <cstdint>
#include <limits>
#include <optional>

// Overflow-checked unsigned 64-bit arithmetic for the importers' range checks (Design/Assets.md §3.2 step 4): data
// controls every operand, and a wrapped sum or product would turn an out-of-range read into one that passes. Plain
// comparisons, so every compiler (MSVC included) builds them without intrinsics. Private to OnyxTools' Import area
// (Arch D28); pure; thread-safe.
namespace Onyx::Utils {

	// first + second, or nullopt when the sum exceeds 2^64 - 1
	constexpr std::optional<uint64_t> AddChecked(uint64_t first, uint64_t second)
	{
		if (first > std::numeric_limits<uint64_t>::max() - second)
			return std::nullopt;
		return first + second;
	}

	// first × second, or nullopt when the product exceeds 2^64 - 1
	constexpr std::optional<uint64_t> MultiplyChecked(uint64_t first, uint64_t second)
	{
		if (second != 0 && first > std::numeric_limits<uint64_t>::max() / second)
			return std::nullopt;
		return first * second;
	}

	// first × second + third, or nullopt when a step exceeds 2^64 - 1
	constexpr std::optional<uint64_t> MultiplyAddChecked(uint64_t first, uint64_t second, uint64_t third)
	{
		const std::optional<uint64_t> product = MultiplyChecked(first, second);
		if (!product)
			return std::nullopt;
		return AddChecked(*product, third);
	}

}
