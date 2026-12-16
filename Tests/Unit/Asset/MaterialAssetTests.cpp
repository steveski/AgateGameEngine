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

	}

	TEST_SUITE("Asset")
	{
		TEST_CASE("MaterialAsset: defaults equal section 7.1" * OX_TEST_PENDING("3.1"))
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

		TEST_CASE("MaterialAsset: Roughness 1.5 fails with /Roughness" * OX_TEST_PENDING("3.1"))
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

		TEST_CASE("MaterialAsset: a texture path resolves and is written back as a handle" * OX_TEST_PENDING("3.1"))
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

		TEST_CASE("MaterialAsset: an sRGB texture in NormalTexture warns" * OX_TEST_PENDING("3.1"))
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
	}

}
