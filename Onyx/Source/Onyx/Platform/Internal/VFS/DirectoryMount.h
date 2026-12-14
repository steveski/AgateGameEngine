#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/Internal/VFS/Mount.h"

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Onyx::Utils {

	// An OS directory mounted read-only (Core.md §3.2, C11). Each segment of a path is looked up in a listing of its
	// directory, so a lookup is exact-case on case-insensitive file systems too, and a symbolic link on the way fails
	// with PathOutsideProject, so no read leaves the mount. Listings are cached and revalidated by the directory's
	// modification time; a listing taken less than SettleTime after that time is taken again on every lookup, because a
	// change within the same tick of a coarse file-system clock keeps the time (git's "racy clean" rule). The tree
	// holds the regular files and directories whose virtual paths pass ValidateProjectPath; links, devices, sockets and
	// pipes are not listed. A file is opened without following a link at its own name, so a file that another process
	// replaces with a link after the lookup fails with PathOutsideProject; a directory on its path that another process
	// swaps for a link between the lookup and the open is still followed (KI-2.4-6). Thread-safe: the cache sits behind
	// a mutex and its listings are immutable snapshots.
	class DirectoryMount final : public Mount
	{
	public:
		// How long after the directory's modification time a listing must have begun to be trusted, in nanoseconds
		// (Assets.md §6 uses the same 2 s for its scans)
		static constexpr int64_t SettleTime = 2'000'000'000;

		// directory: an absolute directory, '/'-separated
		explicit DirectoryMount(std::string directory);

		bool Exists(const VirtualPath& path) const override;
		Result<Buffer> ReadFile(const VirtualPath& path, uint64_t maxSize) const override;
		Result<Scope<VFSFile>> OpenFile(const VirtualPath& path) const override;
		Result<std::vector<VFSEntry>> List(const VirtualPath& path, bool recursive) const override;
		Result<int64_t> GetModificationTime(const VirtualPath& path) const override;
	private:
		// The entries of one directory as one snapshot
		struct Listing
		{
			int64_t ModificationTime = 0; // Of the directory, before it was listed
			int64_t ListedAt = 0;         // Wall-clock time when the listing began, in nanoseconds since 1970
			std::map<std::string, FileType, std::less<>> Types = {}; // Entry name → type
			ProjectPathSet Names = {}; // The names that are valid project-path segments, for case hints
		};

		// What a path names
		enum class EntryKind : uint8_t
		{
			Missing = 0,
			File,
			Directory,
			Other // A device, socket or pipe
		};

		struct Resolution
		{
			EntryKind Kind = EntryKind::Missing;
			std::optional<std::string> Equivalent = {}; // Missing only: the path below the root that path folds to
		};

		// Walks path through the listings; PathOutsideProject at a symbolic link, IOError when a listing fails
		Result<Resolution> Resolve(const VirtualPath& path) const;
		// The existing path (below the root) that unresolved, the rest of a path from directory on, folds equal to
		std::optional<std::string> FindEquivalent(
			const Listing& listing, std::string_view directory, std::string_view unresolved) const;
		// The current listing of the directory below the root ("" for the mount's own directory)
		Result<Ref<const Listing>> GetListing(std::string_view relativeDirectory) const;
		// The OS path of a path below the root
		std::string GetOSPath(std::string_view relativePath) const;
	private:
		std::string m_Directory;
		mutable std::mutex m_ListingsMutex;
		mutable std::map<std::string, Ref<const Listing>, std::less<>> m_Listings; // Directory below the root → listing
	};

}
