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

	// Lua scripts, .lua (Design/Assets.md §3.3, A17; Arch §11.1). No settings (std::monostate). The file stays as it is
	// and the importer writes no product: it applies ReadScriptAsset (Onyx/Asset/ScriptAsset.h), the one rule that the
	// loader applies too, so a script that imports also loads. That rule allows at most MaxScriptFileSize bytes of
	// well-formed UTF-8 text, removes a leading UTF-8 byte order mark and refuses a binary chunk (a first byte 0x1B
	// after the mark); its error becomes the import's one error diagnostic. Syntax is not checked here (script.check).
	// No sub-assets.
	class ScriptImporter final : public IAssetImporter
	{
	public:
		AssetType GetSourceType() const override { return AssetType::Script; }
		Result<std::vector<SubAssetDescriptor>> ListSubAssets(const ImportSource& source) const override;
		ImportResult Import(
			const ImportSource& source, std::span<const SubAssetRecord> subAssets, IProductSink& sink) const override;
	};

}
