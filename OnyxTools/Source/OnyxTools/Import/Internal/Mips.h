#pragma once

#include "Onyx/Asset/TextureData.h"

#include <cstddef>
#include <cstdint>
#include <span>

// The mip chains of cooked textures (Design/Assets.md §3.3, A9, A10). Private to OnyxTools' Import area (Arch D28);
// pure; thread-safe.
namespace Onyx::Utils {

	// The bytes that mips 0 to mipCount - 1 of a width × height texture of format take, packed as TextureData::Pixels
	// holds them. Asserts that both sides are at least 1 and mipCount lies in 1-GetFullMipCount(width, height).
	uint64_t GetMipChainSize(uint32_t width, uint32_t height, uint32_t mipCount, TextureFormat format);

	// Writes mips 1 to mipCount - 1 into chain, the packed mips of a width × height texture of format whose mip 0
	// it already holds. Mip i + 1 is max(1, ⌊w / 2⌋) × max(1, ⌊h / 2⌋) texels of mip i (w × h), a separable box
	// filter of mip i's stored texels: along an axis of 1 texel it takes that texel; of an even n, texel j averages
	// 2j and 2j + 1; of an odd n = 2m + 1, texel j weights 2j, 2j + 1 and 2j + 2 by (m - j) / n, m / n and
	// (j + 1) / n, the exact area weights. Each row is filtered horizontally, then the rows vertically, in float with
	// float weights, in a fixed order: rows top first, texels left first, channels R to A, taps in source order.
	// RGBA8SRGB color channels go through the sRGB tables (SRGBTables.h); alpha and every channel of RGBA8UNORM and
	// RGBA16UNORM are filtered as stored and rounded to the nearest value, halves up. Asserts GetMipChainSize's
	// preconditions and that chain holds that many bytes.
	void GenerateMips(
		std::span<std::byte> chain, uint32_t width, uint32_t height, uint32_t mipCount, TextureFormat format);

}
