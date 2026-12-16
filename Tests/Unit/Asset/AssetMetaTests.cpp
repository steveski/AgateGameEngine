#include "oxpch.h"

#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/SubAssets.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Reflection.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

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

		// A Model .meta document whose "SubAssets" array holds rows (JSON text without the brackets)
		std::string MakeModelMetaText(std::string_view rows)
		{
			return R"({"AssetType": "Model", "FormatVersion": 1, "Handle": "8f3a6c1e2b4d5f70", "Importer": {}, )"
				   R"("SubAssets": [)"
				+ std::string(rows) + R"(], "Type": "AssetMeta"})";
		}

		// A document that DeserializeAssetMeta refuses and the JSON Pointer of the first failure
		struct RefusedMeta
		{
			std::string Text = {};
			std::string Pointer = {};
		};

		// True when value or anything inside it has the key; never throws, so a CHECK may call it
		bool HasKeyAnywhere(const JSON& value, std::string_view key)
		{
			if (value.is_object())
			{
				for (const auto& member : value.items())
				{
					if (member.key() == key || HasKeyAnywhere(member.value(), key))
						return true;
				}
			}
			else if (value.is_array())
			{
				return std::any_of(
					value.begin(), value.end(), [key](const JSON& element) { return HasKeyAnywhere(element, key); });
			}
			return false;
		}

		// True when the JSON array names holds name; never throws, so a CHECK may call it
		bool HasName(const JSON& names, std::string_view name)
		{
			return names.is_array() && std::any_of(names.begin(), names.end(), [name](const JSON& element) {
				return element.is_string() && element.get_ref<const JSON::string_t&>() == name;
			});
		}

	}

	TEST_SUITE("Asset")
	{
		TEST_CASE("AssetMeta: every type round-trips byte-identically")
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

		TEST_CASE("AssetMeta: 'ColourSpace' fails at /Importer/ColourSpace with a suggestion")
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

		TEST_CASE("AssetMeta: FormatVersion 2 is VersionTooNew")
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

		TEST_CASE("AssetMeta: a null or reserved handle reads and is left to the scan")
		{
			// A null file handle reads as the null handle and is written back as null
			const AssetMeta unkeyed = ReadMeta(R"({"AssetType": "Script", "FormatVersion": 1, "Handle": null, )"
											   R"("Importer": {}, "SubAssets": [], "Type": "AssetMeta"})");
			CHECK_FALSE(unkeyed.Handle.IsValid());
			const std::string unkeyedText = WriteCanonical(SerializeAssetMeta(unkeyed));
			CHECK(unkeyedText.find("\"Handle\": null") != std::string::npos);
			const AssetMeta unkeyedReadBack = ReadMeta(unkeyedText);
			CHECK(unkeyedReadBack.Handle == AssetHandle());

			// Reserved and built-in values read as written
			const AssetMeta reserved = ReadMeta(R"({"AssetType": "Script", "FormatVersion": 1, )"
												R"("Handle": "0000000000001234", "Importer": {}, "SubAssets": [], )"
												R"("Type": "AssetMeta"})");
			CHECK(reserved.Handle == AssetHandle(0x1234));
			const AssetMeta builtin = ReadMeta(R"({"AssetType": "Script", "FormatVersion": 1, )"
											   R"("Handle": "00000000000000ff", "Importer": {}, "SubAssets": [], )"
											   R"("Type": "AssetMeta"})");
			CHECK(builtin.Handle == AssetHandle(AssetHandle::LastBuiltin));

			// So do the sub-asset handles: null ones may repeat, since only non-null handles must be unique
			const AssetMeta model = ReadMeta(
				MakeModelMetaText(R"({"Handle": null, "Index": 0, "Kind": "Mesh", "Name": "Hull"}, )"
								  R"({"Handle": null, "Index": 1, "Kind": "Mesh", "Name": "Mast"}, )"
								  R"({"Handle": "0000000000000100", "Index": 0, "Kind": "Material", "Name": "Wood"})"));
			REQUIRE(model.SubAssets.size() == 3);
			CHECK(model.SubAssets[0].Kind == AssetType::Material);
			CHECK(model.SubAssets[0].Handle == AssetHandle(0x100));
			CHECK_FALSE(model.SubAssets[1].Handle.IsValid());
			CHECK_FALSE(model.SubAssets[2].Handle.IsValid());
			const std::string modelText = WriteCanonical(SerializeAssetMeta(model));
			const AssetMeta modelReadBack = ReadMeta(modelText);
			REQUIRE(modelReadBack.SubAssets.size() == 3);
			CHECK(modelReadBack.SubAssets[0].Handle == AssetHandle(0x100));
			CHECK_FALSE(modelReadBack.SubAssets[1].Handle.IsValid());
			const std::string modelReadBackText = WriteCanonical(SerializeAssetMeta(modelReadBack));
			CHECK(modelReadBackText == modelText);
		}

		TEST_CASE("AssetMeta: an unknown key, a wrong JSON type, a bad enumerator and Scale 0 fail at their pointers")
		{
			constexpr std::string_view Texture = R"({"AssetType": "Texture", "FormatVersion": 1, )";
			constexpr std::string_view Handle = R"("Handle": "3f9a0c4e1b2d5e67", )";
			constexpr std::string_view Tail = R"("SubAssets": [], "Type": "AssetMeta"})";
			const auto makeTexture = [&](std::string_view importer) {
				return std::string(Texture) + std::string(Handle) + R"("Importer": )" + std::string(importer) + ", "
					+ std::string(Tail);
			};
			const auto makeModel = [&](std::string_view importer) {
				return R"({"AssetType": "Model", "FormatVersion": 1, )" + std::string(Handle) + R"("Importer": )"
					+ std::string(importer) + ", " + std::string(Tail);
			};

			const std::vector<RefusedMeta> refused = {
				// Unknown and missing keys
				{ .Text = std::string(Texture) + std::string(Handle) + R"("Extra": 1, "Importer": {}, )"
						+ std::string(Tail),
					.Pointer = "/Extra" },
				{ .Text = std::string(Texture) + std::string(Handle) + R"("Importer": {}, "Type": "AssetMeta"})",
					.Pointer = "/SubAssets" },
				{ .Text = makeTexture(R"({"ColorSpace": "SRGB", "Mips": true})"), .Pointer = "/Importer/Mips" },
				// Wrong JSON types
				{ .Text = std::string(Texture) + R"("Handle": 5, "Importer": {}, )" + std::string(Tail),
					.Pointer = "/Handle" },
				{ .Text = makeTexture("[]"), .Pointer = "/Importer" },
				{ .Text = makeTexture(R"({"GenerateMips": "yes"})"), .Pointer = "/Importer/GenerateMips" },
				{ .Text = std::string(Texture) + std::string(Handle) + R"("Importer": {}, "SubAssets": {}, )"
						+ R"("Type": "AssetMeta"})",
					.Pointer = "/SubAssets" },
				{ .Text = R"({"AssetType": 3, "FormatVersion": 1, )" + std::string(Handle) + R"("Importer": {}, )"
						+ std::string(Tail),
					.Pointer = "/AssetType" },
				// Unknown enumerators, None and kinds that no sub-asset has
				{ .Text = R"({"AssetType": "Sound", "FormatVersion": 1, )" + std::string(Handle) + R"("Importer": {}, )"
						+ std::string(Tail),
					.Pointer = "/AssetType" },
				{ .Text = R"({"AssetType": "None", "FormatVersion": 1, )" + std::string(Handle) + R"("Importer": {}, )"
						+ std::string(Tail),
					.Pointer = "/AssetType" },
				{ .Text = makeTexture(R"({"ColorSpace": "sRGB"})"), .Pointer = "/Importer/ColorSpace" },
				{ .Text = makeModel(R"({"GenerateTangents": "Never"})"), .Pointer = "/Importer/GenerateTangents" },
				{ .Text = MakeModelMetaText(R"({"Handle": null, "Index": 0, "Kind": "Model", "Name": "Ship"})"),
					.Pointer = "/SubAssets/0/Kind" },
				{ .Text = MakeModelMetaText(R"({"Handle": null, "Index": 0, "Kind": "Meshes", "Name": "Hull"})"),
					.Pointer = "/SubAssets/0/Kind" },
				// Values out of range
				{ .Text = makeModel(R"({"Scale": 0})"), .Pointer = "/Importer/Scale" },
				{ .Text = makeModel(R"({"Scale": 10001})"), .Pointer = "/Importer/Scale" },
				{ .Text = MakeModelMetaText(R"({"Handle": null, "Index": -1, "Kind": "Mesh", "Name": "Hull"})"),
					.Pointer = "/SubAssets/0/Index" },
				// Malformed and upper-case handles, and asset paths where only handles belong
				{ .Text =
						std::string(Texture) + R"("Handle": "3F9A0C4E1B2D5E67", "Importer": {}, )" + std::string(Tail),
					.Pointer = "/Handle" },
				{ .Text =
						std::string(Texture) + R"("Handle": "0000000000000000", "Importer": {}, )" + std::string(Tail),
					.Pointer = "/Handle" },
				{ .Text = std::string(Texture) + R"("Handle": "Assets/Textures/Wall.png", "Importer": {}, )"
						+ std::string(Tail),
					.Pointer = "/Handle" },
				{ .Text = MakeModelMetaText(
					  R"({"Handle": "AE7B8D32DA1F0FFF", "Index": 0, "Kind": "Mesh", "Name": "Hull"})"),
					.Pointer = "/SubAssets/0/Handle" },
				// Rows other than {Handle, Index, Kind, Name}
				{ .Text = MakeModelMetaText(
					  R"({"Handle": null, "Index": 0, "Kind": "Mesh", "Name": "Hull", "Path": "x"})"),
					.Pointer = "/SubAssets/0/Path" },
				{ .Text = MakeModelMetaText(R"({"Handle": null, "Index": 0, "Kind": "Mesh"})"),
					.Pointer = "/SubAssets/0/Name" },
				// Settings of a type that has none
				{ .Text = R"({"AssetType": "Font", "FormatVersion": 1, )" + std::string(Handle)
						+ R"("Importer": {"ColorSpace": "SRGB"}, )" + std::string(Tail),
					.Pointer = "/Importer/ColorSpace" },
			};
			for (const RefusedMeta& document : refused)
			{
				CAPTURE(document.Text);
				const Result<AssetMeta> meta =
					DeserializeAssetMeta(Parse(document.Text), "Assets/Textures/Wall.png.meta");
				REQUIRE_FALSE(meta.IsOk());
				CHECK(meta.GetError().Code == ErrorCode::ParseError);
				CHECK(meta.GetError().Pointer == document.Pointer);
				CHECK(meta.GetError().Message.find("Assets/Textures/Wall.png.meta") != std::string::npos);
			}

			// A misspelled root key is suggested by name
			const Result<AssetMeta> misspelled = DeserializeAssetMeta(
				Parse(std::string(Texture) + R"("Handel": "3f9a0c4e1b2d5e67", "Importer": {}, )" + std::string(Tail)),
				"Assets/Textures/Wall.png.meta");
			REQUIRE_FALSE(misspelled.IsOk());
			CHECK(misspelled.GetError().Pointer == "/Handel");
			CHECK(misspelled.GetError().Message.find("'Handle'") != std::string::npos);

			// The ends of Scale's range read
			for (const std::string_view importer : { R"({"Scale": 0.0001})", R"({"Scale": 10000})" })
			{
				CAPTURE(importer);
				const AssetMeta model = ReadMeta(makeModel(importer));
				CHECK(std::holds_alternative<ModelImportSettings>(model.Importer));
			}
		}

		TEST_CASE("AssetMeta: a repeated sub-asset handle or (Kind, Index) pair is a ParseError")
		{
			const std::vector<RefusedMeta> refused = {
				{ .Text =
						MakeModelMetaText(R"({"Handle": "ae7b8d32da1f0fff", "Index": 0, "Kind": "Mesh", "Name": "A"}, )"
										  R"({"Handle": "22cef15cb85f3a7d", "Index": 0, "Kind": "Mesh", "Name": "B"})"),
					.Pointer = "/SubAssets/1/Index" },
				{ .Text =
						MakeModelMetaText(R"({"Handle": "ae7b8d32da1f0fff", "Index": 0, "Kind": "Mesh", "Name": "A"}, )"
										  R"({"Handle": "ae7b8d32da1f0fff", "Index": 1, "Kind": "Mesh", "Name": "B"})"),
					.Pointer = "/SubAssets/1/Handle" },
				// Across kinds, and with the rows out of order: the pointer names the row as the file holds it
				{ .Text = MakeModelMetaText(
					  R"({"Handle": "7eae51859a74ba89", "Index": 3, "Kind": "Texture", "Name": "A"}, )"
					  R"({"Handle": "22cef15cb85f3a7d", "Index": 0, "Kind": "Mesh", "Name": "B"}, )"
					  R"({"Handle": "7eae51859a74ba89", "Index": 0, "Kind": "Material", "Name": "C"})"),
					.Pointer = "/SubAssets/2/Handle" },
				{ .Text = MakeModelMetaText(
					  R"({"Handle": "7eae51859a74ba89", "Index": 3, "Kind": "Texture", "Name": "A"}, )"
					  R"({"Handle": "22cef15cb85f3a7d", "Index": 0, "Kind": "Mesh", "Name": "B"}, )"
					  R"({"Handle": null, "Index": 3, "Kind": "Texture", "Name": "C"})"),
					.Pointer = "/SubAssets/2/Index" },
			};
			for (const RefusedMeta& document : refused)
			{
				CAPTURE(document.Text);
				const Result<AssetMeta> meta =
					DeserializeAssetMeta(Parse(document.Text), "Assets/Models/Ship.glb.meta");
				REQUIRE_FALSE(meta.IsOk());
				CHECK(meta.GetError().Code == ErrorCode::ParseError);
				CHECK(meta.GetError().Pointer == document.Pointer);
				CHECK(meta.GetError().Message.find("Assets/Models/Ship.glb.meta") != std::string::npos);
			}

			// One index under two kinds is two sub-assets; rows out of order read in .meta order
			const AssetMeta model = ReadMeta(
				MakeModelMetaText(R"({"Handle": "7eae51859a74ba89", "Index": 3, "Kind": "Texture", "Name": "A"}, )"
								  R"({"Handle": "22cef15cb85f3a7d", "Index": 1, "Kind": "Mesh", "Name": "B"}, )"
								  R"({"Handle": "ae7b8d32da1f0fff", "Index": 0, "Kind": "Mesh", "Name": "C"}, )"
								  R"({"Handle": "be8d73ba35f9fef5", "Index": 0, "Kind": "Material", "Name": "D"})"));
			REQUIRE(model.SubAssets.size() == 4);
			CHECK(model.SubAssets[0].Kind == AssetType::Material);
			CHECK(model.SubAssets[1].Kind == AssetType::Mesh);
			CHECK(model.SubAssets[1].Index == 0);
			CHECK(model.SubAssets[2].Index == 1);
			CHECK(model.SubAssets[3].Kind == AssetType::Texture);
		}

		TEST_CASE("AssetMeta: only a Model has sub-assets, so another type's SubAssets row is a ParseError at "
				  "/SubAssets/0")
		{
			// §2.1: the import of every other type makes one product, the file's own. Each document holds the type's
			// default settings, so only its table is wrong.
			constexpr std::string_view Row =
				R"({"Handle": "ae7b8d32da1f0fff", "Index": 0, "Kind": "Mesh", "Name": "Hull"})";
			for (const std::string_view name : GetEnumNames<AssetType>())
			{
				const AssetType type = ParseAssetType(name).value_or(AssetType::None);
				if (type == AssetType::None || type == AssetType::Model)
					continue;
				CAPTURE(name);
				JSON document = SerializeAssetMeta(AssetMeta{ .AssetType = type,
					.Handle = AssetHandle(0x3f9a0c4e1b2d5e67),
					.Importer = GetDefaultImportSettings(type) });
				document["SubAssets"] = JSON::array({ Parse(Row) });
				const Result<AssetMeta> meta = DeserializeAssetMeta(document, "Assets/Example.meta");
				REQUIRE_FALSE(meta.IsOk());
				const Error& error = meta.GetError();
				CHECK(error.Code == ErrorCode::ParseError);
				CHECK(error.Pointer == "/SubAssets/0");
				CHECK(error.Message.find("Assets/Example.meta") != std::string::npos);
				CHECK(error.Message.find("only a Model has sub-assets") != std::string::npos);
				CHECK(error.Message.find(name) != std::string::npos);
				CHECK_FALSE(error.Hint.empty());

				// The same document with an empty table reads
				document["SubAssets"] = JSON::array();
				const Result<AssetMeta> empty = DeserializeAssetMeta(document, "Assets/Example.meta");
				CHECK(empty.IsOk());
			}

			// A Model reads the same row
			const AssetMeta model = ReadMeta(MakeModelMetaText(Row));
			REQUIRE(model.SubAssets.size() == 1);
			CHECK(model.SubAssets[0].Handle == AssetHandle(0xae7b8d32da1f0fff));

			// The Importer is read before the table, so a document wrong in both reports its unknown Importer key
			const Result<AssetMeta> importer = DeserializeAssetMeta(
				Parse(R"({"AssetType": "Texture", "FormatVersion": 1, "Handle": "3f9a0c4e1b2d5e67", )"
					  R"("Importer": {"Mips": true}, "SubAssets": [)"
					+ std::string(Row) + R"(], "Type": "AssetMeta"})"),
				"Assets/Example.meta");
			REQUIRE_FALSE(importer.IsOk());
			CHECK(importer.GetError().Pointer == "/Importer/Mips");
		}

		TEST_CASE("AssetMeta: import settings read with the caller's code and pointer, and missing keys keep defaults")
		{
			// Missing keys keep their defaults
			const JSONReadOptions options = { .Code = ErrorCode::InvalidArgument, .PointerPrefix = "/Settings" };
			const Result<ImportSettings> model =
				DeserializeImportSettings(AssetType::Model, Parse(R"({"Scale": 2.5})"), options);
			REQUIRE(model.IsOk());
			REQUIRE(std::holds_alternative<ModelImportSettings>(model.GetValue()));
			const ModelImportSettings& modelSettings = std::get<ModelImportSettings>(model.GetValue());
			CHECK(modelSettings.Scale == 2.5f);
			CHECK(modelSettings.GenerateTangents == TangentGeneration::IfMissing);
			CHECK(modelSettings.ImportLights);
			CHECK(modelSettings.ImportCameras);
			const Result<ImportSettings> clip =
				DeserializeImportSettings(AssetType::AudioClip, JSON::object(), options);
			REQUIRE(clip.IsOk());
			REQUIRE(std::holds_alternative<AudioClipImportSettings>(clip.GetValue()));
			CHECK_FALSE(std::get<AudioClipImportSettings>(clip.GetValue()).Stream);

			// Errors carry the caller's code and pointer prefix
			const Result<ImportSettings> misspelled =
				DeserializeImportSettings(AssetType::Texture, Parse(R"({"ColourSpace": "Linear"})"), options);
			REQUIRE_FALSE(misspelled.IsOk());
			CHECK(misspelled.GetError().Code == ErrorCode::InvalidArgument);
			CHECK(misspelled.GetError().Pointer == "/Settings/ColourSpace");
			CHECK(misspelled.GetError().Message.find("ColorSpace") != std::string::npos);
			const Result<ImportSettings> stray =
				DeserializeImportSettings(AssetType::Script, Parse(R"({"Stream": true, "Mode": 1})"), options);
			REQUIRE_FALSE(stray.IsOk());
			CHECK(stray.GetError().Code == ErrorCode::InvalidArgument);
			CHECK(stray.GetError().Pointer == "/Settings/Mode");
			CHECK_FALSE(stray.GetError().Hint.empty());
			const Result<ImportSettings> notObject =
				DeserializeImportSettings(AssetType::Script, JSON::array(), options);
			REQUIRE_FALSE(notObject.IsOk());
			CHECK(notObject.GetError().Pointer == "/Settings");
			const Result<ImportSettings> none = DeserializeImportSettings(AssetType::Script, JSON::object(), options);
			REQUIRE(none.IsOk());
			CHECK(std::holds_alternative<std::monostate>(none.GetValue()));

			// Every field is written; types without settings write {}
			CHECK(SerializeImportSettings(std::monostate()) == JSON::object());
			const JSON textureDefaults = Parse(R"({"ColorSpace": "SRGB", "GenerateMips": true})");
			CHECK(SerializeImportSettings(TextureImportSettings{}) == textureDefaults);
			const JSON modelDefaults = Parse(R"({"GenerateTangents": "IfMissing", "ImportCameras": true, )"
											 R"("ImportLights": true, "Scale": 1.0})");
			CHECK(SerializeImportSettings(ModelImportSettings{}) == modelDefaults);
			const JSON streamed = Parse(R"({"Stream": true})");
			CHECK(SerializeImportSettings(AudioClipImportSettings{ .Stream = true }) == streamed);

			// The §2.1 table: Texture, Model and AudioClip have settings, every other type has none
			for (const std::string_view name : GetEnumNames<AssetType>())
			{
				CAPTURE(name);
				const AssetType type = ParseAssetType(name).value_or(AssetType::None);
				const ImportSettings defaults = GetDefaultImportSettings(type);
				CHECK(IsImportSettingsOf(type, defaults));
				const TypeInfo* typeInfo = GetImportSettingsTypeInfo(type);
				if (type == AssetType::Texture)
				{
					CHECK(std::holds_alternative<TextureImportSettings>(defaults));
					REQUIRE(typeInfo != nullptr);
					CHECK(typeInfo->GetName() == "TextureImportSettings");
				}
				else if (type == AssetType::Model)
				{
					CHECK(std::holds_alternative<ModelImportSettings>(defaults));
					REQUIRE(typeInfo != nullptr);
					CHECK(typeInfo->GetName() == "ModelImportSettings");
				}
				else if (type == AssetType::AudioClip)
				{
					CHECK(std::holds_alternative<AudioClipImportSettings>(defaults));
					REQUIRE(typeInfo != nullptr);
					CHECK(typeInfo->GetName() == "AudioClipImportSettings");
				}
				else
				{
					CHECK(std::holds_alternative<std::monostate>(defaults));
					CHECK(typeInfo == nullptr);
				}
			}
			CHECK_FALSE(IsImportSettingsOf(AssetType::Texture, ModelImportSettings{}));
			CHECK_FALSE(IsImportSettingsOf(AssetType::Texture, std::monostate()));
			CHECK_FALSE(IsImportSettingsOf(AssetType::Script, AudioClipImportSettings{}));
		}

		TEST_CASE("AssetMeta: the schema requires every root key and restricts AssetType, Importer and Kind")
		{
			// Non-const, so that a missing key reads as null instead of asserting in operator[]
			JSON schema = GenerateAssetMetaSchema();
			CHECK(schema["type"] == "object");
			CHECK(schema["additionalProperties"] == false);
			for (const std::string_view key :
				{ "AssetType", "FormatVersion", "Handle", "Importer", "SubAssets", "Type" })
			{
				CAPTURE(key);
				CHECK(HasName(schema["required"], key));
			}
			JSON& properties = schema["properties"];
			CHECK(properties.size() == 6);
			CHECK(properties["Type"]["enum"] == JSON::array({ "AssetMeta" }));

			// AssetType names a file's type: every enumerator but None
			JSON& types = properties["AssetType"]["enum"];
			CHECK(types.size() == GetEnumNames<AssetType>().size() - 1);
			CHECK_FALSE(HasName(types, "None"));
			CHECK(HasName(types, "Model"));

			// Importer takes the keys of the three settings types only
			JSON& importer = properties["Importer"];
			CHECK(importer["type"] == "object");
			CHECK(importer["additionalProperties"] == false);
			JSON& settings = importer["properties"];
			for (const std::string_view key : { "ColorSpace", "GenerateMips", "Scale", "GenerateTangents",
					 "ImportLights", "ImportCameras", "Stream" })
			{
				CAPTURE(key);
				CHECK(settings.contains(std::string(key)));
			}
			CHECK(settings.size() == 7);
			CHECK(settings["ColorSpace"]["enum"] == JSON::array({ "SRGB", "Linear" }));
			CHECK(settings["Scale"].value("minimum", 0.0) == doctest::Approx(0.0001));
			CHECK(settings["Scale"].value("maximum", 0.0) == doctest::Approx(10000.0));

			// A sub-asset row has exactly its four keys, and its Kind is Mesh, Material or Texture
			JSON& row = properties["SubAssets"]["items"];
			CHECK(row["additionalProperties"] == false);
			CHECK(row["required"].size() == 4);
			CHECK(row["properties"]["Kind"]["enum"] == JSON::array({ "Mesh", "Material", "Texture" }));

			// The schema subset (Arch D39) has no combinators and no references
			for (const std::string_view keyword : { "oneOf", "anyOf", "allOf", "$ref", "if" })
			{
				CAPTURE(keyword);
				CHECK_FALSE(HasKeyAnywhere(schema, keyword));
			}
		}
	}

}
