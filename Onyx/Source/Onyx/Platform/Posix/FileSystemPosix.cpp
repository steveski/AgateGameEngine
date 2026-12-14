#include "oxpch.h"

#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/Internal/NativeFileSystem.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

// Platform's file-system calls on Linux and macOS (Design/Core.md §3.1, §6): paths reach the OS as their UTF-8 bytes,
// every descriptor is close-on-exec, interrupted calls are repeated, and modes are 0644, 0600 or 0755 less the umask.
namespace Onyx::NativeFileSystem {

	namespace {

		// Mode 0644, 0600 and 0755 (FilePermissions), and 0755 for directories
		constexpr mode_t DefaultMode = S_IRUSR | S_IWUSR | S_IRGRP | S_IROTH;
		constexpr mode_t OwnerOnlyMode = S_IRUSR | S_IWUSR;
		constexpr mode_t ExecutableMode = S_IRWXU | S_IRGRP | S_IXGRP | S_IROTH | S_IXOTH;
		constexpr mode_t DirectoryMode = ExecutableMode;

		// One read or write call moves at most this much: Linux transfers at most 0x7FFFF000 bytes per call, and macOS
		// refuses more than INT_MAX
		constexpr size_t MaxTransferBytes = size_t{ 1 } << 30u;

		constexpr int64_t NanosecondsPerSecond = 1'000'000'000;

		// Closes a directory stream
		struct DirectoryCloser
		{
			void operator()(DIR* directory) const { ::closedir(directory); }
		};

		using DirectoryStream = std::unique_ptr<DIR, DirectoryCloser>;

#ifndef OX_DIST
		// Releases what the C library allocated for the caller (realpath's result)
		struct AllocationFreer
		{
			void operator()(char* allocation) const { std::free(allocation); }
		};
#endif

		std::string GetErrorMessage(int error)
		{
			return std::generic_category().message(error);
		}

		// NotFound when nothing is at path (ENOENT, or ENOTDIR for a parent that is a file), else IOError
		Error MakeErrnoError(std::string_view action, std::string_view path, int error)
		{
			const ErrorCode code = error == ENOENT || error == ENOTDIR ? ErrorCode::NotFound : ErrorCode::IOError;
			return MakePathError(code, action, path, GetErrorMessage(error));
		}

		// The removal of path failed with errno error: NotFound only when nothing is there anymore (ENOENT); rmdir's
		// ENOTDIR (a link where a directory was) and every other failure are IOError, so no failure is taken for
		// "already gone"
		Error MakeRemovalError(std::string_view path, int error)
		{
			return MakePathError(
				error == ENOENT ? ErrorCode::NotFound : ErrorCode::IOError, "remove", path, GetErrorMessage(error));
		}

		// Repeats a call that a signal interrupted (-1 with EINTR)
		template<typename Call>
		auto RepeatInterrupted(const Call& call)
		{
			auto result = call();
			while (result == -1 && errno == EINTR)
				result = call();
			return result;
		}

		bool IsEntryPresent(const std::string& path)
		{
			struct stat status = {};
			return ::lstat(path.c_str(), &status) == 0;
		}

		// Nanoseconds since 1970-01-01 UTC, saturated beyond the years 1678 and 2262
		int64_t ToNanoseconds(const timespec& time)
		{
			const auto seconds = static_cast<int64_t>(time.tv_sec);
			if (seconds >= std::numeric_limits<int64_t>::max() / NanosecondsPerSecond)
				return std::numeric_limits<int64_t>::max();
			if (seconds <= std::numeric_limits<int64_t>::min() / NanosecondsPerSecond)
				return std::numeric_limits<int64_t>::min();
			return seconds * NanosecondsPerSecond + static_cast<int64_t>(time.tv_nsec);
		}

		const timespec& GetModificationTime(const struct stat& status)
		{
#if defined(__APPLE__)
			return status.st_mtimespec;
#else
			return status.st_mtim;
#endif
		}

