#include "oxpch.h"

#include "OnyxTools/Import/Internal/ImportDiagnostics.h"

#include "Onyx/Core/Log.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx::Utils {

	std::string DescribeError(const Error& error)
	{
		if (error.Hint.empty())
			return error.Message;
		return fmt::format("{}: {}", error.Message, error.Hint);
	}

	AssetDiagnostic MakeErrorDiagnostic(std::string_view path, const Error& error)
	{
		return AssetDiagnostic{ .Severity = DiagnosticSeverity::Error,
			.Path = std::string(path),
			.Pointer = error.Pointer,
			.Message = DescribeError(error) };
	}

	ImportResult MakeImportResult(std::vector<AssetDiagnostic> diagnostics)
	{
		const bool hasError = std::ranges::any_of(diagnostics,
			[](const AssetDiagnostic& diagnostic) { return diagnostic.Severity == DiagnosticSeverity::Error; });
		return ImportResult{ .Succeeded = !hasError, .Diagnostics = std::move(diagnostics) };
	}

}
