#include "oxpch.h"

#include "Onyx/Asset/Internal/BuiltinMeshes.h"

#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Core/Assert.h"

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <optional>
#include <span>
#include <vector>

// Tangents. Onyx must not contain MikkTSpace (Arch D2), so the tangents are closed forms that equal, within 1e-4, what
// MikkTSpace computes on each mesh's own triangles from (u, 1 - v), as the importer runs it (Design/Assets.md §3.2), so
// a normal map shades a built-in as it shades an imported copy. This clarifies §8's "analytic" (WP 3.1):
// - A planar face (the cube's faces, the plane, the cylinder's caps) has the exact tangent of its UV mapping.
// - A grid vertex of a surface of revolution (sphere, capsule, cylinder side) at azimuth φ has T = (-cos φ, 0, sin φ),
//   the direction of increasing u. Every triangle of the grid has an edge along a ring (constant v), so MikkTSpace's
//   face tangent is the chord of that edge, whose direction depends only on the triangle's column; the meridian
//   through a vertex splits its fan into the triangles of the two columns beside it, which span π each, and the two
//   chords, projected into the plane of the vertex normal, are mirror images about the meridian plane, so their
//   angle-weighted average, MikkTSpace's vertex tangent, is T.
// - MikkTSpace welds only vertices whose position, normal and UV are equal, so a seam vertex (u = 0 or u = 1) and a
//   pole vertex see the triangles of one column only. Such a vertex takes that column's chord c = (-cos φc, 0, sin φc)
//   at the column's mid-azimuth φc (π/32 for u = 0, 2π - π/32 for u = 1, the column of its one triangle at a pole),
//   projected into the plane of the vertex normal and normalized. Where the normal is horizontal (an equator, the
//   capsule's band, the cylinder's side) that projection is (-cos φ, 0, sin φ). The pole vertex that no triangle uses
//   (each pole ring has Segments + 1 vertices and Segments triangles) takes (-cos φ, 0, sin φ).
namespace Onyx::Utils {

	namespace {

		constexpr double Radius = 0.5;          // m: the sphere, the capsule and the cylinder
		constexpr double HalfHeight = 0.5;      // m: the cylinder, and the capsule's cylinder part
		constexpr uint32_t Segments = 32;       // Columns around Y
		constexpr uint32_t SphereRings = 16;    // Rows of the sphere from pole to pole
		constexpr uint32_t HemisphereRings = 8; // Rows of one hemisphere of the capsule

		// The sine and cosine of an angle
		struct SineCosine
		{
			double Sine = 0.0;
			double Cosine = 1.0;
		};

		// The polar angle π/2: an equator, the capsule's band and the cylinder's side
		constexpr SineCosine Equator = { .Sine = 1.0, .Cosine = 0.0 };

		// The sine and cosine of π · steps / stepsPerHalfTurn. The angle is reduced to its first quadrant first, so
		// multiples of π/2 give exact zeros and ones (poles, equators and the seam) and equal angles equal bits.
		SineCosine GetSineCosine(uint32_t steps, uint32_t stepsPerHalfTurn)
		{
			OX_CORE_ASSERT(stepsPerHalfTurn > 0 && stepsPerHalfTurn % 2 == 0,
				"Angles step through a half turn in an even number of steps, not {}", stepsPerHalfTurn);
			const uint32_t stepsPerQuarterTurn = stepsPerHalfTurn / 2;
			const uint32_t reduced = steps % (2 * stepsPerHalfTurn);
			const uint32_t remainder = reduced % stepsPerQuarterTurn;
			const double angle =
				std::numbers::pi * static_cast<double>(remainder) / static_cast<double>(stepsPerHalfTurn);
			const double sine = std::sin(angle);
			const double cosine = std::cos(angle);
			switch (reduced / stepsPerQuarterTurn)
			{
				case 0:
					return { .Sine = sine, .Cosine = cosine };
				case 1:
					return { .Sine = cosine, .Cosine = -sine };
				case 2:
					return { .Sine = -sine, .Cosine = -cosine };
				default:
					return { .Sine = -cosine, .Cosine = sine };
			}
		}

