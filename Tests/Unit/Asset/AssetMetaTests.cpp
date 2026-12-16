#include "oxpch.h"

#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/SubAssets.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace Onyx {

	namespace {

		// Design/Assets.md §2.2's Texture example, byte for byte
		constexpr std::string_view TextureMetaText =
			"{\n\t\"AssetType\": \"Texture\",\n\t\"FormatVersion\": 1,\n\t\"Handle\": \"3f9a0c4e1b2d5e67\",\n"
			"\t\"Importer\": {\n\t\t\"ColorSpace\": \"SRGB\",\n\t\t\"GenerateMips\": true\n\t},\n"
			"\t\"SubAssets\": [],\n\t\"Type\": \"AssetMeta\"\n}\n";

		// Design/Assets.md §2.2's Model example, compacted
		constexpr std::string_view ModelMetaText =
			R"({"AssetType": "Model", "FormatVersion": 1, "Handle": "8f3a6c1e2b4d5f70", "Type": "AssetMeta", )"
			R"("Importer": {"GenerateTangents": "IfMissing", "ImportCameras": true, )"
			R"("ImportLights": true, "Scale": 1}, )"
			R"("SubAssets": [{"Handle": "be8d73ba35f9fef5", "Index": 0, "Kind": "Material", "Name": "Wood"}, )"
			R"({"Handle": "ae7b8d32da1f0fff", "Index": 0, "Kind": "Mesh", "Name": "Hull"}, )"
			R"({"Handle": "22cef15cb85f3a7d", "Index": 1, "Kind": "Mesh", "Name": "Mast"}, )"
			R"({"Handle": "7eae51859a74ba89", "Index": 0, "Kind": "Texture", "Name": "Wood_BaseColor"}, )"
			R"({"Handle": "5b3a7cfab576912f", "Index": 3, "Kind": "Texture", "Name": "Wood_Normal"}]})";

		JSON Parse(std::string_view text)
		{
			Result<JSON> document = ParseJSON(text, { .SourceName = "Assets/Example.meta" });
			REQUIRE(document.IsOk());
			return std::move(document).GetValue();
		}

		std::string WriteCanonical(const JSON& document)
		{
			Result<std::string> text = WriteJSON(document);
			REQUIRE(text.IsOk());
			return std::move(text).GetValue();
		}

		AssetMeta ReadMeta(std::string_view text)
		{
			Result<AssetMeta> meta = DeserializeAssetMeta(Parse(text), "Assets/Example.meta");
			if (!meta.IsOk())
				FAIL(meta.GetError().ToString());
			return std::move(meta).GetValue();
		}

	}

	TEST_SUITE("Asset")
	{
		TEST_CASE("AssetMeta: every type round-trips byte-identically" * OX_TEST_PENDING("3.1"))
		{
			// The documented texts read as written and write back canonically
			const AssetMeta texture = ReadMeta(TextureMetaText);
			CHECK(texture.AssetType == AssetType::Texture);
			CHECK(texture.Handle == AssetHandle(0x3f9a0c4e1b2d5e67));
			CHECK(std::holds_alternative<TextureImportSettings>(texture.Importer));
			CHECK(texture.SubAssets.empty());
			const std::string textureText = WriteCanonical(SerializeAssetMeta(texture));
			CHECK(textureText == TextureMetaText);

			const AssetMeta model = ReadMeta(ModelMetaText);
			REQUIRE(model.SubAssets.size() == 5);
			CHECK(model.SubAssets[0].Kind == AssetType::Material);
			CHECK(model.SubAssets[0].Name == "Wood");
			CHECK(model.SubAssets[4].Handle == AssetHandle(0x5b3a7cfab576912f));
			CHECK(model.SubAssets[4].Index == 3);
			const std::string modelText = WriteCanonical(SerializeAssetMeta(model));
			const std::string documentedModelText = WriteCanonical(Parse(ModelMetaText));
			CHECK(modelText == documentedModelText);

			// Every file type, with non-default settings where it has any, reads back to the same bytes
			for (const AssetType type :
				{ AssetType::Texture, AssetType::Environment, AssetType::Model, AssetType::Material, AssetType::Prefab,
					AssetType::Scene, AssetType::Script, AssetType::AudioClip, AssetType::Font, AssetType::Other })
			{
				CAPTURE(GetAssetTypeName(type));
				AssetMeta meta = { .AssetType = type,
					.Handle = AssetHandle(AssetHandle::FirstGenerated + static_cast<uint64_t>(type)),
					.Importer = GetDefaultImportSettings(type) };
				if (type == AssetType::Texture)
					meta.Importer =
						TextureImportSettings{ .ColorSpace = TextureColorSpace::Linear, .GenerateMips = false };
				else if (type == AssetType::Model)
				{
					meta.Importer = ModelImportSettings{ .Scale = 0.01f,
						.GenerateTangents = TangentGeneration::Always,
						.ImportLights = false,
						.ImportCameras = false };
					meta.SubAssets = model.SubAssets;
				}
				else if (type == AssetType::AudioClip)
					meta.Importer = AudioClipImportSettings{ .Stream = true };
				CHECK(IsImportSettingsOf(type, meta.Importer));

				const std::string first = WriteCanonical(SerializeAssetMeta(meta));
				const AssetMeta readBack = ReadMeta(first);
				CHECK(readBack.AssetType == type);
				CHECK(readBack.Handle == meta.Handle);
				CHECK(readBack.Importer.index() == meta.Importer.index());
				CHECK(readBack.SubAssets.size() == meta.SubAssets.size());
				const std::string second = WriteCanonical(SerializeAssetMeta(readBack));
				CHECK(second == first);
			}
		}

		TEST_CASE("AssetMeta: 'ColourSpace' fails at /Importer/ColourSpace with a suggestion" * OX_TEST_PENDING("3.1"))
		{
			const JSON document =
				Parse(R"({"AssetType": "Texture", "FormatVersion": 1, "Handle": "3f9a0c4e1b2d5e67", )"
					  R"("Importer": {"ColourSpace": "Linear"}, "SubAssets": [], "Type": "AssetMeta"})");
			const Result<AssetMeta> meta = DeserializeAssetMeta(document, "Assets/Textures/Wall.png.meta");
			REQUIRE_FALSE(meta.IsOk());
			const Error& error = meta.GetError();
			CHECK(error.Code == ErrorCode::ParseError);
			CHECK(error.Pointer == "/Importer/ColourSpace");
			CHECK(error.Message.find("Assets/Textures/Wall.png.meta") != std::string::npos);
			CHECK(error.Hint.find("ColorSpace") != std::string::npos);

			// A type without settings rejects every key, and the settings reader alone reports the same pointer
			const JSON scriptDocument =
				Parse(R"({"AssetType": "Script", "FormatVersion": 1, "Handle": "3f9a0c4e1b2d5e67", )"
					  R"("Importer": {"Stream": true}, "SubAssets": [], "Type": "AssetMeta"})");
			const Result<AssetMeta> script = DeserializeAssetMeta(scriptDocument, "Assets/Scripts/Player.lua.meta");
			REQUIRE_FALSE(script.IsOk());
			CHECK(script.GetError().Code == ErrorCode::ParseError);
			CHECK(script.GetError().Pointer == "/Importer/Stream");
		}

		TEST_CASE("AssetMeta: FormatVersion 2 is VersionTooNew" * OX_TEST_PENDING("3.1"))
		{
			const JSON document = Parse(R"({"AssetType": "Texture", "FormatVersion": 2, "Handle": "3f9a0c4e1b2d5e67", )"
										R"("Importer": {}, "SubAssets": [], "Type": "AssetMeta"})");
			const Result<AssetMeta> meta = DeserializeAssetMeta(document, "Assets/Textures/Wall.png.meta");
			REQUIRE_FALSE(meta.IsOk());
			CHECK(meta.GetError().Code == ErrorCode::VersionTooNew);
			CHECK(meta.GetError().Message.find("Assets/Textures/Wall.png.meta") != std::string::npos);

			// Another document type is a ParseError, not a version problem
			const JSON scene = Parse(R"({"AssetType": "Texture", "FormatVersion": 1, "Handle": "3f9a0c4e1b2d5e67", )"
									 R"("Importer": {}, "SubAssets": [], "Type": "Scene"})");
			const Result<AssetMeta> wrongType = DeserializeAssetMeta(scene, "Assets/Textures/Wall.png.meta");
			REQUIRE_FALSE(wrongType.IsOk());
			CHECK(wrongType.GetError().Code == ErrorCode::ParseError);
		}
	}

}
