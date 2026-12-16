#include "oxpch.h"

#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/MeshData.h"
#include "Onyx/Core/JSON.h"
#include "OnyxTools/Import/GltfImporter.h"
#include "Unit/Tools/Import/GltfDocument.h"
#include "Unit/Tools/Import/ImportCapture.h"

#include <doctest/doctest.h>
#include <glm/glm.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <span>
#include <utility>
#include <vector>

// MikkTSpace as GltfImporter runs it with GenerateTangents Always (Design/Assets.md §3.2): genTangSpaceDefault on
// (u, 1 - v), unwelded per corner, then re-welded by bit-exact equality of all attributes in first-occurrence order.
namespace Onyx {

	namespace {

		// A triangle-list mesh in glTF terms: VEC3 positions and normals, VEC2 UVs (v down) and indices
		struct SourceMesh
		{
			std::vector<float> Positions = {};
			std::vector<float> Normals = {};
			std::vector<float> TexCoords = {};
			std::vector<uint32_t> Indices = {};

			size_t GetVertexCount() const { return Positions.size() / 3; }

			void AddVertex(const glm::vec3& position, const glm::vec3& normal, const glm::vec2& texCoord)
			{
				Positions.insert(Positions.end(), { position.x, position.y, position.z });
				Normals.insert(Normals.end(), { normal.x, normal.y, normal.z });
				TexCoords.insert(TexCoords.end(), { texCoord.x, texCoord.y });
			}
		};

		// Imports source as mesh 0 of a glTF file with GenerateTangents Always
		MeshData ImportWithGeneratedTangents(const SourceMesh& source)
		{
			Testing::GltfDocument document;
			JSON attributes = { { "NORMAL", document.AddFloatAccessor(source.Normals, "VEC3") },
				{ "POSITION", document.AddFloatAccessor(source.Positions, "VEC3") } };
			attributes["TEXCOORD_0"] = document.AddFloatAccessor(source.TexCoords, "VEC2");
			const uint32_t indices = document.AddIndexAccessor(source.Indices);
			const uint32_t mesh =
				document.AddMesh(Testing::GltfDocument::MakePrimitive(std::move(attributes), indices), "Mesh");
			document.AddNode(JSON{ { "mesh", mesh } });

			ModelImportSettings settings;
			settings.GenerateTangents = TangentGeneration::Always;
			const GltfImporter importer{};
			const Testing::ImportCapture capture = Testing::CaptureImport(
				importer, Testing::MakeImportSource("Assets/Models/Tangents.gltf", document.ToGltf(), settings));
			REQUIRE(capture.Succeeded);
			return Testing::ReadMeshProduct(capture, mesh);
		}

