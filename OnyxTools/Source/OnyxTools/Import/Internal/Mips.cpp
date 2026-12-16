#include "oxpch.h"

#include "OnyxTools/Import/Internal/Mips.h"

#include "Onyx/Asset/TextureData.h"
#include "Onyx/Core/Assert.h"
#include "OnyxTools/Import/Internal/SRGBTables.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// Each mip is filtered from the stored texels of the one above it, as the built-in Checker's mips are (Assets.md §8,
// docs/Decisions.md T-i), one destination row at a time: its 1-3 source rows are decoded to floats and filtered
// horizontally, then combined vertically and encoded. The weights are computed once per level, and the loops run over
// raw pointers, so Debug builds with checked iterators stay fast.
namespace Onyx::Utils {

	static_assert(std::endian::native == std::endian::little, "Cooked texels are written on little-endian hosts only");

	namespace {

		constexpr size_t ChannelCount = 4;      // RGBA
		constexpr size_t ColorChannelCount = 3; // RGB; alpha is always linear
		constexpr size_t MaxTapCount = 3;

		// The source texels of one destination texel along one axis and their weights
		struct AxisTaps
		{
			uint32_t First = 0; // The first source texel
			uint32_t Count = 0; // 1-3 source texels from First on
			std::array<float, MaxTapCount> Weights = {};
		};

		// The taps of every destination texel along an axis of sourceSize texels
		std::vector<AxisTaps> MakeAxisTaps(uint32_t sourceSize)
		{
			const uint32_t size = std::max(1u, sourceSize / 2);
			std::vector<AxisTaps> taps(size);
			if (sourceSize == 1)
			{
				taps[0] = AxisTaps{ .First = 0, .Count = 1, .Weights = { 1.0f, 0.0f, 0.0f } };
				return taps;
			}
			if (sourceSize % 2 == 0)
			{
				for (uint32_t texel = 0; texel < size; ++texel)
					taps[texel] = AxisTaps{ .First = 2 * texel, .Count = 2, .Weights = { 0.5f, 0.5f, 0.0f } };
				return taps;
			}

			// sourceSize = 2m + 1 with m = size: texel j covers source texels [j × n / m, (j + 1) × n / m), so 2j and
			// 2j + 1 contribute (m - j) / n and m / n and 2j + 2 the rest, (j + 1) / n
			const auto n = static_cast<float>(sourceSize);
			for (uint32_t texel = 0; texel < size; ++texel)
			{
				taps[texel] = AxisTaps{ .First = 2 * texel,
					.Count = 3,
					.Weights = { static_cast<float>(size - texel) / n, static_cast<float>(size) / n,
						static_cast<float>(texel + 1) / n } };
			}
			return taps;
		}

		// The width × 4 channel values of a row of format as floats: RGBA8SRGB color through the sRGB decode table,
		// everything else as stored
		void DecodeRow(const std::byte* row, size_t width, TextureFormat format, float* values)
		{
			if (format == TextureFormat::RGBA16UNORM)
			{
				for (size_t index = 0; index < width * ChannelCount; ++index)
				{
					const auto low = std::to_integer<uint32_t>(row[2 * index]);
					const auto high = std::to_integer<uint32_t>(row[2 * index + 1]);
					values[index] = static_cast<float>(low | (high << 8u));
				}
				return;
			}

			const bool isSRGB = format == TextureFormat::RGBA8SRGB;
			const float* decode = GetSRGBDecodeTable().data();
			for (size_t texel = 0; texel < width; ++texel)
			{
				const std::byte* stored = row + texel * ChannelCount;
				float* value = values + texel * ChannelCount;
				for (size_t channel = 0; channel < ColorChannelCount; ++channel)
				{
					const auto code = std::to_integer<uint32_t>(stored[channel]);
					value[channel] = isSRGB ? decode[code] : static_cast<float>(code);
				}
				value[ColorChannelCount] = static_cast<float>(std::to_integer<uint32_t>(stored[ColorChannelCount]));
			}
		}

		// The integer nearest to value in [0, maxValue], a half rounding up (filtered values are never negative)
		uint32_t RoundToStored(float value, float maxValue)
		{
			return static_cast<uint32_t>(std::round(std::clamp(value, 0.0f, maxValue)));
		}