		// The azimuth φ of grid column column (0 to Segments): 2π · column / Segments, from -Z towards -X
		SineCosine GetColumnAzimuth(uint32_t column)
		{
			return GetSineCosine(2 * column, Segments);
		}

		// The mid-azimuth φc of the quads of column column (0 to Segments - 1): 2π · (column + 0.5) / Segments
		SineCosine GetColumnMidAzimuth(uint32_t column)
		{
			return GetSineCosine(2 * column + 1, Segments);
		}

		// The direction of increasing azimuth at azimuth φ: (-cos φ, 0, sin φ)
		glm::dvec3 GetAzimuthDirection(const SineCosine& azimuth)
		{
			return { -azimuth.Cosine, 0.0, azimuth.Sine };
		}

		// The outward unit normal of a surface of revolution about Y at polar angle θ (from +Y) and azimuth φ:
		// (-sin θ sin φ, cos θ, -sin θ cos φ)
		glm::dvec3 GetRevolutionNormal(const SineCosine& polar, const SineCosine& azimuth)
		{
			return { -polar.Sine * azimuth.Sine, polar.Cosine, -polar.Sine * azimuth.Cosine };
		}

		// The point at distance Radius along normal from the point of the Y axis at height centerY
		glm::dvec3 GetRevolutionPoint(double centerY, const glm::dvec3& normal)
		{
			return glm::dvec3(0.0, centerY, 0.0) + Radius * normal;
		}

		// value with every -0 component replaced by +0, so that equal coordinates have equal bytes
		template<glm::length_t L>
		glm::vec<L, float> WithPositiveZeros(glm::vec<L, float> value)
		{
			for (glm::length_t component = 0; component < L; ++component)
			{
				if (value[component] == 0.0f)
					value[component] = 0.0f;
			}
			return value;
		}

		// Collects the vertices and triangles of one mesh and finishes it with its submesh and bounds
		class MeshBuilder
		{
		public:
			MeshBuilder(size_t vertexCount, size_t triangleCount)
			{
				m_Positions.reserve(vertexCount);
				m_Attributes.reserve(vertexCount);
				m_Indices.reserve(triangleCount * 3);
			}

			uint32_t GetVertexCount() const { return static_cast<uint32_t>(m_Positions.size()); }

			// Adds a vertex with tangent w = +1, TexCoord1 = TexCoord0 and a white color; returns its index
			uint32_t AddVertex(
				const glm::vec3& position, const glm::vec3& normal, const glm::vec3& tangent, const glm::vec2& texCoord)
			{
				const uint32_t index = GetVertexCount();
				const glm::vec2 coordinates = WithPositiveZeros(texCoord);
				m_Positions.push_back(WithPositiveZeros(position));
				m_Attributes.push_back(MeshVertexAttributes{ .Normal = WithPositiveZeros(normal),
					.Tangent = glm::vec4(WithPositiveZeros(tangent), 1.0f),
					.TexCoord0 = coordinates,
					.TexCoord1 = coordinates });
				return index;
			}

			// Adds a triangle whose corners run counter-clockwise seen from outside
			void AddTriangle(uint32_t first, uint32_t second, uint32_t third)
			{
				OX_CORE_ASSERT(first < GetVertexCount() && second < GetVertexCount() && third < GetVertexCount(),
					"The triangle ({}, {}, {}) names a vertex beyond the {} added", first, second, third,
					GetVertexCount());
				m_Indices.insert(m_Indices.end(), { first, second, third });
			}