		FileInfo MakeFileInfo(const struct stat& status)
		{
			FileType type = FileType::Other;
			if (S_ISREG(status.st_mode))
				type = FileType::File;
			else if (S_ISDIR(status.st_mode))
				type = FileType::Directory;
			else if (S_ISLNK(status.st_mode))
				type = FileType::Symlink;
			return FileInfo{ .Type = type,
				.Size = type == FileType::File ? static_cast<uint64_t>(status.st_size) : 0,
				.ModificationTime = ToNanoseconds(GetModificationTime(status)) };
		}

		// Closes a file descriptor when it goes out of scope
		class ScopedDescriptor
		{
		public:
			explicit ScopedDescriptor(int descriptor)
				: m_Descriptor(descriptor)
			{}
			~ScopedDescriptor()
			{
				// Never repeated on EINTR: the descriptor is released either way
				if (m_Descriptor >= 0)
					::close(m_Descriptor);
			}

			ScopedDescriptor(ScopedDescriptor&& other) noexcept
				: m_Descriptor(other.m_Descriptor)
			{
				other.m_Descriptor = -1;
			}
			ScopedDescriptor& operator=(ScopedDescriptor&&) = delete;
			ScopedDescriptor(const ScopedDescriptor&) = delete;
			ScopedDescriptor& operator=(const ScopedDescriptor&) = delete;

			int Get() const { return m_Descriptor; }
		private:
			int m_Descriptor = -1;
		};

		// The entries of the directory open at descriptor, which stays open and owned by the caller; path names it in
		// errors. Each entry is described by fstatat relative to the descriptor, never following a link, and one that
		// vanishes meanwhile is left out.
		Result<std::vector<DirectoryEntry>> ListOpenedDirectory(int descriptor, std::string_view path)
		{
			// fdopendir takes over the descriptor that it reads, so it gets a close-on-exec duplicate
			const int duplicate = ::fcntl(descriptor, F_DUPFD_CLOEXEC, 0);
			if (duplicate < 0)
				return MakePathError(ErrorCode::IOError, "list", path, GetErrorMessage(errno));
			const DirectoryStream directory(::fdopendir(duplicate));
			if (directory == nullptr)
			{
				const int error = errno;
				::close(duplicate);
				return MakePathError(ErrorCode::IOError, "list", path, GetErrorMessage(error));
			}

			std::vector<DirectoryEntry> entries;
			for (;;)
			{
				errno = 0;
				const dirent* entry = ::readdir(directory.get());
				if (entry == nullptr)
				{
					if (errno != 0)
						return MakePathError(ErrorCode::IOError, "list", path, GetErrorMessage(errno));
					break;
				}
				const std::string_view name = entry->d_name;
				if (name == "." || name == "..")
					continue;
				struct stat status = {};
				if (::fstatat(descriptor, entry->d_name, &status, AT_SYMLINK_NOFOLLOW) != 0)
				{
					const int error = errno;
					// Removed since readdir saw it
					if (error == ENOENT)
						continue;
					return MakePathError(
						ErrorCode::IOError, "read the metadata of", JoinPath(path, name), GetErrorMessage(error));
				}
				const FileInfo info = MakeFileInfo(status);
				entries.push_back(DirectoryEntry{ .Path = std::string(name),
					.Type = info.Type,
					.Size = info.Size,
					.ModificationTime = info.ModificationTime });
			}
			return entries;
		}

		// Opens the directory name inside the directory open at parent (AT_FDCWD: name is a path) without following a
		// link: -1 with errno ELOOP or ENOTDIR when a link or another entry is there
		int OpenDirectoryAt(int parent, const char* name)
		{
			return RepeatInterrupted(
				[&]() { return ::openat(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC | O_NOCTTY); });
		}

		// One directory of RemoveTree that is being emptied: its descriptor, its name in its parent and the entries
		// that are left
		struct RemovalLevel
		{
			ScopedDescriptor Directory;
			std::string Name = {};
			std::string Path = {}; // For messages
			std::vector<DirectoryEntry> Entries = {};
			size_t Next = 0; // The next entry of Entries to remove
			bool IsListed = false;
		};

