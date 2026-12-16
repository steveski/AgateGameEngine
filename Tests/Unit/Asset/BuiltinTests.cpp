#include "oxpch.h"

#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetReference.h"
#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/BuiltinAssets.h"
#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Asset/MaterialAsset.h"
#include "Onyx/Asset/MeshData.h"
#include "Onyx/Asset/TextureData.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Scene/Components.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>
#include <glm/glm.hpp>
#include <mikktspace.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <set>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace Onyx {

	namespace {

		struct BuiltinRow
		{
			AssetHandle Handle = {};
			AssetType Type = AssetType::None;
			std::string_view Path = {};
		};

		// Design/Assets.md §8's table
		constexpr std::array BuiltinRows = {
			BuiltinRow{ BuiltinAssets::CubeMesh, AssetType::Mesh, "Builtin/Meshes/Cube" },
			BuiltinRow{ BuiltinAssets::SphereMesh, AssetType::Mesh, "Builtin/Meshes/Sphere" },
			BuiltinRow{ BuiltinAssets::PlaneMesh, AssetType::Mesh, "Builtin/Meshes/Plane" },
			BuiltinRow{ BuiltinAssets::CapsuleMesh, AssetType::Mesh, "Builtin/Meshes/Capsule" },
			BuiltinRow{ BuiltinAssets::CylinderMesh, AssetType::Mesh, "Builtin/Meshes/Cylinder" },
			BuiltinRow{ BuiltinAssets::DefaultMaterial, AssetType::Material, "Builtin/Materials/Default" },
			BuiltinRow{ BuiltinAssets::WhiteMaterial, AssetType::Material, "Builtin/Materials/White" },
			BuiltinRow{ BuiltinAssets::BlackMaterial, AssetType::Material, "Builtin/Materials/Black" },
			BuiltinRow{ BuiltinAssets::GrayMaterial, AssetType::Material, "Builtin/Materials/Gray" },
			BuiltinRow{ BuiltinAssets::RedMaterial, AssetType::Material, "Builtin/Materials/Red" },
			BuiltinRow{ BuiltinAssets::GreenMaterial, AssetType::Material, "Builtin/Materials/Green" },
			BuiltinRow{ BuiltinAssets::BlueMaterial, AssetType::Material, "Builtin/Materials/Blue" },
			BuiltinRow{ BuiltinAssets::YellowMaterial, AssetType::Material, "Builtin/Materials/Yellow" },
			BuiltinRow{ BuiltinAssets::OrangeMaterial, AssetType::Material, "Builtin/Materials/Orange" },
			BuiltinRow{ BuiltinAssets::PurpleMaterial, AssetType::Material, "Builtin/Materials/Purple" },
			BuiltinRow{ BuiltinAssets::WhiteTexture, AssetType::Texture, "Builtin/Textures/White" },
			BuiltinRow{ BuiltinAssets::BlackTexture, AssetType::Texture, "Builtin/Textures/Black" },
			BuiltinRow{ BuiltinAssets::FlatNormalTexture, AssetType::Texture, "Builtin/Textures/FlatNormal" },
			BuiltinRow{ BuiltinAssets::CheckerTexture, AssetType::Texture, "Builtin/Textures/Checker" },
			BuiltinRow{ BuiltinAssets::StudioEnvironment, AssetType::Environment, "Builtin/Environments/Studio" },
			BuiltinRow{ BuiltinAssets::OutdoorEnvironment, AssetType::Environment, "Builtin/Environments/Outdoor" },
			BuiltinRow{ BuiltinAssets::DefaultFont, AssetType::Font, "Builtin/Fonts/Default" },
			BuiltinRow{ BuiltinAssets::MonoFont, AssetType::Font, "Builtin/Fonts/Mono" },
		};

		struct MaterialColorRow
		{
			AssetHandle Material = {};
			uint32_t Color = 0; // 0xRRGGBB, sRGB
		};

		constexpr std::array MaterialColors = {
			MaterialColorRow{ BuiltinAssets::DefaultMaterial, 0xCCCCCC },
			MaterialColorRow{ BuiltinAssets::WhiteMaterial, 0xFFFFFF },
			MaterialColorRow{ BuiltinAssets::BlackMaterial, 0x000000 },
			MaterialColorRow{ BuiltinAssets::GrayMaterial, 0x808080 },
			MaterialColorRow{ BuiltinAssets::RedMaterial, 0xE53935 },
			MaterialColorRow{ BuiltinAssets::GreenMaterial, 0x43A047 },
			MaterialColorRow{ BuiltinAssets::BlueMaterial, 0x1E88E5 },
			MaterialColorRow{ BuiltinAssets::YellowMaterial, 0xFDD835 },
			MaterialColorRow{ BuiltinAssets::OrangeMaterial, 0xFB8C00 },
			MaterialColorRow{ BuiltinAssets::PurpleMaterial, 0x8E24AA },
		};

		constexpr std::array MeshHandles = { BuiltinAssets::CubeMesh, BuiltinAssets::SphereMesh,
			BuiltinAssets::PlaneMesh, BuiltinAssets::CapsuleMesh, BuiltinAssets::CylinderMesh };

		bool IsNear(const glm::vec3& a, const glm::vec3& b, float tolerance = 1e-5f)
		{
			return glm::all(glm::lessThanEqual(glm::abs(a - b), glm::vec3(tolerance)));
		}

		// The rules of every built-in mesh (§4 mesh rules, §8): one submesh over all indices with the default
		// material, triangles within range, unit normals, UVs in [0, 1], TexCoord1 = TexCoord0, white, and bounds
		// that are the positions' AABB and a sphere around its center through the farthest vertex
		void CheckCommonGeometry(const MeshData& mesh)
		{
			REQUIRE(mesh.Attributes.size() == mesh.Positions.size());
			REQUIRE(mesh.Indices.size() % 3 == 0);
			REQUIRE(mesh.Submeshes.size() == 1);
			CHECK(mesh.Submeshes[0].IndexOffset == 0);
			CHECK(mesh.Submeshes[0].IndexCount == mesh.Indices.size());
			CHECK(mesh.Submeshes[0].MaterialIndex == DefaultMaterialIndex);
			CHECK(std::ranges::all_of(mesh.Indices, [&](uint32_t index) { return index < mesh.Positions.size(); }));

			glm::vec3 boundsMin(std::numeric_limits<float>::max());
			glm::vec3 boundsMax(std::numeric_limits<float>::lowest());
			size_t badAttributes = 0;
			for (size_t vertex = 0; vertex < mesh.Positions.size(); ++vertex)
			{
				boundsMin = glm::min(boundsMin, mesh.Positions[vertex]);
				boundsMax = glm::max(boundsMax, mesh.Positions[vertex]);
				const MeshVertexAttributes& attributes = mesh.Attributes[vertex];
				const bool isValid = std::abs(glm::length(attributes.Normal) - 1.0f) < 1e-5f
					&& glm::all(glm::greaterThanEqual(attributes.TexCoord0, glm::vec2(0.0f)))
					&& glm::all(glm::lessThanEqual(attributes.TexCoord0, glm::vec2(1.0f)))
					&& attributes.TexCoord1 == attributes.TexCoord0
					&& attributes.Color == glm::u16vec4(65535, 65535, 65535, 65535);
				if (!isValid)
					++badAttributes;
			}
			CHECK(badAttributes == 0);
			CHECK(mesh.BoundsMin == boundsMin);
			CHECK(mesh.BoundsMax == boundsMax);
			const glm::vec3 center = (boundsMin + boundsMax) * 0.5f;
			CHECK(mesh.SphereCenter == center);
			float radius = 0.0f;
			for (const glm::vec3& position : mesh.Positions)
				radius = std::max(radius, glm::length(position - center));
			CHECK(mesh.SphereRadius == doctest::Approx(radius).epsilon(1e-6));
		}

		// The vertices with a degenerate UV mapping: those that share their position and normal with a vertex of
		// another TexCoord0, as at a pole or along a seam. MikkTSpace sees only one side's triangles there, so its
		// tangent is no reference for them (Design/Assets.md §13).
		std::set<size_t> FindDegenerateUVVertices(const MeshData& mesh)
		{
			std::set<size_t> vertices;
			for (size_t first = 0; first < mesh.Positions.size(); ++first)
			{
				for (size_t second = first + 1; second < mesh.Positions.size(); ++second)
				{
					const MeshVertexAttributes& firstAttributes = mesh.Attributes[first];
					const MeshVertexAttributes& secondAttributes = mesh.Attributes[second];
					if (IsNear(mesh.Positions[first], mesh.Positions[second])
						&& IsNear(firstAttributes.Normal, secondAttributes.Normal)
						&& firstAttributes.TexCoord0 != secondAttributes.TexCoord0)
					{
						vertices.insert(first);
						vertices.insert(second);
					}
				}
			}
			return vertices;
		}

		// The number of vertices for which check is false
		template<typename Check>
		size_t CountFailures(const MeshData& mesh, Check check)
		{
			size_t failures = 0;
			for (size_t vertex = 0; vertex < mesh.Positions.size(); ++vertex)
			{
				if (!check(mesh.Positions[vertex], mesh.Attributes[vertex]))
					++failures;
			}
			return failures;
		}

		// MikkTSpace's tangents of a mesh, one per triangle corner, from (u, 1 - v) as the importer feeds it (§3.2)
		class MikkTSpaceTangents
		{
		public:
			explicit MikkTSpaceTangents(const MeshData& mesh)
				: m_Mesh(mesh), m_Tangents(mesh.Indices.size())
			{
				SMikkTSpaceInterface callbacks = {};
				callbacks.m_getNumFaces = GetFaceCount;
				callbacks.m_getNumVerticesOfFace = GetFaceVertexCount;
				callbacks.m_getPosition = GetPosition;
				callbacks.m_getNormal = GetNormal;
				callbacks.m_getTexCoord = GetTexCoord;
				callbacks.m_setTSpaceBasic = SetTangent;
				SMikkTSpaceContext context = {};
				context.m_pInterface = &callbacks;
				context.m_pUserData = this;
				m_IsGenerated = genTangSpaceDefault(&context) != 0;
			}

			bool IsGenerated() const { return m_IsGenerated; }
			const glm::vec4& GetTangent(size_t corner) const { return m_Tangents[corner]; }
		private:
			static const MikkTSpaceTangents& Get(const SMikkTSpaceContext* context)
			{
				return *static_cast<const MikkTSpaceTangents*>(context->m_pUserData);
			}

			static uint32_t GetVertex(const SMikkTSpaceContext* context, int face, int corner)
			{
				return Get(context).m_Mesh.Indices[static_cast<size_t>(face) * 3 + static_cast<size_t>(corner)];
			}

			static int GetFaceCount(const SMikkTSpaceContext* context)
			{
				return static_cast<int>(Get(context).m_Mesh.Indices.size() / 3);
			}

			static int GetFaceVertexCount(const SMikkTSpaceContext*, int) { return 3; }

			static void GetPosition(const SMikkTSpaceContext* context, float* position, int face, int corner)
			{
				const glm::vec3& value = Get(context).m_Mesh.Positions[GetVertex(context, face, corner)];
				position[0] = value.x;
				position[1] = value.y;
				position[2] = value.z;
			}

			static void GetNormal(const SMikkTSpaceContext* context, float* normal, int face, int corner)
			{
				const glm::vec3& value = Get(context).m_Mesh.Attributes[GetVertex(context, face, corner)].Normal;
				normal[0] = value.x;
				normal[1] = value.y;
				normal[2] = value.z;
			}

			static void GetTexCoord(const SMikkTSpaceContext* context, float* texCoord, int face, int corner)
			{
				const glm::vec2& value = Get(context).m_Mesh.Attributes[GetVertex(context, face, corner)].TexCoord0;
				texCoord[0] = value.x;
				texCoord[1] = 1.0f - value.y;
			}

			static void SetTangent(
				const SMikkTSpaceContext* context, const float* tangent, float sign, int face, int corner)
			{
				MikkTSpaceTangents& self = *static_cast<MikkTSpaceTangents*>(context->m_pUserData);
				self.m_Tangents[static_cast<size_t>(face) * 3 + static_cast<size_t>(corner)] =
					glm::vec4(tangent[0], tangent[1], tangent[2], sign);
			}
		private:
			const MeshData& m_Mesh;
			std::vector<glm::vec4> m_Tangents;
			bool m_IsGenerated = false;
		};

	}

	TEST_SUITE("Asset")
	{
		TEST_CASE("BuiltinAssets: handles are unique and paths resolve" * OX_TEST_PENDING("3.1"))
		{
			AssetRegistry registry;
			BuiltinAssets::Register(registry);
			CHECK(registry.GetCount() == BuiltinRows.size());
			std::set<AssetHandle> handles;
			for (const BuiltinRow& row : BuiltinRows)
			{
				CAPTURE(row.Path);
				CHECK(row.Handle.IsBuiltin());
				handles.insert(row.Handle);
				const AssetMetadata* metadata = registry.Find(row.Handle);
				REQUIRE(metadata != nullptr);
				CHECK(metadata->Type == row.Type);
				CHECK(metadata->Path == row.Path);
				CHECK(metadata->Name == row.Path.substr(row.Path.rfind('/') + 1));
				CHECK_FALSE(metadata->Parent.IsValid());
				CHECK(IsImportSettingsOf(row.Type, metadata->Settings));
				CHECK(registry.FindByPath(row.Path) == row.Handle);
				CHECK(registry.GetReferencePath(row.Handle) == row.Path);
				const Result<AssetHandle> resolved = ResolveAssetReference(registry, row.Path, row.Type);
				REQUIRE(resolved.IsOk());
				CHECK(resolved.GetValue() == row.Handle);
			}
			CHECK(handles.size() == BuiltinRows.size());

			// A built-in texture's ColorSpace is its format's, so ValidateMaterialTextures can read it: only the
			// Checker is sRGB
			for (const auto& [texture, colorSpace] :
				{ std::pair{ BuiltinAssets::WhiteTexture, TextureColorSpace::Linear },
					std::pair{ BuiltinAssets::BlackTexture, TextureColorSpace::Linear },
					std::pair{ BuiltinAssets::FlatNormalTexture, TextureColorSpace::Linear },
					std::pair{ BuiltinAssets::CheckerTexture, TextureColorSpace::SRGB } })
			{
				CAPTURE(texture.GetValue());
				const AssetMetadata* metadata = registry.Find(texture);
				REQUIRE(metadata != nullptr);
				const TextureImportSettings* settings = std::get_if<TextureImportSettings>(&metadata->Settings);
				REQUIRE(settings != nullptr);
				CHECK(settings->ColorSpace == colorSpace);
			}

			// Environments and fonts are engine files; the others are made by code
			CHECK(BuiltinAssets::GetEngineResourcePath(BuiltinAssets::StudioEnvironment)
				== "Engine/Environments/Studio.oxenv");
			CHECK(BuiltinAssets::GetEngineResourcePath(BuiltinAssets::OutdoorEnvironment)
				== "Engine/Environments/Outdoor.oxenv");
			CHECK(BuiltinAssets::GetEngineResourcePath(BuiltinAssets::DefaultFont) == "Engine/Fonts/Roboto-Medium.ttf");
			CHECK(BuiltinAssets::GetEngineResourcePath(BuiltinAssets::MonoFont) == "Engine/Fonts/Cousine-Regular.ttf");
			CHECK(BuiltinAssets::GetEngineResourcePath(BuiltinAssets::CubeMesh).empty());
			CHECK(BuiltinAssets::GetEngineResourcePath(BuiltinAssets::CheckerTexture).empty());
		}

		TEST_CASE(
			"BuiltinAssets: material colors and texture pixels equal the section 8 table" * OX_TEST_PENDING("3.1"))
		{
			for (const MaterialColorRow& row : MaterialColors)
			{
				CAPTURE(row.Color);
				const MaterialAsset material = BuiltinAssets::CreateMaterial(row.Material);
				CHECK(material.BaseColor.r == doctest::Approx(static_cast<float>((row.Color >> 16u) & 0xFFu) / 255.0f));
				CHECK(material.BaseColor.g == doctest::Approx(static_cast<float>((row.Color >> 8u) & 0xFFu) / 255.0f));
				CHECK(material.BaseColor.b == doctest::Approx(static_cast<float>(row.Color & 0xFFu) / 255.0f));
				CHECK(material.BaseColor.a == 1.0f);
				CHECK(material.Metallic == 0.0f);
				CHECK(material.Roughness == 0.5f);
				CHECK(material.ShadingModel == ShadingModel::Lit);
				CHECK(material.AlphaMode == AlphaMode::Opaque);
			}

			struct PixelRow
			{
				AssetHandle Texture = {};
				std::array<uint8_t, 4> Pixel = {};
			};
			for (const PixelRow& row : { PixelRow{ BuiltinAssets::WhiteTexture, { 255, 255, 255, 255 } },
					 PixelRow{ BuiltinAssets::BlackTexture, { 0, 0, 0, 255 } },
					 PixelRow{ BuiltinAssets::FlatNormalTexture, { 128, 128, 255, 255 } } })
			{
				const TextureData texture = BuiltinAssets::CreateTexture(row.Texture);
				CHECK(texture.Width == 1);
				CHECK(texture.Height == 1);
				CHECK(texture.MipCount == 1);
				CHECK(texture.Format == TextureFormat::RGBA8UNORM);
				REQUIRE(texture.Pixels.GetSize() == 4);
				for (size_t channel = 0; channel < 4; ++channel)
					CHECK(std::to_integer<uint8_t>(texture.Pixels.GetBytes()[channel]) == row.Pixel[channel]);
			}

			// 64 × 64 sRGB with 8-texel squares, #FF00FF at the origin, and its full mip chain
			const TextureData checker = BuiltinAssets::CreateTexture(BuiltinAssets::CheckerTexture);
			CHECK(checker.Width == 64);
			CHECK(checker.Height == 64);
			CHECK(checker.MipCount == 7);
			CHECK(checker.Format == TextureFormat::RGBA8SRGB);
			uint64_t chainSize = 0;
			for (uint32_t mip = 0; mip < 7; ++mip)
				chainSize += GetMipLevelSize(64, 64, TextureFormat::RGBA8SRGB, mip);
			REQUIRE(checker.Pixels.GetSize() == chainSize);
			const auto texel = [&checker](uint32_t x, uint32_t y) {
				const size_t offset = (static_cast<size_t>(y) * 64 + x) * 4;
				return std::array<uint8_t, 4>{ std::to_integer<uint8_t>(checker.Pixels.GetBytes()[offset]),
					std::to_integer<uint8_t>(checker.Pixels.GetBytes()[offset + 1]),
					std::to_integer<uint8_t>(checker.Pixels.GetBytes()[offset + 2]),
					std::to_integer<uint8_t>(checker.Pixels.GetBytes()[offset + 3]) };
			};
			const std::array<uint8_t, 4> magenta = { 255, 0, 255, 255 };
			const std::array<uint8_t, 4> dark = { 0x20, 0x20, 0x20, 255 };
			CHECK(texel(0, 0) == magenta);
			CHECK(texel(7, 7) == magenta);
			CHECK(texel(8, 0) == dark);
			CHECK(texel(0, 8) == dark);
			CHECK(texel(8, 8) == magenta);
			CHECK(texel(63, 63) == magenta);
		}

		TEST_CASE(
			"BuiltinGeometry: counts, normals, UVs and bounds equal the analytic reference" * OX_TEST_PENDING("3.1"))
		{
			SUBCASE("Cube: 1 m edge, 24 vertices, 12 triangles")
			{
				const MeshData cube = BuiltinAssets::CreateMesh(BuiltinAssets::CubeMesh);
				CheckCommonGeometry(cube);
				CHECK(cube.Positions.size() == 24);
				CHECK(cube.Indices.size() == 36);
				CHECK(cube.BoundsMin == glm::vec3(-0.5f));
				CHECK(cube.BoundsMax == glm::vec3(0.5f));
				// Each normal is a unit axis, and its face lies 0.5 m out along it
				CHECK(CountFailures(cube, [](const glm::vec3& position, const MeshVertexAttributes& attributes) {
					const glm::vec3 axis = glm::abs(attributes.Normal);
					return std::abs(axis.x + axis.y + axis.z - 1.0f) < 1e-6f
						&& std::abs(glm::dot(position, attributes.Normal) - 0.5f) < 1e-6f;
				}) == 0);
			}
			SUBCASE("Sphere: r 0.5, 561 vertices, 960 triangles")
			{
				const MeshData sphere = BuiltinAssets::CreateMesh(BuiltinAssets::SphereMesh);
				CheckCommonGeometry(sphere);
				CHECK(sphere.Positions.size() == 561);
				CHECK(sphere.Indices.size() == 2880);
				CHECK(IsNear(sphere.BoundsMin, glm::vec3(-0.5f)));
				CHECK(IsNear(sphere.BoundsMax, glm::vec3(0.5f)));
				// p = r(-sin θ sin φ, cos θ, -sin θ cos φ) with v = θ / π, and the normal is p / r
				CHECK(CountFailures(sphere, [](const glm::vec3& position, const MeshVertexAttributes& attributes) {
					const float theta = attributes.TexCoord0.y * std::numbers::pi_v<float>;
					return std::abs(glm::length(position) - 0.5f) < 1e-5f && IsNear(attributes.Normal, position / 0.5f)
						&& std::abs(position.y - 0.5f * std::cos(theta)) < 1e-5f;
				}) == 0);
			}
			SUBCASE("Plane: 1 x 1 m in XZ, 4 vertices, 2 triangles")
			{
				const MeshData plane = BuiltinAssets::CreateMesh(BuiltinAssets::PlaneMesh);
				CheckCommonGeometry(plane);
				CHECK(plane.Positions.size() == 4);
				CHECK(plane.Indices.size() == 6);
				CHECK(plane.BoundsMin == glm::vec3(-0.5f, 0.0f, -0.5f));
				CHECK(plane.BoundsMax == glm::vec3(0.5f, 0.0f, 0.5f));
				CHECK(CountFailures(plane, [](const glm::vec3& position, const MeshVertexAttributes& attributes) {
					return attributes.Normal == glm::vec3(0.0f, 1.0f, 0.0f)
						&& attributes.TexCoord0 == glm::vec2(position.x + 0.5f, position.z + 0.5f);
				}) == 0);
			}
			SUBCASE("Capsule: r 0.5, height 2 along Y")
			{
				const MeshData capsule = BuiltinAssets::CreateMesh(BuiltinAssets::CapsuleMesh);
				CheckCommonGeometry(capsule);
				CHECK(IsNear(capsule.BoundsMin, glm::vec3(-0.5f, -1.0f, -0.5f)));
				CHECK(IsNear(capsule.BoundsMax, glm::vec3(0.5f, 1.0f, 0.5f)));
				// Every vertex lies 0.5 m from the axis segment y in [-0.5, 0.5], along its normal
				CHECK(CountFailures(capsule, [](const glm::vec3& position, const MeshVertexAttributes& attributes) {
					const glm::vec3 axisPoint(0.0f, std::clamp(position.y, -0.5f, 0.5f), 0.0f);
					return IsNear(position, axisPoint + attributes.Normal * 0.5f);
				}) == 0);
			}
			SUBCASE("Cylinder: r 0.5, height 1 along Y")
			{
				const MeshData cylinder = BuiltinAssets::CreateMesh(BuiltinAssets::CylinderMesh);
				CheckCommonGeometry(cylinder);
				CHECK(IsNear(cylinder.BoundsMin, glm::vec3(-0.5f)));
				CHECK(IsNear(cylinder.BoundsMax, glm::vec3(0.5f)));
				// Side normals are horizontal through the axis; cap normals are ±Y on the caps
				CHECK(CountFailures(cylinder, [](const glm::vec3& position, const MeshVertexAttributes& attributes) {
					if (std::abs(attributes.Normal.y) > 0.5f)
						return std::abs(position.y - 0.5f * attributes.Normal.y) < 1e-6f;
					return IsNear(
						position, glm::vec3(attributes.Normal.x * 0.5f, position.y, attributes.Normal.z * 0.5f));
				}) == 0);
			}
		}

		TEST_CASE("BuiltinGeometry: every face normal agrees with its vertex normals (outward, counter-clockwise)"
			* OX_TEST_PENDING("3.1"))
		{
			for (const AssetHandle handle : MeshHandles)
			{
				CAPTURE(handle.ToString());
				const MeshData mesh = BuiltinAssets::CreateMesh(handle);
				REQUIRE(mesh.Indices.size() % 3 == 0);
				size_t degenerate = 0;
				size_t disagreeing = 0;
				size_t inward = 0;
				for (size_t first = 0; first < mesh.Indices.size(); first += 3)
				{
					const std::array<uint32_t, 3> corners = { mesh.Indices[first], mesh.Indices[first + 1],
						mesh.Indices[first + 2] };
					const glm::vec3 cross = glm::cross(mesh.Positions[corners[1]] - mesh.Positions[corners[0]],
						mesh.Positions[corners[2]] - mesh.Positions[corners[0]]);
					if (glm::length(cross) < 1e-9f)
					{
						++degenerate;
						continue;
					}
					const glm::vec3 faceNormal = glm::normalize(cross);
					for (const uint32_t corner : corners)
					{
						if (glm::dot(faceNormal, mesh.Attributes[corner].Normal) <= 0.0f)
							++disagreeing;
					}
					// Every built-in is centered on the origin and convex, so outward faces point away from it; the
					// plane's face points up
					const glm::vec3 centroid =
						(mesh.Positions[corners[0]] + mesh.Positions[corners[1]] + mesh.Positions[corners[2]]) / 3.0f;
					const float outward =
						handle == BuiltinAssets::PlaneMesh ? faceNormal.y : glm::dot(faceNormal, centroid);
					if (outward <= 0.0f)
						++inward;
				}
				CHECK(degenerate == 0);
				CHECK(disagreeing == 0);
				CHECK(inward == 0);
			}
		}

		TEST_CASE(
			"BuiltinGeometry: tangents are orthogonal, w = +1 and within 1e-4 of MikkTSpace" * OX_TEST_PENDING("3.1"))
		{
			for (const AssetHandle handle : MeshHandles)
			{
				CAPTURE(handle.ToString());
				const MeshData mesh = BuiltinAssets::CreateMesh(handle);
				// Every vertex: a unit tangent orthogonal to the normal, with w = +1
				CHECK(CountFailures(mesh, [](const glm::vec3&, const MeshVertexAttributes& attributes) {
					const glm::vec3 tangent(attributes.Tangent);
					return std::abs(glm::length(tangent) - 1.0f) < 1e-5f
						&& std::abs(glm::dot(tangent, attributes.Normal)) < 1e-5f && attributes.Tangent.w == 1.0f;
				}) == 0);

				// Every other vertex: MikkTSpace on the mesh's own triangles within 1e-4
				const MikkTSpaceTangents reference(mesh);
				REQUIRE(reference.IsGenerated());
				const std::set<size_t> degenerate = FindDegenerateUVVertices(mesh);
				size_t compared = 0;
				size_t differing = 0;
				for (size_t corner = 0; corner < mesh.Indices.size(); ++corner)
				{
					if (degenerate.contains(mesh.Indices[corner]))
						continue;
					const glm::vec4& expected = reference.GetTangent(corner);
					const glm::vec4& actual = mesh.Attributes[mesh.Indices[corner]].Tangent;
					++compared;
					if (!IsNear(glm::vec3(actual), glm::vec3(expected), 1e-4f) || actual.w != expected.w)
						++differing;
				}
				CHECK(compared > 0);
				CHECK(differing == 0);
			}
		}

		TEST_CASE("BuiltinGeometry: collider defaults match the primitive sizes" * OX_TEST_PENDING("3.1"))
		{
			const MeshData cube = BuiltinAssets::CreateMesh(BuiltinAssets::CubeMesh);
			CHECK(IsNear((cube.BoundsMax - cube.BoundsMin) * 0.5f, BoxColliderComponent{}.HalfExtents));

			const MeshData sphere = BuiltinAssets::CreateMesh(BuiltinAssets::SphereMesh);
			CHECK(sphere.SphereRadius == doctest::Approx(SphereColliderComponent{}.Radius));

			// A capsule's height is its cylinder part plus both caps
			const MeshData capsule = BuiltinAssets::CreateMesh(BuiltinAssets::CapsuleMesh);
			const CapsuleColliderComponent capsuleCollider = {};
			CHECK(capsule.BoundsMax.x == doctest::Approx(capsuleCollider.Radius));
			CHECK(capsule.BoundsMax.y == doctest::Approx(capsuleCollider.HalfHeight + capsuleCollider.Radius));

			const MeshData cylinder = BuiltinAssets::CreateMesh(BuiltinAssets::CylinderMesh);
			const CylinderColliderComponent cylinderCollider = {};
			CHECK(cylinder.BoundsMax.x == doctest::Approx(cylinderCollider.Radius));
			CHECK(cylinder.BoundsMax.y == doctest::Approx(cylinderCollider.HalfHeight));
		}
	}

}
