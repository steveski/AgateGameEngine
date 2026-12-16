#include "oxpch.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Asset/MaterialAsset.h"
#include "Onyx/Asset/MeshData.h"
#include "Onyx/Asset/ModelData.h"
#include "Onyx/Asset/TextureData.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/RenderTypes.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Platform/FileSystem.h"
#include "OnyxTools/Cook/AssetCooker.h"
#include "OnyxTools/Import/AssetImporter.h"
#include "OnyxTools/Import/GltfImporter.h"
#include "Support/Testing.h"
#include "Unit/Tools/Import/GltfDocument.h"
#include "Unit/Tools/Import/ImportCapture.h"
#include "Unit/Tools/Import/PNGFiles.h"

#include <doctest/doctest.h>
#include <glm/glm.hpp>
#include <stb_image.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <numbers>
#include <set>
#include <span>
#include <string>
#include <string_view>

namespace Onyx {

	namespace {

		constexpr double DegreesPerRadian = 180.0 / std::numbers::pi;

		// The repository path of the Khronos sample name: Vendor/GltfSampleAssets/Models/<name>/glTF/<name>.gltf
		std::string GetSampleFile(std::string_view name)
		{
			const std::string sample(name);
			return "Vendor/GltfSampleAssets/Models/" + sample + "/glTF/" + sample + ".gltf";
		}

		// Imports the Khronos sample name as Assets/Models/<name>.gltf with its buffers and images, read as a cook
		// reads them
		Testing::ImportCapture ImportSample(std::string_view name, const ModelImportSettings& settings = {})
		{
			const std::string file = JoinPath(Testing::GetRepositoryDirectory(), GetSampleFile(name));
			const std::string path = "Assets/Models/" + std::string(name) + ".gltf";
			const ImportSource source = Testing::RequireValue(
				ReadImportSource(file, path, AssetType::Model, Testing::ImportSourceHandle, settings));
			const GltfImporter importer{};
			return Testing::CaptureImport(importer, source);
		}

		// ImportSample with each image file (.png, .jpg, .jpeg) served as a generated 1 × 1 white PNG, for a case
		// that checks no texel: every material, texture slot and sampler stays the file's, and each image still
		// decodes, so its slots keep their textures, while the importer no longer decodes and filters the samples'
		// full-size images
		Testing::ImportCapture ImportSampleWithTinyImages(std::string_view name)
		{
			const std::string file = JoinPath(Testing::GetRepositoryDirectory(), GetSampleFile(name));
			const std::string path = "Assets/Models/" + std::string(name) + ".gltf";
			ImportSource source = Testing::RequireValue(
				ReadImportSource(file, path, AssetType::Model, Testing::ImportSourceHandle, ModelImportSettings{}));
			constexpr std::array<uint8_t, 5> WhiteScanline = { 0, 255, 255, 255, 255 }; // Filter byte, then RGBA
			for (ImportFile& dependency : source.Files)
			{
				const std::string_view dependencyPath = dependency.Path;
				if (dependencyPath.ends_with(".png") || dependencyPath.ends_with(".jpg")
					|| dependencyPath.ends_with(".jpeg"))
				{
					dependency.Bytes = Testing::MakePNGFile(1, 1, 8, 6, std::span<const uint8_t>(WhiteScanline));
				}
			}
			const GltfImporter importer{};
			return Testing::CaptureImport(importer, source);
		}

		// The sample's glTF JSON: the reference that its import is checked against
		JSON ReadSampleJSON(std::string_view name)
		{
			const Buffer bytes = Testing::ReadRepositoryFile(GetSampleFile(name));
			return Testing::RequireValue(
				ParseJSON(bytes.GetText(), JSONParseOptions{ .SourceName = GetSampleFile(name) }));
		}

		// Member key of object; nullptr when object is nullptr, no object or without it
		const JSON* FindMember(const JSON* object, std::string_view key)
		{
			if (object == nullptr || !object->is_object())
				return nullptr;
			const auto found = object->find(std::string(key));
			return found == object->end() ? nullptr : &*found;
		}

		// The number array key of object as a vector; fallback when object has none
		template<glm::length_t Length>
		glm::vec<Length, double> ReadVector(const JSON* object, std::string_view key, glm::vec<Length, double> fallback)
		{
			const JSON* values = FindMember(object, key);
			if (values == nullptr)
				return fallback;
			glm::vec<Length, double> vector(0.0);
			for (glm::length_t component = 0; component < Length; ++component)
				vector[component] = values->at(static_cast<size_t>(component)).get<double>();
			return vector;
		}