		// EINVAL and ENOTSUP (macOS also EOPNOTSUPP): a file system that cannot sync a directory
		bool IsDirectorySyncUnsupported(int error)
		{
#if ENOTSUP != EOPNOTSUPP
			if (error == EOPNOTSUPP)
				return true;
#endif
			return error == EINVAL || error == ENOTSUP;
		}

		// Renames source to target only while nothing is at target: renameat2 with RENAME_NOREPLACE (Linux), renamex_np
		// with RENAME_EXCL (macOS); on a file system without them, rename after a check, which a concurrent creation
		// of target can still race. -1 with errno on failure.
		int RenameExclusive(const std::string& source, const std::string& target)
		{
#if defined(__APPLE__)
			if (::renamex_np(source.c_str(), target.c_str(), RENAME_EXCL) == 0)
				return 0;
			if (errno != ENOTSUP && errno != EINVAL)
				return -1;
#else
			if (::renameat2(AT_FDCWD, source.c_str(), AT_FDCWD, target.c_str(), RENAME_NOREPLACE) == 0)
				return 0;
			if (errno != EINVAL && errno != ENOSYS)
				return -1;
#endif
			if (IsEntryPresent(target))
			{
				errno = EEXIST;
				return -1;
			}
			return ::rename(source.c_str(), target.c_str());
		}

		// The process's working directory
		Result<std::string> GetWorkingDirectory()
		{
			std::string directory(256, '\0');
			while (::getcwd(directory.data(), directory.size()) == nullptr)
			{
				const int error = errno;
				if (error != ERANGE)
				{
					return Error{ .Code = ErrorCode::IOError,
						.Message = fmt::format("Cannot read the working directory: {}", GetErrorMessage(error)) };
				}
				directory.resize(directory.size() * 2);
			}
			directory.resize(std::strlen(directory.c_str()));
			return directory;
		}

		// "/" followed by the segments of the absolute path, with "." and empty segments dropped and each ".." removing
		// the segment before it (at the root it stays at the root)
		std::string NormalizeAbsolutePath(std::string_view path)
		{
			std::vector<std::string_view> segments;
			size_t start = 0;
			while (start <= path.size())
			{
				const size_t end = std::min(path.find('/', start), path.size());
				const std::string_view segment = path.substr(start, end - start);
				if (segment == "..")
				{
					if (!segments.empty())
						segments.pop_back();
				}
				else if (!segment.empty() && segment != ".")
				{
					segments.push_back(segment);
				}
				start = end + 1;
			}
			std::string normalized;
			for (const std::string_view segment : segments)
			{
				normalized += '/';
				normalized.append(segment);
			}
			return normalized.empty() ? std::string("/") : normalized;
		}

	}

	std::string ToGenericPath(std::string_view path)
	{
		return std::string(path);
	}

	bool IsAbsolutePath(std::string_view path)
	{
		return path.starts_with('/');
	}

	Result<OpenedFile> OpenForReading(std::string_view path, bool followSymlink)
	{
		const std::string nativePath(path);
		// O_NONBLOCK: opening a FIFO never waits for a writer (it is refused below with every other non-file); it does
		// not change reads of a regular file. O_NOFOLLOW refuses a symbolic link at the path itself.
		const int flags = followSymlink ? (O_RDONLY | O_CLOEXEC | O_NOCTTY | O_NONBLOCK)
										: (O_RDONLY | O_CLOEXEC | O_NOCTTY | O_NONBLOCK | O_NOFOLLOW);
		const int descriptor = RepeatInterrupted([&]() { return ::open(nativePath.c_str(), flags); });
		if (descriptor < 0)
		{
			const int error = errno;
			struct stat status = {};
			if (!followSymlink && error == ELOOP && ::lstat(nativePath.c_str(), &status) == 0
				&& S_ISLNK(status.st_mode))
				return MakePathError(
					ErrorCode::IOError, "open", path, "it is a symbolic link, which is never followed");
			return MakeErrnoError("open", path, error);
		}

		struct stat status = {};
		if (::fstat(descriptor, &status) != 0)
		{
			const int error = errno;
			::close(descriptor);
			return MakePathError(ErrorCode::IOError, "read the metadata of", path, GetErrorMessage(error));
		}
		if (!S_ISREG(status.st_mode))
		{
			::close(descriptor);
			return MakePathError(ErrorCode::IOError, "open", path,
				S_ISDIR(status.st_mode) ? "it is a directory" : "it is not a regular file");
		}
		return OpenedFile{ .Handle = descriptor, .Size = static_cast<uint64_t>(status.st_size) };
	}

