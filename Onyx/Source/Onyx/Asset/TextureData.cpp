#include "oxpch.h"

#include "Onyx/Asset/TextureData.h"

#include "Onyx/Core/Assert.h"

#include <algorithm>
#include <bit>
#include <cstdint>

namespace Onyx {

	uint32_t GetTexelSize(TextureFormat format)
	{
		switch (format)
		{
			case TextureFormat::RGBA8UNORM:
			case TextureFormat::RGBA8SRGB:
				return 4;
			case TextureFormat::RGBA16UNORM:
				return 8;
		}
		OX_CORE_ASSERT(false, "GetTexelSize of the undeclared TextureFormat {}", static_cast<uint32_t>(format));
		return 0;
	}

	uint32_t GetFullMipCount(uint32_t width, uint32_t height)
	{
		OX_CORE_ASSERT(width >= 1 && height >= 1, "GetFullMipCount of a {} × {} texture: both sides are at least 1",
			width, height);
		// floor(log2(n)) + 1 is the bit width of n
		return static_cast<uint32_t>(std::bit_width(std::max(width, height)));
	}

	uint64_t GetMipLevelSize(uint32_t width, uint32_t height, TextureFormat format, uint32_t mip)
	{
		// A shift by 32 or more is undefined for uint32_t; every side is 1 texel at that depth anyway
		const uint64_t mipWidth = mip < 32 ? std::max(width >> mip, 1u) : 1u;
		const uint64_t mipHeight = mip < 32 ? std::max(height >> mip, 1u) : 1u;
		return mipWidth * mipHeight * GetTexelSize(format);
	}

}
