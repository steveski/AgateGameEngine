#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/JSON.h"

#include <cstdint>
#include <optional>
#include <string>

// The rules of JSON numbers that Core's canonical writer and its strict readers share (Arch §8.2, Core.md §2.5, C6):
// the canonical text, which Scripts/OnyxJSON.py writes too, and the float and integer ranges that the readers accept.
// Module-private (Arch D28); the writer's float32 sweep test includes it too. Pure functions; thread-safe.
namespace Onyx::Utils {

	// The float32 magnitude whose shortest form fails decimal -> double -> float32 (double rounding), found by the
	// exhaustive sweep; it is written with 9 significant digits
	inline constexpr uint32_t DoubleRoundingFloat32Bits = 0x15AE43FD;

	// FLT_MAX in float32's shortest decimal form (3.4028235e+38) as a double. Every number up to it in magnitude rounds
	// to a finite float32, and it is what the canonical text of ±FLT_MAX reads back as, so it bounds the numbers that
	// Core's readers accept for a float.
	inline constexpr double FloatRangeLimit = 3.4028235e38;

	// 2^53 - 1, the largest integer that every JSON reader represents exactly: the bound of the 64-bit integers that
	// Core's readers accept (Core.md §2.5, JSON Schema 2020-12)
	inline constexpr int64_t MaxSafeInteger = 9007199254740991;

	// Appends the canonical text of a finite value and returns true; returns false and appends nothing for NaN and
	// infinities. A value that is exactly a float32 takes fmt's shortest float32 digits ("{}" of the float), any other
	// value fmt's shortest double digits ("{}" of the double), both in the notation that fmt gives a double: fixed for
	// decimal exponents -4 to 15, so a float32 from 1e7 up to 1e16 in magnitude is its digits followed by zeros (1e7f →
	// "10000000", 123456792f → "123456790", where fmt's float form is "1e+07" and "1.2345679e+08"), and exponent form
	// otherwise (1e16f → "1e+16", 1.5e-5f → "1.5e-05"); -0 is "0", and the magnitude DoubleRoundingFloat32Bits takes
	// "{:.9g}".
	bool AppendJSONNumber(std::string& text, double value);

	// The bounds of a float value, each within ±FloatRangeLimit
	struct FloatBounds
	{
		double Minimum = -FloatRangeLimit;
		double Maximum = FloatRangeLimit;
		bool MinimumExclusive = false; // Minimum itself is excluded
	};

	// True when the finite number, rounded to float32, lies within bounds compared as float32 values. Rounding first
	// keeps every stored value within its bounds, so a value read and written back always reads again.
	bool IsWithinFloatBounds(double number, const FloatBounds& bounds);

	// The value as an exact integer: an integer, or a finite number with no fractional part (2.0, JSON Schema 2020-12),
	// as a double (an integer beyond ±2^53 rounded); nullopt for every other value
	std::optional<double> GetIntegralJSONNumber(const JSON& value);

}
