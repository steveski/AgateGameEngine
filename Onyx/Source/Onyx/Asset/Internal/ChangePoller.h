#pragma once

#include "Onyx/Asset/CookKey.h"
#include "Onyx/Asset/Internal/ProjectScanner.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Hash.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// Hot-reload change detection behind ProjectDirectorySource::PollForChanges (Design/Assets.md §6, Arch §9.3): the
// last scan's files, .meta files and directories under Assets/, checked round-robin within a budget on a monotonic
// clock. A file changed when its stat fails or its size or modification time differs; a racily clean one (modified no
// earlier than 2 s before its hash began) is hashed again, resumably across calls, and returns to stat-only checks
// once a hash begun at least 2 s after its modification time matches. A directory changed when its children (names
// and kinds, ignored names left out) differ; directory modification times are not trusted. Module-private (Arch
// D28); main thread.
namespace Onyx::Utils {

	// A file that polling watches, as the last scan left it
	struct WatchedFile
	{
		std::string Path = {}; // Absolute
		uint64_t Size = 0;
		int64_t ModificationTime = 0;
		std::optional<Digest256> Digest = {}; // nullopt: watched by size and modification time only
		int64_t ReferenceTime = 0;            // When the hash behind Digest began (ReadReferenceTime)
	};

	// A directory that polling watches, with its children as the last scan saw them (ReadDirectoryChildren's form)
	struct WatchedDirectory
	{
		std::string Path = {}; // Absolute
		std::optional<std::vector<DirectoryChild>> Children = {};
	};

	// The polling state of one source; detects only, so it never writes and never changes a registry
	class ChangePoller
	{
	public:
		// The largest budget of one Poll, in milliseconds; a frame passes about one
		static constexpr double MaxBudgetMilliseconds = 60'000.0;

		// Watches directories, then files, from the first of them, and drops the progress of an unfinished hash
		void Reset(std::vector<WatchedDirectory> directories, std::vector<WatchedFile> files);
		// Checks the watched items round-robin for about budgetMilliseconds (std::chrono::steady_clock; at most
		// MaxBudgetMilliseconds, and at least one item even for a budget of 0, a negative one or NaN), continuing
		// where the last call stopped: true at the first change, which the next call checks first again, false after
		// a full round without one or when the budget ends. Holds no file open across calls. False before Reset.
		bool Poll(float budgetMilliseconds);
	private:
		enum class Check : uint8_t
		{
			Unchanged = 0,
			Changed,
			Incomplete // The budget ended inside a hash, which the next call continues
		};

		// A hash of a racily clean file in progress
		struct PendingHash
		{
			size_t File = 0;     // Index into m_Files
			uint64_t Offset = 0; // Bytes hashed so far
			SHA256 Hash = {};
			int64_t ReferenceTime = 0; // When the hash began
		};

		Check CheckDirectory(const WatchedDirectory& directory) const;
		Check CheckFile(size_t index, std::chrono::steady_clock::time_point deadline);
	private:
		std::vector<WatchedDirectory> m_Directories;
		std::vector<WatchedFile> m_Files;
		std::vector<bool> m_IsRacy; // Per file: content checks until a late enough hash matches
		size_t m_Cursor = 0;        // The next item: directories first, then files
		std::optional<PendingHash> m_PendingHash;
	};

}
