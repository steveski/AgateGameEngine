#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"

#include <string>
#include <vector>

// Termination requests (Core.md §3.3, Automation.md §19): Claude Code and terminals stop a process with SIGINT or
// SIGTERM and escalate after 100 + 400 ms (Auto §2.2), so the reaction does only what cannot wait.
//
// WP 2.0 ships stub definitions (Arch D109) that WP 2.4 replaces: until then Install returns Unsupported.
namespace Onyx::Termination {

	// From now on SIGINT, SIGTERM and SIGHUP (POSIX) or a console control event (Windows) remove filesToRemove
	// (absolute paths, unlinked async-signal-safely from paths prepared here) and end the process with exitCode at
	// once, doing no other shutdown work. The editor passes its session file (Automation.md §10.3). A later call
	// replaces the files and the code. IOError when the handlers cannot be installed. Main thread.
	Result<void> Install(std::vector<std::string> filesToRemove, int exitCode);

}
