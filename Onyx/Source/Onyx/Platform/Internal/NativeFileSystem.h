#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Platform/FileSystem.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The OS calls under Platform's FileSystem (Design/Core.md §3.1, §6). FileSystem.cpp keeps every rule that is the same
// on each OS (path helpers, project paths, the steps of atomic writes with their fault hook, the recursion of listings,
// sorting), so that the Linux tests cover it for every OS, and Platform/Posix/FileSystemPosix.cpp and
// Platform/Windows/FileSystemWindows.cpp translate single calls: open, read, create, write, flush, rename, stat, list,
// make and remove one entry. A recursive listing holds each directory open while it lists the directories below it
// (OpenSubdirectory). Only the removal of a tree recurses in the OS code (RemoveTree), because it must hold each
// directory open while it works below it, so no entry that another process swaps for a link is followed. Paths are
// UTF-8 with '/' (ToGenericPath) and hold no U+0000, which FileSystem.cpp checks first; Windows converts each to the
// "\\?\" form (Utils::ToExtendedPath). Errors name the path (QuotePath) and carry the OS message. Every function is
// thread-safe.
namespace Onyx::NativeFileSystem {

	// An open file or directory: a file descriptor (POSIX) or a HANDLE (Windows), held as an integer so that no OS
	// header reaches this one; -1 means none on both (INVALID_HANDLE_VALUE)
	using NativeHandle = intptr_t;
	inline constexpr NativeHandle InvalidHandle = -1;

	// A file that OpenForReading opened
	struct OpenedFile
	{
		NativeHandle Handle = InvalidHandle;
		uint64_t Size = 0; // At open
	};

	// What MakeDirectory found
	enum class DirectoryCreation : uint8_t
	{
		Created = 0,
		Exists,       // A directory, or a symbolic link to one, is already there
		ParentMissing // The parent directory does not exist
	};

	// path with the OS's separators made '/': '\' becomes '/' on Windows ("C:\x" is "C:/x"), and POSIX, where '\' is a
	// file-name character, keeps path as it is
	std::string ToGenericPath(std::string_view path);
	// True for a path that names one place whatever the working directory is: "/x" (POSIX); "C:/x" and "//server/x"
	// (Windows, also with '\')
	bool IsAbsolutePath(std::string_view path);

	// Opens the regular file at path for positional reads; other processes may read, write, rename and delete it
	// meanwhile. NotFound when nothing is at path; IOError for a directory, another entry that is no regular file, a
	// refusal of the OS and, unless followSymlink, a symbolic link at path itself (Copy never follows one).
	Result<OpenedFile> OpenForReading(std::string_view path, bool followSymlink);
	// Reads at most destination.size() bytes at offset with one positional read (pread; ReadFile with an OVERLAPPED
	// offset), repeating interrupted calls; 0 at or beyond the end of the file. path names the file in errors.
	Result<size_t> ReadAt(NativeHandle file, uint64_t offset, std::span<std::byte> destination, std::string_view path);
	// Creates the file path, which must not exist, for writing (O_CREAT | O_EXCL, CREATE_NEW) with permissions: mode
	// 0644, 0600 or 0755 less the umask; on Windows the inherited ACL, or an owner-only DACL for OwnerOnly. Conflict
	// when something is already at path, so a caller can pick another name.
	Result<NativeHandle> CreateNewFile(std::string_view path, FilePermissions permissions);
	// Writes all of data after what the handle wrote before, repeating short and interrupted writes
	Result<void> WriteAll(NativeHandle file, std::span<const std::byte> data, std::string_view path);
	// Flushes the file's data to the device (fsync, FlushFileBuffers)
	Result<void> Flush(NativeHandle file, std::string_view path);
	// Closes a file or directory handle; InvalidHandle is ignored
	void Close(NativeHandle file);

	// Renames from to to on one volume. replace: a file at to is replaced atomically, also while readers that share
	// deletion (every Onyx reader) hold it open, and they keep reading the replaced file: rename; on Windows a rename
	// by handle with FileRenameInfoEx and FILE_RENAME_FLAG_REPLACE_IF_EXISTS | FILE_RENAME_FLAG_POSIX_SEMANTICS on a
	// write-through handle, or, where the volume refuses POSIX semantics (ERROR_INVALID_PARAMETER, ERROR_NOT_SUPPORTED:
	// FAT32, for example), MoveFileExW with MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH, which cannot replace a
	// file that is held open (KI-2.4-4). A directory, or a directory link, is never replaced. Otherwise to must not
	// exist (Move of a directory: RENAME_NOREPLACE, RENAME_EXCL, MoveFileExW without MOVEFILE_REPLACE_EXISTING).
	// Windows retries sharing, access and lock violations 20 times 50 ms apart. NotFound when nothing is at from.
	Result<void> Rename(std::string_view from, std::string_view to, bool replace);
	// Makes the renames in directory durable: fsync of the directory, ignoring EINVAL and ENOTSUP, which file systems
	// without directory sync return; nothing on Windows, whose renames write through before they return
	Result<void> SyncDirectory(std::string_view directory);