		// A glTF material's textureInfo, the MaterialAsset slot that it becomes and the color space of its texture
		// sub-asset (Index = 2 × image + ColorSpace)
		struct SlotMapping
		{
			std::string_view Parent = {}; // "pbrMetallicRoughness", or empty for a member of the material itself
			std::string_view Name = {};   // The textureInfo's key
			TextureSlot MaterialAsset::* Slot = nullptr;
			uint32_t ColorSpace = 0; // 0 for SRGB (BaseColor, Emissive), 1 for Linear
		};

		constexpr std::array<SlotMapping, 5> SlotMappings = {
			SlotMapping{ "pbrMetallicRoughness", "baseColorTexture", &MaterialAsset::BaseColorTexture, 0 },
			SlotMapping{
				"pbrMetallicRoughness", "metallicRoughnessTexture", &MaterialAsset::MetallicRoughnessTexture, 1 },
			SlotMapping{ "", "normalTexture", &MaterialAsset::NormalTexture, 1 },
			SlotMapping{ "", "occlusionTexture", &MaterialAsset::OcclusionTexture, 1 },
			SlotMapping{ "", "emissiveTexture", &MaterialAsset::EmissiveTexture, 0 },
		};

		// The default range of a light without one (§3.2): where its illuminance falls below 0.01 lx
		double GetDefaultRange(double intensity)
		{
			return std::max(std::sqrt(intensity / 0.01), 0.1);
		}

		// The number key of object; fallback when object has none
		double ReadNumber(const JSON* object, std::string_view key, double fallback)
		{
			const JSON* value = FindMember(object, key);
			return value != nullptr ? value->get<double>() : fallback;
		}

		// The integer key of object; fallback when object has none
		int64_t ReadInteger(const JSON* object, std::string_view key, int64_t fallback)
		{
			const JSON* value = FindMember(object, key);
			return value != nullptr ? value->get<int64_t>() : fallback;
		}

		// A texture slot's sampler state
		struct SamplerState
		{
			TextureWrap WrapU = TextureWrap::Repeat;
			TextureWrap WrapV = TextureWrap::Repeat;
			TextureFilter Filter = TextureFilter::Linear;
		};

		// glTF's wrapS or wrapT value as §3.2 maps it: 33071 ClampToEdge, 33648 MirroredRepeat, 10497 (the spec's
		// default) Repeat
		TextureWrap MapWrap(int64_t wrap)
		{
			if (wrap == 33071)
				return TextureWrap::ClampToEdge;
			if (wrap == 33648)
				return TextureWrap::MirroredRepeat;
			return TextureWrap::Repeat;
		}

		// The sampler state §3.2 gives the slot whose textureInfo is textureInfo: its texture's sampler with wrapS,
		// wrapT and a magFilter of 9728 (Nearest, else Linear), each missing value the spec's default; no sampler is
		// Repeat, Repeat and Linear
		SamplerState MapSampler(const JSON& document, const JSON& textureInfo)
		{
			const JSON& texture = document.at("textures").at(textureInfo.at("index").get<size_t>());
			const JSON* samplerIndex = FindMember(&texture, "sampler");
			const JSON* sampler =
				samplerIndex != nullptr ? &document.at("samplers").at(samplerIndex->get<size_t>()) : nullptr;
			return SamplerState{ .WrapU = MapWrap(ReadInteger(sampler, "wrapS", 10497)),
				.WrapV = MapWrap(ReadInteger(sampler, "wrapT", 10497)),
				.Filter =
					ReadInteger(sampler, "magFilter", 9729) == 9728 ? TextureFilter::Nearest : TextureFilter::Linear };
		}

		// True when product passes the checks of its type's reader (Onyx/Asset/CookedFormats.h, MaterialAsset.h);
		// never throws, so a CHECK may call it
		bool ReadsBack(const Testing::CapturedProduct& product)
		{
			if (product.Type == AssetType::Model)
				return ReadCookedModel(product.Bytes).IsOk();
			if (product.Type == AssetType::Mesh)
				return ReadCookedMesh(product.Bytes).IsOk();
			if (product.Type == AssetType::Texture)
				return ReadCookedTexture(product.Bytes).IsOk();
			if (product.Type == AssetType::Material)
			{
				const Result<JSON> document = ParseJSON(product.Bytes.GetText());
				return document.IsOk()
					&& DeserializeMaterial(document.GetValue(), "the cooked material", nullptr).IsOk();
			}
			return false;
		}