			// The mesh: one submesh over every index with the default material, the positions' AABB and the sphere
			// about its center through the farthest vertex (§4)
			MeshData Finish()
			{
				MeshData mesh;
				mesh.Submeshes.push_back(Submesh{ .IndexOffset = 0,
					.IndexCount = static_cast<uint32_t>(m_Indices.size()),
					.MaterialIndex = DefaultMaterialIndex });
				glm::vec3 boundsMin(std::numeric_limits<float>::max());
				glm::vec3 boundsMax(std::numeric_limits<float>::lowest());
				for (const glm::vec3& position : m_Positions)
				{
					boundsMin = glm::min(boundsMin, position);
					boundsMax = glm::max(boundsMax, position);
				}
				mesh.BoundsMin = boundsMin;
				mesh.BoundsMax = boundsMax;
				mesh.SphereCenter = (boundsMin + boundsMax) * 0.5f;
				for (const glm::vec3& position : m_Positions)
					mesh.SphereRadius = std::max(mesh.SphereRadius, glm::length(position - mesh.SphereCenter));
				mesh.Positions = std::move(m_Positions);
				mesh.Attributes = std::move(m_Attributes);
				mesh.Indices = std::move(m_Indices);
				return mesh;
			}
		private:
			std::vector<glm::vec3> m_Positions;
			std::vector<MeshVertexAttributes> m_Attributes;
			std::vector<uint32_t> m_Indices;
		};

		// One ring of grid vertices of a surface of revolution about Y; rings run from the top down
		struct Ring
		{
			SineCosine Polar = {}; // The polar angle θ from +Y; a pole where sin θ is 0
			double CenterY = 0.0;  // m: the height of the axis point that the ring's normals start from
			float V = 0.0f;        // The ring's v, 0 at the top
		};

		bool IsPole(const Ring& ring)
		{
			return ring.Polar.Sine == 0.0;
		}

		// The tangent of the grid vertex in column column of ring ringIndex, whose unit normal is normal (the rule at
		// the top of this file)
		glm::dvec3 GetGridTangent(
			std::span<const Ring> rings, size_t ringIndex, uint32_t column, const glm::dvec3& normal)
		{
			// The column whose triangles alone use the vertex: at a seam and at a pole, whose vertex i belongs to the
			// triangle of column i - 1 on the top ring and of column i on the bottom ring
			std::optional<uint32_t> onlyColumn;
			if (IsPole(rings[ringIndex]))
			{
				OX_CORE_ASSERT(
					ringIndex == 0 || ringIndex + 1 == rings.size(), "Only the first and last rings are poles");
				if (ringIndex == 0 && column > 0)
					onlyColumn = column - 1;
				else if (ringIndex > 0 && column < Segments)
					onlyColumn = column;
			}
			else if (column == 0)
				onlyColumn = 0;
			else if (column == Segments)
				onlyColumn = Segments - 1;

			const glm::dvec3 direction = onlyColumn.has_value() ? GetAzimuthDirection(GetColumnMidAzimuth(*onlyColumn))
																: GetAzimuthDirection(GetColumnAzimuth(column));
			return glm::normalize(direction - glm::dot(normal, direction) * normal);
		}

		// Adds the grid of a surface of revolution of radius Radius: Segments + 1 vertices per ring (u = i / Segments,
		// so the seam at -Z has two columns of vertices) and two triangles per column between consecutive rings, (a, c,
		// b) and (b, c, d) for the quad with a and b on the upper ring and c and d below them, except the zero-area one
		// at a pole
		void AddRevolution(MeshBuilder& builder, std::span<const Ring> rings)
		{
			const uint32_t first = builder.GetVertexCount();
			for (size_t ringIndex = 0; ringIndex < rings.size(); ++ringIndex)
			{
				const Ring& ring = rings[ringIndex];
				for (uint32_t column = 0; column <= Segments; ++column)
				{
					const glm::dvec3 normal = GetRevolutionNormal(ring.Polar, GetColumnAzimuth(column));
					const glm::dvec3 tangent = GetGridTangent(rings, ringIndex, column, normal);
					const glm::vec2 texCoord(static_cast<float>(column) / static_cast<float>(Segments), ring.V);
					builder.AddVertex(glm::vec3(GetRevolutionPoint(ring.CenterY, normal)), glm::vec3(normal),
						glm::vec3(tangent), texCoord);
				}
			}

			constexpr uint32_t RingVertexCount = Segments + 1;
			for (size_t ringIndex = 0; ringIndex + 1 < rings.size(); ++ringIndex)
			{
				const uint32_t ringStart = first + static_cast<uint32_t>(ringIndex) * RingVertexCount;
				for (uint32_t column = 0; column < Segments; ++column)
				{
					const uint32_t a = ringStart + column;
					const uint32_t b = a + 1;
					const uint32_t c = a + RingVertexCount;
					const uint32_t d = c + 1;
					if (!IsPole(rings[ringIndex]))
						builder.AddTriangle(a, c, b);
					if (!IsPole(rings[ringIndex + 1]))
						builder.AddTriangle(b, c, d);
				}
			}
		}

