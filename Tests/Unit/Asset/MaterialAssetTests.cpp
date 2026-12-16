#include "oxpch.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/BuiltinAssets.h"
#include "Onyx/Asset/MaterialAsset.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>
#include <glm/glm.hpp>

#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		constexpr AssetHandle WoodHandle = AssetHandle(0x7eae51859a74ba89);
		constexpr AssetHandle WoodNormalHandle = AssetHandle(0x5b3a7cfab576912f);

		JSON Parse(std::string_view text)
		{
			Result<JSON> document = ParseJSON(text, { .SourceName = "Assets/Materials/Wood.oxmat" });
			REQUIRE(document.IsOk());
			return std::move(document).GetValue();
		}

		std::string WriteCanonical(const JSON& document)
		{
			Result<std::string> text = WriteJSON(document);
			REQUIRE(text.IsOk());
			return std::move(text).GetValue();
		}

		// Assets/Textures/Wood.png (sRGB) and Assets/Textures/WoodNormal.png (sRGB too: the common mistake)
		AssetRegistry MakeRegistry()
		{
			AssetRegistry registry;
			BuiltinAssets::Register(registry);
			for (const auto& [handle, path] : { std::pair{ WoodHandle, "Assets/Textures/Wood.png" },
					 std::pair{ WoodNormalHandle, "Assets/Textures/WoodNormal.png" } })
			{
				const Result<void> added = registry.Add({ .Handle = handle,
					.Type = AssetType::Texture,
					.Path = path,
					.Settings = GetDefaultImportSettings(AssetType::Texture) });
				REQUIRE(added.IsOk());
			}
			return registry;
		}

		void CheckDefaultSlot(const TextureSlot& slot)
		{
			CHECK_FALSE(slot.Texture.IsValid());
			CHECK(slot.TexCoord == 0);
			CHECK(slot.Offset == glm::vec2(0.0f, 0.0f));
			CHECK(slot.Rotation == 0.0f);
			CHECK(slot.Scale == glm::vec2(1.0f, 1.0f));
			CHECK(slot.WrapU == TextureWrap::Repeat);
			CHECK(slot.WrapV == TextureWrap::Repeat);
			CHECK(slot.Filter == TextureFilter::Linear);
		}

		void CheckDefaults(const MaterialAsset& material)
		{
			CHECK(material.ShadingModel == ShadingModel::Lit);
			CHECK(material.BaseColor == glm::vec4(1.0f, 1.0f, 1.0f, 1.0f));
			CHECK(material.Metallic == 0.0f);
			CHECK(material.Roughness == 0.5f);
			CHECK(material.Emissive == glm::vec3(0.0f, 0.0f, 0.0f));
			CHECK(material.EmissiveStrength == 1.0f);
			CHECK(material.NormalScale == 1.0f);
			CHECK(material.OcclusionStrength == 1.0f);
			CHECK(material.AlphaMode == AlphaMode::Opaque);
			CHECK(material.AlphaCutoff == 0.5f);
			CHECK_FALSE(material.DoubleSided);
			CheckDefaultSlot(material.BaseColorTexture);
			CheckDefaultSlot(material.EmissiveTexture);
			CheckDefaultSlot(material.MetallicRoughnessTexture);
			CheckDefaultSlot(material.OcclusionTexture);
			CheckDefaultSlot(material.NormalTexture);
		}

		// Checks that diagnostics hold exactly one diagnostic, a warning at pointer
		void CheckOneWarning(const std::vector<AssetDiagnostic>& diagnostics, std::string_view pointer)
		{
			REQUIRE(diagnostics.size() == 1);
			CHECK(diagnostics[0].Severity == DiagnosticSeverity::Warning);
			CHECK(diagnostics[0].Pointer == pointer);
		}

		// Checks that every field of actual equals expected's
		void CheckSlotsEqual(const TextureSlot& actual, const TextureSlot& expected)
		{
			CHECK(actual.Texture == expected.Texture);
			CHECK(actual.TexCoord == expected.TexCoord);
			CHECK(actual.Offset == expected.Offset);
			CHECK(actual.Rotation == expected.Rotation);
			CHECK(actual.Scale == expected.Scale);
			CHECK(actual.WrapU == expected.WrapU);
			CHECK(actual.WrapV == expected.WrapV);
			CHECK(actual.Filter == expected.Filter);
		}

		// True when text contains part
		bool Contains(std::string_view text, std::string_view part)
		{
			return text.find(part) != std::string_view::npos;
		}

		// Assets/Models/Ship.glb with the Texture sub-assets of two of its images (Index = 2 × image + 0 for SRGB or
		// 1 for Linear, §2.3): image 0, Planks, used as SRGB (#0) and as Linear (#1), and image 2, Rope, as SRGB only
		// (#4)
		constexpr AssetHandle ShipHandle = AssetHandle(0x8f3a6c1e2b4d5f70);
		constexpr AssetHandle PlanksSRGBHandle = AssetHandle(0x6d2c1b0a99887766);
		constexpr AssetHandle PlanksLinearHandle = AssetHandle(0x6d2c1b0a99887767);
		constexpr AssetHandle RopeSRGBHandle = AssetHandle(0x6d2c1b0a99887768);

		void AddShipTextures(AssetRegistry& registry)
		{
			const Result<void> addedModel = registry.Add({ .Handle = ShipHandle,
				.Type = AssetType::Model,
				.Path = "Assets/Models/Ship.glb",
				.Settings = GetDefaultImportSettings(AssetType::Model) });
			REQUIRE(addedModel.IsOk());
			for (const auto& [handle, index, name] : { std::tuple{ PlanksSRGBHandle, 0u, "Planks" },
					 std::tuple{ PlanksLinearHandle, 1u, "Planks" }, std::tuple{ RopeSRGBHandle, 4u, "Rope" } })
			{
				const Result<void> added = registry.Add({ .Handle = handle,
					.Type = AssetType::Texture,
					.Path = "Assets/Models/Ship.glb",
					.Parent = ShipHandle,
					.SubAssetIndex = index,
					.Name = name });
				REQUIRE(added.IsOk());
			}
		}

	}

	TEST_SUITE("Asset")
	{
		TEST_CASE("MaterialAsset: defaults equal section 7.1")
		{
			CheckDefaults(MaterialAsset{});

			// A document with only its header reads as the defaults, and the defaults write every field
			const Result<MaterialAsset> minimal =
				DeserializeMaterial(Parse(R"({"FormatVersion": 1, "Type": "Material"})"), "Wood.oxmat", nullptr);
			REQUIRE(minimal.IsOk());
			CheckDefaults(minimal.GetValue());
			const JSON written = SerializeMaterial(MaterialAsset{});
			CHECK(written.contains("Roughness"));
			CHECK(written.contains("NormalTexture"));
			CHECK(written.at("FormatVersion") == MaterialFormatVersion);
			CHECK(written.at("Type") == "Material");
		}

		TEST_CASE("MaterialAsset: Roughness 1.5 fails with /Roughness")
		{
			const Result<MaterialAsset> material = DeserializeMaterial(
				Parse(R"({"FormatVersion": 1, "Roughness": 1.5, "Type": "Material"})"), "Assets/Wood.oxmat", nullptr);
			REQUIRE_FALSE(material.IsOk());
			CHECK(material.GetError().Code == ErrorCode::ParseError);
			CHECK(material.GetError().Pointer == "/Roughness");
			CHECK(material.GetError().Message.find("Assets/Wood.oxmat") != std::string::npos);

			// An unknown enumerator name points into its slot
			const Result<MaterialAsset> wrap = DeserializeMaterial(
				Parse(R"({"FormatVersion": 1, "NormalTexture": {"WrapU": "Clamp"}, "Type": "Material"})"),
				"Assets/Wood.oxmat", nullptr);
			REQUIRE_FALSE(wrap.IsOk());
			CHECK(wrap.GetError().Pointer == "/NormalTexture/WrapU");
		}

		TEST_CASE("MaterialAsset: a texture path resolves and is written back as a handle")
		{
			const AssetRegistry registry = MakeRegistry();
			const JSON document = Parse(R"({"BaseColorTexture": {"Texture": "Assets/Textures/Wood.png"}, )"
										R"("FormatVersion": 1, "Type": "Material"})");
			const Result<MaterialAsset> material = DeserializeMaterial(document, "Assets/Wood.oxmat", &registry);
			REQUIRE(material.IsOk());
			CHECK(material.GetValue().BaseColorTexture.Texture == WoodHandle);
			const JSON written = SerializeMaterial(material.GetValue());
			CHECK(written.at("BaseColorTexture").at("Texture") == WoodHandle.ToString());

			// The canonical text reads back to the same bytes
			const std::string text = WriteCanonical(written);
			const Result<MaterialAsset> readBack = DeserializeMaterial(Parse(text), "Assets/Wood.oxmat", nullptr);
			REQUIRE(readBack.IsOk());
			const std::string rewritten = WriteCanonical(SerializeMaterial(readBack.GetValue()));
			CHECK(rewritten == text);

			// Without a registry a path cannot resolve; a path of another type fails at its pointer
			const Result<MaterialAsset> withoutRegistry = DeserializeMaterial(document, "Assets/Wood.oxmat", nullptr);
			REQUIRE_FALSE(withoutRegistry.IsOk());
			CHECK(withoutRegistry.GetError().Pointer == "/BaseColorTexture/Texture");
			const Result<MaterialAsset> wrongType = DeserializeMaterial(
				Parse(R"({"BaseColorTexture": {"Texture": "Builtin/Meshes/Cube"}, "FormatVersion": 1, )"
					  R"("Type": "Material"})"),
				"Assets/Wood.oxmat", &registry);
			REQUIRE_FALSE(wrongType.IsOk());
			CHECK(wrongType.GetError().Code == ErrorCode::ParseError);
			CHECK(wrongType.GetError().Pointer == "/BaseColorTexture/Texture");
		}

		TEST_CASE("MaterialAsset: an sRGB texture in NormalTexture warns")
		{
			const AssetRegistry registry = MakeRegistry();
			MaterialAsset material;
			material.BaseColorTexture.Texture = WoodHandle;
			material.NormalTexture.Texture = WoodNormalHandle;
			const std::vector<AssetDiagnostic> diagnostics =
				ValidateMaterialTextures(material, registry, "Assets/Materials/Wood.oxmat");
			REQUIRE(diagnostics.size() == 1);
			CHECK(diagnostics[0].Severity == DiagnosticSeverity::Warning);
			CHECK(diagnostics[0].Path == "Assets/Materials/Wood.oxmat");
			CHECK(diagnostics[0].Pointer == "/NormalTexture/Texture");
			CHECK_FALSE(HasErrors(diagnostics));

			// The built-in flat normal is linear and passes
			material.NormalTexture.Texture = BuiltinAssets::FlatNormalTexture;
			CHECK(ValidateMaterialTextures(material, registry, "Assets/Materials/Wood.oxmat").empty());

			// A built-in texture's color space is its section 8 format's, as the renderer judges it: the sRGB Checker
			// and the Linear White, Black and FlatNormal pass in the slots of their own color space
			constexpr std::string_view BuiltinsPath = "Assets/Materials/Builtins.oxmat";
			MaterialAsset builtins;
			builtins.BaseColorTexture.Texture = BuiltinAssets::CheckerTexture;
			builtins.EmissiveTexture.Texture = BuiltinAssets::CheckerTexture;
			builtins.MetallicRoughnessTexture.Texture = BuiltinAssets::WhiteTexture;
			builtins.OcclusionTexture.Texture = BuiltinAssets::BlackTexture;
			builtins.NormalTexture.Texture = BuiltinAssets::FlatNormalTexture;
			CHECK(ValidateMaterialTextures(builtins, registry, BuiltinsPath).empty());

			// Each warns in a slot of the other color space, where the renderer binds the slot's fallback. White and
			// Black read the same in both color spaces, but no texture is exempt.
			builtins.EmissiveTexture.Texture = BuiltinAssets::WhiteTexture;
			CheckOneWarning(ValidateMaterialTextures(builtins, registry, BuiltinsPath), "/EmissiveTexture/Texture");
			builtins.EmissiveTexture.Texture = BuiltinAssets::CheckerTexture;
			builtins.BaseColorTexture.Texture = BuiltinAssets::BlackTexture;
			CheckOneWarning(ValidateMaterialTextures(builtins, registry, BuiltinsPath), "/BaseColorTexture/Texture");
			builtins.BaseColorTexture.Texture = BuiltinAssets::CheckerTexture;
			builtins.OcclusionTexture.Texture = BuiltinAssets::CheckerTexture;
			CheckOneWarning(ValidateMaterialTextures(builtins, registry, BuiltinsPath), "/OcclusionTexture/Texture");
		}

		TEST_CASE("MaterialAsset: unknown keys, a bad enumerator and FormatVersion 2 fail at their pointers")
		{
			struct FailingDocument
			{
				std::string_view Text = {};
				ErrorCode Code = ErrorCode::ParseError;
				std::string_view Pointer = {};
				std::string_view Suggestion = {}; // A did-you-mean name that the message holds, if any
			};
			for (const FailingDocument& row :
				{
					FailingDocument{ R"({"FormatVersion": 1, "Roughnes": 0.25, "Type": "Material"})",
						ErrorCode::ParseError, "/Roughnes", "'Roughness'" },
					FailingDocument{ R"({"FormatVersion": 1, "NormalTexture": {"Scal": [2, 2]}, "Type": "Material"})",
						ErrorCode::ParseError, "/NormalTexture/Scal", "'Scale'" },
					FailingDocument{ R"({"AlphaMode": "Masked", "FormatVersion": 1, "Type": "Material"})",
						ErrorCode::ParseError, "/AlphaMode", "'Mask'" },
					FailingDocument{
						R"({"BaseColorTexture": {"WrapV": "ClampToEgde"}, "FormatVersion": 1, "Type": "Material"})",
						ErrorCode::ParseError, "/BaseColorTexture/WrapV", "'ClampToEdge'" },
					FailingDocument{ R"({"BaseColor": [1, 1, 1], "FormatVersion": 1, "Type": "Material"})",
						ErrorCode::ParseError, "/BaseColor" },
					FailingDocument{ R"({"EmissiveStrength": -1, "FormatVersion": 1, "Type": "Material"})",
						ErrorCode::ParseError, "/EmissiveStrength" },
					FailingDocument{ R"({"FormatVersion": 1, "OcclusionTexture": {"TexCoord": 2}, "Type": "Material"})",
						ErrorCode::ParseError, "/OcclusionTexture/TexCoord" },
					FailingDocument{
						R"({"FormatVersion": 2, "Type": "Material"})", ErrorCode::VersionTooNew, "/FormatVersion" },
					FailingDocument{ R"({"FormatVersion": 1, "Type": "Materials"})", ErrorCode::ParseError, "/Type" },
				})
			{
				CAPTURE(row.Text);
				const Result<MaterialAsset> material =
					DeserializeMaterial(Parse(row.Text), "Assets/Materials/Wood.oxmat", nullptr);
				REQUIRE_FALSE(material.IsOk());
				CHECK(material.GetError().Code == row.Code);
				CHECK(material.GetError().Pointer == row.Pointer);
				CHECK(Contains(material.GetError().Message, "Assets/Materials/Wood.oxmat"));
				CHECK(Contains(material.GetError().Message, row.Suggestion));
			}
		}

		TEST_CASE("MaterialAsset: handles are taken unchecked without a registry and must name textures with one")
		{
			const AssetRegistry registry = MakeRegistry();
			constexpr std::string_view Source = "Assets/Materials/Wood.oxmat";

			// A well-formed handle that names no registered asset is kept either way (ValidateMaterialTextures warns)
			const JSON unregistered =
				Parse(R"({"FormatVersion": 1, "NormalTexture": {"Texture": "00000000deadbeef"}, "Type": "Material"})");
			for (const AssetRegistry* candidate : { static_cast<const AssetRegistry*>(nullptr), &registry })
			{
				const Result<MaterialAsset> material = DeserializeMaterial(unregistered, Source, candidate);
				REQUIRE(material.IsOk());
				CHECK(material.GetValue().NormalTexture.Texture == AssetHandle(0xdeadbeef));
			}

			// The handle of a registered mesh is kept unchecked without the registry and fails with it
			const JSON cube = Parse(
				R"({"EmissiveTexture": {"Texture": "0000000000000001"}, "FormatVersion": 1, "Type": "Material"})");
			const Result<MaterialAsset> unchecked = DeserializeMaterial(cube, Source, nullptr);
			REQUIRE(unchecked.IsOk());
			CHECK(unchecked.GetValue().EmissiveTexture.Texture == BuiltinAssets::CubeMesh);
			const Result<MaterialAsset> checked = DeserializeMaterial(cube, Source, &registry);
			REQUIRE_FALSE(checked.IsOk());
			CHECK(checked.GetError().Code == ErrorCode::ParseError);
			CHECK(checked.GetError().Pointer == "/EmissiveTexture/Texture");
			CHECK(Contains(checked.GetError().Message, Source));
			CHECK(Contains(checked.GetError().Message, "Builtin/Meshes/Cube"));

			// A registered texture's handle and a built-in texture's path resolve
			const Result<MaterialAsset> textures = DeserializeMaterial(
				Parse(R"({"BaseColorTexture": {"Texture": "7eae51859a74ba89"}, "FormatVersion": 1, )"
					  R"("NormalTexture": {"Texture": "Builtin/Textures/FlatNormal"}, "Type": "Material"})"),
				Source, &registry);
			REQUIRE(textures.IsOk());
			CHECK(textures.GetValue().BaseColorTexture.Texture == WoodHandle);
			CHECK(textures.GetValue().NormalTexture.Texture == BuiltinAssets::FlatNormalTexture);

			// An unknown path is NotFound, and malformed handle text is ParseError with or without the registry
			const Result<MaterialAsset> missing = DeserializeMaterial(
				Parse(R"({"FormatVersion": 1, "OcclusionTexture": {"Texture": "Assets/Textures/Missing.png"}, )"
					  R"("Type": "Material"})"),
				Source, &registry);
			REQUIRE_FALSE(missing.IsOk());
			CHECK(missing.GetError().Code == ErrorCode::NotFound);
			CHECK(missing.GetError().Pointer == "/OcclusionTexture/Texture");
			CHECK(Contains(missing.GetError().Message, Source));
			const JSON malformed = Parse(
				R"({"FormatVersion": 1, "OcclusionTexture": {"Texture": "7EAE51859A74BA89"}, "Type": "Material"})");
			for (const AssetRegistry* candidate : { static_cast<const AssetRegistry*>(nullptr), &registry })
			{
				const Result<MaterialAsset> material = DeserializeMaterial(malformed, Source, candidate);
				REQUIRE_FALSE(material.IsOk());
				CHECK(material.GetError().Code == ErrorCode::ParseError);
				CHECK(material.GetError().Pointer == "/OcclusionTexture/Texture");
			}
		}

		TEST_CASE("MaterialAsset: every field survives a round trip through its canonical text")
		{
			MaterialAsset material;
			material.ShadingModel = ShadingModel::Unlit;
			material.BaseColor = { 0.25f, 0.5f, 0.75f, 0.5f };
			material.Metallic = 1.0f;
			material.Roughness = 0.125f;
			material.Emissive = { 1.0f, 0.5f, 0.0f };
			material.EmissiveStrength = 1000.0f;
			material.NormalScale = -2.5f;
			material.OcclusionStrength = 0.75f;
			material.AlphaMode = AlphaMode::Mask;
			material.AlphaCutoff = 0.25f;
			material.DoubleSided = true;
			material.BaseColorTexture = TextureSlot{ .Texture = WoodHandle, .Filter = TextureFilter::Nearest };
			material.EmissiveTexture = TextureSlot{ .Texture = BuiltinAssets::CheckerTexture, .TexCoord = 1 };
			material.MetallicRoughnessTexture = TextureSlot{ .Offset = { 0.5f, -0.25f }, .Rotation = 90.0f };
			material.OcclusionTexture = TextureSlot{ .Scale = { 2.0f, 4.0f }, .WrapU = TextureWrap::MirroredRepeat };
			material.NormalTexture = TextureSlot{ .Texture = WoodNormalHandle, .WrapV = TextureWrap::ClampToEdge };

			const std::string text = WriteCanonical(SerializeMaterial(material));
			// Enumerators are written by name and handles as 16 lowercase hex digits
			CHECK(Contains(text, R"("Unlit")"));
			CHECK(Contains(text, R"("MirroredRepeat")"));
			CHECK(Contains(text, R"("7eae51859a74ba89")"));
			const Result<MaterialAsset> readBack =
				DeserializeMaterial(Parse(text), "Assets/Materials/Wood.oxmat", nullptr);
			REQUIRE(readBack.IsOk());
			const MaterialAsset& copy = readBack.GetValue();
			CHECK(copy.ShadingModel == material.ShadingModel);
			CHECK(copy.BaseColor == material.BaseColor);
			CHECK(copy.Metallic == material.Metallic);
			CHECK(copy.Roughness == material.Roughness);
			CHECK(copy.Emissive == material.Emissive);
			CHECK(copy.EmissiveStrength == material.EmissiveStrength);
			CHECK(copy.NormalScale == material.NormalScale);
			CHECK(copy.OcclusionStrength == material.OcclusionStrength);
			CHECK(copy.AlphaMode == material.AlphaMode);
			CHECK(copy.AlphaCutoff == material.AlphaCutoff);
			CHECK(copy.DoubleSided == material.DoubleSided);
			CheckSlotsEqual(copy.BaseColorTexture, material.BaseColorTexture);
			CheckSlotsEqual(copy.EmissiveTexture, material.EmissiveTexture);
			CheckSlotsEqual(copy.MetallicRoughnessTexture, material.MetallicRoughnessTexture);
			CheckSlotsEqual(copy.OcclusionTexture, material.OcclusionTexture);
			CheckSlotsEqual(copy.NormalTexture, material.NormalTexture);
			const std::string copyText = WriteCanonical(SerializeMaterial(copy));
			CHECK(copyText == text);
		}

		TEST_CASE("MaterialAsset: unregistered and non-texture handles warn, and every warning names the fix")
		{
			const AssetRegistry registry = MakeRegistry();
			constexpr std::string_view Path = "Assets/Materials/Wood.oxmat";
			MaterialAsset material;
			material.BaseColorTexture.Texture = AssetHandle(0xdeadbeef);
			material.MetallicRoughnessTexture.Texture = BuiltinAssets::CubeMesh;
			material.NormalTexture.Texture = WoodNormalHandle;
			const std::vector<AssetDiagnostic> diagnostics = ValidateMaterialTextures(material, registry, Path);

			// One warning per slot, in declaration order, each naming its texture
			REQUIRE(diagnostics.size() == 3);
			for (const AssetDiagnostic& diagnostic : diagnostics)
			{
				CHECK(diagnostic.Severity == DiagnosticSeverity::Warning);
				CHECK(diagnostic.Path == Path);
			}
			CHECK(diagnostics[0].Pointer == "/BaseColorTexture/Texture");
			CHECK(Contains(diagnostics[0].Message, "00000000deadbeef"));
			CHECK(Contains(diagnostics[0].Message, "not registered"));
			CHECK(diagnostics[1].Pointer == "/MetallicRoughnessTexture/Texture");
			CHECK(Contains(diagnostics[1].Message, "Builtin/Meshes/Cube"));
			CHECK(Contains(diagnostics[1].Message, "Mesh"));
			CHECK(diagnostics[2].Pointer == "/NormalTexture/Texture");
			CHECK(Contains(diagnostics[2].Message, "Assets/Textures/WoodNormal.png"));
			CHECK(Contains(diagnostics[2].Message, "set ColorSpace = Linear in its import settings"));

			// A built-in in the other color space is replaced by another texture, since its settings are fixed
			MaterialAsset builtin;
			builtin.EmissiveTexture.Texture = BuiltinAssets::FlatNormalTexture;
			const std::vector<AssetDiagnostic> builtinDiagnostics = ValidateMaterialTextures(builtin, registry, Path);
			CheckOneWarning(builtinDiagnostics, "/EmissiveTexture/Texture");
			CHECK(Contains(builtinDiagnostics[0].Message, "Builtin/Textures/FlatNormal"));
			CHECK(Contains(builtinDiagnostics[0].Message, "use a texture in the SRGB color space"));

			// An empty material has nothing to check
			CHECK(ValidateMaterialTextures(MaterialAsset{}, registry, Path).empty());
		}

		TEST_CASE("MaterialAsset: a glTF texture's color space is the low bit of its sub-asset index")
		{
			AssetRegistry registry = MakeRegistry();
			AddShipTextures(registry);
			constexpr std::string_view Path = "Assets/Materials/Deck.oxmat";

			// Each sub-asset passes in a slot of its own color space
			MaterialAsset matching;
			matching.BaseColorTexture.Texture = PlanksSRGBHandle;
			matching.EmissiveTexture.Texture = RopeSRGBHandle;
			matching.NormalTexture.Texture = PlanksLinearHandle;
			CHECK(ValidateMaterialTextures(matching, registry, Path).empty());

			// In the other color space, the warning names the image's sub-asset of the slot's color space
			MaterialAsset swapped;
			swapped.BaseColorTexture.Texture = PlanksLinearHandle;
			swapped.OcclusionTexture.Texture = PlanksSRGBHandle;
			const std::vector<AssetDiagnostic> diagnostics = ValidateMaterialTextures(swapped, registry, Path);
			REQUIRE(diagnostics.size() == 2);
			CHECK(diagnostics[0].Pointer == "/BaseColorTexture/Texture");
			CHECK(Contains(diagnostics[0].Message, "use Assets/Models/Ship.glb/Texture/#0, the SRGB texture"));
			CHECK(diagnostics[1].Pointer == "/OcclusionTexture/Texture");
			CHECK(Contains(diagnostics[1].Message, "use Assets/Models/Ship.glb/Texture/#1, the Linear texture"));

			// An image without a sub-asset of the slot's color space gets the general fix
			MaterialAsset rope;
			rope.MetallicRoughnessTexture.Texture = RopeSRGBHandle;
			const std::vector<AssetDiagnostic> ropeDiagnostics = ValidateMaterialTextures(rope, registry, Path);
			CheckOneWarning(ropeDiagnostics, "/MetallicRoughnessTexture/Texture");
			CHECK(Contains(ropeDiagnostics[0].Message, "Assets/Models/Ship.glb/Texture/Rope"));
			CHECK(Contains(ropeDiagnostics[0].Message, "use a texture in the Linear color space"));
		}
	}

}
