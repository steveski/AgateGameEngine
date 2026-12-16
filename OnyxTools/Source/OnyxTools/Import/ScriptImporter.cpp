#include "oxpch.h"

#include "OnyxTools/Import/ScriptImporter.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/ScriptAsset.h"
#include "Onyx/Asset/SubAssets.h"
#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Result.h"
#include "OnyxTools/Import/Internal/ImportDiagnostics.h"

#include <span>
#include <vector>

// The script importer (Design/Assets.md §3.3, A17). The loader's own rule, ReadScriptAsset, decides: it checks the
// size first, so an oversized file is refused before anything is copied, and a script that imports also loads. The
// file is used as it is, so nothing is cooked.
namespace Onyx {

	Result<std::vector<SubAssetDescriptor>> ScriptImporter::ListSubAssets(const ImportSource&) const
	{
		return std::vector<SubAssetDescriptor>();
	}

	ImportResult ScriptImporter::Import(
		const ImportSource& source, std::span<const SubAssetRecord>, IProductSink&) const
	{
		OX_CORE_ASSERT(IsImportSettingsOf(AssetType::Script, source.Settings),
			"A Script source takes no import settings (std::monostate), not settings alternative {}",
			source.Settings.index());
		const Result<ScriptAsset> script = ReadScriptAsset(source.Bytes, source.Path);
		if (!script.IsOk())
			return Utils::MakeImportResult({ Utils::MakeErrorDiagnostic(source.Path, script.GetError()) });
		return Utils::MakeImportResult({});
	}

}
