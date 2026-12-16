#include "oxpch.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Asset/EnvironmentData.h"
#include "Onyx/Asset/MaterialAsset.h"
#include "Onyx/Asset/MeshData.h"
#include "Onyx/Asset/ModelData.h"
#include "Onyx/Asset/TextureData.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Image.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/RenderTypes.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Platform/FileSystem.h"
#include "OnyxTools/Cook/AssetCooker.h"
#include "OnyxTools/Cook/CookedWriters.h"
#include "Support/GeneratedFixture.h"
#include "Support/TempDirectory.h"
#include "Support/Testing.h"
#include "Unit/Audio/AudioClipProbeFiles.h"
#include "Unit/Tools/Import/GeneratedFiles.h"
#include "Unit/Tools/Import/GltfDocument.h"
#include "Unit/Tools/Import/ImportCapture.h"
#include "Unit/Tools/Import/PNGFiles.h"
#include "Unit/Tools/Import/RadianceFiles.h"

#include <doctest/doctest.h>
#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		// The folders of Tests/Data whose files cook (Design/Assets.md §13); their Corrupt/ folders are the corpus
		constexpr std::array<std::string_view, 5> InputFolders = { "Gltf", "Textures", "HDR", "Audio", "Fonts" };

		// 1000 frames of 22,050 Hz stereo, which play ceil(1000 × 48000 / 22050) = 2177 output frames
		constexpr CookedClipInfo Clip = {
			.LengthFrames = 2177, .SourceFrames = 1000, .SourceRate = 22050, .Channels = 2
		};

		// MakeOneTriangleMesh's .oxmesh, written out from the layout of CookedFormats.h and CookedWriters.h. A change
		// to these bytes is a format change, which bumps CookedFormatVersion::Mesh.
		constexpr std::array<uint8_t, 308> OneTriangleMeshBytes = {
			// Header: "OXCK", AssetType Mesh (4), format version 1, Reserved 0
			0x4F, 0x58, 0x43, 0x4B, 0x04, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
			// Header: payload size 276 (u64), the payload's CRC-32 0xEBF266A0, Reserved 0
			0x14, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xA0, 0x66, 0xF2, 0xEB, 0x00, 0x00, 0x00, 0x00,
			// VertexCount 3, IndexCount 3, SubmeshCount 1, Reserved 0
			0x03, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
			// BoundsMin (0, 0, 0)
			0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
			// BoundsMax (1, 1, 0)
			0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x00,
			// SphereCenter (0.5, 0.5, 0), SphereRadius 0.70710677 (0x3F3504F3)
			0x00, 0x00, 0x00, 0x3F, 0x00, 0x00, 0x00, 0x3F, 0x00, 0x00, 0x00, 0x00, 0xF3, 0x04, 0x35, 0x3F,
			// Submesh: IndexOffset 0, IndexCount 3, MaterialIndex DefaultMaterialIndex, Reserved 0
			0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00,
			// Position 0 (0, 0, 0)
			0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
			// Position 1 (1, 0, 0)
			0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
			// Position 2 (0, 1, 0)
			0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x00,
			// Vertex 0: Normal (0, 0, 1)
			0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F,
			// Vertex 0: Tangent (1, 0, 0, 1)
			0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F,
			// Vertex 0: TexCoord0 (0, 0), TexCoord1 (0, 0)
			0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
			// Vertex 0: Color white (65535 × 4)
			0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
			// Vertex 1: Normal (0, 0, 1)
			0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F,
			// Vertex 1: Tangent (1, 0, 0, 1)
			0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F,
			// Vertex 1: TexCoord0 (1, 0), TexCoord1 (1, 0)
			0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x00,
			// Vertex 1: Color white (65535 × 4)
			0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
			// Vertex 2: Normal (0, 0, 1)
			0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F,
			// Vertex 2: Tangent (1, 0, 0, 1)
			0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F,
			// Vertex 2: TexCoord0 (0, 1), TexCoord1 (0, 1)
			0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F,
			// Vertex 2: Color white (65535 × 4)
			0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
			// Indices 0, 1, 2
			0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00
		};

		// The right triangle (0, 0, 0), (1, 0, 0), (0, 1, 0) facing +Z, its UVs equal to its XY in both sets, drawn
		// with the default material
		MeshData MakeOneTriangleMesh()
		{
			MeshData mesh;
			mesh.Positions = { { 0.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f } };
			mesh.Attributes.reserve(mesh.Positions.size());
			for (const glm::vec3& position : mesh.Positions)
			{
				const glm::vec2 texCoord = { position.x, position.y };
				mesh.Attributes.push_back(MeshVertexAttributes{ .Normal = { 0.0f, 0.0f, 1.0f },
					.Tangent = { 1.0f, 0.0f, 0.0f, 1.0f },
					.TexCoord0 = texCoord,
					.TexCoord1 = texCoord });
			}
			mesh.Indices = { 0, 1, 2 };
			mesh.Submeshes = { Submesh{ .IndexOffset = 0, .IndexCount = 3, .MaterialIndex = DefaultMaterialIndex } };
			mesh.BoundsMin = { 0.0f, 0.0f, 0.0f };
			mesh.BoundsMax = { 1.0f, 1.0f, 0.0f };
			mesh.SphereCenter = { 0.5f, 0.5f, 0.0f };
			mesh.SphereRadius = 0.70710677f;
			return mesh;
		}

		// Two triangles in two submeshes, the second with the default material, and every attribute set apart
		MeshData MakeTwoSubmeshMesh()
		{
			MeshData mesh;
			mesh.Positions = { { 0.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, { 1.0f, 1.0f, 0.5f } };
			mesh.Attributes.reserve(mesh.Positions.size());
			for (size_t vertex = 0; vertex < mesh.Positions.size(); ++vertex)
			{
				const glm::vec3& position = mesh.Positions[vertex];
				const auto shade = static_cast<uint16_t>(vertex * 16384);
				mesh.Attributes.push_back(MeshVertexAttributes{ .Normal = { 0.0f, 0.0f, 1.0f },
					.Tangent = { 1.0f, 0.0f, 0.0f, vertex % 2 == 0 ? 1.0f : -1.0f },
					.TexCoord0 = { position.x, position.y },
					.TexCoord1 = { position.y, position.x },
					.Color = { 65535, shade, 0, 32768 } });
			}
			mesh.Indices = { 0, 1, 2, 2, 1, 3 };
			mesh.Submeshes = { Submesh{ .IndexOffset = 0, .IndexCount = 3, .MaterialIndex = 0 },
				Submesh{ .IndexOffset = 3, .IndexCount = 3, .MaterialIndex = DefaultMaterialIndex } };
			mesh.BoundsMin = { 0.0f, 0.0f, 0.0f };
			mesh.BoundsMax = { 1.0f, 1.0f, 0.5f };
			mesh.SphereCenter = { 0.5f, 0.5f, 0.25f };
			mesh.SphereRadius = 0.75f;
			return mesh;
		}

		// Width × height texels of format with mipCount mips, byte i of the pixels being i mod 251
		TextureData MakeTexture(uint32_t width, uint32_t height, TextureFormat format, uint32_t mipCount)
		{
			uint64_t size = 0;
			for (uint32_t mip = 0; mip < mipCount; ++mip)
				size += GetMipLevelSize(width, height, format, mip);
			std::vector<std::byte> pixels(static_cast<size_t>(size));
			for (size_t index = 0; index < pixels.size(); ++index)
				pixels[index] = static_cast<std::byte>(index % 251);
			return TextureData{
				.Width = width, .Height = height, .MipCount = mipCount, .Format = format, .Pixels = Buffer::Copy(pixels)
			};
		}

		// Width × height texels whose halves are taken from halves in turn (little-endian)
		EnvironmentData MakeEnvironment(uint32_t width, uint32_t height, std::span<const uint16_t> halves)
		{
			std::vector<std::byte> pixels(size_t{ width } * height * 8);
			for (size_t index = 0; index < pixels.size() / 2; ++index)
			{
				const uint32_t half = halves[index % halves.size()];
				pixels[2 * index] = static_cast<std::byte>(half & 0xFFu);
				pixels[2 * index + 1] = static_cast<std::byte>(half >> 8u);
			}
			return EnvironmentData{ .Width = width, .Height = height, .Pixels = Buffer::Copy(pixels) };
		}

		// A root with a mesh, two materials and a spot light, and a child with an orthographic camera
		ModelData MakeModel()
		{
			ModelNode ship;
			ship.Name = "Ship";
			ship.Translation = { 1.0f, 2.0f, 3.0f };
			ship.Rotation = { 10.0f, 20.0f, 30.0f };
			ship.Scale = { 2.0f, 2.0f, 2.0f };
			ship.Mesh = AssetHandle(0x8000000000000011);
			ship.Materials = { AssetHandle(0x8000000000000021), AssetHandle(0x8000000000000022) };
			ship.Light = ModelLight{ .Type = ModelLightType::Spot,
				.Color = { 1.0f, 0.5f, 0.25f },
				.Intensity = 800.0f,
				.Range = 25.0f,
				.InnerConeAngle = 20.0f,
				.OuterConeAngle = 30.0f };
			ModelNode lookout;
			lookout.Name = "Lookout";
			lookout.Parent = 0;
			lookout.Translation = { 0.0f, 4.0f, 0.0f };
			lookout.Camera = ModelCamera{ .Projection = CameraProjection::Orthographic,
				.VerticalFieldOfView = 50.0f,
				.OrthographicSize = 12.0f,
				.NearClip = 0.5f,
				.FarClip = 400.0f };
			return ModelData{ .Name = "Harbor", .Nodes = { ship, lookout } };
		}

		// Every field away from its default, one texture slot fully set
		MaterialAsset MakeMaterial()
		{
			MaterialAsset material;
			material.BaseColor = { 0.5f, 0.25f, 1.0f, 0.75f };
			material.Metallic = 1.0f;
			material.Roughness = 0.25f;
			material.Emissive = { 0.125f, 0.25f, 0.5f };
			material.EmissiveStrength = 4.0f;
			material.NormalScale = 0.5f;
			material.OcclusionStrength = 0.75f;
			material.AlphaMode = AlphaMode::Mask;
			material.AlphaCutoff = 0.375f;
			material.DoubleSided = true;
			material.BaseColorTexture = TextureSlot{ .Texture = AssetHandle(0x8000000000000031),
				.TexCoord = 1,
				.Offset = { 0.5f, 0.25f },
				.Rotation = 90.0f,
				.Scale = { 2.0f, 4.0f },
				.WrapU = TextureWrap::ClampToEdge,
				.WrapV = TextureWrap::MirroredRepeat,
				.Filter = TextureFilter::Nearest };
			material.NormalTexture.Texture = AssetHandle(0x8000000000000032);
			return material;
		}

		MaterialAsset ReadMaterial(const Buffer& bytes)
		{
			const JSON document = Testing::RequireValue(ParseJSON(bytes.GetText(), { .SourceName = "material" }));
			return Testing::RequireValue(DeserializeMaterial(document, "material", nullptr));
		}

		bool HaveEqualBytes(const Buffer& first, const Buffer& second)
		{
			return std::ranges::equal(first.GetBytes(), second.GetBytes());
		}

		template<typename T>
		std::optional<ErrorCode> GetErrorCode(const Result<T>& result)
		{
			if (result.IsOk())
				return std::nullopt;
			return result.GetError().Code;
		}

		// Checks that two texture slots are equal field by field
		void CheckSlot(const TextureSlot& actual, const TextureSlot& expected)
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

		// Sets texel number texel of RGBA8 pixels to the low bytes of rgba
		void SetTexel(std::span<std::byte> pixels, size_t texel, const std::array<uint32_t, 4>& rgba)
		{
			for (size_t channel = 0; channel < rgba.size(); ++channel)
				pixels[texel * 4 + channel] = static_cast<std::byte>(rgba[channel] & 0xFFu);
		}

		// The verification model of Roadmap 3.2, one self-contained file: the root node Hull with the mesh Hull (a quad
		// with normals and texture coordinates) and the perspective camera Deck, and its child Lantern with the mesh
		// Lantern (a triangle) and the point light Lantern. Both meshes are drawn with the material Paint, whose base
		// color texture is an embedded 4 × 4 PNG with a KHR_texture_transform. Every number is exact in binary.
		Buffer MakeTwoNodesModel()
		{
			constexpr std::array<float, 12> HullPositions = { -0.5f, 0.0f, 0.0f, 0.5f, 0.0f, 0.0f, 0.5f, 1.0f, 0.0f,
				-0.5f, 1.0f, 0.0f };
			constexpr std::array<float, 12> HullNormals = { 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f,
				0.0f, 1.0f };
			constexpr std::array<float, 8> HullTexCoords = { 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f };
			constexpr std::array<uint32_t, 6> HullIndices = { 0, 1, 2, 0, 2, 3 };
			constexpr std::array<float, 9> LanternPositions = { -0.25f, 0.0f, 0.0f, 0.25f, 0.0f, 0.0f, 0.0f, 0.5f,
				0.0f };
			constexpr std::array<uint32_t, 3> LanternIndices = { 0, 1, 2 };

			// The checker: two colors in alternate texels
			Image checker(4, 4, ImageFormat::RGBA8);
			for (uint32_t texel = 0; texel < 16; ++texel)
			{
				const bool isDark = ((texel % 4 + texel / 4) & 1u) != 0;
				SetTexel(checker.GetPixels(), texel,
					isDark ? std::array<uint32_t, 4>{ 48, 64, 96, 255 }
						   : std::array<uint32_t, 4>{ 224, 208, 176, 255 });
			}
			const Buffer png = Testing::RequireValue(checker.EncodePNG());

			Testing::GltfDocument document;
			document.Add("images",
				JSON{ { "name", "Checker" },
					{ "uri", "data:image/png;base64," + Testing::GltfDocument::EncodeBase64(png.GetBytes()) } });
			// NEAREST filtering and CLAMP_TO_EDGE wrapping
			document.Add("samplers",
				JSON{ { "magFilter", 9728 }, { "minFilter", 9728 }, { "wrapS", 33071 }, { "wrapT", 33071 } });
			document.Add("textures", JSON{ { "sampler", 0 }, { "source", 0 } });
			const JSON transform = { { "offset", JSON::array({ 0.25, 0.5 }) }, { "rotation", 0.5 },
				{ "scale", JSON::array({ 2.0, 2.0 }) } };
			document.Add("materials",
				JSON{ { "name", "Paint" },
					{ "pbrMetallicRoughness",
						JSON{ { "baseColorFactor", JSON::array({ 1.0, 0.75, 0.5, 1.0 }) },
							{ "baseColorTexture",
								JSON{ { "extensions", JSON{ { "KHR_texture_transform", transform } } },
									{ "index", 0 } } },
							{ "metallicFactor", 0.0 }, { "roughnessFactor", 0.5 } } } });

			// One statement per accessor, so their indices never depend on an evaluation order
			const uint32_t hullPositions = document.AddFloatAccessor(HullPositions, "VEC3");
			const uint32_t hullNormals = document.AddFloatAccessor(HullNormals, "VEC3");
			const uint32_t hullTexCoords = document.AddFloatAccessor(HullTexCoords, "VEC2");
			const uint32_t hullIndices = document.AddIndexAccessor(HullIndices);
			JSON hull = Testing::GltfDocument::MakePrimitive(
				JSON{ { "NORMAL", hullNormals }, { "POSITION", hullPositions }, { "TEXCOORD_0", hullTexCoords } },
				hullIndices);
			hull["material"] = 0;
			const uint32_t hullMesh = document.AddMesh(std::move(hull), "Hull");
			const uint32_t lanternPositions = document.AddFloatAccessor(LanternPositions, "VEC3");
			const uint32_t lanternIndices = document.AddIndexAccessor(LanternIndices);
			JSON lantern =
				Testing::GltfDocument::MakePrimitive(JSON{ { "POSITION", lanternPositions } }, lanternIndices);
			lantern["material"] = 0;
			const uint32_t lanternMesh = document.AddMesh(std::move(lantern), "Lantern");

			document.Add("cameras",
				JSON{ { "name", "Deck" },
					{ "perspective",
						JSON{ { "aspectRatio", 1.5 }, { "yfov", 0.75 }, { "zfar", 128.0 }, { "znear", 0.125 } } },
					{ "type", "perspective" } });
			JSON& root = document.GetJSON();
			root["extensionsUsed"] = JSON::array({ "KHR_lights_punctual", "KHR_texture_transform" });
			root["extensions"]["KHR_lights_punctual"]["lights"] =
				JSON::array({ JSON{ { "color", JSON::array({ 1.0, 0.875, 0.75 }) }, { "intensity", 20.0 },
					{ "name", "Lantern" }, { "range", 16.0 }, { "type", "point" } } });
			const uint32_t hullNode =
				document.AddNode(JSON{ { "camera", 0 }, { "mesh", hullMesh }, { "name", "Hull" } });
			const uint32_t lanternNode = document.AddNode(
				JSON{ { "extensions", JSON{ { "KHR_lights_punctual", JSON{ { "light", 0 } } } } },
					{ "mesh", lanternMesh }, { "name", "Lantern" }, { "translation", JSON::array({ 0.0, 2.0, 0.0 }) } },
				false);
			root["nodes"][hullNode]["children"] = JSON::array({ lanternNode });
			return document.ToGltf();
		}

		// A one-mesh model: a right triangle facing +Z with normals, drawn with the material named materialName
		Testing::GltfDocument MakeTriangleModel(std::string_view meshName, std::string_view materialName)
		{
			constexpr std::array<float, 9> Positions = { 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f };
			constexpr std::array<float, 9> Normals = { 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f };
			constexpr std::array<uint32_t, 3> Indices = { 0, 1, 2 };
			Testing::GltfDocument document;
			document.Add("materials",
				JSON{ { "name", std::string(materialName) },
					{ "pbrMetallicRoughness", JSON{ { "baseColorFactor", JSON::array({ 0.25, 0.5, 0.75, 1.0 }) } } } });
			const uint32_t positions = document.AddFloatAccessor(Positions, "VEC3");
			const uint32_t normals = document.AddFloatAccessor(Normals, "VEC3");
			const uint32_t indices = document.AddIndexAccessor(Indices);
			JSON primitive =
				Testing::GltfDocument::MakePrimitive(JSON{ { "NORMAL", normals }, { "POSITION", positions } }, indices);
			primitive["material"] = 0;
			const uint32_t mesh = document.AddMesh(std::move(primitive), meshName);
			document.AddNode(JSON{ { "mesh", mesh }, { "name", std::string(meshName) } });
			return document;
		}

		// Gltf/: the verification model TwoNodes.gltf, the binary Triangle.glb, and External.gltf, whose buffer is the
		// file External.bin beside it
		std::vector<Testing::GeneratedFile> MakeModelFiles()
		{
			const Testing::GltfDocument triangle = MakeTriangleModel("Triangle", "Paint");
			const Testing::GltfDocument external = MakeTriangleModel("Plank", "Wood");
			std::vector<Testing::GeneratedFile> files;
			files.push_back({ .Path = "Tests/Data/Gltf/TwoNodes.gltf", .Bytes = MakeTwoNodesModel() });
			files.push_back({ .Path = "Tests/Data/Gltf/Triangle.glb", .Bytes = triangle.ToGlb() });
			files.push_back({ .Path = "Tests/Data/Gltf/External.gltf", .Bytes = external.ToGltf("External.bin") });
			files.push_back({ .Path = "Tests/Data/Gltf/External.bin", .Bytes = Buffer::Copy(external.GetBinary()) });
			return files;
		}

		// Textures/: Checker.png, 8 × 8 RGBA8 through Image::EncodePNG, and Gradient16.png, an 8 × 4 RGB PNG of 16-bit
		// samples built by hand, since stb_image_write writes 8-bit samples only
		std::vector<Testing::GeneratedFile> MakeTextureFiles()
		{
			Image image(8, 8, ImageFormat::RGBA8);
			for (uint32_t texel = 0; texel < 64; ++texel)
			{
				const uint32_t x = texel % 8;
				const uint32_t y = texel / 8;
				SetTexel(image.GetPixels(), texel,
					{ x * 32 + 16, y * 32 + 16, ((x ^ y) & 1u) != 0 ? 224u : 32u, 255 - 8 * (x + y) });
			}
			std::vector<uint8_t> scanlines;
			for (uint32_t y = 0; y < 4; ++y)
			{
				scanlines.push_back(0); // Filter type None
				for (uint32_t x = 0; x < 8; ++x)
				{
					for (const uint32_t sample : { x * 9362u, y * 21845u, 65535u - x * 4681u })
					{
						scanlines.push_back(static_cast<uint8_t>(sample >> 8u));
						scanlines.push_back(static_cast<uint8_t>(sample & 0xFFu));
					}
				}
			}
			std::vector<Testing::GeneratedFile> files;
			files.push_back(
				{ .Path = "Tests/Data/Textures/Checker.png", .Bytes = Testing::RequireValue(image.EncodePNG()) });
			files.push_back({ .Path = "Tests/Data/Textures/Gradient16.png",
				.Bytes = Testing::MakePNGFile(8, 4, 16, 2, std::span<const uint8_t>(scanlines)) });
			return files;
		}

	}

	TEST_SUITE("Tools")
	{
		TEST_CASE("Cook: two cooks of every T/Data input are byte-identical")
		{
			// Every source that the importers read, its glTF dependencies beside it, cooked twice into two directories
			const Testing::TempDirectory directory;
			size_t sourceCount = 0;
			for (const std::string_view folder : InputFolders)
			{
				const std::string inputDirectory =
					JoinPath(Testing::GetRepositoryDirectory(), "Tests/Data/" + std::string(folder));
				const Result<std::vector<DirectoryEntry>> entries = FileSystem::ListDirectory(inputDirectory, true);
				REQUIRE(entries.IsOk());
				for (const DirectoryEntry& entry : entries.GetValue())
				{
					const AssetType type = GetAssetTypeForPath(entry.Path);
					if (entry.Type != FileType::File || type == AssetType::Other || entry.Path.starts_with("Corrupt/"))
						continue;
					CAPTURE(entry.Path);
					++sourceCount;
					const ImportSource source = Testing::RequireValue(ReadImportSource(
						JoinPath(inputDirectory, entry.Path), "Assets/" + std::string(folder) + "/" + entry.Path, type,
						Testing::ImportSourceHandle, GetDefaultImportSettings(type)));
					std::array<CookOutput, 2> cooks;
					for (size_t cook = 0; cook < cooks.size(); ++cook)
					{
						const std::string outputDirectory =
							JoinPath(directory.GetPath(), std::to_string(sourceCount) + "/" + (cook == 0 ? "A" : "B"));
						REQUIRE(FileSystem::CreateDirectories(outputDirectory).IsOk());
						cooks[cook] = CookSource(type, source, {}, outputDirectory, {});
					}

					// Every committed input cooks; the negative fixtures live in the Corrupt/ folders
					std::string diagnostics;
					for (const AssetDiagnostic& diagnostic : cooks[0].Diagnostics)
						diagnostics += diagnostic.Pointer + ": " + diagnostic.Message + "\n";
					INFO(diagnostics);
					CHECK(cooks[0].Succeeded);
					CHECK(cooks[0].Succeeded == cooks[1].Succeeded);
					REQUIRE(cooks[0].Diagnostics.size() == cooks[1].Diagnostics.size());
					for (size_t index = 0; index < cooks[0].Diagnostics.size(); ++index)
					{
						CHECK(cooks[0].Diagnostics[index].Severity == cooks[1].Diagnostics[index].Severity);
						CHECK(cooks[0].Diagnostics[index].Pointer == cooks[1].Diagnostics[index].Pointer);
						CHECK(cooks[0].Diagnostics[index].Message == cooks[1].Diagnostics[index].Message);
					}
					REQUIRE(cooks[0].Products.size() == cooks[1].Products.size());
					for (size_t index = 0; index < cooks[0].Products.size(); ++index)
					{
						const CookedProduct& first = cooks[0].Products[index];
						const CookedProduct& second = cooks[1].Products[index];
						CAPTURE(index);
						CHECK(first.Type == second.Type);
						CHECK(first.Index == second.Index);
						CHECK(first.Name == second.Name);
						CHECK(first.Handle == second.Handle);
						CHECK(first.Key == second.Key);
						const Buffer firstBytes = Testing::RequireValue(FileSystem::ReadFile(first.File));
						const Buffer secondBytes = Testing::RequireValue(FileSystem::ReadFile(second.File));
						CHECK(HaveEqualBytes(firstBytes, secondBytes));
					}
				}
			}
			CHECK(sourceCount > 0);
		}

		TEST_CASE(
			"Cook: T/Data/Gltf/ holds the generated TwoNodes.gltf, Triangle.glb and External.gltf with its buffer")
		{
			const std::vector<Testing::GeneratedFile> files = MakeModelFiles();
			Testing::CheckGeneratedFiles(files);
		}

		TEST_CASE("Cook: T/Data/Textures/ holds the generated 8-bit and 16-bit PNG images")
		{
			const std::vector<Testing::GeneratedFile> files = MakeTextureFiles();
			Testing::CheckGeneratedFiles(files);
		}

		TEST_CASE("Cook: T/Data/HDR/ holds the generated ASCII-pixel Gradient.hdr")
		{
			// 16 × 8 texels: the 2:1 aspect of an equirectangular environment
			const std::string text = Testing::MakeRadianceHeader("-Y 8 +X 16") + Testing::MakeASCIIScanlines(16, 8);
			const Buffer hdr = Buffer::Copy(std::string_view(text));
			CHECK(Testing::CheckGeneratedFixture("Tests/Data/HDR/Gradient.hdr", hdr.GetBytes()));
		}

		TEST_CASE("Cook: T/Data/Audio/ holds the generated Tone.wav")
		{
			// 10 ms of 48 kHz mono 16-bit PCM
			const Buffer wav = Testing::MakeWavFile(1, 48000, 480);
			CHECK(Testing::CheckGeneratedFixture("Tests/Data/Audio/Tone.wav", wav.GetBytes()));
		}

		TEST_CASE("CookedWriters: each format round-trips through its reader")
		{
			// Write, read and write again: the reader returns every written field and the second bytes equal the first
			SUBCASE("Mesh")
			{
				const MeshData mesh = MakeTwoSubmeshMesh();
				const Buffer written = Testing::RequireValue(WriteCookedMesh(mesh));
				// 32-byte header, 56 + 16 per submesh + 64 per vertex + 4 per index
				CHECK(written.GetSize() == 32 + 56 + 16 * 2 + 64 * 4 + 4 * 6);
				const MeshData read = Testing::RequireValue(ReadCookedMesh(written));
				CHECK(read.Positions == mesh.Positions);
				REQUIRE(read.Attributes.size() == mesh.Attributes.size());
				for (size_t vertex = 0; vertex < mesh.Attributes.size(); ++vertex)
				{
					CAPTURE(vertex);
					CHECK(read.Attributes[vertex].Normal == mesh.Attributes[vertex].Normal);
					CHECK(read.Attributes[vertex].Tangent == mesh.Attributes[vertex].Tangent);
					CHECK(read.Attributes[vertex].TexCoord0 == mesh.Attributes[vertex].TexCoord0);
					CHECK(read.Attributes[vertex].TexCoord1 == mesh.Attributes[vertex].TexCoord1);
					CHECK(read.Attributes[vertex].Color == mesh.Attributes[vertex].Color);
				}
				CHECK(read.Indices == mesh.Indices);
				REQUIRE(read.Submeshes.size() == mesh.Submeshes.size());
				for (size_t index = 0; index < mesh.Submeshes.size(); ++index)
				{
					CAPTURE(index);
					CHECK(read.Submeshes[index].IndexOffset == mesh.Submeshes[index].IndexOffset);
					CHECK(read.Submeshes[index].IndexCount == mesh.Submeshes[index].IndexCount);
					CHECK(read.Submeshes[index].MaterialIndex == mesh.Submeshes[index].MaterialIndex);
				}
				CHECK(read.BoundsMin == mesh.BoundsMin);
				CHECK(read.BoundsMax == mesh.BoundsMax);
				CHECK(read.SphereCenter == mesh.SphereCenter);
				CHECK(read.SphereRadius == mesh.SphereRadius);
				const Buffer rewritten = Testing::RequireValue(WriteCookedMesh(read));
				CHECK(HaveEqualBytes(rewritten, written));
			}
			SUBCASE("Texture")
			{
				// RGBA8SRGB 3 × 2 with its full chain (3 × 2 and 1 × 1), RGBA16UNORM 2 × 2 with one mip
				const std::array<TextureData, 2> textures = { MakeTexture(3, 2, TextureFormat::RGBA8SRGB, 2),
					MakeTexture(2, 2, TextureFormat::RGBA16UNORM, 1) };
				for (const TextureData& texture : textures)
				{
					CAPTURE(texture.Width);
					const Buffer written = Testing::RequireValue(WriteCookedTexture(texture));
					CHECK(written.GetSize() == 32 + 16 + texture.Pixels.GetSize());
					const TextureData read = Testing::RequireValue(ReadCookedTexture(written));
					CHECK(read.Width == texture.Width);
					CHECK(read.Height == texture.Height);
					CHECK(read.MipCount == texture.MipCount);
					CHECK(read.Format == texture.Format);
					CHECK(HaveEqualBytes(read.Pixels, texture.Pixels));
					const Buffer rewritten = Testing::RequireValue(WriteCookedTexture(read));
					CHECK(HaveEqualBytes(rewritten, written));
				}
			}
			SUBCASE("Environment")
			{
				// Zero, one, the largest half, a half, a quarter and the smallest subnormal
				constexpr std::array<uint16_t, 8> Halves = { 0x0000, 0x3C00, 0x7BFF, 0x3C00, 0x3800, 0x3400, 0x0001,
					0x3C00 };
				const EnvironmentData environment = MakeEnvironment(4, 2, Halves);
				const Buffer written = Testing::RequireValue(WriteCookedEnvironment(environment));
				CHECK(written.GetSize() == 32 + 16 + 4 * 2 * 8);
				const EnvironmentData read = Testing::RequireValue(ReadCookedEnvironment(written));
				CHECK(read.Width == 4);
				CHECK(read.Height == 2);
				CHECK(HaveEqualBytes(read.Pixels, environment.Pixels));
				const Buffer rewritten = Testing::RequireValue(WriteCookedEnvironment(read));
				CHECK(HaveEqualBytes(rewritten, written));
			}
			SUBCASE("Model")
			{
				const ModelData model = MakeModel();
				const Buffer written = Testing::RequireValue(WriteCookedModel(model));
				const ModelData read = Testing::RequireValue(ReadCookedModel(written));
				CHECK(read.Name == model.Name);
				REQUIRE(read.Nodes.size() == model.Nodes.size());
				for (size_t index = 0; index < model.Nodes.size(); ++index)
				{
					CAPTURE(index);
					const ModelNode& actual = read.Nodes[index];
					const ModelNode& expected = model.Nodes[index];
					CHECK(actual.Name == expected.Name);
					CHECK(actual.Parent == expected.Parent);
					CHECK(actual.Translation == expected.Translation);
					CHECK(actual.Rotation == expected.Rotation);
					CHECK(actual.Scale == expected.Scale);
					CHECK(actual.Mesh == expected.Mesh);
					CHECK(actual.Materials == expected.Materials);
					REQUIRE(actual.Light.has_value() == expected.Light.has_value());
					const ModelLight actualLight = actual.Light.value_or(ModelLight{});
					const ModelLight expectedLight = expected.Light.value_or(ModelLight{});
					CHECK(actualLight.Type == expectedLight.Type);
					CHECK(actualLight.Color == expectedLight.Color);
					CHECK(actualLight.Intensity == expectedLight.Intensity);
					CHECK(actualLight.Range == expectedLight.Range);
					CHECK(actualLight.InnerConeAngle == expectedLight.InnerConeAngle);
					CHECK(actualLight.OuterConeAngle == expectedLight.OuterConeAngle);
					REQUIRE(actual.Camera.has_value() == expected.Camera.has_value());
					const ModelCamera actualCamera = actual.Camera.value_or(ModelCamera{});
					const ModelCamera expectedCamera = expected.Camera.value_or(ModelCamera{});
					CHECK(actualCamera.Projection == expectedCamera.Projection);
					CHECK(actualCamera.VerticalFieldOfView == expectedCamera.VerticalFieldOfView);
					CHECK(actualCamera.OrthographicSize == expectedCamera.OrthographicSize);
					CHECK(actualCamera.NearClip == expectedCamera.NearClip);
					CHECK(actualCamera.FarClip == expectedCamera.FarClip);
				}
				const Buffer rewritten = Testing::RequireValue(WriteCookedModel(read));
				CHECK(HaveEqualBytes(rewritten, written));
			}
			SUBCASE("Material")
			{
				const MaterialAsset material = MakeMaterial();
				const Buffer written = Testing::RequireValue(WriteCookedMaterial(material));
				const MaterialAsset read = ReadMaterial(written);
				CHECK(read.ShadingModel == material.ShadingModel);
				CHECK(read.BaseColor == material.BaseColor);
				CHECK(read.Metallic == material.Metallic);
				CHECK(read.Roughness == material.Roughness);
				CHECK(read.Emissive == material.Emissive);
				CHECK(read.EmissiveStrength == material.EmissiveStrength);
				CHECK(read.NormalScale == material.NormalScale);
				CHECK(read.OcclusionStrength == material.OcclusionStrength);
				CHECK(read.AlphaMode == material.AlphaMode);
				CHECK(read.AlphaCutoff == material.AlphaCutoff);
				CHECK(read.DoubleSided == material.DoubleSided);
				CheckSlot(read.BaseColorTexture, material.BaseColorTexture);
				CheckSlot(read.EmissiveTexture, material.EmissiveTexture);
				CheckSlot(read.MetallicRoughnessTexture, material.MetallicRoughnessTexture);
				CheckSlot(read.OcclusionTexture, material.OcclusionTexture);
				CheckSlot(read.NormalTexture, material.NormalTexture);
				const Buffer rewritten = Testing::RequireValue(WriteCookedMaterial(read));
				CHECK(HaveEqualBytes(rewritten, written));
			}
			SUBCASE("Clip info")
			{
				const CookedClipInfo clipInfo = Clip;
				const Buffer written = Testing::RequireValue(WriteCookedClipInfo(clipInfo));
				CHECK(written.GetSize() == 32 + 24);
				const CookedClipInfo read = Testing::RequireValue(ReadCookedClipInfo(written));
				CHECK(read.LengthFrames == clipInfo.LengthFrames);
				CHECK(read.SourceFrames == clipInfo.SourceFrames);
				CHECK(read.SourceRate == clipInfo.SourceRate);
				CHECK(read.Channels == clipInfo.Channels);
				const Buffer rewritten = Testing::RequireValue(WriteCookedClipInfo(read));
				CHECK(HaveEqualBytes(rewritten, written));
			}
		}

		TEST_CASE("CookedWriters: a one-triangle mesh equals its golden bytes")
		{
			const Buffer written = Testing::RequireValue(WriteCookedMesh(MakeOneTriangleMesh()));
			CHECK(std::ranges::equal(written.GetBytes(), std::as_bytes(std::span(OneTriangleMeshBytes))));
		}

		TEST_CASE("CookedWriters: data that its reader would refuse is InvalidArgument")
		{
			// A writer validates what it writes, so a cook never publishes an entry that every load would refuse
			std::optional<ErrorCode> code;
			SUBCASE("A mesh index at the vertex count")
			{
				MeshData mesh = MakeOneTriangleMesh();
				mesh.Indices[2] = 3;
				code = GetErrorCode(WriteCookedMesh(mesh));
			}
			SUBCASE("A mesh index count that is no multiple of 3")
			{
				MeshData mesh = MakeOneTriangleMesh();
				mesh.Indices.push_back(0);
				code = GetErrorCode(WriteCookedMesh(mesh));
			}
			SUBCASE("A submesh beyond the indices")
			{
				MeshData mesh = MakeOneTriangleMesh();
				mesh.Submeshes[0].IndexCount = 6;
				code = GetErrorCode(WriteCookedMesh(mesh));
			}
			SUBCASE("A mesh attribute stream of another length")
			{
				MeshData mesh = MakeOneTriangleMesh();
				mesh.Attributes.pop_back();
				code = GetErrorCode(WriteCookedMesh(mesh));
			}
			SUBCASE("A NaN position")
			{
				MeshData mesh = MakeOneTriangleMesh();
				mesh.Positions[1].y = std::numeric_limits<float>::quiet_NaN();
				code = GetErrorCode(WriteCookedMesh(mesh));
			}
			SUBCASE("A texture without mips")
			{
				code = GetErrorCode(WriteCookedTexture(MakeTexture(3, 2, TextureFormat::RGBA8UNORM, 0)));
			}
			SUBCASE("A texture with more mips than its full chain")
			{
				code = GetErrorCode(WriteCookedTexture(MakeTexture(3, 2, TextureFormat::RGBA8UNORM, 3)));
			}
			SUBCASE("Texture pixels of another size")
			{
				TextureData texture = MakeTexture(3, 2, TextureFormat::RGBA8UNORM, 1);
				texture.Pixels = Buffer::Copy(texture.Pixels.GetBytes().first(texture.Pixels.GetSize() - 1));
				code = GetErrorCode(WriteCookedTexture(texture));
			}
			SUBCASE("An infinite environment half")
			{
				constexpr std::array<uint16_t, 4> Halves = { 0x3C00, 0x7C00, 0x3C00, 0x3C00 };
				code = GetErrorCode(WriteCookedEnvironment(MakeEnvironment(2, 1, Halves)));
			}
			SUBCASE("Environment pixels of another size")
			{
				constexpr std::array<uint16_t, 1> Halves = { 0x3C00 };
				EnvironmentData environment = MakeEnvironment(2, 1, Halves);
				environment.Height = 2;
				code = GetErrorCode(WriteCookedEnvironment(environment));
			}
			SUBCASE("A node whose parent comes after it")
			{
				ModelData model = MakeModel();
				model.Nodes[0].Parent = 1;
				model.Nodes[1].Parent.reset();
				code = GetErrorCode(WriteCookedModel(model));
			}
			SUBCASE("A non-finite node translation")
			{
				ModelData model = MakeModel();
				model.Nodes[1].Translation.x = std::numeric_limits<float>::infinity();
				code = GetErrorCode(WriteCookedModel(model));
			}
			SUBCASE("A material roughness above 1")
			{
				MaterialAsset material = MakeMaterial();
				material.Roughness = 1.5f;
				const Result<Buffer> written = WriteCookedMaterial(material);
				code = GetErrorCode(written);
				const std::string pointer = written.IsOk() ? std::string() : written.GetError().Pointer;
				CHECK(pointer == "/Roughness");
			}
			SUBCASE("A clip length that does not follow from its source")
			{
				CookedClipInfo clipInfo = Clip;
				clipInfo.LengthFrames = 2178;
				code = GetErrorCode(WriteCookedClipInfo(clipInfo));
			}
			SUBCASE("A clip without channels")
			{
				CookedClipInfo clipInfo = Clip;
				clipInfo.Channels = 0;
				code = GetErrorCode(WriteCookedClipInfo(clipInfo));
			}

			CHECK(code == ErrorCode::InvalidArgument);
		}
	}

}
