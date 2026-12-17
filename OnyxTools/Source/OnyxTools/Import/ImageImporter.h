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

	// Textures from .png, .jpg, .jpeg, .tga and .bmp files (Design/Assets.md §3.3, A9, A10; stb_image stays inside the
	// .cpp, never its process-global flip setters or stbi_loadf on LDR data). Settings are TextureImportSettings.
	//
	// The one product (Texture, 0) is an .oxtex of 4-channel texels (gray, gray-alpha and RGB expand; RGB8 is not a
	// mandatory sampled format), rows top first: RGBA8SRGB for ColorSpace SRGB, RGBA8UNORM for Linear, and RGBA16UNORM
	// for a 16-bit PNG imported Linear (imported SRGB, a 16-bit PNG becomes 8-bit, with an info diagnostic). ICC and
	// gamma chunks are ignored. With GenerateMips the full chain down to 1 × 1 follows, size(i + 1) = max(1,
	// floor(size(i) / 2)), each a separable box filter with exact area weights on odd axes, computed in float in a
	// fixed loop order: SRGB texels are decoded and re-encoded through 256-entry tables (rounded to nearest, never
	// pow), alpha and Linear data are filtered as stored, without alpha weighting. Without it the texture has one mip.
	//
	// Errors: data that stb_image cannot decode, and a side above MaxTextureDimension, which stbi_info reports before
	// anything is decoded; also before decoding, a BMP or TGA whose data ends past the file, naming the bytes needed
	// and the bytes present. A top-down BMP imports like a bottom-up one. No sub-assets.
	class ImageImporter final : public IAssetImporter
	{
	public:
		AssetType GetSourceType() const override { return AssetType::Texture; }
		Result<std::vector<SubAssetDescriptor>> ListSubAssets(const ImportSource& source) const override;
		ImportResult Import(
			const ImportSource& source, std::span<const SubAssetRecord> subAssets, IProductSink& sink) const override;
	};

}
