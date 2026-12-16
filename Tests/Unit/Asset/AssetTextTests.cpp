#include "oxpch.h"

#include "Onyx/Asset/Internal/AssetText.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <string_view>

namespace Onyx {

	TEST_SUITE("Asset")
	{
		TEST_CASE("AssetText: only ASCII letters compare without case")
		{
			CHECK(Utils::ToASCIILower('A') == 'a');
			CHECK(Utils::ToASCIILower('Z') == 'z');
			CHECK(Utils::ToASCIILower('a') == 'a');
			// The neighbours of the letters, whose bit 0x20 also differs, stay as they are
			CHECK(Utils::ToASCIILower('@') == '@');
			CHECK(Utils::ToASCIILower('[') == '[');
			CHECK(Utils::ToASCIILower('\xc3') == '\xc3');

			CHECK(Utils::EqualsIgnoringASCIICase("Ship.GLB", "ship.glb"));
			CHECK(Utils::EqualsIgnoringASCIICase("", ""));
			CHECK_FALSE(Utils::EqualsIgnoringASCIICase("Ship.glb", "Ship.gl"));
			CHECK_FALSE(Utils::EqualsIgnoringASCIICase("@", "`"));
			CHECK_FALSE(Utils::EqualsIgnoringASCIICase("[", "{"));
			// The bytes of UTF-8 sequences compare as they are: "É" and "é" differ
			CHECK_FALSE(Utils::EqualsIgnoringASCIICase("\xc3\x89", "\xc3\xa9"));
		}

		TEST_CASE("AssetText: EndsWithIgnoringASCIICase compares the tail only")
		{
			CHECK(Utils::EndsWithIgnoringASCIICase("Wall.png.META", ".meta"));
			CHECK(Utils::EndsWithIgnoringASCIICase(".meta", ".Meta"));
			CHECK(Utils::EndsWithIgnoringASCIICase("Wall.png", ""));
			CHECK_FALSE(Utils::EndsWithIgnoringASCIICase("meta", ".meta"));
			CHECK_FALSE(Utils::EndsWithIgnoringASCIICase("Wall.meta.png", ".meta"));
			CHECK_FALSE(Utils::EndsWithIgnoringASCIICase("", ".meta"));
		}
	}

}