	Result<size_t> ReadAt(NativeHandle file, uint64_t offset, std::span<std::byte> destination, std::string_view path)
	{
		if (offset > static_cast<uint64_t>(std::numeric_limits<off_t>::max()))
			return size_t{ 0 };
		const size_t count = std::min(destination.size(), MaxTransferBytes);
		const ssize_t bytesRead = RepeatInterrupted(
			[&]() { return ::pread(static_cast<int>(file), destination.data(), count, static_cast<off_t>(offset)); });
		if (bytesRead < 0)
			return MakePathError(ErrorCode::IOError, "read", path, GetErrorMessage(errno));
		return static_cast<size_t>(bytesRead);
	}

	Result<NativeHandle> CreateNewFile(std::string_view path, FilePermissions permissions)
	{
		mode_t mode = DefaultMode;
		if (permissions == FilePermissions::OwnerOnly)
			mode = OwnerOnlyMode;
		else if (permissions == FilePermissions::Executable)
			mode = ExecutableMode;

		const std::string nativePath(path);
		const int descriptor = RepeatInterrupted(
			[&]() { return ::open(nativePath.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOCTTY, mode); });
		if (descriptor < 0)
		{
			const int error = errno;
			return MakePathError(
				error == EEXIST ? ErrorCode::Conflict : ErrorCode::IOError, "create", path, GetErrorMessage(error));
		}
		return NativeHandle{ descriptor };
	}

	Result<void> WriteAll(NativeHandle file, std::span<const std::byte> data, std::string_view path)
	{
		size_t written = 0;
		while (written < data.size())
		{
			const size_t count = std::min(data.size() - written, MaxTransferBytes);
			const ssize_t result =
				RepeatInterrupted([&]() { return ::write(static_cast<int>(file), data.data() + written, count); });
			if (result < 0)
				return MakePathError(ErrorCode::IOError, "write", path, GetErrorMessage(errno));
			if (result == 0)
				return MakePathError(ErrorCode::IOError, "write", path, "the device accepted no bytes");
			written += static_cast<size_t>(result);
		}
		return {};
	}

	Result<void> Flush(NativeHandle file, std::string_view path)
	{
		// fsync, also on macOS, where F_FULLFSYNC would add power-loss safety that the contract does not promise
		if (RepeatInterrupted([&]() { return ::fsync(static_cast<int>(file)); }) != 0)
			return MakePathError(ErrorCode::IOError, "flush", path, GetErrorMessage(errno));
		return {};
	}

	void Close(NativeHandle file)
	{
		// Never repeated on EINTR: the descriptor is released either way, and a second close could hit a reused one
		if (file != InvalidHandle)
			::close(static_cast<int>(file));
	}

	Result<void> Rename(std::string_view from, std::string_view to, bool replace)
	{
		const std::string source(from);
		const std::string target(to);
		const int result = replace ? ::rename(source.c_str(), target.c_str()) : RenameExclusive(source, target);
		if (result == 0)
			return {};
		const int error = errno;
		const bool isSourceMissing = (error == ENOENT || error == ENOTDIR) && !IsEntryPresent(source);
		return Error{ .Code = isSourceMissing ? ErrorCode::NotFound : ErrorCode::IOError,
			.Message =
				fmt::format("Cannot rename {} to {}: {}", QuotePath(from), QuotePath(to), GetErrorMessage(error)) };
	}

	Result<void> SyncDirectory(std::string_view directory)
	{
		const std::string nativePath(directory);
		const int descriptor =
			RepeatInterrupted([&]() { return ::open(nativePath.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC); });
		if (descriptor < 0)
			return MakePathError(ErrorCode::IOError, "sync the directory", directory, GetErrorMessage(errno));
		const int result = RepeatInterrupted([&]() { return ::fsync(descriptor); });
		const int error = errno;
		::close(descriptor);
		if (result != 0 && !IsDirectorySyncUnsupported(error))
			return MakePathError(ErrorCode::IOError, "sync the directory", directory, GetErrorMessage(error));
		return {};
	}

