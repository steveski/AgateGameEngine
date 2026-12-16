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

	// TrueType and OpenType fonts, .ttf and .otf (Design/Assets.md §3.3, A13). No settings (std::monostate). The file
	// stays as it is and the importer writes no product: a font is validated, because stb_truetype, which the Renderer
	// rasterizes face 0 with, is unsafe on malformed files ("NO SECURITY GUARANTEE"). The checks run where a font is
	// imported (asset.import, OnyxCooker), so a failing font is reported in the editor; loading itself checks nothing
	// (Onyx/Asset/FontAsset.h), and fonts are trusted data (§10, §14).
	//
	// Checks, in order: at most MaxFontFileSize bytes; an sfnt table directory inside the file with cmap, head, hhea
	// and hmtx, plus glyf and loca or "CFF "; stbtt_InitFont on face 0 (a collection is a warning: only face 0 is
	// used); an SDF render of every glyph of ASCII 32-126. Each failure is an error naming the check. No sub-assets.
	class FontImporter final : public IAssetImporter
	{
	public:
		AssetType GetSourceType() const override { return AssetType::Font; }
		Result<std::vector<SubAssetDescriptor>> ListSubAssets(const ImportSource& source) const override;
		ImportResult Import(
			const ImportSource& source, std::span<const SubAssetRecord> subAssets, IProductSink& sink) const override;
	};

}