		// A smooth unit sphere of segments × rings quads, p = (sin θ sin φ, cos θ, sin θ cos φ), u = φ / 2π, v = θ / π:
		// a seam column (u 0 and 1) and one pole vertex per pole triangle (u at the segment's middle), so every
		// triangle has an area in UV space and every vertex one tangent space, outward faces counter-clockwise
		SourceMesh MakeSphere(uint32_t segments, uint32_t rings)
		{
			SourceMesh sphere;
			const auto addRingVertex = [&sphere, segments, rings](uint32_t ring, uint32_t column) {
				const float theta = std::numbers::pi_v<float> * static_cast<float>(ring) / static_cast<float>(rings);
				const float phi =
					2.0f * std::numbers::pi_v<float> * static_cast<float>(column) / static_cast<float>(segments);
				const glm::vec3 position(
					std::sin(theta) * std::sin(phi), std::cos(theta), std::sin(theta) * std::cos(phi));
				const glm::vec2 texCoord(static_cast<float>(column) / static_cast<float>(segments),
					static_cast<float>(ring) / static_cast<float>(rings));
				sphere.AddVertex(position, position, texCoord);
			};
			const auto addPoleVertex = [&sphere, segments](float y, uint32_t segment, float v) {
				const float u = (static_cast<float>(segment) + 0.5f) / static_cast<float>(segments);
				sphere.AddVertex({ 0.0f, y, 0.0f }, { 0.0f, y, 0.0f }, { u, v });
			};

			// Vertices: the top pole's, rings 1 to rings - 1 with segments + 1 columns each, the bottom pole's
			for (uint32_t segment = 0; segment < segments; ++segment)
				addPoleVertex(1.0f, segment, 0.0f);
			for (uint32_t ring = 1; ring < rings; ++ring)
			{
				for (uint32_t column = 0; column <= segments; ++column)
					addRingVertex(ring, column);
			}
			const uint32_t bottom = segments + (rings - 1) * (segments + 1);
			for (uint32_t segment = 0; segment < segments; ++segment)
				addPoleVertex(-1.0f, segment, 1.0f);

			const auto ringVertex = [segments](uint32_t ring, uint32_t column) {
				return segments + (ring - 1) * (segments + 1) + column;
			};
			for (uint32_t segment = 0; segment < segments; ++segment)
			{
				sphere.Indices.insert(
					sphere.Indices.end(), { segment, ringVertex(1, segment), ringVertex(1, segment + 1) });
				for (uint32_t ring = 1; ring + 1 < rings; ++ring)
				{
					const uint32_t upperLeft = ringVertex(ring, segment);
					const uint32_t lowerLeft = ringVertex(ring + 1, segment);
					sphere.Indices.insert(sphere.Indices.end(),
						{ upperLeft, lowerLeft, lowerLeft + 1, upperLeft, lowerLeft + 1, upperLeft + 1 });
				}
				sphere.Indices.insert(sphere.Indices.end(),
					{ ringVertex(rings - 1, segment), bottom + segment, ringVertex(rings - 1, segment + 1) });
			}
			return sphere;
		}

	}

	TEST_SUITE("Tools")
	{
		TEST_CASE("MikkTSpace: a unit quad gives tangent (1, 0, 0, +1)" * OX_TEST_PENDING("3.2"))
		{
			// The unit quad in the XY plane facing +Z; glTF's v runs down, so (u, 1 - v) increases along +Y
			SourceMesh quad;
			quad.AddVertex({ 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 0.0f, 1.0f });
			quad.AddVertex({ 1.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 1.0f, 1.0f });
			quad.AddVertex({ 1.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 1.0f, 0.0f });
			quad.AddVertex({ 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f });
			quad.Indices = { 0, 1, 2, 0, 2, 3 };

			const MeshData mesh = ImportWithGeneratedTangents(quad);
			CHECK(mesh.Positions.size() == 4); // Re-welded: the corners of a vertex share their tangent
			CHECK(mesh.Indices.size() == 6);
			REQUIRE(mesh.Attributes.size() == mesh.Positions.size());
			for (const MeshVertexAttributes& vertex : mesh.Attributes)
				CHECK(Testing::IsNear(vertex.Tangent, glm::vec4(1.0f, 0.0f, 0.0f, 1.0f), 1e-5f));
		}

		TEST_CASE("MikkTSpace: re-welding restores the vertex count of a smooth sphere" * OX_TEST_PENDING("3.2"))
		{
			const SourceMesh sphere = MakeSphere(32, 16);
			REQUIRE(sphere.GetVertexCount() == 559);
			REQUIRE(sphere.Indices.size() == 3 * 960);

			const MeshData mesh = ImportWithGeneratedTangents(sphere);
			CHECK(mesh.Positions.size() == sphere.GetVertexCount());
			CHECK(mesh.Indices.size() == sphere.Indices.size());
			REQUIRE(mesh.Attributes.size() == mesh.Positions.size());

			// Unit tangents orthogonal to their normals, u along the tangent and v against the bitangent (w = +1)
			size_t badTangents = 0;
			for (const MeshVertexAttributes& vertex : mesh.Attributes)
			{
				const glm::vec3 tangent(vertex.Tangent);
				const bool isUnit = std::abs(glm::length(tangent) - 1.0f) <= 1e-4f;
				const bool isOrthogonal = std::abs(glm::dot(tangent, vertex.Normal)) <= 1e-4f;
				badTangents += isUnit && isOrthogonal && vertex.Tangent.w == 1.0f ? 0u : 1u;
			}
			CHECK(badTangents == 0);
		}
	}

}
