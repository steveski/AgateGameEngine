#include "oxpch.h"

#include "Onyx/Platform/Internal/VFS/DirectoryMount.h"

#include "Onyx/Platform/Internal/NativeFileSystem.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx::Utils {

	namespace {

		// The wall clock in nanoseconds since 1970, the epoch of FileInfo::ModificationTime. It only decides whether a
		// cached listing may be trusted, never what a lookup returns, and no simulation reads it (Arch §14).
		int64_t GetWallClockTime()
		{
			const auto sinceEpoch = std::chrono::system_clock::now().time_since_epoch();
			return static_cast<int64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(sinceEpoch).count());
		}

		// A file of a directory mount for random access through the OS file, which it owns and closes; ReadAt is
		// thread-safe (positional reads)
		class DirectoryFile final : public VFSFile
		{
		public:
			DirectoryFile(const NativeFileSystem::OpenedFile& file, std::string osPath)
				: m_Handle(file.Handle), m_Size(file.Size), m_OSPath(std::move(osPath))
			{}
			~DirectoryFile() override { NativeFileSystem::Close(m_Handle); }

			DirectoryFile(const DirectoryFile&) = delete;
			DirectoryFile& operator=(const DirectoryFile&) = delete;

			// As File::ReadAt: min(destination.size(), size - offset) bytes, fewer only when the file shrank
			Result<size_t> ReadAt(uint64_t offset, std::span<std::byte> destination) const override
			{
				if (offset >= m_Size)
					return size_t{ 0 };
				const auto count = static_cast<size_t>(std::min<uint64_t>(destination.size(), m_Size - offset));
				size_t filled = 0;
				while (filled < count)
				{
					Result<size_t> read = NativeFileSystem::ReadAt(
						m_Handle, offset + filled, destination.subspan(filled, count - filled), m_OSPath);
					if (!read.IsOk())
						return read.GetError();
					if (read.GetValue() == 0)
						break;
					filled += read.GetValue();
				}
				return filled;
			}

			uint64_t GetSize() const override { return m_Size; }
		private:
			NativeFileSystem::NativeHandle m_Handle = NativeFileSystem::InvalidHandle;
			uint64_t m_Size = 0; // At open
			std::string m_OSPath;
		};

		// linkPath: the part of path below the root that names the link
		Error MakeLinkError(const VirtualPath& path, std::string_view linkPath)
		{
			const std::string message = linkPath.size() == path.Relative.size()
				? fmt::format("The virtual path {} is a symbolic link, which the virtual file system never follows",
					  NativeFileSystem::QuotePath(path.Full))
				: fmt::format("The virtual path {} passes through the symbolic link {}, which the virtual file system "
							  "never follows",
					  NativeFileSystem::QuotePath(path.Full),
					  NativeFileSystem::QuotePath(fmt::format("{}/{}", path.Root, linkPath)));
			return Error{ .Code = ErrorCode::PathOutsideProject,
				.Message = message,
				.Hint = "Replace the link with the files or the directory that it points to" };
		}

		Error MakeSpecialFileError(const VirtualPath& path)
		{
			return Error{ .Code = ErrorCode::NotFound,
				.Message =
					fmt::format("The virtual path {} names a device, socket or pipe, neither a file nor a directory",
						NativeFileSystem::QuotePath(path.Full)) };
		}

		std::optional<std::string_view> ToView(const std::optional<std::string>& text)
		{
			if (!text.has_value())
				return std::nullopt;
			return std::string_view(*text);
		}

	}

	DirectoryMount::DirectoryMount(std::string directory)
		: m_Directory(std::move(directory))
	{}

	bool DirectoryMount::Exists(const VirtualPath& path) const
	{
		const Result<Resolution> resolved = Resolve(path);
		return resolved.IsOk()
			&& (resolved.GetValue().Kind == EntryKind::File || resolved.GetValue().Kind == EntryKind::Directory);
	}

	Result<Buffer> DirectoryMount::ReadFile(const VirtualPath& path, uint64_t maxSize) const
	{
		const Result<Scope<VFSFile>> opened = OpenFile(path);
		if (!opened.IsOk())
			return opened.GetError();
		const VFSFile& file = *opened.GetValue();
		const uint64_t size = file.GetSize();
		if (size > maxSize)
			return MakeFileTooLargeError(path, size, maxSize);

		Buffer data(static_cast<size_t>(size));
		const Result<size_t> read = file.ReadAt(0, data.GetBytes());
		if (!read.IsOk())
			return read.GetError();
		if (read.GetValue() != data.GetSize())
		{
			return Error{ .Code = ErrorCode::IOError,
				.Message = fmt::format("The file {} became shorter while it was read, from {} to {} bytes",
					NativeFileSystem::QuotePath(GetOSPath(path.Relative)), size, read.GetValue()) };
		}
		return data;
	}

	Result<Scope<VFSFile>> DirectoryMount::OpenFile(const VirtualPath& path) const
	{
		const Result<Resolution> resolved = Resolve(path);
		if (!resolved.IsOk())
			return resolved.GetError();
		switch (resolved.GetValue().Kind)
		{
			case EntryKind::Missing:
				return MakeMissingPathError(path, ToView(resolved.GetValue().Equivalent));
			case EntryKind::Directory:
				return MakeDirectoryReadError(path);
			case EntryKind::Other:
				return MakeSpecialFileError(path);
			case EntryKind::File:
				break;
		}

		// The file itself is opened without following a link (O_NOFOLLOW, FILE_FLAG_OPEN_REPARSE_POINT), so a file that
		// another process replaces with a link after the lookup is refused, not followed out of the mount
		std::string osPath = GetOSPath(path.Relative);
		const Result<NativeFileSystem::OpenedFile> opened = NativeFileSystem::OpenForReading(osPath, false);
		if (!opened.IsOk())
		{
			// Removed since the listing
			if (opened.GetError().Code == ErrorCode::NotFound)
				return MakeMissingPathError(path, std::nullopt);
			const Result<FileInfo> info = NativeFileSystem::GetInfo(osPath);
			if (info.IsOk() && info.GetValue().Type == FileType::Symlink)
				return MakeLinkError(path, path.Relative);
			return opened.GetError();
		}
		return Scope<VFSFile>(CreateScope<DirectoryFile>(opened.GetValue(), std::move(osPath)));
	}

	Result<std::vector<VFSEntry>> DirectoryMount::List(const VirtualPath& path, bool recursive) const
	{
		const Result<Resolution> resolved = Resolve(path);
		if (!resolved.IsOk())
			return resolved.GetError();
		switch (resolved.GetValue().Kind)
		{
			case EntryKind::Missing:
				return MakeMissingPathError(path, ToView(resolved.GetValue().Equivalent));
			case EntryKind::File:
				return MakeFileListError(path);
			case EntryKind::Other:
				return MakeSpecialFileError(path);
			case EntryKind::Directory:
				break;
		}

		// A fresh listing, since the cached ones hold no sizes, which change without the directory's time
		const Result<std::vector<DirectoryEntry>> listed =
			FileSystem::ListDirectory(GetOSPath(path.Relative), recursive);
		if (!listed.IsOk())
		{
			if (listed.GetError().Code == ErrorCode::NotFound)
				return MakeMissingPathError(path, std::nullopt);
			return listed.GetError();
		}

		// Sorted by path bytes already; ListDirectory never descends through a link, and the contents of a directory
		// whose virtual path fails ValidateProjectPath fail it too
		std::vector<VFSEntry> entries;
		for (const DirectoryEntry& entry : listed.GetValue())
		{
			if (entry.Type != FileType::File && entry.Type != FileType::Directory)
				continue;
			if (!ValidateProjectPath(JoinPath(path.Full, entry.Path)).IsOk())
				continue;
			entries.push_back(VFSEntry{ .Path = entry.Path,
				.IsDirectory = entry.Type == FileType::Directory,
				.Size = entry.Type == FileType::File ? entry.Size : 0 });
		}
		return entries;
	}

	Result<int64_t> DirectoryMount::GetModificationTime(const VirtualPath& path) const
	{
		const Result<Resolution> resolved = Resolve(path);
		if (!resolved.IsOk())
			return resolved.GetError();
		switch (resolved.GetValue().Kind)
		{
			case EntryKind::Missing:
				return MakeMissingPathError(path, ToView(resolved.GetValue().Equivalent));
			case EntryKind::Other:
				return MakeSpecialFileError(path);
			case EntryKind::File:
			case EntryKind::Directory:
				break;
		}

		// A file's time changes without its directory's, so it is read now, never from a listing
		const Result<FileInfo> info = FileSystem::GetInfo(GetOSPath(path.Relative));
		if (!info.IsOk())
		{
			if (info.GetError().Code == ErrorCode::NotFound)
				return MakeMissingPathError(path, std::nullopt);
			return info.GetError();
		}
		return info.GetValue().ModificationTime;
	}

	Result<DirectoryMount::Resolution> DirectoryMount::Resolve(const VirtualPath& path) const
	{
		Result<Ref<const Listing>> listing = GetListing({});
		if (!listing.IsOk())
		{
			// The mounted directory was removed
			if (listing.GetError().Code == ErrorCode::NotFound)
				return Resolution{};
			return listing.GetError();
		}
		if (path.Relative.empty())
			return Resolution{ .Kind = EntryKind::Directory };

		Ref<const Listing> current = std::move(listing).GetValue();
		for (size_t start = 0;;)
		{
			const size_t end = path.Relative.find('/', start);
			const std::string_view name =
				path.Relative.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
			const auto entry = current->Types.find(name);
			if (entry == current->Types.end())
			{
				return Resolution{ .Kind = EntryKind::Missing,
					.Equivalent =
						FindEquivalent(*current, path.Relative.substr(0, start), path.Relative.substr(start)) };
			}

			const bool isLast = end == std::string_view::npos;
			const std::string_view resolvedPath = path.Relative.substr(0, end);
			switch (entry->second)
			{
				case FileType::Symlink:
					return MakeLinkError(path, resolvedPath);
				case FileType::File:
					return Resolution{ .Kind = isLast ? EntryKind::File : EntryKind::Missing };
				case FileType::Other:
					return Resolution{ .Kind = isLast ? EntryKind::Other : EntryKind::Missing };
				case FileType::Directory:
					break;
			}
			if (isLast)
				return Resolution{ .Kind = EntryKind::Directory };

			Result<Ref<const Listing>> next = GetListing(resolvedPath);
			if (!next.IsOk())
			{
				if (next.GetError().Code == ErrorCode::NotFound)
					return Resolution{};
				return next.GetError();
			}
			current = std::move(next).GetValue();
			start = end + 1;
		}
	}

	std::optional<std::string> DirectoryMount::FindEquivalent(
		const Listing& listing, std::string_view directory, std::string_view unresolved) const
	{
		std::string equivalent(directory);
		const Listing* current = &listing;
		Ref<const Listing> held; // Keeps the listings below the first alive
		for (size_t start = 0;;)
		{
			const size_t end = unresolved.find('/', start);
			const std::string_view name =
				unresolved.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
			const std::optional<std::string_view> match = current->Types.contains(name)
				? std::optional<std::string_view>(name)
				: current->Names.FindEquivalent(name);
			if (!match.has_value())
				return std::nullopt;

			const FileType type = current->Types.find(*match)->second;
			equivalent += *match;
			if (end == std::string_view::npos)
			{
				if (type == FileType::File || type == FileType::Directory)
					return equivalent;
				return std::nullopt;
			}
			if (type != FileType::Directory)
				return std::nullopt;

			Result<Ref<const Listing>> next = GetListing(equivalent);
			if (!next.IsOk())
				return std::nullopt;
			held = std::move(next).GetValue();
			current = held.get();
			equivalent += '/';
			start = end + 1;
		}
	}

	Result<Ref<const DirectoryMount::Listing>> DirectoryMount::GetListing(std::string_view relativeDirectory) const
	{
		const std::string osDirectory = GetOSPath(relativeDirectory);
		const Result<FileInfo> info = FileSystem::GetInfo(osDirectory);
		if (!info.IsOk() || info.GetValue().Type != FileType::Directory)
		{
			{
				const std::scoped_lock lock(m_ListingsMutex);
				const auto cached = m_Listings.find(relativeDirectory);
				if (cached != m_Listings.end())
					m_Listings.erase(cached);
			}
			if (!info.IsOk())
				return info.GetError();
			return Error{ .Code = ErrorCode::NotFound,
				.Message = fmt::format("{} is no directory any more", NativeFileSystem::QuotePath(osDirectory)) };
		}

		const int64_t modificationTime = info.GetValue().ModificationTime;
		{
			const std::scoped_lock lock(m_ListingsMutex);
			const auto cached = m_Listings.find(relativeDirectory);
			if (cached != m_Listings.end() && cached->second->ModificationTime == modificationTime
				&& cached->second->ListedAt - modificationTime >= SettleTime)
			{
				return cached->second;
			}
		}

		// Taken before the listing, so a change during it never makes the snapshot look settled
		const Ref<Listing> listing = CreateRef<Listing>();
		listing->ModificationTime = modificationTime;
		listing->ListedAt = GetWallClockTime();
		const Result<std::vector<DirectoryEntry>> entries = FileSystem::ListDirectory(osDirectory, false);
		if (!entries.IsOk())
			return entries.GetError();
		for (const DirectoryEntry& entry : entries.GetValue())
		{
			listing->Types.emplace(entry.Path, entry.Type);
			// A name that is no valid project-path segment, or that folds equal to an earlier one, gives no hint
			static_cast<void>(listing->Names.Insert(entry.Path));
		}

		{
			const std::scoped_lock lock(m_ListingsMutex);
			m_Listings.insert_or_assign(std::string(relativeDirectory), listing);
		}
		return Ref<const Listing>(listing);
	}

	std::string DirectoryMount::GetOSPath(std::string_view relativePath) const
	{
		return JoinPath(m_Directory, relativePath);
	}

}
