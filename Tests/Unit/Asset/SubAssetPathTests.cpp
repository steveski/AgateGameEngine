#include "oxpch.h"

#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/Internal/SubAssetPath.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>
#include <vector>

namespace Onyx {

	TEST_SUITE("Asset")
	{
		TEST_CASE("SubAssetPath: an index is a number sign and canonical decimal from 0 to 4294967295")
		{
			CHECK(Utils::ParseSubAssetIndex("#0") == 0u);
			CHECK(Utils::ParseSubAssetIndex("#7") == 7u);
			CHECK(Utils::ParseSubAssetIndex("#12") == 12u);
			CHECK(Utils::ParseSubAssetIndex("#4294967295") == std::numeric_limits<uint32_t>::max());
			for (const std::string_view text : { "", "#", "0", "12", "Hull", "##1", "#01", "#00", "#+1", "#-1", "# 1",
					 "#1 ", "#1a", "#0x1", "#4294967296", "#9999999999", "#10000000000", "#\xd9\xa1" })
			{
				CAPTURE(text);
				CHECK(Utils::ParseSubAssetIndex(text) == std::nullopt);
			}

			for (const uint32_t index : { 0u, 1u, 10u, 4294967295u })
			{
				CAPTURE(index);
				CHECK(Utils::ParseSubAssetIndex(Utils::FormatSubAssetIndex(index)) == index);
			}
			CHECK(Utils::FormatSubAssetIndex(4) == "#4");
		}

		TEST_CASE("SubAssetPath: a path reads at every singular kind folder with a file before it and a name after it")
		{
			const std::vector<Utils::SubAssetPath> hull = Utils::ParseSubAssetPaths("Assets/Models/Ship.glb/Mesh/Hull");
			REQUIRE(hull.size() == 1);
			CHECK(hull[0].File == "Assets/Models/Ship.glb");
			CHECK(hull[0].Kind == AssetType::Mesh);
			CHECK(hull[0].Name == "Hull");
			CHECK(hull[0].Index == std::nullopt);

			const std::vector<Utils::SubAssetPath> indexed =
				Utils::ParseSubAssetPaths("Assets/Models/Ship.glb/Texture/#3");
			REQUIRE(indexed.size() == 1);
			CHECK(indexed[0].Kind == AssetType::Texture);
			CHECK(indexed[0].Index == 3u);

			// A name may hold '/' and kind folders, so one path can read several ways, in order of position
			const std::vector<Utils::SubAssetPath> nested =
				Utils::ParseSubAssetPaths("Assets/Mesh/Ship.glb/Material/A/Texture/#1");
			REQUIRE(nested.size() == 3);
			CHECK(nested[0].File == "Assets");
			CHECK(nested[0].Kind == AssetType::Mesh);
			CHECK(nested[0].Name == "Ship.glb/Material/A/Texture/#1");
			CHECK(nested[0].Index == std::nullopt);
			CHECK(nested[1].File == "Assets/Mesh/Ship.glb");
			CHECK(nested[1].Kind == AssetType::Material);
			CHECK(nested[1].Name == "A/Texture/#1");
			CHECK(nested[2].File == "Assets/Mesh/Ship.glb/Material/A");
			CHECK(nested[2].Kind == AssetType::Texture);
			CHECK(nested[2].Index == 1u);

			// Plural, lower-case or other kind folders, an empty file or name and a missing name never read
			for (const std::string_view path : { "", "Assets/Models/Ship.glb", "Assets/Models/Ship.glb/Meshes/Hull",
					 "Assets/Models/Ship.glb/mesh/Hull", "Assets/Models/Ship.glb/Model/#0",
					 "Assets/Models/Ship.glb/Mesh", "Assets/Models/Ship.glb/Mesh/", "/Mesh/Hull", "Mesh/Hull",
					 "Builtin/Meshes/Cube" })
			{
				CAPTURE(path);
				CHECK(Utils::ParseSubAssetPaths(path).empty());
			}
		}

		TEST_CASE("SubAssetPath: kinds, .meta order and the paths it makes")
		{
			for (const AssetType kind : { AssetType::Mesh, AssetType::Material, AssetType::Texture })
				CHECK(Utils::IsSubAssetKind(kind));
			for (const AssetType kind : { AssetType::None, AssetType::Model, AssetType::Environment, AssetType::Font,
					 AssetType::Script, AssetType::Other })
			{
				CHECK_FALSE(Utils::IsSubAssetKind(kind));
			}

			// Kind name first ("Material" < "Mesh" < "Texture"), then index
			CHECK(Utils::IsBeforeInMetaOrder(AssetType::Material, 9, AssetType::Mesh, 0));
			CHECK(Utils::IsBeforeInMetaOrder(AssetType::Mesh, 0, AssetType::Mesh, 1));
			CHECK(Utils::IsBeforeInMetaOrder(AssetType::Mesh, 4294967295u, AssetType::Texture, 0));
			CHECK_FALSE(Utils::IsBeforeInMetaOrder(AssetType::Mesh, 1, AssetType::Mesh, 1));
			CHECK_FALSE(Utils::IsBeforeInMetaOrder(AssetType::Texture, 0, AssetType::Material, 1));

			CHECK(Utils::MakeSubAssetPath("Assets/Models/Ship.glb", AssetType::Mesh, "Hull")
				== "Assets/Models/Ship.glb/Mesh/Hull");
			CHECK(Utils::MakeSubAssetPath("Assets/Models/Ship.glb", AssetType::Texture, "#2")
				== "Assets/Models/Ship.glb/Texture/#2");
		}
	}

}
