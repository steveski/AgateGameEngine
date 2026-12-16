#pragma once

#include "Onyx/Asset/TextureData.h"
#include "Onyx/Core/Base.h"

#include <array>
#include <cstdint>

// The pixels of the built-in textures (Design/Assets.md §8), which BuiltinAssets::CreateTexture returns. Every call
// returns the same bytes. Module-private (Arch D28); pure; thread-safe.
namespace Onyx::Utils {

	// The format of the 1 × 1 textures White, Black and FlatNormal: linear data
	inline constexpr TextureFormat SolidTextureFormat = TextureFormat::RGBA8UNORM;
	// The format of the Checker: sRGB-encoded color
	inline constexpr TextureFormat CheckerTextureFormat = TextureFormat::RGBA8SRGB;

	// The 1 × 1 SolidTextureFormat texture of the one texel (R, G, B, A)
	TextureData CreateSolidTexture(const std::array<uint8_t, 4>& texel);
	// The 64 × 64 CheckerTextureFormat Checker, the error fallback: 8-texel squares, #FF00FF where x / 8 + y / 8 is
	// even (the origin's) and #202020 elsewhere, with the full chain of 7 mips (§3.3, A9). A mip texel is the 2 × 2
	// box average of the level above, separable (pairs along x, then along y), each color channel decoded to linear
	// light by Core's SRGBToLinear, averaged in float and encoded by LinearToSRGB to the nearest 8-bit code; alpha is
	// averaged as it is. Mips 0-3 keep the squares; mips 4-6 are (189, 20, 189, 255) throughout.
	TextureData CreateCheckerTexture();

}
