#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"

#include <string>
#include <string_view>

// The test write guard (Design/Testing.md §2.3, Design/Core.md §3.1, Arch §16.1; docs/Decisions.md, 2.amend-4, I-b).
// While the environment variable ONYX_TEST_WRITE_ROOTS names a directory, every Platform function that creates,
// changes or removes an entry first checks that the change lies inside that directory, the write root, and a change
// outside it ends the process before it happens, with one Critical log line that names the function, the path as
// given, its resolved form and the root, a flush of the log and std::abort(). The guarded functions are FileSystem's
// WriteFileAtomic, Copy (its target), CreateDirectories, Remove, RemoveAll and Move (both paths), AtomicFileWriter's
// Create and Commit, Core's log-file hook Detail::OpenFileForAppend with its rollover, and the files that
// Termination::Install prepares for removal. A path is resolved as the OS call will resolve it, and a path that
// cannot be resolved counts as outside. Tests/Support's TestMain confines every test process, doctest runs and
// helpers alike, to build/<preset>/TestOutput: an unset or empty variable becomes that directory, which children
// inherit, a value at or below it stays, and any other value ends the process with exit code 1 before a case or
// helper runs, so no test changes the tree outside TestOutput through Platform.
// The guard does not see the test's own OS calls, programs without Onyx's Platform code (scripts, CMake), Dist builds,
// or a link that another process swaps between the check and the change; non-Dist Onyx programs that a test starts
// inherit the variable and are guarded. Absent in Dist, which ships no tests.
namespace Onyx::TestWriteGuard {

#ifndef OX_DIST
	// The variable that names the write root: one absolute directory, read on every guarded call; unset or empty
	// confines nothing. Only the one root exists now; a later work package may make it a list through a
	// docs/Decisions.md entry (Design/Testing.md §2.3).
	inline constexpr std::string_view RootsVariable = "ONYX_TEST_WRITE_ROOTS";

	// The physical form of directory as the guard resolves a write root: every link on it followed, a link at
	// directory itself too, "." and ".." resolved as the OS resolves them, and a part that does not exist yet kept as
	// text; '/'-separated, without a trailing '/' unless it is a root. InvalidArgument when directory is not absolute,
	// holds U+0000, ends in a link to nothing or has a "." or ".." segment after a part that does not exist yet, and on
	// Windows also when it is not well-formed UTF-8 or its absolute form starts with no root: a "\\?\" path whose rest
	// starts neither with "UNC" in upper case and a separator, nor with a drive letter, ':' and a separator, nor with
	// a separator ("\\?\C:", "\\?\unc\server\share", "\\?\Volume{...}\", "\\?\GLOBALROOT\..."); the OS error when it
	// cannot be resolved otherwise ("\\?\UNC\server", a directory that cannot be searched, a loop of links). Reads the
	// file system only. Thread-safe.
	Result<std::string> ResolveRoot(std::string_view directory);
	// True when path is directory itself or lies below it by whole segments, both resolved forms: "/T/Inside/x" and
	// "/T/Inside" lie at or below "/T/Inside", "/T/InsideX" does not. Compares bytes. Pure.
	bool IsAtOrBelow(std::string_view path, std::string_view directory);
#endif

}