		// Stores the width × 4 channel values of a row of format: RGBA8SRGB color through the sRGB encoder, everything
		// else rounded to the nearest stored value
		void EncodeRow(const float* values, size_t width, TextureFormat format, std::byte* row)
		{
			if (format == TextureFormat::RGBA16UNORM)
			{
				for (size_t index = 0; index < width * ChannelCount; ++index)
				{
					const uint32_t stored = RoundToStored(values[index], 65535.0f);
					row[2 * index] = static_cast<std::byte>(stored & 0xFFu);
					row[2 * index + 1] = static_cast<std::byte>(stored >> 8u);
				}
				return;
			}

			const bool isSRGB = format == TextureFormat::RGBA8SRGB;
			for (size_t texel = 0; texel < width; ++texel)
			{
				const float* value = values + texel * ChannelCount;
				std::byte* stored = row + texel * ChannelCount;
				for (size_t channel = 0; channel < ColorChannelCount; ++channel)
				{
					stored[channel] = static_cast<std::byte>(
						isSRGB ? EncodeSRGB(value[channel]) : RoundToStored(value[channel], 255.0f));
				}
				stored[ColorChannelCount] = static_cast<std::byte>(RoundToStored(value[ColorChannelCount], 255.0f));
			}
		}

		// Filters a decoded source row horizontally into one value per channel of each destination texel
		void FilterRow(const float* source, const std::vector<AxisTaps>& columns, float* destination)
		{
			const AxisTaps* taps = columns.data();
			for (size_t texel = 0; texel < columns.size(); ++texel)
			{
				const float* first = source + size_t{ taps[texel].First } * ChannelCount;
				const float* weights = taps[texel].Weights.data();
				const uint32_t count = taps[texel].Count;
				float* value = destination + texel * ChannelCount;
				for (size_t channel = 0; channel < ChannelCount; ++channel)
				{
					float sum = weights[0] * first[channel];
					for (uint32_t tap = 1; tap < count; ++tap)
						sum += weights[tap] * first[tap * ChannelCount + channel];
					value[channel] = sum;
				}
			}
		}

		// Writes the mip below the sourceWidth × sourceHeight level source of format into destination
		void WriteNextMip(const std::byte* source, uint32_t sourceWidth, uint32_t sourceHeight, TextureFormat format,
			std::byte* destination)
		{
			const std::vector<AxisTaps> columns = MakeAxisTaps(sourceWidth);
			const std::vector<AxisTaps> rows = MakeAxisTaps(sourceHeight);
			const size_t texelSize = GetTexelSize(format);
			const size_t sourceRowSize = size_t{ sourceWidth } * texelSize;
			const size_t width = columns.size();
			const size_t rowSize = width * texelSize;
			const size_t rowValueCount = width * ChannelCount;

			std::vector<float> decoded(size_t{ sourceWidth } * ChannelCount);
			std::vector<float> filtered(MaxTapCount * rowValueCount); // One row of values per vertical tap
			std::vector<float> combined(rowValueCount);
			float* decodedValues = decoded.data();
			float* filteredValues = filtered.data();
			float* combinedValues = combined.data();
			for (size_t y = 0; y < rows.size(); ++y)
			{
				const AxisTaps& taps = rows[y];
				for (uint32_t tap = 0; tap < taps.Count; ++tap)
				{
					DecodeRow(
						source + (size_t{ taps.First } + tap) * sourceRowSize, sourceWidth, format, decodedValues);
					FilterRow(decodedValues, columns, filteredValues + tap * rowValueCount);
				}

				const float* weights = taps.Weights.data();
				for (size_t index = 0; index < rowValueCount; ++index)
				{
					float sum = weights[0] * filteredValues[index];
					for (uint32_t tap = 1; tap < taps.Count; ++tap)
						sum += weights[tap] * filteredValues[tap * rowValueCount + index];
					combinedValues[index] = sum;
				}
				EncodeRow(combinedValues, width, format, destination + y * rowSize);
			}
		}

	}

	uint64_t GetMipChainSize(uint32_t width, uint32_t height, uint32_t mipCount, TextureFormat format)
	{
		const uint32_t fullMipCount = GetFullMipCount(width, height);
		OX_CORE_ASSERT(mipCount >= 1 && mipCount <= fullMipCount, "A {} × {} texture has 1-{} mips, not {}", width,
			height, fullMipCount, mipCount);
		uint64_t size = 0;
		for (uint32_t mip = 0; mip < mipCount; ++mip)
			size += GetMipLevelSize(width, height, format, mip);
		return size;
	}

	void GenerateMips(
		std::span<std::byte> chain, uint32_t width, uint32_t height, uint32_t mipCount, TextureFormat format)
	{
		const uint64_t chainSize = GetMipChainSize(width, height, mipCount, format);
		OX_CORE_ASSERT(chain.size() == chainSize, "The {} mips of a {} × {} texture take {} bytes, not {}", mipCount,
			width, height, chainSize, chain.size());

		std::byte* level = chain.data();
		uint32_t levelWidth = width;
		uint32_t levelHeight = height;
		for (uint32_t mip = 1; mip < mipCount; ++mip)
		{
			std::byte* next = level + static_cast<size_t>(GetMipLevelSize(width, height, format, mip - 1));
			WriteNextMip(level, levelWidth, levelHeight, format, next);
			level = next;
			levelWidth = std::max(1u, levelWidth / 2);
			levelHeight = std::max(1u, levelHeight / 2);
		}
	}

}