		// Adds a flat cap of the cylinder at height y, facing +Y (isTop) or -Y: a center and one rim vertex per column,
		// mapped as the Plane (u = x + 0.5; v = z + 0.5 on top and 0.5 - z below, so that w stays +1) and fanned
		// counter-clockwise seen from outside. The rim vertices lie exactly on the side's rings.
		void AddCap(MeshBuilder& builder, double y, bool isTop)
		{
			const glm::vec3 normal(0.0f, isTop ? 1.0f : -1.0f, 0.0f);
			const glm::vec3 tangent(1.0f, 0.0f, 0.0f);
			const auto addVertex = [&](const glm::vec3& position) {
				const float v = isTop ? position.z + 0.5f : 0.5f - position.z;
				return builder.AddVertex(position, normal, tangent, glm::vec2(position.x + 0.5f, v));
			};

			const uint32_t center = addVertex(glm::vec3(GetRevolutionPoint(y, glm::dvec3(0.0))));
			for (uint32_t column = 0; column < Segments; ++column)
				addVertex(glm::vec3(GetRevolutionPoint(y, GetRevolutionNormal(Equator, GetColumnAzimuth(column)))));
			for (uint32_t column = 0; column < Segments; ++column)
			{
				const uint32_t current = center + 1 + column;
				const uint32_t next = center + 1 + (column + 1) % Segments;
				if (isTop)
					builder.AddTriangle(center, current, next);
				else
					builder.AddTriangle(center, next, current);
			}
		}

	}

	MeshData CreateCubeMesh()
	{
		// Each face: its normal and its tangent (u), with bitangent cross(normal, tangent) the image's up
		struct Face
		{
			glm::vec3 Normal = {};
			glm::vec3 Tangent = {};
		};
		const std::array<Face, 6> faces = {
			Face{ .Normal = { 1.0f, 0.0f, 0.0f }, .Tangent = { 0.0f, 0.0f, -1.0f } },
			Face{ .Normal = { -1.0f, 0.0f, 0.0f }, .Tangent = { 0.0f, 0.0f, 1.0f } },
			Face{ .Normal = { 0.0f, 1.0f, 0.0f }, .Tangent = { 1.0f, 0.0f, 0.0f } },
			Face{ .Normal = { 0.0f, -1.0f, 0.0f }, .Tangent = { 1.0f, 0.0f, 0.0f } },
			Face{ .Normal = { 0.0f, 0.0f, 1.0f }, .Tangent = { 1.0f, 0.0f, 0.0f } },
			Face{ .Normal = { 0.0f, 0.0f, -1.0f }, .Tangent = { -1.0f, 0.0f, 0.0f } },
		};

		MeshBuilder builder(faces.size() * 4, faces.size() * 2);
		for (const Face& face : faces)
		{
			const glm::vec3 bitangent = glm::cross(face.Normal, face.Tangent);
			const uint32_t first = builder.GetVertexCount();
			// The corners at (u, v) = (0, 0), (1, 0), (0, 1), (1, 1): u along the tangent, v against the bitangent
			for (const float v : { 0.0f, 1.0f })
			{
				for (const float u : { 0.0f, 1.0f })
				{
					const glm::vec3 position = 0.5f * face.Normal + (u - 0.5f) * face.Tangent + (0.5f - v) * bitangent;
					builder.AddVertex(position, face.Normal, face.Tangent, glm::vec2(u, v));
				}
			}
			builder.AddTriangle(first, first + 2, first + 1);
			builder.AddTriangle(first + 1, first + 2, first + 3);
		}
		return builder.Finish();
	}

