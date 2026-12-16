#pragma once

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"

#include <string>
#include <string_view>
#include <vector>

// The diagnostics that importers build from errors (Design/Assets.md §3.1): a failed rule, decoder or sink becomes one
// Error diagnostic about the file, and the import's result follows from its diagnostics. Private to OnyxTools' Import
// area (Arch D28); pure; thread-safe.
namespace Onyx::Utils {

	// The one sentence of an error's diagnostic: error's message, then ": " and its hint when it has one (the form in
	// which AssetDataSource reports errors)
	std::string DescribeError(const Error& error);

	// An Error diagnostic about the file at path, with error's sentence and JSON Pointer
	AssetDiagnostic MakeErrorDiagnostic(std::string_view path, const Error& error);

	// The result of an import that reported diagnostics: Succeeded exactly when none of them is an Error
	ImportResult MakeImportResult(std::vector<AssetDiagnostic> diagnostics);

}
