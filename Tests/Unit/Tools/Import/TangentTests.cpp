#include "oxpch.h"

#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/MeshData.h"
#include "Onyx/Core/JSON.h"
#include "OnyxTools/Import/GltfImporter.h"
#include "OnyxTools/Import/Internal/Tangents.h"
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
// (u, 1 - v), unwelded per corner, then re-welded by bit-exact equality of all attributes in first-occurrence order;
// and the helpers of OnyxTools/Import/Internal/Tangents.h, Duff et al.'s orthonormal tangent and the re-weld.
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
		TEST_CASE("MikkTSpace: a unit quad gives tangent (1, 0, 0, +1)")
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

		TEST_CASE("MikkTSpace: re-welding restores the vertex count of a smooth sphere")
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

		TEST_CASE("Tangents: the orthonormal tangent is a unit vector orthogonal to its normal, with w = +1")
		{
			// Duff et al. 2017, Listing 3: +Z gives +X, and every direction stays well conditioned, -Z included
			CHECK(Testing::IsNear(Utils::ComputeOrthonormalTangent(glm::vec3(0.0f, 0.0f, 1.0f)),
				glm::vec4(1.0f, 0.0f, 0.0f, 1.0f), 0.0f));
			const std::array<glm::vec3, 9> normals = { glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(0.0f, 0.0f, -1.0f),
				glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(-1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f),
				glm::vec3(0.0f, -1.0f, 0.0f), glm::normalize(glm::vec3(1.0f, 2.0f, 3.0f)),
				glm::normalize(glm::vec3(-0.3f, 0.2f, -0.999f)), glm::normalize(glm::vec3(1e-4f, 0.0f, -1.0f)) };
			for (const glm::vec3& normal : normals)
			{
				CAPTURE(normal.x);
				CAPTURE(normal.y);
				CAPTURE(normal.z);
				const glm::vec4 tangent = Utils::ComputeOrthonormalTangent(normal);
				CHECK(std::abs(glm::length(glm::vec3(tangent)) - 1.0f) <= 1e-6f);
				CHECK(std::abs(glm::dot(glm::vec3(tangent), normal)) <= 1e-6f);
				CHECK(tangent.w == 1.0f);
			}
		}

		TEST_CASE("Tangents: WeldCorners merges bit-equal corners in first-occurrence order")
		{
			const auto makeCorner = [](const glm::vec3& position, const glm::vec2& texCoord) {
				Utils::CornerVertex corner;
				corner.Position = position;
				corner.Attributes.TexCoord0 = texCoord;
				corner.Attributes.TexCoord1 = texCoord;
				return corner;
			};
			const Utils::CornerVertex first = makeCorner({ 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f });
			const Utils::CornerVertex second = makeCorner({ 1.0f, 0.0f, 0.0f }, { 1.0f, 0.0f });
			const Utils::CornerVertex third = makeCorner({ 0.0f, 1.0f, 0.0f }, { 0.0f, 1.0f });
			const Utils::CornerVertex fourth = makeCorner({ 1.0f, 1.0f, 0.0f }, { 1.0f, 1.0f });
			// -0 differs from +0 bit for bit, and so does a corner that differs in TexCoord1 alone
			const Utils::CornerVertex negativeZero = makeCorner({ -0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f });
			Utils::CornerVertex otherSet = third;
			otherSet.Attributes.TexCoord1 = { 0.5f, 0.5f };

			// Three triangles' corners appended after two existing vertices, whose count offsets the new indices
			const std::array<Utils::CornerVertex, 9> corners = { first, second, third, third, second, fourth,
				negativeZero, otherSet, first };
			std::vector<glm::vec3> positions(2, glm::vec3(9.0f));
			std::vector<MeshVertexAttributes> attributes(2);
			std::vector<uint32_t> indices = { 0, 1 };
			Utils::WeldCorners(corners, positions, attributes, indices);

			CHECK(indices == std::vector<uint32_t>{ 0, 1, 2, 3, 4, 4, 3, 5, 6, 7, 2 });
			REQUIRE(positions.size() == 8);
			REQUIRE(attributes.size() == 8);
			CHECK(positions[2] == first.Position);
			CHECK(positions[5] == fourth.Position);
			CHECK(std::signbit(positions[6].x));
			CHECK(attributes[7].TexCoord1 == glm::vec2(0.5f, 0.5f));
		}

		TEST_CASE("Tangents: WeldCorners keeps every distinct vertex of a large primitive")
		{
			// 4096 distinct vertices, each named by three corners, exercise the hash table's probing at scale
			constexpr size_t GridSize = 64;
			constexpr size_t VertexCount = GridSize * GridSize;
			std::vector<Utils::CornerVertex> corners;
			corners.reserve(3 * VertexCount);
			for (size_t repeat = 0; repeat < 3; ++repeat)
			{
				for (size_t vertex = 0; vertex < VertexCount; ++vertex)
				{
					const size_t column = vertex % GridSize;
					const size_t row = vertex / GridSize;
					Utils::CornerVertex corner;
					corner.Position = glm::vec3(static_cast<float>(column), static_cast<float>(row), 0.0f);
					corners.push_back(corner);
				}
			}
			std::vector<glm::vec3> positions;
			std::vector<MeshVertexAttributes> attributes;
			std::vector<uint32_t> indices;
			Utils::WeldCorners(corners, positions, attributes, indices);

			CHECK(positions.size() == VertexCount);
			REQUIRE(indices.size() == corners.size());
			size_t misplaced = 0;
			for (size_t corner = 0; corner < corners.size(); ++corner)
				misplaced += indices[corner] == corner % VertexCount ? 0u : 1u;
			CHECK(misplaced == 0);
		}
	}

}