	MeshData CreateSphereMesh()
	{
		std::array<Ring, SphereRings + 1> rings = {};
		for (uint32_t ring = 0; ring <= SphereRings; ++ring)
		{
			rings[ring] = Ring{ .Polar = GetSineCosine(ring, SphereRings),
				.CenterY = 0.0,
				.V = static_cast<float>(ring) / static_cast<float>(SphereRings) };
		}

		MeshBuilder builder(rings.size() * (Segments + 1), static_cast<size_t>(SphereRings - 1) * Segments * 2);
		AddRevolution(builder, rings);
		return builder.Finish();
	}

	MeshData CreatePlaneMesh()
	{
		MeshBuilder builder(4, 2);
		const glm::vec3 normal(0.0f, 1.0f, 0.0f);
		const glm::vec3 tangent(1.0f, 0.0f, 0.0f);
		for (const float z : { -0.5f, 0.5f })
		{
			for (const float x : { -0.5f, 0.5f })
				builder.AddVertex(glm::vec3(x, 0.0f, z), normal, tangent, glm::vec2(x + 0.5f, z + 0.5f));
		}
		builder.AddTriangle(0, 2, 1);
		builder.AddTriangle(1, 2, 3);
		return builder.Finish();
	}

	MeshData CreateCapsuleMesh()
	{
		// v is the arc length from the top pole over the whole meridian: two quarter circles and the band between them.
		// Both ends sum alike, so the bottom pole's v is exactly 1.
		const double quarterArc = Radius * std::numbers::pi / 2.0;
		const double band = 2.0 * HalfHeight;
		const double length = quarterArc + band + quarterArc;
		constexpr uint32_t PolarStepsPerHalfTurn = 2 * HemisphereRings;
		constexpr size_t RingCount = 2 * (static_cast<size_t>(HemisphereRings) + 1); // Both poles to both equators

		std::array<Ring, RingCount> rings = {};
		for (uint32_t ring = 0; ring <= HemisphereRings; ++ring)
		{
			const double arc = quarterArc * static_cast<double>(ring) / static_cast<double>(HemisphereRings);
			rings[ring] = Ring{ .Polar = GetSineCosine(ring, PolarStepsPerHalfTurn),
				.CenterY = HalfHeight,
				.V = static_cast<float>(arc / length) };
		}
		for (uint32_t ring = 0; ring <= HemisphereRings; ++ring)
		{
			const double arc =
				quarterArc + band + quarterArc * static_cast<double>(ring) / static_cast<double>(HemisphereRings);
			rings[HemisphereRings + 1 + ring] =
				Ring{ .Polar = GetSineCosine(HemisphereRings + ring, PolarStepsPerHalfTurn),
					.CenterY = -HalfHeight,
					.V = static_cast<float>(arc / length) };
		}

		MeshBuilder builder(rings.size() * (Segments + 1), (rings.size() - 2) * Segments * 2);
		AddRevolution(builder, rings);
		return builder.Finish();
	}

	MeshData CreateCylinderMesh()
	{
		const std::array<Ring, 2> rings = { Ring{ .Polar = Equator, .CenterY = HalfHeight, .V = 0.0f },
			Ring{ .Polar = Equator, .CenterY = -HalfHeight, .V = 1.0f } };

		// The side's rings and two caps of a center and Segments rim vertices each, all of Segments + 1 vertices
		MeshBuilder builder((rings.size() + 2) * (Segments + 1), 4 * static_cast<size_t>(Segments));
		AddRevolution(builder, rings);
		AddCap(builder, HalfHeight, true);
		AddCap(builder, -HalfHeight, false);
		return builder.Finish();
	}

}
