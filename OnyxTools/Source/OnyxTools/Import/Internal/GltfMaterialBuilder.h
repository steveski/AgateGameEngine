#pragma once

#include "Onyx/Asset/MaterialAsset.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"
#include "OnyxTools/Import/Internal/GltfSubAssets.h"
#include "OnyxTools/Import/Internal/GltfWarnings.h"

#include <cgltf.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

// The Material products of a glTF document (Design/Assets.md §3.2, rows Material and Texture slot). Private to
// OnyxTools' Import area (Arch D28); one instance per import, used on one thread.
namespace Onyx::Utils {

	class GltfMaterialBuilder
	{
	public:
		// data is a document that GltfSource::Load accepted, subAssets the import's final sub-asset table and
		// missingTextures the sorted Texture sub-asset indices whose image has no product (missing or undecodable,
		// which the importer has reported); all of them and warnings must outlive the builder
		GltfMaterialBuilder(const cgltf_data& data, const GltfSubAssetTable& subAssets,
			std::span<const uint32_t> missingTextures, const GltfWarnings& warnings);

		// The material of index: a material of data, or the spec's default material for DefaultMaterialIndex
		// (metallic and roughness 1, every other value the glTF default). The linear baseColorFactor RGB and
		// emissiveFactor become sRGB-encoded floats through LinearToSRGB (the exact OETF in double, rounded once);
		// alpha, metallic, roughness, normal scale, occlusion strength, alpha mode and cutoff and double-sided are
		// copied, the glTF defaults written explicitly; KHR_materials_unlit gives Unlit and
		// KHR_materials_emissive_strength EmissiveStrength. A value outside its MaterialAsset range takes the nearest
		// bound and NaN the glTF default, with one warning per field. A slot names the (image, color space) sub-asset
		// (BaseColor and Emissive SRGB, the other three Linear); it stays null with a warning when its texture has no
		// core image, and without one when that image is in missingTextures. TexCoord is KHR_texture_transform's
		// texCoord, else the slot's, and 0 with a warning when it is not 0 or 1; the transform's offset, rotation (rad
		// to deg) and scale are copied, a value that is not finite taking its default with a warning; wrapS and wrapT
		// 10497, 33071 and 33648 give Repeat, ClampToEdge and MirroredRepeat, magFilter 9728 Nearest and any other
		// Linear, and no sampler Repeat, Repeat and Linear, an invalid sampler value taking its default with one
		// warning per sampler. Internal error for a texture missing from subAssets, a programmer error (asserted).
		Result<MaterialAsset> Build(uint32_t index);

	private:
		// A sampler's mapped state
		struct SamplerState
		{
			TextureWrap WrapU = TextureWrap::Repeat;
			TextureWrap WrapV = TextureWrap::Repeat;
			TextureFilter Filter = TextureFilter::Linear;
		};

		Result<TextureSlot> MakeSlot(
			const cgltf_texture_view& view, GltfColorSpace colorSpace, const std::string& pointer);
		void SetTransform(
			const cgltf_texture_transform& transform, const std::string& pointer, TextureSlot& slot) const;
		const SamplerState& GetSampler(const cgltf_sampler& sampler);

		const cgltf_data& m_Data;
		const GltfSubAssetTable& m_SubAssets;
		std::span<const uint32_t> m_MissingTextures;
		const GltfWarnings& m_Warnings;
		std::vector<std::optional<SamplerState>> m_Samplers; // Per sampler, mapped at its first use
	};

}
