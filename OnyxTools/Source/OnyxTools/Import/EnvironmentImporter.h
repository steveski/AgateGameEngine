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

	// Equirectangular HDR environments from Radiance .hdr files (Design/Assets.md §3.3, Arch §9.2; stb_image stays
	// inside the .cpp). No settings (std::monostate). OnyxCooker --engine-environment cooks the built-in environments
	// with it at build time (§8).
	//
	// The one product (Environment, 0) is an .oxenv of RGBA16_SFLOAT texels, alpha 1, row 0 the zenith, decoded with
	// stbi_loadf_from_memory to 4 channels. Per channel, NaN and negative values become 0 and values above 65504, +Inf
	// included, become 65504 (the kloofendal sun peaks at 73,472, Assets H1), the number of clamped values reported as
	// an info diagnostic; each float then converts to the nearest half, ties to even. A width other than 2 × height is
	// a warning.
	//
	// Errors: data that stbi_is_hdr_from_memory rejects or stb_image cannot decode, and a side above
	// MaxTextureDimension. No sub-assets.
	class EnvironmentImporter final : public IAssetImporter
	{
	public:
		AssetType GetSourceType() const override { return AssetType::Environment; }
		Result<std::vector<SubAssetDescriptor>> ListSubAssets(const ImportSource& source) const override;
		ImportResult Import(
			const ImportSource& source, std::span<const SubAssetRecord> subAssets, IProductSink& sink) const override;
	};

}