	Result<FileInfo> GetInfo(std::string_view path)
	{
		const std::string nativePath(path);
		struct stat status = {};
		if (::lstat(nativePath.c_str(), &status) != 0)
			return MakeErrnoError("read the metadata of", path, errno);
		return MakeFileInfo(status);
	}

	Result<NativeHandle> OpenDirectory(std::string_view path)
	{
		const std::string nativePath(path);
		const int descriptor = RepeatInterrupted(
			[&]() { return ::open(nativePath.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOCTTY); });
		if (descriptor < 0)
		{
			const int error = errno;
			struct stat status = {};
			if (error == ENOTDIR && ::stat(nativePath.c_str(), &status) == 0)
				return MakePathError(ErrorCode::IOError, "list", path, "it is not a directory");
			return MakeErrnoError("list", path, error);
		}
		return NativeHandle{ descriptor };
	}

	Result<NativeHandle> OpenSubdirectory(NativeHandle parent, std::string_view name, std::string_view path)
	{
		const std::string nativeName(name);
		const int descriptor = OpenDirectoryAt(static_cast<int>(parent), nativeName.c_str());
		if (descriptor < 0)
		{
			const int error = errno;
			// O_NOFOLLOW with O_DIRECTORY fails with ELOOP or ENOTDIR at a link, and with ENOTDIR at another entry that
			// replaced the directory
			if (error == ELOOP || error == ENOTDIR)
				return MakePathError(ErrorCode::NotFound, "list", path, "it is no longer a directory");
			return MakeErrnoError("list", path, error);
		}
		return NativeHandle{ descriptor };
	}

	Result<std::vector<DirectoryEntry>> ReadOpenedDirectory(NativeHandle directory, std::string_view path)
	{
		return ListOpenedDirectory(static_cast<int>(directory), path);
	}

	Result<DirectoryCreation> MakeDirectory(std::string_view path)
	{
		const std::string nativePath(path);
		if (::mkdir(nativePath.c_str(), DirectoryMode) == 0)
			return DirectoryCreation::Created;
		const int error = errno;
		if (error == ENOENT)
			return DirectoryCreation::ParentMissing;
		// EEXIST, but also EISDIR (macOS for "/"), EROFS or EACCES where a directory already exists
		struct stat status = {};
		if (::stat(nativePath.c_str(), &status) == 0)
		{
			if (S_ISDIR(status.st_mode))
				return DirectoryCreation::Exists;
			return MakePathError(
				ErrorCode::IOError, "create the directory", path, "an entry that is not a directory is there");
		}
		return MakePathError(ErrorCode::IOError, "create the directory", path, GetErrorMessage(error));
	}

	Result<void> RemoveEntry(std::string_view path)
	{
		const std::string nativePath(path);
		struct stat status = {};
		if (::lstat(nativePath.c_str(), &status) != 0)
			return MakeErrnoError("remove", path, errno);
		// unlink removes a symbolic link itself, never its target
		const int result = S_ISDIR(status.st_mode) ? ::rmdir(nativePath.c_str()) : ::unlink(nativePath.c_str());
		if (result != 0)
			return MakeRemovalError(path, errno);
		return {};
	}

