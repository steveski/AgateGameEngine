#pragma once

#include "Onyx/Asset/MeshData.h"
#include "Onyx/Core/Base.h"

#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <cstdint>
#include <span>
#include <vector>

// Tangent generation and re-welding for imported meshes (Design/Assets.md §3.2, Tangents row): MikkTSpace on the
// unwelded triangle corners of a primitive, the orthonormal tangent of a normal for primitives without UVs, and the
// re-weld that turns corners back into indexed vertices. Private to OnyxTools' Import area (Arch D28); pure; any
// thread (MikkTSpace keeps no global state).
namespace Onyx::Utils {

	// The vertex of one triangle corner before re-welding: the 64 bytes that a vertex has in the mesh's two streams
	struct CornerVertex
	{
		glm::vec3 Position = { 0.0f, 0.0f, 0.0f };
		MeshVertexAttributes Attributes = {};
	};

	// MikkTSpace's genTangSpaceDefault (angular threshold disabled) over corners, three per triangle in order, with
	// each corner's position, normal and texture coordinate (u, 1 - v) of TexCoord0 (texCoordSet 0) or TexCoord1
	// (texCoordSet 1), the flip that Rendering §3's tangent frame expects. Writes every corner's Attributes.Tangent:
	// a unit xyz and w = ±1. False when MikkTSpace fails (its allocations) or corners cannot be counted in an int, and
	// some tangents may then be written. corners.size() must be a multiple of 3 (asserted).
	bool GenerateMikkTSpaceTangents(std::span<CornerVertex> corners, uint32_t texCoordSet);

	// The tangent of unit normal from Duff et al. 2017, "Building an Orthonormal Basis, Revisited" (JCGT 6(1)): the
	// first vector of the branchless basis around normal, with w = +1
	glm::vec4 ComputeOrthonormalTangent(const glm::vec3& normal);

	// Re-welds corners by bit-exact equality of the position and every attribute, in first-occurrence order: appends
	// each distinct vertex to positions and attributes, whose sizes must be equal (asserted), and one index per corner
	// to indices, offset by the vertices that they held before. A hash table serves the lookups only, so the output
	// never depends on its iteration order.
	void WeldCorners(std::span<const CornerVertex> corners, std::vector<glm::vec3>& positions,
		std::vector<MeshVertexAttributes>& attributes, std::vector<uint32_t>& indices);

}
