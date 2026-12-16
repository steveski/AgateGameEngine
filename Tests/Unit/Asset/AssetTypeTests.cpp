#include "oxpch.h"

#include "Onyx/Asset/AssetType.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

namespace Onyx {

	TEST_SUITE("Asset")
	{
		TEST_CASE(
			"AssetType: extensions map ASCII case-insensitively, and .mp3, unknown and missing extensions are Other")
		{
			// Design/Assets.md §2.1's table, each extension also in another case
			constexpr std::pair<std::string_view, AssetType> Table[] = {
				{ "Assets/Textures/Wall.png", AssetType::Texture },
				{ "Assets/Textures/Wall.PNG", AssetType::Texture },
				{ "Assets/Textures/Wall.jpg", AssetType::Texture },
				{ "Assets/Textures/Wall.Jpg", AssetType::Texture },
				{ "Assets/Textures/Wall.jpeg", AssetType::Texture },
				{ "Assets/Textures/Wall.JPEG", AssetType::Texture },
				{ "Assets/Textures/Wall.tga", AssetType::Texture },
				{ "Assets/Textures/Wall.TGA", AssetType::Texture },
				{ "Assets/Textures/Wall.bmp", AssetType::Texture },
				{ "Assets/Textures/Wall.bMp", AssetType::Texture },
				{ "Assets/Sky/Studio.hdr", AssetType::Environment },
				{ "Assets/Sky/Studio.HDR", AssetType::Environment },
				{ "Assets/Models/Ship.gltf", AssetType::Model },
				{ "Assets/Models/Ship.GLTF", AssetType::Model },
				{ "Assets/Models/Ship.glb", AssetType::Model },
				{ "Assets/Models/Ship.GLB", AssetType::Model },
				{ "Assets/Materials/Wood.oxmat", AssetType::Material },
				{ "Assets/Materials/Wood.OxMat", AssetType::Material },
				{ "Assets/Prefabs/Crate.oxprefab", AssetType::Prefab },
				{ "Assets/Prefabs/Crate.OXPREFAB", AssetType::Prefab },
				{ "Assets/Scenes/Main.oxscene", AssetType::Scene },
				{ "Assets/Scenes/Main.OxScene", AssetType::Scene },
				{ "Assets/Scripts/Player.lua", AssetType::Script },
				{ "Assets/Scripts/Player.LUA", AssetType::Script },
				{ "Assets/Audio/Jump.wav", AssetType::AudioClip },
				{ "Assets/Audio/Jump.WAV", AssetType::AudioClip },
				{ "Assets/Audio/Theme.ogg", AssetType::AudioClip },
				{ "Assets/Audio/Theme.Ogg", AssetType::AudioClip },
				{ "Assets/Audio/Theme.flac", AssetType::AudioClip },
				{ "Assets/Audio/Theme.FLAC", AssetType::AudioClip },
				{ "Assets/Fonts/Body.ttf", AssetType::Font },
				{ "Assets/Fonts/Body.TTF", AssetType::Font },
				{ "Assets/Fonts/Body.otf", AssetType::Font },
				{ "Assets/Fonts/Body.oTf", AssetType::Font },
				// Only the last segment's last extension counts
				{ "Assets/Models.glb/Wall.png", AssetType::Texture },
				{ "Assets/Textures/Wall.tar.png", AssetType::Texture },
			};
			for (const auto& [path, type] : Table)
			{
				CAPTURE(path);
				CHECK(GetAssetTypeForPath(path) == type);
			}

			// No MP3 decoder in v1 (Arch D42); other extensions, none at all and a lone leading '.' are Other
			for (const std::string_view path :
				{ "Assets/Audio/Theme.mp3", "Assets/Audio/Theme.MP3", "Assets/Shaders/A.glsl", "Assets/Models/Ship.bin",
					"Assets/README", "Assets/Models.glb/Notes", "Assets/.png", "Assets/Textures/Wall.pngx",
					"Assets/Textures/Wall.png.zip", "Assets/Wall.p ng", "Assets/Textures/Wall.p\xc3\xa9ng", "" })
			{
				CAPTURE(path);
				CHECK(GetAssetTypeForPath(path) == AssetType::Other);
			}
		}

		TEST_CASE("AssetType: IsAssetFileName skips dot files, .meta files, Thumbs.db and desktop.ini")
		{
			for (const std::string_view name :
				{ "Player.lua", "Ship.glb", "README", "Theme.mp3", "metadata", "Wall.png.meta.bak", "Shader.metal",
					"Thumbs.dbx", "MyThumbs.db", "old desktop.ini", "Château.lua" })
			{
				CAPTURE(name);
				CHECK(IsAssetFileName(name));
			}

			// Dot files (atomic-write temporaries among them), .meta files and the shells' index files, in any ASCII
			// case; an empty name names no file
			for (const std::string_view name :
				{ ".gitignore", ".Player.lua.swp", ".", ".meta", "Player.lua.meta", "Wall.png.META", "Notes.Meta",
					"Thumbs.db", "THUMBS.DB", "thumbs.Db", "desktop.ini", "Desktop.INI", "DESKTOP.ini", "" })
			{
				CAPTURE(name);
				CHECK_FALSE(IsAssetFileName(name));
			}
		}

		TEST_CASE("AssetType: every name round-trips through ParseAssetType")
		{
			const std::span<const std::string_view> names = GetEnumNames<AssetType>();
			REQUIRE(names.size() == static_cast<size_t>(AssetType::Other) + 1);
			for (size_t value = 0; value < names.size(); ++value)
			{
				const auto type = static_cast<AssetType>(value);
				CAPTURE(names[value]);
				CHECK(GetAssetTypeName(type) == names[value]);
				CHECK(ParseAssetType(names[value]) == type);
			}
			CHECK(GetAssetTypeName(AssetType::None) == "None");
			CHECK(GetAssetTypeName(AssetType::AudioClip) == "AudioClip");
			CHECK(GetAssetTypeName(AssetType::Other) == "Other");

			// Exact case and the whole text only
			for (const std::string_view text :
				{ "", "none", "texture", "TEXTURE", " Texture", "Texture ", "Audioclip", "Meshes", "Textures", "Any" })
			{
				CAPTURE(text);
				CHECK(ParseAssetType(text) == std::nullopt);
			}
		}
	}

}
