#pragma once

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/ModelData.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"
#include "OnyxTools/Import/Internal/GltfSubAssets.h"

#include <cgltf.h>

#include <string_view>
#include <vector>

// The .oxmodel node tree of a glTF document (Design/Assets.md §3.2, rows Scene and Node). Private to OnyxTools' Import
// area (Arch D28); pure; thread-safe for distinct documents.
namespace Onyx::Utils {

	// The node tree of data, a document that GltfSource::Load accepted (so cgltf_validate ruled out cycles and scene
	// roots with parents, and cgltf_parse nodes with two parents): the nodes of data->scene, else of scenes[0], else
	// every root node in index order, in depth-first pre-order; nodes outside that scene are dropped, and a scene root
	// listed again imports once, with a warning. Name: the first of the node's name, its mesh's name and "Node <i>" (i:
	// its index in ModelData::Nodes) that Scene::ValidateEntityName accepts, with one warning per rejected name at its
	// pointer. A matrix goes through DecomposeTransform, with a warning when that fails or the recomposition differs by
	// more than 1e-4 (relative to each basis column's largest entry); a rotation quaternion through ComputeEulerAngles;
	// the translation is multiplied by settings.Scale. Mesh and Materials hold the handles of subAssets: the mesh's,
	// and one material per primitive that IsGltfTrianglePrimitive accepts. Non-finite TRS values take their defaults,
	// a non-finite matrix the identity, a zero quaternion the identity, and a scaled translation beyond the float
	// range the largest float, each with one warning; a skin (bind pose) and EXT_mesh_gpu_instancing (one instance)
	// warn too. With settings.ImportLights a node's KHR_lights_punctual light becomes its Light (BuildGltfLight), and
	// with settings.ImportCameras its camera its Camera (BuildGltfCamera); each light and camera is built at its first
	// use, so one that no imported node uses never warns and a shared one warns once. ParseError naming sourcePath for
	// a scene name that DecodeGltfString refuses or a FindGltfLightRanges failure; a sub-asset missing from subAssets
	// is a programmer error (asserted; Internal where asserts are compiled out).
	Result<ModelData> BuildGltfModel(const cgltf_data& data, const GltfSubAssetTable& subAssets,
		const ModelImportSettings& settings, std::string_view sourcePath, std::vector<AssetDiagnostic>& diagnostics);

}
