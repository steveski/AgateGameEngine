#pragma once

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/SubAssets.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"
#include "OnyxTools/Import/AssetImporter.h"

#include <span>
#include <vector>

namespace Onyx {

	// glTF 2.0 models, .gltf and .glb (Design/Assets.md §3.2, Arch §9.2, D35; cgltf stays inside the .cpp). Settings
	// are ModelImportSettings: Scale (baked into positions, node translations, light ranges and camera distances, A7),
	// GenerateTangents, ImportLights and ImportCameras.
	//
	// Sub-assets (§2.3): Mesh per glTF mesh (Index = mesh index, Name = mesh.name); Material per glTF material (Index =
	// material index, Name = material.name), plus DefaultMaterialIndex for the spec's default material when a
	// primitive has none; Texture per (image, color space) that a material slot uses (Index = 2 × image index + 0 for
	// SRGB, 1 for Linear; Name = image.name, else the decoded URI's file name, else empty).
	//
	// Products, in (Type, Index) order: (Texture, i) as ImageImporter cooks the image with the index's color space and
	// GenerateMips true (the full chain); (Model, 0), the .oxmodel node tree (§4: Onyx units and conventions,
	// sub-assets named by handle); (Mesh, i), one .oxmesh of all of a glTF mesh's triangle primitives; (Material, i),
	// plain canonical .oxmat JSON. An image that is missing or undecodable leaves its slots null with a warning and has
	// no product.
	//
	// Limits and safety (§3.2, §10): a source at most MaxSourceFileSize bytes; cgltf parses with a counting allocator
	// (MaxGltfAllocationSize in total) and a file sandbox that serves only ImportSource::Files, so a file shorter than
	// its buffer's byteLength is an error; at most MaxGltfNodes nodes, MaxSubAssets sub-assets, MaxMeshVertices
	// vertices and MaxMeshIndices indices per mesh; every buffer view, accessor and sparse range is checked with
	// 64-bit arithmetic before cgltf_validate (cgltf's saturating number parsing makes a count beyond LLONG_MAX arrive
	// as LLONG_MAX, which fails these checks), and an accessor without a buffer view must have a count that fits the
	// mesh product's uint32_t counts (else an error at "/accessors/<i>/count") before anything is allocated; Import
	// also refuses, before cgltf_validate, parent links that form a cycle and a node deeper than MaxGltfNodeDepth,
	// each an error at "/nodes/<i>";
	// extensionsRequired may name only KHR_texture_transform, KHR_mesh_quantization, KHR_materials_unlit,
	// KHR_materials_emissive_strength and KHR_lights_punctual (any other is an error at "/extensionsRequired/<i>");
	// sparse indices and non-finite positions are errors. Points and lines are dropped, skins import in bind pose and
	// morph targets are ignored, each with a warning.
	//
	// Non-finite numbers (§3.2): importers never pass the writers a value that they refuse. Where §3.2 gives no rule,
	// ±Inf in a field that has a range becomes the range bound, and NaN, or ±Inf in a field without a range, becomes
	// the field's default, each case with one warning per field or accessor at its JSON Pointer; non-finite normals
	// and tangents follow their own rows. A writer's InvalidArgument therefore marks an importer defect and fails the
	// cook with an error.
	//
	// Clamps (§3.2, §8): a light's intensity clamps to its Arch §10.3 range and its cone angles to [1, 89] (outer) and
	// [0, outer - 1] (inner) degrees; a camera's NearClip is max(znear × Scale, 0.001 m), and its other values clamp to
	// CameraComponent's ranges (Arch §10.3). Each clamp gives one warning at the clamped field's JSON Pointer, such as
	// "/extensions/KHR_lights_punctual/lights/<i>/intensity" or "/cameras/<i>/perspective/yfov", which OnyxCooker's
	// report keeps.
	class GltfImporter final : public IAssetImporter
	{
	public:
		AssetType GetSourceType() const override { return AssetType::Model; }
		Result<std::vector<SubAssetDescriptor>> ListSubAssets(const ImportSource& source) const override;
		ImportResult Import(
			const ImportSource& source, std::span<const SubAssetRecord> subAssets, IProductSink& sink) const override;
	};

}
