#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"

#include <string>
#include <string_view>

namespace Onyx::Testing {

	// A fresh directory TestOutput/Temp/<test>-<pid>-<n>/ for one test (Design/Testing.md §3), where <test> is the
	// running case's (or helper's) name reduced to ASCII letters, digits and '_' (at most 48 characters), <pid> this
	// process's ID and <n> a per-process counter, so parallel processes and repeated constructions never share one.
	// The destructor removes it after a passing test and keeps it, naming it on stderr, after a failing one (a failed
	// check or ReportFailure, recorded by TestMain's doctest listener, or an exception leaving the scope). Platform's
	// FileSystem only (Arch §8.1). Main thread.
	class TempDirectory
	{
	public:
		// Creates the directory; throws std::runtime_error naming it when that fails, which fails the case
		TempDirectory();
		~TempDirectory();

		TempDirectory(const TempDirectory&) = delete;
		TempDirectory& operator=(const TempDirectory&) = delete;

		// The directory's absolute path, '/'-separated, without a trailing '/'
		const std::string& GetPath() const { return m_Path; }

		// Copies the committed file or directory repositoryPath (relative to the repository root, e.g. a fixture
		// project "Tests/Data/Projects/Empty") into destination (relative to GetPath(); "" is GetPath() itself). A
		// directory's contents are copied recursively into destination; a file is copied to destination, or to its own
		// name in GetPath() when destination is "". Missing directories are created and existing files replaced. Never
		// follows symbolic links: a link in the source fails with PathOutsideProject. Both paths must pass
		// ValidateProjectPath (destination unless empty).
		Result<void> CopyFrom(std::string_view repositoryPath, std::string_view destination = "");
	private:
		std::string m_Path;
		int m_UncaughtExceptions = 0; // At construction: a higher count at destruction means the scope is unwinding
	};

}
