#include "oxpch.h"

#include "OnyxTools/Import/EnvironmentImporter.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/SubAssets.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Result.h"

#include <span>
#include <string_view>
#include <vector>

// WP 3.0's stub definitions (Arch D109): the engine and the test executables link before WP 3.2 replaces this file.
// ListSubAssets reports Unsupported and Import fails with one Error diagnostic, so nothing is imported yet.
namespace Onyx {

	namespace {

		// The result of every stubbed operation; operation names it with its input
		Error MakeStubError(std::string_view operation)
		{
			return Error{ .Code = ErrorCode::Unsupported,
				.Message = fmt::format("{} is unsupported: the import pipeline is a stub", operation),
				.Hint = "WP 3.2 implements the importers and the cooker (Arch D109)" };
		}

	}

	Result<std::vector<SubAssetDescriptor>> EnvironmentImporter::ListSubAssets(const ImportSource& source) const
	{
		return MakeStubError(fmt::format("EnvironmentImporter::ListSubAssets(\"{}\")", source.Path));
	}

	ImportResult EnvironmentImporter::Import(
		const ImportSource& source, std::span<const SubAssetRecord>, IProductSink&) const
	{
		const Error error = MakeStubError(fmt::format("EnvironmentImporter::Import(\"{}\")", source.Path));
		return ImportResult{ .Succeeded = false,
			.Diagnostics = { AssetDiagnostic{
				.Severity = DiagnosticSeverity::Error, .Path = source.Path, .Message = error.Message } } };
	}

}