		// The Texture sub-asset indices of document: 2 × image + the color space of each (image, color space) pair
		// that a material slot uses
		std::set<uint32_t> GetUsedTextures(const JSON& document)
		{
			std::set<uint32_t> textures;
			const JSON* materials = FindMember(&document, "materials");
			if (materials == nullptr)
				return textures;
			for (const JSON& material : *materials)
			{
				for (const SlotMapping& mapping : SlotMappings)
				{
					const JSON* owner = mapping.Parent.empty() ? &material : FindMember(&material, mapping.Parent);
					const JSON* textureInfo = FindMember(owner, mapping.Name);
					if (textureInfo == nullptr)
						continue;
					const JSON& texture = document.at("textures").at(textureInfo->at("index").get<size_t>());
					if (const JSON* source = FindMember(&texture, "source"))
						textures.insert(2 * source->get<uint32_t>() + mapping.ColorSpace);
				}
			}
			return textures;
		}

		// True when a triangle primitive of document has no material, so the import adds the default material
		bool HasDefaultMaterial(const JSON& document)
		{
			for (const JSON& mesh : document.at("meshes"))
			{
				for (const JSON& primitive : mesh.at("primitives"))
				{
					const int64_t mode = ReadInteger(&primitive, "mode", 4);
					const bool isTriangles = mode >= 4 && mode <= 6;
					if (isTriangles && FindMember(&primitive, "material") == nullptr)
						return true;
				}
			}
			return false;
		}

		// A warning that a sample's import must give: its JSON Pointer and a part of its message
		struct ExpectedWarning
		{
			std::string_view Pointer = {};
			std::string_view Part = {};
		};

