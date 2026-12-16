#include "oxpch.h"

#include "OnyxTools/Import/ImageImporter.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/SubAssets.h"
#include "Onyx/Asset/TextureData.h"
#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Result.h"
#include "OnyxTools/Cook/CookedWriters.h"
#include "OnyxTools/Import/Internal/ImageTexture.h"
#include "OnyxTools/Import/Internal/ImportDiagnostics.h"

#include <span>
#include <utility>
#include <variant>
#include <vector>

// The image importer (Design/Assets.md §3.3, A9, A10): the image pipeline of ImageTexture.h with the source's
// settings, then the cooked texture writer.
namespace Onyx {

	Result<std::vector<SubAssetDescriptor>> ImageImporter::ListSubAssets(const ImportSource&) const
	{
		return std::vector<SubAssetDescriptor>();
	}

	ImportResult ImageImporter::Import(
		const ImportSource& source, std::span<const SubAssetRecord>, IProductSink& sink) const
	{
		const auto* settings = std::get_if<TextureImportSettings>(&source.Settings);
		OX_CORE_ASSERT(settings != nullptr, "A Texture source takes TextureImportSettings, not settings alternative {}",
			source.Settings.index());

		std::vector<AssetDiagnostic> diagnostics;
		const Result<TextureData> texture =
			Utils::DecodeImageTexture(source.Bytes.GetBytes(), *settings, diagnostics, source.Path);
		if (!texture.IsOk())
		{
			diagnostics.push_back(Utils::MakeErrorDiagnostic(source.Path, texture.GetError()));
			return Utils::MakeImportResult(std::move(diagnostics));
		}
		Result<Buffer> product = WriteCookedTexture(texture.GetValue());
		if (!product.IsOk())
		{
			diagnostics.push_back(Utils::MakeErrorDiagnostic(source.Path, product.GetError()));
			return Utils::MakeImportResult(std::move(diagnostics));
		}
		const Result<void> written = sink.Write(AssetType::Texture, 0, std::move(product).GetValue());
		if (!written.IsOk())
			diagnostics.push_back(Utils::MakeErrorDiagnostic(source.Path, written.GetError()));
		return Utils::MakeImportResult(std::move(diagnostics));
	}

}
