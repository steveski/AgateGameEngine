#include "oxpch.h"

#include "OnyxTools/Cook/AssetCooker.h"

#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Platform/FileSystem.h"

#include <functional>
#include <span>
#include <string_view>
#include <vector>

// WP 3.0's stub definitions (Arch D109): the engine and the test executables link before WP 3.2 replaces this file.
// Reading reports Unsupported and every cook fails with one Error diagnostic, publishing nothing and writing no .meta.
namespace Onyx {

	namespace {

		// The result of every stubbed operation; operation names it with its input
		Error MakeStubError(std::string_view operation)
		{
			return Error{ .Code = ErrorCode::Unsupported,
				.Message = fmt::format("{} is unsupported: the cooker is a stub", operation),
				.Hint = "WP 3.2 implements the importers and the cooker (Arch D109)" };
		}

		// The one diagnostic of a stubbed cook of the source at path
		AssetDiagnostic MakeStubDiagnostic(std::string_view operation, std::string_view path)
		{
			return AssetDiagnostic{ .Severity = DiagnosticSeverity::Error,
				.Path = std::string(path),
				.Message = MakeStubError(fmt::format("{}(\"{}\")", operation, path)).Message };
		}

	}

	Result<ImportSource> ReadImportSource(
		std::string_view, std::string_view path, AssetType, AssetHandle, ImportSettings)
	{
		return MakeStubError(fmt::format("ReadImportSource(\"{}\")", path));
	}

	CookOutput CookSource(AssetType, const ImportSource& source, std::span<const SubAssetRecord> recorded,
		std::string_view, const std::function<bool(AssetHandle handle)>&)
	{
		return CookOutput{ .Succeeded = false,
			.Diagnostics = { MakeStubDiagnostic("CookSource", source.Path) },
			.SubAssets = std::vector<SubAssetRecord>(recorded.begin(), recorded.end()) };
	}

	AssetCooker::AssetCooker(std::string_view projectDirectory)
		: m_ProjectDirectory(projectDirectory), m_CacheDirectory(JoinPath(projectDirectory, ".onyx/Cache/Cooked"))
	{}

	CookResult AssetCooker::Cook(const AssetMetadata& source, const AssetRegistry&) const
	{
		return CookResult{ .Succeeded = false,
			.Diagnostics = { MakeStubDiagnostic("AssetCooker::Cook", source.Path) } };
	}

}