	Result<void> RemoveTree(std::string_view path)
	{
		const std::string nativePath(path);
		struct stat status = {};
		if (::lstat(nativePath.c_str(), &status) != 0)
			return MakeErrnoError("remove", path, errno);
		if (!S_ISDIR(status.st_mode))
		{
			if (::unlink(nativePath.c_str()) != 0)
				return MakeRemovalError(path, errno);
			return {};
		}

		const int root = OpenDirectoryAt(AT_FDCWD, nativePath.c_str());
		if (root < 0)
		{
			const int error = errno;
			// Replaced by a link or a file since lstat: that entry is removed, never followed
			if (error == ELOOP || error == ENOTDIR)
				return RemoveEntry(path);
			return MakeErrnoError("remove", path, error);
		}
		std::vector<RemovalLevel> levels;
		levels.push_back(RemovalLevel{ .Directory = ScopedDescriptor(root), .Name = {}, .Path = nativePath });
		while (!levels.empty())
		{
			RemovalLevel& level = levels.back();
			if (!level.IsListed)
			{
				// Listed once before its removals start: whether readdir returns entries removed after it began is
				// unspecified, and some file systems skip entries then
				Result<std::vector<DirectoryEntry>> entries = ListOpenedDirectory(level.Directory.Get(), level.Path);
				if (!entries.IsOk())
					return entries.GetError();
				level.Entries = std::move(entries).GetValue();
				level.IsListed = true;
				RunTreeWalkHook(level.Path);
				continue;
			}
			if (level.Next < level.Entries.size())
			{
				const DirectoryEntry& entry = level.Entries[level.Next++];
				const std::string entryPath = JoinPath(level.Path, entry.Path);
				if (entry.Type == FileType::Directory)
				{
					const int child = OpenDirectoryAt(level.Directory.Get(), entry.Path.c_str());
					if (child >= 0)
					{
						RemovalLevel next{
							.Directory = ScopedDescriptor(child), .Name = entry.Path, .Path = entryPath
						};
						levels.push_back(std::move(next));
						continue;
					}
					const int error = errno;
					if (error == ENOENT)
						continue;
					// Replaced by a link or a file since it was listed: that entry is removed below, never followed
					if (error != ELOOP && error != ENOTDIR)
						return MakePathError(ErrorCode::IOError, "remove", entryPath, GetErrorMessage(error));
				}
				// unlinkat without AT_REMOVEDIR removes a link itself, and refuses a directory that replaced the entry
				if (::unlinkat(level.Directory.Get(), entry.Path.c_str(), 0) != 0 && errno != ENOENT)
					return MakeRemovalError(entryPath, errno);
				continue;
			}

			// Every entry is gone: the directory is removed relative to its parent, the root by its path
			const std::string name = std::move(level.Name);
			const std::string directoryPath = std::move(level.Path);
			levels.pop_back();
			const int removed = levels.empty() ? ::rmdir(nativePath.c_str())
											   : ::unlinkat(levels.back().Directory.Get(), name.c_str(), AT_REMOVEDIR);
			// ENOENT: another process removed it meanwhile
			if (removed != 0 && errno != ENOENT)
				return MakeRemovalError(directoryPath, errno);
		}
		return {};
	}

	Result<std::string> MakeAbsolute(std::string_view path)
	{
		if (IsAbsolutePath(path))
			return NormalizeAbsolutePath(path);
		Result<std::string> workingDirectory = GetWorkingDirectory();
		if (!workingDirectory.IsOk())
			return workingDirectory.GetError();
		return NormalizeAbsolutePath(JoinPath(workingDirectory.GetValue(), path));
	}

#ifndef OX_DIST
	Result<std::string> MakeAbsoluteForResolution(std::string_view path)
	{
		std::string joined;
		if (IsAbsolutePath(path))
		{
			joined = path;
		}
		else
		{
			Result<std::string> workingDirectory = GetWorkingDirectory();
			if (!workingDirectory.IsOk())
				return workingDirectory.GetError();
			joined = JoinPath(workingDirectory.GetValue(), path);
		}
		// Repeated '/' name what one does, also at the start, where Linux and macOS read "//" as "/"
		std::string absolute;
		absolute.reserve(joined.size());
		for (const char character : joined)
		{
			if (character != '/' || !absolute.ends_with('/'))
				absolute += character;
		}
		return absolute;
	}

	Result<std::string> ResolveExistingPath(std::string_view path)
	{
		const std::string nativePath(path);
		const std::unique_ptr<char, AllocationFreer> resolved(::realpath(nativePath.c_str(), nullptr));
		if (resolved == nullptr)
			return MakeErrnoError("resolve", path, errno);
		return std::string(resolved.get());
	}
#endif

}
