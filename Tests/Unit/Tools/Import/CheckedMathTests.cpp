#include "oxpch.h"

#include "OnyxTools/Import/Internal/CheckedMath.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <limits>
#include <optional>

// The overflow-checked arithmetic of the importers' range checks (Design/Assets.md §3.2 step 4)
namespace Onyx {

	TEST_SUITE("Tools")
	{
		TEST_CASE("CheckedMath: results up to 2^64 - 1 are exact and larger ones are nullopt")
		{
			constexpr uint64_t Max = std::numeric_limits<uint64_t>::max();
			CHECK(Utils::AddChecked(Max - 1, 1) == std::optional<uint64_t>(Max));
			CHECK_FALSE(Utils::AddChecked(Max, 1).has_value());
			CHECK_FALSE(Utils::AddChecked(Max / 2 + 1, Max / 2 + 1).has_value());
			CHECK(Utils::AddChecked(0, 0) == std::optional<uint64_t>(0));

			CHECK(Utils::MultiplyChecked(0xFFFFFFFFull, 0x100000001ull) == std::optional<uint64_t>(Max));
			CHECK_FALSE(Utils::MultiplyChecked(0x100000000ull, 0x100000000ull).has_value());
			CHECK(Utils::MultiplyChecked(Max, 0) == std::optional<uint64_t>(0));
			CHECK(Utils::MultiplyChecked(0, Max) == std::optional<uint64_t>(0));

			// GltfImporterTests' overflow cases: 12 × (count - 1) + 12 and 252 × (count - 1) + 12 wrap without checks
			CHECK_FALSE(Utils::MultiplyAddChecked(12, 0x1555555555555555ull, 12).has_value());
			CHECK_FALSE(Utils::MultiplyAddChecked(252, 0x0F3CF3CF3CF3CF3Dull, 12).has_value());
			CHECK(Utils::MultiplyAddChecked(12, 2, 12) == std::optional<uint64_t>(36));
			// The sum overflows although the product does not
			CHECK_FALSE(Utils::MultiplyAddChecked(1, Max, 1).has_value());
			static_assert(Utils::MultiplyAddChecked(4, 5, 6) == std::optional<uint64_t>(26));
		}
	}

}
