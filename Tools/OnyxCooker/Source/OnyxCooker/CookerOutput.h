#pragma once

#include "Onyx/Asset/AssetDiagnostics.h"

#include <cstdio>
#include <string_view>

// What OnyxCooker writes besides files (Design/Assets.md §8): the report goes to stdout and the usage to stderr, and
// diagnostics and failures go to stderr through Core's loggers (Arch §12.2). Main thread.
namespace Onyx::Cooker {

	// Writes text to stream whole and flushes it; false when either fails (a closed pipe, a full disk). A text-mode
	// stream on Windows writes each LF as CR LF, which a JSON reader takes as whitespace.
	bool WriteToStream(std::FILE* stream, std::string_view text);

	// Logs diagnostic with the App logger at its severity (Info, Warning or Error) as "<file>: <Message>", or as
	// "<file> at <Pointer>: <Message>" when it has a pointer, the form of AssetManager's log lines. file names the
	// file concerned for the reader of the log.
	void LogDiagnostic(const AssetDiagnostic& diagnostic, std::string_view file);

}
