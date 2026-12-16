#include "oxpch.h"

#include "OnyxTools/Import/Internal/HalfFloat.h"

#include <bit>
#include <cstdint>

// The conversions work on the bit patterns, so no floating-point environment or compiler setting changes a result.
namespace Onyx::Utils {

	namespace {

		// Float bit patterns (IEEE 754 binary32) of the boundaries
		constexpr uint32_t FloatSignMask = 0x80000000u;
		constexpr uint32_t FloatInfinity = 0x7F800000u;
		constexpr uint32_t HalfOverflow = 0x477FF000u;       // 65520: halfway from 65504 to 65536, which rounds up
		constexpr uint32_t SmallestNormalHalf = 0x38800000u; // 2^-14
		constexpr uint32_t HalfUnderflow = 0x33000000u;      // 2^-25: halfway from 0 to 2^-24, which rounds down
		constexpr uint32_t ExponentRebias = (127u - 15u) << 23u;

		// Half bit patterns (IEEE 754 binary16)
		constexpr uint32_t HalfSignMask = 0x8000u;
		constexpr uint32_t HalfInfinity = 0x7C00u;
		constexpr uint32_t HalfQuietNan = 0x7E00u;

		constexpr uint32_t DroppedMantissaBits = 23u - 10u; // A float's mantissa bits beyond a half's

	}

	uint16_t ConvertFloatToHalf(float value)
	{
		const auto bits = std::bit_cast<uint32_t>(value);
		const uint32_t sign = (bits & FloatSignMask) >> 16u;
		const uint32_t magnitude = bits & ~FloatSignMask;
		if (magnitude > FloatInfinity)
			return static_cast<uint16_t>(sign | HalfQuietNan);
		if (magnitude >= HalfOverflow)
			return static_cast<uint16_t>(sign | HalfInfinity);
		if (magnitude >= SmallestNormalHalf)
		{
			// Rebias the exponent, then round the dropped bits: adding 0xFFF plus the kept lowest bit carries into it
			// exactly when they exceed half a step, or equal it with an odd kept mantissa; a carry out of the mantissa
			// raises the exponent, as rounding up to the next power of two must
			const uint32_t rebiased = magnitude - ExponentRebias;
			const uint32_t lowestKeptBit = (rebiased >> DroppedMantissaBits) & 1u;
			const uint32_t rounded = rebiased + ((1u << (DroppedMantissaBits - 1u)) - 1u) + lowestKeptBit;
			return static_cast<uint16_t>(sign | (rounded >> DroppedMantissaBits));
		}
		if (magnitude <= HalfUnderflow)
			return static_cast<uint16_t>(sign);

		// A subnormal half counts steps of 2^-24: the float's 24-bit significand shifted right by 14-24 places, rounded
		// to nearest, ties to even; 2^-14 itself comes out as the smallest normal half
		const uint32_t exponent = magnitude >> 23u; // 102-112
		const uint32_t significand = (magnitude & 0x7FFFFFu) | 0x800000u;
		const uint32_t shift = 126u - exponent;
		const uint32_t kept = significand >> shift;
		const uint32_t dropped = significand & ((1u << shift) - 1u);
		const uint32_t halfway = 1u << (shift - 1u);
		const bool roundsUp = dropped > halfway || (dropped == halfway && (kept & 1u) != 0);
		return static_cast<uint16_t>(sign | (kept + (roundsUp ? 1u : 0u)));
	}

	float ConvertHalfToFloat(uint16_t half)
	{
		const uint32_t bits = half;
		const uint32_t sign = (bits & HalfSignMask) << 16u;
		const uint32_t exponent = (bits >> 10u) & 0x1Fu;
		const uint32_t mantissa = bits & 0x3FFu;
		if (exponent == 0x1Fu)
			return std::bit_cast<float>(sign | FloatInfinity | (mantissa << DroppedMantissaBits));
		if (exponent != 0)
			return std::bit_cast<float>(
				sign | ((exponent << 23u) + ExponentRebias) | (mantissa << DroppedMantissaBits));

		// Zero or a subnormal: mantissa × 2^-24, a normal float
		const float magnitude = static_cast<float>(mantissa) * 0x1p-24f;
		return sign != 0 ? -magnitude : magnitude;
	}

	float ClampToHalfRange(float value)
	{
		// Written so that NaN, which fails every comparison, takes the first branch
		if (!(value > 0.0f))
			return 0.0f;
		if (value > LargestHalfValue)
			return LargestHalfValue;
		return value;
	}

	bool IsOutsideHalfRange(float value)
	{
		return !(value >= 0.0f) || value > LargestHalfValue;
	}

}
