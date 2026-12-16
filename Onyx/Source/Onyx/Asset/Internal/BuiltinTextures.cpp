#include "oxpch.h"

#include "Onyx/Asset/Internal/BuiltinTextures.h"

#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/ColorSpace.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace Onyx::Utils {

	namespace {

		constexpr uint32_t CheckerSize = 64;      // Texels per side of mip 0
		constexpr uint32_t CheckerSquareSize = 8; // Texels per side of one square of mip 0
		constexpr std::array<uint8_t, 4> CheckerMagenta = { 0xFF, 0x00, 0xFF, 0xFF }; // #FF00FF, at the origin
		constexpr std::array<uint8_t, 4> CheckerDark = { 0x20, 0x20, 0x20, 0xFF };    // #202020
		constexpr size_t ChannelCount = 4;                                            // RGBA, 8 bits each
		constexpr size_t ColorChannelCount = 3;                                       // RGB; alpha is linear

		// The linear value of every 8-bit sRGB code (Core's SRGBToLinear of code / 255)
		using DecodeTable = std::array<float, 256>;

		DecodeTable MakeDecodeTable()
		{
			DecodeTable table = {};
			for (size_t code = 0; code < table.size(); ++code)
				table[code] = SRGBToLinear(static_cast<float>(code) / 255.0f);
			return table;
		}

		// The 8-bit code nearest to value, a code in [0, 255] with a fraction
		uint8_t RoundToCode(float value)
		{
			return static_cast<uint8_t>(std::clamp(std::round(value), 0.0f, 255.0f));
		}

		// The 2 × 2 box average of four values, separable as the importer's (pairs along x, then along y)
		float AverageBox(float topLeft, float topRight, float bottomLeft, float bottomRight)
		{
			return ((topLeft + topRight) * 0.5f + (bottomLeft + bottomRight) * 0.5f) * 0.5f;
		}

		// Writes the mip below source, a square sRGB level of sourceSize texels per side (even), into destination:
		// each texel the box average of its 2 × 2 source texels, color in linear light, alpha as it is
		void WriteNextMip(std::span<const uint8_t> source, uint32_t sourceSize, const DecodeTable& decode,
			std::span<uint8_t> destination)
		{
			OX_CORE_ASSERT(sourceSize >= 2 && sourceSize % 2 == 0, "A mip of the {} × {} level has no even side",
				sourceSize, sourceSize);
			const uint32_t size = sourceSize / 2;
			OX_CORE_ASSERT(source.size() == static_cast<size_t>(sourceSize) * sourceSize * ChannelCount
					&& destination.size() == static_cast<size_t>(size) * size * ChannelCount,
				"The mip spans do not hold {} × {} and {} × {} texels", sourceSize, sourceSize, size, size);
			const auto getSourceTexel = [&](uint32_t x, uint32_t y) {
				return source.subspan((static_cast<size_t>(y) * sourceSize + x) * ChannelCount, ChannelCount);
			};

			for (uint32_t y = 0; y < size; ++y)
			{
				for (uint32_t x = 0; x < size; ++x)
				{
					const std::span<const uint8_t> topLeft = getSourceTexel(2 * x, 2 * y);
					const std::span<const uint8_t> topRight = getSourceTexel(2 * x + 1, 2 * y);
					const std::span<const uint8_t> bottomLeft = getSourceTexel(2 * x, 2 * y + 1);
					const std::span<const uint8_t> bottomRight = getSourceTexel(2 * x + 1, 2 * y + 1);
					const std::span<uint8_t> texel =
						destination.subspan((static_cast<size_t>(y) * size + x) * ChannelCount, ChannelCount);
					for (size_t channel = 0; channel < ColorChannelCount; ++channel)
					{
						const float linear = AverageBox(decode[topLeft[channel]], decode[topRight[channel]],
							decode[bottomLeft[channel]], decode[bottomRight[channel]]);
						texel[channel] = RoundToCode(LinearToSRGB(linear) * 255.0f);
					}
					constexpr size_t Alpha = ColorChannelCount;
					texel[Alpha] =
						RoundToCode(AverageBox(static_cast<float>(topLeft[Alpha]), static_cast<float>(topRight[Alpha]),
							static_cast<float>(bottomLeft[Alpha]), static_cast<float>(bottomRight[Alpha])));
				}
			}
		}

	}

	TextureData CreateSolidTexture(const std::array<uint8_t, 4>& texel)
	{
		return TextureData{ .Width = 1,
			.Height = 1,
			.MipCount = 1,
			.Format = SolidTextureFormat,
			.Pixels = Buffer::Copy(std::as_bytes(std::span(texel))) };
	}

	TextureData CreateCheckerTexture()
	{
		const uint32_t mipCount = GetFullMipCount(CheckerSize, CheckerSize);
		std::vector<size_t> mipOffsets;
		mipOffsets.reserve(mipCount);
		size_t chainSize = 0;
		for (uint32_t mip = 0; mip < mipCount; ++mip)
		{
			mipOffsets.push_back(chainSize);
			chainSize += static_cast<size_t>(GetMipLevelSize(CheckerSize, CheckerSize, CheckerTextureFormat, mip));
		}
		std::vector<uint8_t> chain(chainSize);

		for (uint32_t y = 0; y < CheckerSize; ++y)
		{
			for (uint32_t x = 0; x < CheckerSize; ++x)
			{
				const bool isMagenta = (x / CheckerSquareSize + y / CheckerSquareSize) % 2 == 0;
				const std::array<uint8_t, 4>& color = isMagenta ? CheckerMagenta : CheckerDark;
				const size_t offset = (static_cast<size_t>(y) * CheckerSize + x) * ChannelCount;
				std::ranges::copy(color, chain.begin() + static_cast<std::ptrdiff_t>(offset));
			}
		}

		const DecodeTable decode = MakeDecodeTable();
		const std::span<uint8_t> pixels(chain);
		for (uint32_t mip = 1; mip < mipCount; ++mip)
		{
			const uint32_t sourceSize = CheckerSize >> (mip - 1);
			const std::span<const uint8_t> source =
				pixels.subspan(mipOffsets[mip - 1], mipOffsets[mip] - mipOffsets[mip - 1]);
			const size_t end = mip + 1 < mipCount ? mipOffsets[mip + 1] : chain.size();
			WriteNextMip(source, sourceSize, decode, pixels.subspan(mipOffsets[mip], end - mipOffsets[mip]));
		}

		return TextureData{ .Width = CheckerSize,
			.Height = CheckerSize,
			.MipCount = mipCount,
			.Format = CheckerTextureFormat,
			.Pixels = Buffer::Copy(std::as_bytes(std::span(chain))) };
	}

}
