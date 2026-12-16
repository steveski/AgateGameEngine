#pragma once

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/MeshData.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"

#include <cgltf.h>

#include <cstddef>
#include <string_view>
#include <vector>

// The .oxmesh of one glTF mesh (Design/Assets.md §3.2, rows Primitive, Attributes, Normals, Tangents and Mesh).
// Private to OnyxTools' Import area (Arch D28); pure; thread-safe for distinct documents.
namespace Onyx::Utils {

	// The mesh data of mesh meshIndex of data, a document that GltfSource::Load accepted (ranges checked, buffers
	// loaded, cgltf_validate passed). One submesh per primitive that IsGltfTrianglePrimitive accepts, in primitive
	// order, whose MaterialIndex is the primitive's material index or DefaultMaterialIndex; strips and fans become
	// lists by the spec's formulas, missing indices are generated and index-degenerate triangles removed. Positions are
	// multiplied by settings.Scale. Normals that are absent, non-finite or zero-length make the primitive's normals
	// flat and its TANGENT ignored; other normals are renormalized. A valid TANGENT is kept under IfMissing
	// (renormalized, w snapped to ±1); every other primitive gets MikkTSpace tangents on the UV set of its material's
	// normal texture, or Duff et al.'s orthonormal tangent without UVs; corners are re-welded per primitive. The
	// bounds are the positions' AABB and the sphere about its center through the farthest vertex. Appends one warning
	// per dropped primitive, ignored morph target list, rejected attribute and replaced value set to diagnostics.
	// ParseError naming sourcePath at the offending value's JSON Pointer for sparse or view-less indices, non-finite
	// positions (Scale applied), more than MaxMeshVertices vertices or MaxMeshIndices indices, and bounds beyond the
	// float range.
	Result<MeshData> BuildGltfMesh(const cgltf_data& data, size_t meshIndex, const ModelImportSettings& settings,
		std::string_view sourcePath, std::vector<AssetDiagnostic>& diagnostics);

}
