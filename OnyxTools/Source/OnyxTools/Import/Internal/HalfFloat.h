#pragma once

#include <cstdint>

// Half floats (IEEE 754 binary16) for the environment cooker (Design/Assets.md §3.3, §4): the conversions and the
// per-channel range rule of cooked RGBA16_SFLOAT texels. Private to OnyxTools' Import area (Arch D28); pure;
// thread-safe.
namespace Onyx::Utils {

	inline constexpr float LargestHalfValue = 65504.0f; // The largest finite half
	inline constexpr uint16_t HalfOne = 0x3C00;         // 1.0, the alpha of every cooked environment texel

	// The half nearest to value, a tie rounding to the half with an even mantissa (roundTiesToEven): magnitudes of
	// 65520 and above, infinity included, become infinity, at most 2^-25 a zero, both with value's sign, and NaN a
	// quiet NaN with value's sign
	uint16_t ConvertFloatToHalf(float value);

	// The value of half, which a float holds exactly: zeros, subnormals, normals, infinities and NaNs alike
	float ConvertHalfToFloat(uint16_t half);

	// The environment rule (§3.3), applied before ConvertFloatToHalf: NaN, negative values and -0 become +0, values
	// above 65504, +Inf included, become 65504, and every other value stays as it is
	float ClampToHalfRange(float value);

	// Whether ClampToHalfRange changes value: true for NaN, a value below 0 and a value above 65504 (the clamped values
	// that the environment importer counts), false for -0, which only loses its sign
	bool IsOutsideHalfRange(float value);

}