	// The metadata of path itself, never following a symbolic link (lstat; on Windows a name-surrogate reparse point,
	// a symbolic link or junction, is a Symlink); NotFound when nothing is at path
	Result<FileInfo> GetInfo(std::string_view path);
	// Opens the directory at path for ReadOpenedDirectory and OpenSubdirectory, following a symbolic link at path
	// itself (the path that ListDirectory lists). NotFound when nothing is at path; IOError when path is no directory
	// or the OS refuses. Close releases the handle.
	Result<NativeHandle> OpenDirectory(std::string_view path);
	// Opens the directory name, an entry that ReadOpenedDirectory listed in the directory open at parent, without
	// following a link; path is parent's path joined with name. POSIX opens it relative to parent (openat with
	// O_NOFOLLOW), so a directory above it that another process swaps for a link after it was opened is never followed.
	// Windows opens path with FILE_FLAG_OPEN_REPARSE_POINT, which guards name only: a directory above it that is
	// swapped for a link meanwhile is still followed (KI-2.4-6). NotFound when nothing is there any more, or a link or
	// another entry that is no directory; IOError when the OS refuses. Close releases the handle.
	Result<NativeHandle> OpenSubdirectory(NativeHandle parent, std::string_view name, std::string_view path);
	// The entries of the directory open at directory (OpenDirectory, OpenSubdirectory), one level, in no particular
	// order and without "." and "..": each Path is the entry's name, and Type, Size and ModificationTime describe the
	// entry itself, never a link's target. An entry that vanishes while it is read is left out. path names the
	// directory in errors.
	Result<std::vector<DirectoryEntry>> ReadOpenedDirectory(NativeHandle directory, std::string_view path);
	// Creates the directory path (mode 0755 less the umask; the inherited ACL). IOError when an entry that is not a
	// directory is already there or the OS refuses.
	Result<DirectoryCreation> MakeDirectory(std::string_view path);
	// Removes the file, symbolic link (never its target) or empty directory at path; a read-only file too, as POSIX
	// allows (Windows clears FILE_ATTRIBUTE_READONLY first). NotFound when nothing is at path, also when it vanishes
	// before the removal; any other failure, a link where a directory was included, is IOError.
	Result<void> RemoveEntry(std::string_view path);
	// Removes the entry at path and, for a directory, everything below it, never following a symbolic link: not at
	// path, and not below it when another process swaps an entry for a link meanwhile. Each directory is opened without
	// following a link and held open while its entries are removed relative to it (openat, fstatat, unlinkat; on
	// Windows a handle without FILE_SHARE_DELETE, so no directory of the tree can be renamed meanwhile, its entries
	// opened with FILE_FLAG_OPEN_REPARSE_POINT and deleted by handle). A link is removed, never its target. Entries
	// that vanish meanwhile count as removed; NotFound only when nothing is at path. Windows clears
	// FILE_ATTRIBUTE_READONLY first and retries sharing, access and lock violations, and a directory that is not empty
	// yet (delete-pending entries), 20 times 50 ms apart.
	Result<void> RemoveTree(std::string_view path);
	// Calls the test-only tree-walk hook (SetTreeWalkHook) with directory, which RemoveTree or a recursive
	// ListDirectory has just listed and not yet worked below; nothing in Dist. Defined in FileSystem.cpp.
	void RunTreeWalkHook(std::string_view directory);
#ifndef OX_DIST
	// Test-only, as Detail::SetAtomicWriteFaultHook: lets a test change the tree at the moment another process could,
	// between the listing of a directory and the work below it (swapping a directory for a link): RemoveTree's
	// removal of the directory's entries, or a recursive ListDirectory's listing of its subdirectories
	using TreeWalkHook = void (*)(std::string_view directory);
	// Installs hook (nullptr removes it) for every later RemoveTree and recursive ListDirectory of the process. Set it
	// while no other thread removes or lists files.
	void SetTreeWalkHook(TreeWalkHook hook);
#endif
	// The absolute, lexically normalized form of path ('/'-separated; no "." or ".." segment, no repeated or trailing
	// '/'): POSIX joins a relative path to getcwd(); Windows uses GetFullPathNameW, which also resolves "C:x" and "\x"
	Result<std::string> MakeAbsolute(std::string_view path);

	// path in double quotes for a message: a control character or an ill-formed UTF-8 byte becomes \xNN, and a path
	// beyond 4,096 bytes is cut at a UTF-8 boundary with "...", so every message stays valid UTF-8 (log entries, RPC
	// errors). Defined in FileSystem.cpp.
	std::string QuotePath(std::string_view path);
	// The Error code with the message "Cannot <action> <QuotePath(path)>: <reason>", e.g. MakePathError(IOError,
	// "read", path, "Permission denied"). Defined in FileSystem.cpp.
	Error MakePathError(ErrorCode code, std::string_view action, std::string_view path, std::string_view reason);

}
