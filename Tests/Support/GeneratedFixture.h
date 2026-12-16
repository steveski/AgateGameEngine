#pragma once

#include "Onyx/Core/Base.h"

#include <cstddef>
#include <span>
#include <string_view>

namespace Onyx::Testing {

	// Checks a generated fixture (Design/Testing.md §3, "Generated fixtures"): bytes, which the calling case generated
	// deterministically from Onyx-authored data, against the committed file repositoryPath, read with ReadFixtureFile.
	// - Equal bytes: returns true and writes nothing.
	// - A missing file or other bytes: writes bytes atomically, through Platform's FileSystem, to the candidate
	//   <GetTestOutputDirectory()>/Fixtures/<repositoryPath>, creating its directories; records one doctest MESSAGE
	//   that names repositoryPath, the reason (missing, or both sizes and the first differing byte offset), the
	//   candidate and the command that copies the candidate into the tree, "python3 Scripts/PromoteFixtures.py
	//   --preset <preset> <repositoryPath>", where build/<preset>/ is the build directory that holds the test output
	//   directory; and returns false.
	// - A committed file that cannot be read (IOError, such as a directory) or a candidate that cannot be written:
	//   records one MESSAGE that names the error and returns false; an unreadable file gets no candidate.
	// repositoryPath is a path that PromoteFixtures.py accepts, asserted before anything is read or written: below
	// "Tests/", a valid project path (ValidateProjectPath: relative, '/'-separated, without an empty, "." or ".."
	// segment, and with names that Windows can hold) and without a name that starts with '.', which atomic writes give
	// their temporary files and the script therefore skips.
	// A case wraps the call in CHECK (Testing.md §3, S4); a call that drops the result does not compile, since warnings
	// are errors. It has no REQUIRE or FAIL, and its asserts fire before it reads or writes anything. It logs nothing,
	// so it leaves no Error entry that would fail the test (T6). The candidate is a test-support output, like a
	// golden's .actual image (Testing.md §2.4), so the test write guard's root must hold the test output directory, as
	// it does unless the case narrowed it (§2.3): under a narrowed root, the guard ends the process (one Critical log
	// line, then std::abort) when the candidate of a missing or different fixture is written, so a generator case never
	// narrows it. Main thread, which is not asserted. Inside a running doctest case, the only place where doctest
	// records a MESSAGE: asserted as doctest's test run (never a helper process or static initialization) with a
	// current case (never the moments between cases).
	[[nodiscard]] bool CheckGeneratedFixture(std::string_view repositoryPath, std::span<const std::byte> bytes);

}
