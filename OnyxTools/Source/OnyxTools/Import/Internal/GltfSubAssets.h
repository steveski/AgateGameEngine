#pragma once

#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/SubAssets.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"

#include <cgltf.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

// The sub-assets of a glTF model (Design/Assets.md §2.3, GltfImporter.h): which primitives become submeshes, which
// (image, color space) pairs the materials use, the list that ListSubAssets returns and the handle table that Import
// receives. Private to OnyxTools' Import area (Arch D28); pure; thread-safe for distinct documents.
namespace Onyx::Utils {

	// The color space of a texture sub-asset: Index = 2 × image index + the color space
	enum class GltfColorSpace : uint32_t
	{
		SRGB = 0, // BaseColor and Emissive slots
		Linear    // MetallicRoughness, Normal and Occlusion slots
	};

	// True for a primitive that becomes a submesh (§3.2 Primitive row): triangles, a strip or a fan, with POSITION.
	// Points and lines are dropped, and so is a primitive without POSITION, each with a warning.
	bool IsGltfTrianglePrimitive(const cgltf_primitive& primitive);

	// The Texture sub-asset index of the texture view's core image in colorSpace; nullopt when the view has no
	// texture or the texture has no core source (only KHR_texture_basisu or EXT_texture_webp). The index fits a
	// uint32_t for every document that cgltf can hold within MaxGltfAllocationSize.
	std::optional<uint32_t> GetGltfTextureIndex(
		const cgltf_data& data, const cgltf_texture_view& view, GltfColorSpace colorSpace);

	// ListSubAssets of a parsed document, which reads no buffer: one Texture per (image, color space) that a material
	// slot uses, named by the image's name, else its decoded URI's file name, else empty; one Mesh per mesh and one
	// Material per material, named by their names; and the Material DefaultMaterialIndex, unnamed, when a primitive
	// that IsGltfTrianglePrimitive accepts has no material. In ascending (Kind, Index) order, Kind by AssetType value.
	// ParseError naming sourcePath for more than MaxSubAssets entries, or for a name that DecodeGltfString refuses.
	Result<std::vector<SubAssetDescriptor>> ListGltfSubAssets(const cgltf_data& data, std::string_view sourcePath);

	// The handles of an import's final sub-asset table (IAssetImporter::Import's subAssets, in .meta order), found
	// by (Kind, Index)
	class GltfSubAssetTable
	{
	public:
		explicit GltfSubAssetTable(std::span<const SubAssetRecord> records);

		// The handle of sub-asset (kind, index); nullopt when the table has no such entry
		std::optional<AssetHandle> Find(AssetType kind, uint32_t index) const;

	private:
		struct Entry
		{
			AssetType Kind = AssetType::None;
			uint32_t Index = 0;
			AssetHandle Handle = {};
		};

		std::vector<Entry> m_Entries; // Sorted by (Kind, Index)
	};

}
