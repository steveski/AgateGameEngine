#pragma once

#include "Onyx/Asset/MeshData.h"
#include "Onyx/Core/Base.h"

// The geometry of the five built-in meshes (Design/Assets.md §8), which BuiltinAssets::CreateMesh returns. Each has
// one submesh with DefaultMaterialIndex, counter-clockwise outward winding, unit normals, tangents with w = +1 (u runs
// along the tangent, v against the bitangent cross(Normal, Tangent)), TexCoord1 = TexCoord0, white vertex colors, and
// bounds that are the positions' AABB plus a sphere about its center through the farthest vertex. Every call returns
// the same bytes. Module-private (Arch D28); pure; thread-safe.
namespace Onyx::Utils {

	// 1 m edge, centered: 24 vertices and 12 triangles, each face UV 0-1 with image up +Y on the sides, -Z on top and
	// +Z below
	MeshData CreateCubeMesh();
	// Radius 0.5: 33 × 17 grid vertices (561) and 960 triangles, seam at -Z
	MeshData CreateSphereMesh();
	// 1 × 1 m in XZ at y = 0, normal +Y, u = x + 0.5 and v = z + 0.5: 4 vertices and 2 triangles
	MeshData CreatePlaneMesh();
	// Radius 0.5, height 2 along Y (cylinder half-height 0.5): 32 segments, 8 rings per hemisphere plus the band, v
	// proportional to the arc length from the top: 594 vertices and 1024 triangles
	MeshData CreateCapsuleMesh();
	// Radius 0.5, height 1 along Y: 32 segments, the side with u = i / 32 and v from top to bottom, planar caps (the
	// top mapped as the Plane, the bottom mirrored in v): 132 vertices and 128 triangles
	MeshData CreateCylinderMesh();

}
