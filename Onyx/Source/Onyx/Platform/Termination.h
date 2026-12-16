#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"

#include <string>
#include <vector>

// Termination requests (Core.md §3.3, Automation.md §19): Claude Code and terminals stop a process with SIGINT or
// SIGTERM and escalate after 100 + 400 ms (Auto §2.2), so the reaction does only what cannot wait.
namespace Onyx::Termination {

	// From now on SIGINT, SIGTERM and SIGHUP (POSIX) or a console control event (Windows) remove filesToRemove
	// (absolute paths, unlinked async-signal-safely from paths prepared here) and end the process with exitCode at
	// once, doing no other shutdown work. The editor passes its session file (Automation.md §10.3). A later call
	// replaces the files and the code. IOError when the handlers cannot be installed. Before anything is installed,
	// the files are checked one after another: on Windows a file is first converted, and one that is empty, not
	// well-formed UTF-8 or holds U+0000 fails with InvalidArgument; then, in every build but Dist, while
	// ONYX_TEST_WRITE_ROOTS names a directory, the test write guard (TestWriteGuard.h) checks the file, and one that
	// does not lie inside that directory, or that the guard cannot resolve, such as an empty one on POSIX, ends the
	// process: one Critical log line, a flush of the log and std::abort(). Main thread.
	Result<void> Install(std::vector<std::string> filesToRemove, int exitCode);

}
