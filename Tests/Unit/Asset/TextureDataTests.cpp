#include "oxpch.h"

#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Asset/TextureData.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <set>

namespace Onyx {

	namespace {

		// floor(log2(side)) + 1, counted by halving: the §4 chain of a side down to 1
		uint32_t CountMipsByHalving(uint32_t side)
		{
			uint32_t count = 1;
			while (side > 1)
			{
				side /= 2;
				++count;
			}
			return count;
		}

		// Every side that the §4 formulas treat differently up to MaxTextureDimension: each power of two, its
		// neighbours and a few odd sides
		std::set<uint32_t> GetSides()
		{
			std::set<uint32_t> sides = { 3, 5, 7, 100, 1000, 4095, 4097, 12345 };
			for (uint32_t power = 1; power <= MaxTextureDimension; power *= 2)
			{
				sides.insert(power);
				sides.insert(power + 1);
				if (power > 1)
					sides.insert(power - 1);
			}
			std::erase_if(sides, [](uint32_t side) { return side > MaxTextureDimension; });
			return sides;
		}

	}

	TEST_SUITE("Asset")
	{
		TEST_CASE("TextureData: GetTexelSize, GetFullMipCount and GetMipLevelSize equal the section 4 formulas up to "
				  "16384")
		{
			CHECK(GetTexelSize(TextureFormat::RGBA8UNORM) == 4);
			CHECK(GetTexelSize(TextureFormat::RGBA8SRGB) == 4);
			CHECK(GetTexelSize(TextureFormat::RGBA16UNORM) == 8);

			const std::set<uint32_t> sides = GetSides();
			REQUIRE(sides.contains(MaxTextureDimension));
			for (const uint32_t width : sides)
			{
				for (const uint32_t height : sides)
				{
					CAPTURE(width);
					CAPTURE(height);
					const uint32_t fullMipCount = GetFullMipCount(width, height);
					CHECK(fullMipCount == CountMipsByHalving(std::max(width, height)));
					CHECK(fullMipCount <= MaxTextureMipCount);
					for (uint32_t mip = 0; mip < fullMipCount; ++mip)
					{
						const uint64_t texels = uint64_t{ std::max(width >> mip, 1u) } * std::max(height >> mip, 1u);
						CHECK(GetMipLevelSize(width, height, TextureFormat::RGBA8UNORM, mip) == texels * 4);
						CHECK(GetMipLevelSize(width, height, TextureFormat::RGBA16UNORM, mip) == texels * 8);
					}
					// The last level of the full chain is 1 × 1
					CHECK(GetMipLevelSize(width, height, TextureFormat::RGBA8SRGB, fullMipCount - 1) == 4);
				}
			}

			// The largest level, 16384 × 16384 × 8 bytes, needs 64 bits
			CHECK(GetMipLevelSize(MaxTextureDimension, MaxTextureDimension, TextureFormat::RGBA16UNORM, 0)
				== 2147483648ull);
			CHECK(GetFullMipCount(MaxTextureDimension, MaxTextureDimension) == MaxTextureMipCount);
			CHECK(GetFullMipCount(1, 1) == 1);

			// Levels past the chain, also by 32 or more bits, are 1 × 1
			for (const uint32_t mip : { 15u, 31u, 32u, 33u, 100u })
			{
				CAPTURE(mip);
				CHECK(GetMipLevelSize(MaxTextureDimension, 3, TextureFormat::RGBA16UNORM, mip) == 8);
			}

			// A side of 0 and an undeclared format are programmer errors
			CHECK_THROWS_AS(static_cast<void>(GetFullMipCount(0, 1)), Testing::AssertionFailure);
			CHECK_THROWS_AS(static_cast<void>(GetFullMipCount(1, 0)), Testing::AssertionFailure);
			CHECK_THROWS_AS(static_cast<void>(GetTexelSize(static_cast<TextureFormat>(3))), Testing::AssertionFailure);
		}
	}

}