		// Imports the Khronos sample name with default settings (Design/Assets.md §13): the import succeeds without an
		// error diagnostic; it writes exactly one model, one mesh per glTF mesh, one material per material (and the
		// default material when a primitive has none) and one texture per (image, color space) pair that a slot uses;
		// every product reads back through its reader, each texture with stbi_info's size of its image; and the
		// warnings are exactly expectedWarnings
		void CheckSampleReadsBack(std::string_view name, std::initializer_list<ExpectedWarning> expectedWarnings = {})
		{
			const JSON document = ReadSampleJSON(name);
			const Testing::ImportCapture capture = ImportSample(name);
			REQUIRE(capture.Succeeded);
			CHECK(capture.FindDiagnostic(DiagnosticSeverity::Error) == nullptr);

			const size_t meshCount = document.at("meshes").size();
			const size_t materialCount = document.at("materials").size();
			const std::set<uint32_t> textures = GetUsedTextures(document);
			const bool hasDefaultMaterial = HasDefaultMaterial(document);
			CHECK(capture.Products.size()
				== 1 + meshCount + materialCount + textures.size() + (hasDefaultMaterial ? 1 : 0));
			CHECK(capture.FindProduct(AssetType::Model, 0) != nullptr);
			for (uint32_t mesh = 0; mesh < meshCount; ++mesh)
				CHECK(capture.FindProduct(AssetType::Mesh, mesh) != nullptr);
			for (uint32_t material = 0; material < materialCount; ++material)
				CHECK(capture.FindProduct(AssetType::Material, material) != nullptr);
			for (const uint32_t texture : textures)
				CHECK(capture.FindProduct(AssetType::Texture, texture) != nullptr);
			for (const Testing::CapturedProduct& product : capture.Products)
			{
				CAPTURE(static_cast<uint32_t>(product.Type));
				CAPTURE(product.Index);
				CHECK(ReadsBack(product));
			}

			// Every texture has its image's size, read from the file's header as the importer's check reads it
			const std::string folder = "Vendor/GltfSampleAssets/Models/" + std::string(name) + "/glTF/";
			for (const uint32_t index : textures)
			{
				CAPTURE(index);
				const JSON& image = document.at("images").at(index / 2);
				const Buffer bytes = Testing::ReadRepositoryFile(folder + image.at("uri").get<std::string>());
				int width = 0;
				int height = 0;
				int channels = 0;
				REQUIRE(stbi_info_from_memory(reinterpret_cast<const stbi_uc*>(bytes.GetBytes().data()),
							static_cast<int>(bytes.GetSize()), &width, &height, &channels)
					== 1);
				const Buffer* product = capture.FindProduct(AssetType::Texture, index);
				REQUIRE(product != nullptr);
				const TextureData texture = Testing::RequireValue(ReadCookedTexture(*product));
				CHECK(texture.Width == static_cast<uint32_t>(width));
				CHECK(texture.Height == static_cast<uint32_t>(height));
			}

			CHECK(capture.CountDiagnostics(DiagnosticSeverity::Warning) == expectedWarnings.size());
			for (const ExpectedWarning& expected : expectedWarnings)
			{
				CAPTURE(expected.Pointer);
				const AssetDiagnostic* warning =
					capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, expected.Pointer);
				REQUIRE(warning != nullptr);
				CHECK(warning->Message.find(expected.Part) != std::string::npos);
			}
		}

	}

	TEST_SUITE("Tools")
	{
		TEST_CASE("GltfSample: every TextureTransform slot's Offset, Rotation, Scale and TexCoord equal the file")
		{
			const JSON document = ReadSampleJSON("TextureTransformTest");
			const Testing::ImportCapture capture = ImportSample("TextureTransformTest");
			REQUIRE(capture.Succeeded);
			const JSON& materials = document.at("materials");
			REQUIRE(materials.size() == 9);

			size_t transformedSlots = 0;
			for (uint32_t index = 0; index < materials.size(); ++index)
			{
				const MaterialAsset material = Testing::ReadMaterialProduct(capture, index);
				const JSON& source = materials.at(index);
				for (const SlotMapping& mapping : SlotMappings)
				{
					CAPTURE(index);
					CAPTURE(mapping.Name);
					const JSON* owner = mapping.Parent.empty() ? &source : FindMember(&source, mapping.Parent);
					const JSON* textureInfo = FindMember(owner, mapping.Name);
					const TextureSlot& slot = material.*mapping.Slot;
					if (textureInfo == nullptr)
					{
						CHECK_FALSE(slot.Texture.IsValid());
						continue;
					}

					// KHR_texture_transform's defaults are the identity; its texCoord overrides the textureInfo's
					const JSON* transform = FindMember(FindMember(textureInfo, "extensions"), "KHR_texture_transform");
					transformedSlots += transform != nullptr ? 1u : 0u;
					const glm::dvec2 offset = ReadVector<2>(transform, "offset", glm::dvec2(0.0));
					const glm::dvec2 scale = ReadVector<2>(transform, "scale", glm::dvec2(1.0));
					const double rotation = transform != nullptr ? transform->value("rotation", 0.0) : 0.0;
					uint32_t texCoord = textureInfo->value("texCoord", 0u);
					if (transform != nullptr)
						texCoord = transform->value("texCoord", texCoord);

					CHECK(slot.Texture.IsValid());
					CHECK(slot.Offset == glm::vec2(offset));
					CHECK(slot.Scale == glm::vec2(scale));
					CHECK(slot.Rotation == doctest::Approx(rotation * DegreesPerRadian));
					CHECK(slot.TexCoord == (texCoord < 2 ? texCoord : 0));
				}
			}
			CHECK(transformedSlots == 6);
		}

		TEST_CASE("GltfSample: NormalTangentMirror tangents generated with Always match the supplied ones (w per "
				  "vertex, xyz within 1e-3)")
		{
			ModelImportSettings supplied;
			supplied.GenerateTangents = TangentGeneration::IfMissing;
			ModelImportSettings generated;
			generated.GenerateTangents = TangentGeneration::Always;
			const Testing::ImportCapture kept = ImportSample("NormalTangentMirrorTest", supplied);
			const Testing::ImportCapture always = ImportSample("NormalTangentMirrorTest", generated);
			REQUIRE(kept.Succeeded);
			REQUIRE(always.Succeeded);
			const MeshData expected = Testing::ReadMeshProduct(kept, 0);
			const MeshData actual = Testing::ReadMeshProduct(always, 0);

			// Both meshes keep the primitives' triangles in order, so corner c is the same glTF corner in both, however
			// the re-weld numbered its vertex
			REQUIRE(actual.Indices.size() == expected.Indices.size());
			REQUIRE_FALSE(expected.Indices.empty());
			size_t positionMismatches = 0;
			size_t handednessMismatches = 0;
			size_t directionMismatches = 0;
			for (size_t corner = 0; corner < expected.Indices.size(); ++corner)
			{
				const uint32_t expectedVertex = expected.Indices[corner];
				const uint32_t actualVertex = actual.Indices[corner];
				const glm::vec4& expectedTangent = expected.Attributes[expectedVertex].Tangent;
				const glm::vec4& actualTangent = actual.Attributes[actualVertex].Tangent;
				positionMismatches += expected.Positions[expectedVertex] != actual.Positions[actualVertex] ? 1u : 0u;
				handednessMismatches += expectedTangent.w != actualTangent.w ? 1u : 0u;
				const glm::vec3 difference = glm::abs(glm::vec3(expectedTangent) - glm::vec3(actualTangent));
				directionMismatches += glm::any(glm::greaterThan(difference, glm::vec3(1e-3f))) ? 1u : 0u;
			}
			CHECK(positionMismatches == 0);
			CHECK(handednessMismatches == 0);
			CHECK(directionMismatches == 0);
		}

		TEST_CASE("GltfSample: LightsPunctual lights import with candela, cone angles and sRGB colors")
		{
			SUBCASE("The point lights of LightsPunctualLamp")
			{
				const JSON document = ReadSampleJSON("LightsPunctualLamp");
				const Testing::ImportCapture capture = ImportSample("LightsPunctualLamp");
				REQUIRE(capture.Succeeded);
				const ModelData model = Testing::ReadModelProduct(capture);

				// Every node is a root of scene 0, in index order, so node i is model node i
				const JSON& nodes = document.at("nodes");
				const JSON& lights = document.at("extensions").at("KHR_lights_punctual").at("lights");
				REQUIRE(model.Nodes.size() == nodes.size());
				size_t lightCount = 0;
				for (size_t index = 0; index < nodes.size(); ++index)
				{
					CAPTURE(index);
					const ModelNode& node = model.Nodes[index];
					const JSON* reference =
						FindMember(FindMember(&nodes.at(index), "extensions"), "KHR_lights_punctual");
					if (reference == nullptr)
					{
						CHECK_FALSE(node.Light.has_value());
						continue;
					}
					REQUIRE(node.Light.has_value());
					const ModelLight imported = node.Light.value_or(ModelLight{});
					const JSON& light = lights.at(reference->at("light").get<size_t>());
					const double intensity = light.at("intensity").get<double>();
					CHECK(imported.Type == ModelLightType::Point);
					CHECK(imported.Intensity == doctest::Approx(intensity));
					CHECK(imported.Range == doctest::Approx(GetDefaultRange(intensity)));
					const glm::dvec3 color = ReadVector<3>(&light, "color", glm::dvec3(1.0));
					CHECK(Testing::IsNear(imported.Color, Testing::EncodeSRGB(color), 2e-6f));
					++lightCount;
				}
				CHECK(lightCount == 5);
			}
			SUBCASE("Spot, directional and clamped lights")
			{
				// LightsPunctualLamp has point lights only: a spot light within the limits, one whose outer cone
				// angle exceeds 89° (1.5707 rad), a directional light and a point light brighter than 1e7 cd
				const JSON spotCone = { { "innerConeAngle", 0.2f }, { "outerConeAngle", 0.6f } };
				const JSON wideCone = { { "innerConeAngle", 0.0f }, { "outerConeAngle", 1.5707f } };
				JSON lights = JSON::array();
				lights.push_back(JSON{ { "color", JSON::array({ 0.5f, 0.25f, 1.0f }) }, { "intensity", 500.0f },
					{ "range", 12.0f }, { "spot", spotCone }, { "type", "spot" } });
				lights.push_back(JSON{ { "intensity", 500.0f }, { "spot", wideCone }, { "type", "spot" } });
				lights.push_back(JSON{ { "intensity", 3.0f }, { "type", "directional" } });
				lights.push_back(JSON{ { "intensity", 2.0e7f }, { "range", 5.0f }, { "type", "point" } });
				constexpr uint32_t LightCount = 4;
				Testing::GltfDocument document;
				document.GetJSON()["extensionsUsed"] = JSON::array({ "KHR_lights_punctual" });
				document.GetJSON()["extensions"]["KHR_lights_punctual"]["lights"] = std::move(lights);
				for (uint32_t light = 0; light < LightCount; ++light)
				{
					const JSON extensions = { { "KHR_lights_punctual", { { "light", light } } } };
					document.AddNode(
						JSON{ { "extensions", extensions }, { "name", "Light " + std::to_string(light) } });
				}

				const GltfImporter importer{};
				const Testing::ImportCapture capture = Testing::CaptureImport(importer,
					Testing::MakeImportSource("Assets/Models/Lights.gltf", document.ToGltf(), ModelImportSettings{}));
				REQUIRE(capture.Succeeded);
				const ModelData model = Testing::ReadModelProduct(capture);
				REQUIRE(model.Nodes.size() == LightCount);
				for (const ModelNode& node : model.Nodes)
					REQUIRE(node.Light.has_value());

				const ModelLight spot = model.Nodes[0].Light.value_or(ModelLight{});
				CHECK(spot.Type == ModelLightType::Spot);
				CHECK(spot.Intensity == 500.0f);
				CHECK(spot.Range == 12.0f);
				CHECK(spot.InnerConeAngle == doctest::Approx(0.2f * DegreesPerRadian));
				CHECK(spot.OuterConeAngle == doctest::Approx(0.6f * DegreesPerRadian));
				CHECK(Testing::IsNear(spot.Color, Testing::EncodeSRGB(glm::dvec3(0.5f, 0.25f, 1.0f)), 2e-6f));

				// The outer angle clamps to 89° with a warning at the clamped field (Design/Assets.md §8); the inner
				// one stays inside [0, outer - 1]
				const ModelLight wide = model.Nodes[1].Light.value_or(ModelLight{});
				CHECK(wide.Type == ModelLightType::Spot);
				CHECK(wide.OuterConeAngle == 89.0f);
				CHECK(wide.InnerConeAngle == 0.0f);
				CHECK(wide.Range == doctest::Approx(GetDefaultRange(500.0)));
				CHECK(wide.Color == glm::vec3(1.0f, 1.0f, 1.0f));
				constexpr std::string_view WideConePointer =
					"/extensions/KHR_lights_punctual/lights/1/spot/outerConeAngle";
				CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, WideConePointer) != nullptr);

				const ModelLight directional = model.Nodes[2].Light.value_or(ModelLight{});
				CHECK(directional.Type == ModelLightType::Directional);
				CHECK(directional.Intensity == 3.0f); // lux

				// A point light's intensity clamps to Arch §10.3's 1e7 cd, with a warning at the clamped field
				const ModelLight bright = model.Nodes[3].Light.value_or(ModelLight{});
				CHECK(bright.Type == ModelLightType::Point);
				CHECK(bright.Intensity == 1.0e7f);
				CHECK(bright.Range == 5.0f);
				constexpr std::string_view BrightIntensityPointer =
					"/extensions/KHR_lights_punctual/lights/3/intensity";
				CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, BrightIntensityPointer) != nullptr);

				// Without ImportLights the nodes stay and carry no light
				ModelImportSettings settings;
				settings.ImportLights = false;
				const Testing::ImportCapture unlit = Testing::CaptureImport(
					importer, Testing::MakeImportSource("Assets/Models/Lights.gltf", document.ToGltf(), settings));
				REQUIRE(unlit.Succeeded);
				const ModelData plain = Testing::ReadModelProduct(unlit);
				REQUIRE(plain.Nodes.size() == LightCount);
				for (const ModelNode& node : plain.Nodes)
					CHECK_FALSE(node.Light.has_value());
			}
		}

		TEST_CASE("GltfSample: every material's factors, alpha mode, cutoff, sides and samplers equal the file")
		{
			// Every vendored sample against its own JSON with the spec's defaults (§3.2's Material and Texture slot
			// rows): among them AlphaBlendModeTest's OPAQUE, BLEND and MASK with cutoffs 0.25, 0.75 and the default,
			// the empty sampler of AlphaBlendModeTest and the clamped ones of MetalRoughSpheres and
			// TextureTransformTest. The case checks no texel, so it serves every image as a 1 × 1 PNG: importing the
			// seven samples' full-size images took about 9 s alone in Clang Debug and 24 s in a loaded wp gate, and
			// the cases 'GltfSample: <Model> imports without an error and every product reads back' cook them.
			constexpr std::array<std::string_view, 7> Samples = { "AlphaBlendModeTest", "EmissiveStrengthTest",
				"LightsPunctualLamp", "MetalRoughSpheres", "NormalTangentMirrorTest", "NormalTangentTest",
				"TextureTransformTest" };
			for (const std::string_view sample : Samples)
			{
				CAPTURE(sample);
				const JSON document = ReadSampleJSON(sample);
				const Testing::ImportCapture capture = ImportSampleWithTinyImages(sample);
				REQUIRE(capture.Succeeded);
				const JSON& materials = document.at("materials");
				for (uint32_t index = 0; index < materials.size(); ++index)
				{
					CAPTURE(index);
					const MaterialAsset material = Testing::ReadMaterialProduct(capture, index);
					const JSON& source = materials.at(index);
					const JSON* pbr = FindMember(&source, "pbrMetallicRoughness");
					const glm::dvec4 baseColor = ReadVector<4>(pbr, "baseColorFactor", glm::dvec4(1.0));
					const glm::dvec3 emissive = ReadVector<3>(&source, "emissiveFactor", glm::dvec3(0.0));
					const float metallic = static_cast<float>(ReadNumber(pbr, "metallicFactor", 1.0));
					const float roughness = static_cast<float>(ReadNumber(pbr, "roughnessFactor", 1.0));
					const float alphaCutoff = static_cast<float>(ReadNumber(&source, "alphaCutoff", 0.5));
					const float normalScale =
						static_cast<float>(ReadNumber(FindMember(&source, "normalTexture"), "scale", 1.0));
					const float occlusionStrength =
						static_cast<float>(ReadNumber(FindMember(&source, "occlusionTexture"), "strength", 1.0));
					const bool isDoubleSided = source.value("doubleSided", false);
					const bool isUnlit =
						FindMember(FindMember(&source, "extensions"), "KHR_materials_unlit") != nullptr;
					const std::string alphaModeName = source.value("alphaMode", std::string("OPAQUE"));
					AlphaMode alphaMode = AlphaMode::Opaque;
					if (alphaModeName == "MASK")
						alphaMode = AlphaMode::Mask;
					else if (alphaModeName == "BLEND")
						alphaMode = AlphaMode::Blend;

					CHECK(material.ShadingModel == (isUnlit ? ShadingModel::Unlit : ShadingModel::Lit));
					CHECK(Testing::IsNear(
						glm::vec3(material.BaseColor), Testing::EncodeSRGB(glm::dvec3(baseColor)), 2e-6f));
					CHECK(material.BaseColor.a == static_cast<float>(baseColor.a));
					CHECK(material.Metallic == metallic);
					CHECK(material.Roughness == roughness);
					CHECK(Testing::IsNear(material.Emissive, Testing::EncodeSRGB(emissive), 2e-6f));
					CHECK(material.NormalScale == normalScale);
					CHECK(material.OcclusionStrength == occlusionStrength);
					CHECK(material.AlphaMode == alphaMode);
					CHECK(material.AlphaCutoff == alphaCutoff);
					CHECK(material.DoubleSided == isDoubleSided);
					for (const SlotMapping& mapping : SlotMappings)
					{
						CAPTURE(mapping.Name);
						const JSON* owner = mapping.Parent.empty() ? &source : FindMember(&source, mapping.Parent);
						const JSON* textureInfo = FindMember(owner, mapping.Name);
						const TextureSlot& slot = material.*mapping.Slot;
						if (textureInfo == nullptr)
						{
							CHECK_FALSE(slot.Texture.IsValid());
							continue;
						}
						const SamplerState sampler = MapSampler(document, *textureInfo);
						CHECK(slot.Texture.IsValid());
						CHECK(slot.WrapU == sampler.WrapU);
						CHECK(slot.WrapV == sampler.WrapV);
						CHECK(slot.Filter == sampler.Filter);
					}
				}
			}
		}

		TEST_CASE("GltfSample: EmissiveStrength values match")
		{
			const JSON document = ReadSampleJSON("EmissiveStrengthTest");
			const Testing::ImportCapture capture = ImportSample("EmissiveStrengthTest");
			REQUIRE(capture.Succeeded);
			const JSON& materials = document.at("materials");
			REQUIRE(materials.size() == 6);
			for (uint32_t index = 0; index < materials.size(); ++index)
			{
				CAPTURE(index);
				const MaterialAsset material = Testing::ReadMaterialProduct(capture, index);
				const JSON& source = materials.at(index);
				const JSON* extension =
					FindMember(FindMember(&source, "extensions"), "KHR_materials_emissive_strength");
				const float strength = extension != nullptr ? extension->at("emissiveStrength").get<float>() : 1.0f;
				const glm::dvec3 emissive = ReadVector<3>(&source, "emissiveFactor", glm::dvec3(0.0));
				CHECK(material.EmissiveStrength == strength);
				CHECK(Testing::IsNear(material.Emissive, Testing::EncodeSRGB(emissive), 2e-6f));
			}
		}

		TEST_CASE("GltfImporter: cameras map yfov, ymag, znear and an absent zfar as section 3.2")
		{
			// aspectRatio and xmag are ignored: the aspect comes from the viewport (Arch §10.3)
			Testing::GltfDocument document;
			const JSON perspective = { { "aspectRatio", 1.5f }, { "yfov", 0.8f }, { "znear", 0.05f } };
			const JSON orthographic = { { "xmag", 4.0f }, { "ymag", 3.0f }, { "zfar", 50.0f }, { "znear", 0.0001f } };
			// 3.14 rad is 179.9°, beyond VerticalFieldOfView's [1, 179]
			const JSON wide = { { "yfov", 3.14f }, { "znear", 0.1f } };
			document.GetJSON()["cameras"] =
				JSON::array({ JSON{ { "perspective", perspective }, { "type", "perspective" } },
					JSON{ { "orthographic", orthographic }, { "type", "orthographic" } },
					JSON{ { "perspective", wide }, { "type", "perspective" } } });
			document.AddNode(JSON{ { "camera", 0 }, { "name", "Perspective" } });
			document.AddNode(JSON{ { "camera", 1 }, { "name", "Orthographic" } });
			document.AddNode(JSON{ { "camera", 2 }, { "name", "Wide" } });
			const GltfImporter importer{};

			const Testing::ImportCapture capture = Testing::CaptureImport(importer,
				Testing::MakeImportSource("Assets/Models/Cameras.gltf", document.ToGltf(), ModelImportSettings{}));
			REQUIRE(capture.Succeeded);
			const ModelData model = Testing::ReadModelProduct(capture);
			REQUIRE(model.Nodes.size() == 3);
			REQUIRE(model.Nodes[0].Camera.has_value());
			REQUIRE(model.Nodes[1].Camera.has_value());
			REQUIRE(model.Nodes[2].Camera.has_value());

			// yfov in degrees; no zfar is an infinite projection, which becomes 1000 m
			const ModelCamera perspectiveCamera = model.Nodes[0].Camera.value_or(ModelCamera{});
			CHECK(perspectiveCamera.Projection == CameraProjection::Perspective);
			CHECK(perspectiveCamera.VerticalFieldOfView == doctest::Approx(0.8f * DegreesPerRadian));
			CHECK(perspectiveCamera.NearClip == 0.05f);
			CHECK(perspectiveCamera.FarClip == 1000.0f);

			// OrthographicSize is the full height, 2 × ymag; NearClip is at least 0.001 m
			const ModelCamera orthographicCamera = model.Nodes[1].Camera.value_or(ModelCamera{});
			CHECK(orthographicCamera.Projection == CameraProjection::Orthographic);
			CHECK(orthographicCamera.OrthographicSize == 6.0f);
			CHECK(orthographicCamera.NearClip == doctest::Approx(0.001));
			CHECK(orthographicCamera.FarClip == 50.0f);

			// An out-of-range value clamps to CameraComponent's range with one warning at its field
			const ModelCamera wideCamera = model.Nodes[2].Camera.value_or(ModelCamera{});
			CHECK(wideCamera.VerticalFieldOfView == 179.0f);
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/cameras/2/perspective/yfov") != nullptr);
			CHECK(capture.FindDiagnosticUnder(DiagnosticSeverity::Warning, "/cameras/0") == nullptr);

			// Without ImportCameras the nodes stay and carry no camera
			ModelImportSettings settings;
			settings.ImportCameras = false;
			const Testing::ImportCapture plain = Testing::CaptureImport(
				importer, Testing::MakeImportSource("Assets/Models/Cameras.gltf", document.ToGltf(), settings));
			REQUIRE(plain.Succeeded);
			const ModelData withoutCameras = Testing::ReadModelProduct(plain);
			REQUIRE(withoutCameras.Nodes.size() == 3);
			CHECK_FALSE(withoutCameras.Nodes[0].Camera.has_value());
			CHECK_FALSE(withoutCameras.Nodes[1].Camera.has_value());
			CHECK_FALSE(withoutCameras.Nodes[2].Camera.has_value());
		}

		// One case per sample of the glTF suite (Assets.md section 13), so a failure names its sample
		TEST_CASE("GltfSample: AlphaBlendModeTest imports without an error and every product reads back")
		{
			CheckSampleReadsBack("AlphaBlendModeTest");
		}

		TEST_CASE("GltfSample: EmissiveStrengthTest imports without an error and every product reads back")
		{
			CheckSampleReadsBack("EmissiveStrengthTest");
		}

		TEST_CASE("GltfSample: LightsPunctualLamp imports without an error and every product reads back")
		{
			// Its third material uses KHR_materials_transmission, which Onyx does not implement
			CheckSampleReadsBack("LightsPunctualLamp", { { "/extensionsUsed/0", "KHR_materials_transmission" } });
		}

		TEST_CASE("GltfSample: MetalRoughSpheres imports without an error and every product reads back")
		{
			CheckSampleReadsBack("MetalRoughSpheres");
		}

		TEST_CASE("GltfSample: NormalTangentMirrorTest imports without an error and every product reads back")
		{
			CheckSampleReadsBack("NormalTangentMirrorTest");
		}

		TEST_CASE("GltfSample: NormalTangentTest imports without an error and every product reads back")
		{
			CheckSampleReadsBack("NormalTangentTest");
		}

		TEST_CASE("GltfSample: TextureTransformTest imports without an error and every product reads back")
		{
			CheckSampleReadsBack("TextureTransformTest");
		}
	}

}
