#include "oxpch.h"

#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/CookKey.h"
#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Asset/SubAssets.h"
#include "Onyx/Core/Hash.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		// The canonical "Importer" text of a Model with default settings, without the final newline
		constexpr std::string_view DefaultModelSettings =
			"{\n\t\"GenerateTangents\": \"IfMissing\",\n\t\"ImportCameras\": true,\n\t\"ImportLights\": true,\n"
			"\t\"Scale\": 1\n}";

		Digest256 Digest(std::string_view bytes)
		{
			SHA256 hash;
			hash.Update(bytes);
			return hash.Finalize();
		}

		// Mesh #1 of a .gltf whose first dependency is missing: the input of the committed digest. Its versions are 1
		// whatever CookedFormats.h holds, so a version bump leaves the digest as it is.
		CookKeyInputs GetFixedInputs()
		{
			return { .ProductType = AssetType::Mesh,
				.ProductIndex = 1,
				.ImporterVersion = 1,
				.FormatVersion = 1,
				.CanonicalSettings = std::string(DefaultModelSettings),
				.CanonicalSubAssets = "[]",
				.Sources = { Digest("glTF source bytes"), std::nullopt, Digest("buffer bytes") } };
		}

		AssetMeta ReadMeta(std::string_view text)
		{
			Result<JSON> document = ParseJSON(text, { .SourceName = "Assets/Models/Ship.gltf.meta" });
			REQUIRE(document.IsOk());
			Result<AssetMeta> meta = DeserializeAssetMeta(document.GetValue(), "Assets/Models/Ship.gltf.meta");
			if (!meta.IsOk())
				FAIL(meta.GetError().ToString());
			return std::move(meta).GetValue();
		}

	}

	TEST_SUITE("Asset")
	{
		TEST_CASE("CookKey: a fixed input matches the committed digest")
		{
			// The digest of Design/Assets.md §5's byte sequence for GetFixedInputs, computed independently
			CHECK(ToHex(ComputeCookKey(GetFixedInputs()))
				== "ea24cb4ff9c2a0e4757dc7a1e7faac2eb4c6d279733d881a6dc7b11cef6097a6");

			// MakeCookKeyInputs takes the versions of CookedFormats.h and the canonical .meta texts: with those
			// versions, it builds the fixed input
			const AssetMeta meta = { .AssetType = AssetType::Model,
				.Handle = AssetHandle(0x8f3a6c1e2b4d5f70),
				.Importer = GetDefaultImportSettings(AssetType::Model) };
			const CookKeyInputs inputs = MakeCookKeyInputs(
				meta, AssetType::Mesh, 1, { Digest("glTF source bytes"), std::nullopt, Digest("buffer bytes") });
			CHECK(inputs.ProductType == AssetType::Mesh);
			CHECK(inputs.ProductIndex == 1);
			CHECK(inputs.ImporterVersion == ImporterVersion::Model);
			CHECK(inputs.FormatVersion == CookedFormatVersion::Mesh);
			CHECK(inputs.CanonicalSettings == DefaultModelSettings);
			CHECK(inputs.CanonicalSubAssets == "[]");
			CookKeyInputs versioned = GetFixedInputs();
			versioned.ImporterVersion = ImporterVersion::Model;
			versioned.FormatVersion = CookedFormatVersion::Mesh;
			CHECK(ComputeCookKey(inputs) == ComputeCookKey(versioned));
		}

		TEST_CASE("CookKey: changes with source bytes, dependency bytes, a missing dependency, settings, importer "
				  "version, format version, product type, product index and sub-asset table")
		{
			const CookKey original = ComputeCookKey(GetFixedInputs());
			CookKeyInputs changed = GetFixedInputs();
			SUBCASE("Source bytes")
			{
				changed.Sources[0] = Digest("glTF source bytes, edited");
			}
			SUBCASE("Dependency bytes")
			{
				changed.Sources[2] = Digest("buffer bytes, edited");
			}
			SUBCASE("A missing dependency")
			{
				changed.Sources[2] = std::nullopt;
			}
			SUBCASE("A dependency that appears")
			{
				changed.Sources[1] = Digest("");
			}
			SUBCASE("Settings")
			{
				changed.CanonicalSettings = "{\n\t\"GenerateTangents\": \"Always\",\n\t\"ImportCameras\": true,\n\t"
											"\"ImportLights\": true,\n\t\"Scale\": 1\n}";
			}
			SUBCASE("Importer version")
			{
				changed.ImporterVersion = 2;
			}
			SUBCASE("Format version")
			{
				changed.FormatVersion = 2;
			}
			SUBCASE("Product type")
			{
				changed.ProductType = AssetType::Material;
			}
			SUBCASE("Product index")
			{
				changed.ProductIndex = 0;
			}
			SUBCASE("Sub-asset table")
			{
				changed.CanonicalSubAssets = "[\n\t{\n\t\t\"Handle\": \"ae7b8d32da1f0fff\",\n\t\t\"Index\": 0,\n\t\t"
											 "\"Kind\": \"Mesh\",\n\t\t\"Name\": \"Hull\"\n\t}\n]";
			}
			SUBCASE("A source moved between items: the lengths and flags keep items apart")
			{
				changed.CanonicalSettings += "[]";
				changed.CanonicalSubAssets.clear();
			}
			CHECK(ComputeCookKey(changed) != original);
		}

		TEST_CASE("CookKey: unchanged by path, .meta whitespace or CRLF")
		{
			// The same .meta content written canonically, with other whitespace and with CRLF line endings, and once
			// with another handle (a copied file): none of these is a key input
			const AssetMeta canonical = ReadMeta(
				"{\n\t\"AssetType\": \"Model\",\n\t\"FormatVersion\": 1,\n\t\"Handle\": \"8f3a6c1e2b4d5f70\",\n\t"
				"\"Importer\": {\n\t\t\"GenerateTangents\": \"IfMissing\",\n\t\t\"ImportCameras\": true,\n\t\t"
				"\"ImportLights\": true,\n\t\t\"Scale\": 1\n\t},\n\t\"SubAssets\": [],\n"
				"\t\"Type\": \"AssetMeta\"\n}\n");
			const AssetMeta spaced = ReadMeta(
				"{ \"Type\" : \"AssetMeta\", \"SubAssets\" : [ ], \"Importer\" : { \"Scale\" : 1.0, \"ImportLights\" : "
				"true, \"ImportCameras\" : true, \"GenerateTangents\" : \"IfMissing\" }, \"Handle\" : "
				"\"8f3a6c1e2b4d5f70\", \"FormatVersion\" : 1, \"AssetType\" : \"Model\" }");
			const AssetMeta crlf = ReadMeta(
				"{\r\n\t\"AssetType\": \"Model\",\r\n\t\"FormatVersion\": 1,\r\n"
				"\t\"Handle\": \"8f3a6c1e2b4d5f70\",\r\n\t"
				"\"Importer\": {\r\n\t\t\"GenerateTangents\": \"IfMissing\",\r\n\t\t\"ImportCameras\": true,\r\n\t\t"
				"\"ImportLights\": true,\r\n\t\t\"Scale\": 1\r\n\t},\r\n\t\"SubAssets\": [],\r\n\t\"Type\": "
				"\"AssetMeta\"\r\n}\r\n");
			AssetMeta copied = canonical;
			copied.Handle = AssetHandle(0x3f9a0c4e1b2d5e67);

			// The sources are digests of bytes, never of paths: the same bytes under another path give the same digest
			const std::vector<std::optional<Digest256>> sources = { Digest("glTF source bytes"),
				Digest("buffer bytes") };
			const CookKey key = ComputeCookKey(MakeCookKeyInputs(canonical, AssetType::Model, 0, sources));
			CHECK(ComputeCookKey(MakeCookKeyInputs(spaced, AssetType::Model, 0, sources)) == key);
			CHECK(ComputeCookKey(MakeCookKeyInputs(crlf, AssetType::Model, 0, sources)) == key);
			CHECK(ComputeCookKey(MakeCookKeyInputs(copied, AssetType::Model, 0, sources)) == key);
		}

		TEST_CASE("CookKey: MakeCookKeyInputs takes the canonical Importer and SubAssets texts and the format versions")
		{
			// Settings off their defaults and two sub-assets out of .meta order: the texts are WriteJSON's without the
			// final newline, with the sub-assets in (Kind name, Index) order
			const AssetMeta meta = { .AssetType = AssetType::Model,
				.Handle = AssetHandle(0x8f3a6c1e2b4d5f70),
				.Importer = ModelImportSettings{ .Scale = 0.01f,
					.GenerateTangents = TangentGeneration::Always,
					.ImportLights = false,
					.ImportCameras = true },
				.SubAssets = { SubAssetRecord{ .Handle = AssetHandle(0xae7b8d32da1f0fff),
								   .Kind = AssetType::Mesh,
								   .Index = 0,
								   .Name = "Hull" },
					SubAssetRecord{ .Handle = AssetHandle(0xbe8d73ba35f9fef5),
						.Kind = AssetType::Material,
						.Index = 0,
						.Name = "Wood" } } };
			const std::vector<std::optional<Digest256>> sources = { Digest("glTF source bytes"), std::nullopt };
			const CookKeyInputs inputs = MakeCookKeyInputs(meta, AssetType::Material, 0, sources);
			CHECK(inputs.ProductType == AssetType::Material);
			CHECK(inputs.ProductIndex == 0);
			CHECK(inputs.ImporterVersion == ImporterVersion::Model);
			CHECK(inputs.FormatVersion == CookedFormatVersion::Material);
			CHECK(inputs.CanonicalSettings
				== "{\n\t\"GenerateTangents\": \"Always\",\n\t\"ImportCameras\": true,\n\t\"ImportLights\": false,\n"
				   "\t\"Scale\": 0.01\n}");
			CHECK(inputs.CanonicalSubAssets
				== "[\n\t{\n\t\t\"Handle\": \"be8d73ba35f9fef5\",\n\t\t\"Index\": 0,\n\t\t\"Kind\": \"Material\",\n\t\t"
				   "\"Name\": \"Wood\"\n\t},\n\t{\n\t\t\"Handle\": \"ae7b8d32da1f0fff\",\n\t\t\"Index\": 0,\n\t\t"
				   "\"Kind\": \"Mesh\",\n\t\t\"Name\": \"Hull\"\n\t}\n]");
			CHECK(inputs.Sources == sources);

			// Each product of a model takes the model's importer version and its own format version
			for (const AssetType product :
				{ AssetType::Model, AssetType::Mesh, AssetType::Material, AssetType::Texture })
			{
				CAPTURE(GetAssetTypeName(product));
				const CookKeyInputs productInputs = MakeCookKeyInputs(meta, product, 3, sources);
				CHECK(productInputs.ImporterVersion == ImporterVersion::Model);
				CHECK(productInputs.FormatVersion == GetCookedFormatVersion(product));
				CHECK(productInputs.ProductIndex == 3);
			}

			// The other cooked sources, with their own settings ({} for an Environment)
			const AssetMeta texture = { .AssetType = AssetType::Texture,
				.Importer = TextureImportSettings{ .ColorSpace = TextureColorSpace::Linear, .GenerateMips = false } };
			const CookKeyInputs textureInputs = MakeCookKeyInputs(texture, AssetType::Texture, 0, sources);
			CHECK(textureInputs.ImporterVersion == ImporterVersion::Texture);
			CHECK(textureInputs.FormatVersion == CookedFormatVersion::Texture);
			CHECK(textureInputs.CanonicalSettings == "{\n\t\"ColorSpace\": \"Linear\",\n\t\"GenerateMips\": false\n}");
			CHECK(textureInputs.CanonicalSubAssets == "[]");
			const AssetMeta environment = { .AssetType = AssetType::Environment };
			const CookKeyInputs environmentInputs = MakeCookKeyInputs(environment, AssetType::Environment, 0, sources);
			CHECK(environmentInputs.ImporterVersion == ImporterVersion::Environment);
			CHECK(environmentInputs.FormatVersion == CookedFormatVersion::Environment);
			CHECK(environmentInputs.CanonicalSettings == "{}");
			const AssetMeta clip = { .AssetType = AssetType::AudioClip,
				.Importer = AudioClipImportSettings{ .Stream = true } };
			const CookKeyInputs clipInputs = MakeCookKeyInputs(clip, AssetType::AudioClip, 0, sources);
			CHECK(clipInputs.ImporterVersion == ImporterVersion::AudioClip);
			CHECK(clipInputs.FormatVersion == CookedFormatVersion::AudioClip);
			CHECK(clipInputs.CanonicalSettings == "{\n\t\"Stream\": true\n}");

			// The CookedFormats.h tables behind the versions, and the cache extensions
			struct TableRow
			{
				AssetType Type = AssetType::None;
				std::optional<uint32_t> Importer = {};
				std::optional<uint32_t> Format = {};
				std::string_view Extension = {};
			};
			const std::vector<TableRow> table = {
				{ AssetType::None },
				{ AssetType::Texture, ImporterVersion::Texture, CookedFormatVersion::Texture, ".oxtex" },
				{ AssetType::Environment, ImporterVersion::Environment, CookedFormatVersion::Environment, ".oxenv" },
				{ AssetType::Model, ImporterVersion::Model, CookedFormatVersion::Model, ".oxmodel" },
				{ AssetType::Mesh, std::nullopt, CookedFormatVersion::Mesh, ".oxmesh" },
				{ AssetType::Material, std::nullopt, CookedFormatVersion::Material, ".oxmat" },
				{ AssetType::Prefab },
				{ AssetType::Scene },
				{ AssetType::Script },
				{ AssetType::AudioClip, ImporterVersion::AudioClip, CookedFormatVersion::AudioClip, ".oxclip" },
				{ AssetType::Font },
				{ AssetType::Other },
			};
			REQUIRE(table.size() == static_cast<size_t>(AssetType::Other) + 1);
			for (const TableRow& row : table)
			{
				CAPTURE(GetAssetTypeName(row.Type));
				CHECK(GetImporterVersion(row.Type) == row.Importer);
				CHECK(GetCookedFormatVersion(row.Type) == row.Format);
				CHECK(GetCookedExtension(row.Type) == row.Extension);
			}

			// A source type without an importer or a product type without a cooked format is a programmer error
			const AssetMeta scene = { .AssetType = AssetType::Scene };
			CHECK_THROWS_AS(MakeCookKeyInputs(scene, AssetType::Scene, 0, sources), Testing::AssertionFailure);
			CHECK_THROWS_AS(MakeCookKeyInputs(meta, AssetType::Prefab, 0, sources), Testing::AssertionFailure);
		}
	}

}
