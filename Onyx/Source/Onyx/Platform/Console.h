#pragma once

#include "Onyx/Core/Base.h"

// The Windows console of Onyx executables (Core.md §3.3, Auto §5, Runtime.md §13); both functions do nothing on Linux
// and macOS, so callers need no platform #if. Main thread, at startup, before anything writes to the standard streams.
//
// WP 2.0 ships stub definitions (Arch D109) that WP 2.4 replaces: until then both functions do nothing on every OS.
namespace Onyx::Console {

	// Frees the console when this process is its only process (FreeConsole), so the GUI editor launched from Explorer
	// closes the console window Windows created for it while a terminal it was started from keeps it
	void DetachIfSoleOwner();
	// For WIN32_EXECUTABLE players: checks stdin, stdout and stderr; a stream is absent when GetStdHandle returns null
	// or INVALID_HANDLE_VALUE or GetFileType returns FILE_TYPE_UNKNOWN. Only if one is absent it attaches to the
	// parent's console (AttachConsole(ATTACH_PARENT_PROCESS)) and reopens exactly the absent streams on CONIN$ or
	// CONOUT$. A redirected stream (a pipe from the exporter's "--version --json" probe or player.run, a file) is never
	// touched, so --version, --help and usage text reach a parent console and still reach pipes.
	void AttachToParent();

}
