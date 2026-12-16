#pragma once

#include <cstdint>
#include <span>

// The sRGB transfer of the texture cooker (Design/Assets.md §3.3, A10): literal 256-entry tables, so cooked texels
// never depend on a platform's pow. The decode table holds the sRGB EOTF (IEC 61966-2-1) of every 8-bit code, and
// the encoder rounds a linear value to its nearest code. Private to OnyxTools' Import area (Arch D28); pure;
// thread-safe.
namespace Onyx::Utils {

	// The linear value of every 8-bit sRGB code c: the EOTF of c / 255 computed in double precision with pow and
	// rounded to the nearest float, which is also the exact EOTF rounded to the nearest float
	std::span<const float, 256> GetSRGBDecodeTable();

	// The 8-bit sRGB code nearest to the encoding of linear: round(255 × OETF(linear)), a half rounding up, computed
	// exactly from the boundaries between codes. Values below 0 and NaN give 0, values above 1 give 255.
	uint8_t EncodeSRGB(float linear);

}
