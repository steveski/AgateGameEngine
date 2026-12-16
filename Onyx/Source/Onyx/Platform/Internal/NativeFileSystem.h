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
	// write-through handle, or, where the volume, its driver or the OS refuses POSIX semantics
	// (ERROR_INVALID_PARAMETER, ERROR_NOT_SUPPORTED or ERROR_INVALID_FUNCTION: FAT32, for example; any other error is
	// returned), MoveFileExW with MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH, which cannot replace a file that
	// is held open (KI-2.4-4). A directory, or a directory link, is never replaced. Otherwise to must not exist (Move
	// of a directory: RENAME_NOREPLACE, RENAME_EXCL, MoveFileExW without MOVEFILE_REPLACE_EXISTING). Windows retries
	// sharing, access and lock violations 20 times 50 ms apart. NotFound when nothing is at from.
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
	// allows (Windows clears FILE_ATTRIBUTE_READONLY first). The name is gone on return, also while readers that share
	// deletion hold the file, which they keep reading: unlink or rmdir; on Windows the entry itself is opened
	// (FILE_FLAG_OPEN_REPARSE_POINT; FILE_WRITE_ATTRIBUTES only for a read-only entry) and deleted by handle with POSIX
	// semantics (FileDispositionInfoEx), or with FileDispositionInfo where the volume, its driver or the OS refuses
	// them as Rename lists, which keeps a held file's name until its last handle closes (KI-2.4-4). Nothing is
	// retried. NotFound when nothing is at path, also when it vanishes before the removal; any other failure, a link
	// where a directory was included, is IOError.
	Result<void> RemoveEntry(std::string_view path);
	// Removes the entry at path and, for a directory, everything below it, never following a symbolic link: not at
	// path, and not below it when another process swaps an entry for a link meanwhile. Each directory is opened without
	// following a link and held open while its entries are removed relative to it (openat, fstatat, unlinkat; on
	// Windows a handle without FILE_SHARE_DELETE, so no directory of the tree can be renamed meanwhile, its entries
	// opened with FILE_FLAG_OPEN_REPARSE_POINT and deleted by handle as RemoveEntry deletes them, so a file that a
	// reader holds keeps no directory from being removed, except on a volume without POSIX semantics, KI-2.4-4). A
	// link is removed, never its target. Entries that vanish meanwhile count as removed; NotFound only when nothing is
	// at path. Windows clears FILE_ATTRIBUTE_READONLY first and retries sharing, access and lock violations, and a
	// directory that is not empty yet (delete-pending entries), 20 times 50 ms apart.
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
	// The absolute form of path, '/'-separated, with no trailing '/' but that of "/" and of a drive root ("C:/").
	// POSIX joins a relative path to getcwd() and normalizes the result lexically: no "." or ".." segment and no
	// repeated '/'. Windows gives the form that every Windows call receives (Utils::ToExtendedPath): a drive or share
	// path normalized as text the same way, a path without a root ("x", "\x", "C:x") first made absolute by
	// GetFullPathNameW, and an input already in the "\\?\" or "\\.\" form changed only in its separators, so it keeps
	// its "." and ".." segments and repeated separators as the Windows call receives them: Windows takes a "\\?\"
	// path literally and normalizes a "\\.\" path itself ("\\?\C:\a\..\b" gives "C:/a/../b", "\\.\pipe\x" gives
	// "//./pipe/x"). IOError when the working directory cannot be read (getcwd(), GetFullPathNameW); on Windows the
	// errors of Utils::ToExtendedPath, InvalidArgument for a path that no Windows call can take included.
	Result<std::string> MakeAbsolute(std::string_view path);

	// How a path names what Remove, RemoveAll and Move refuse before any OS call changes anything (Design/Core.md §3.1;
	// docs/Decisions.md, 2.amend-4, I-a)
	enum class RootForm : uint8_t
	{
		None = 0,
		// The root of a file system: "/", "C:/", "//server/share", "\\?\C:\" and the other forms of GetRootForm
		FileSystemRoot,
		// "C:", "C:." or "C:x/..": the working directory of a Windows drive, or a directory above it, by an alias
		DriveWorkingDirectory,
		// A path in the Windows device or NT namespace ("\\.\C:\x", "\??\C:\", "\\?\GLOBALROOT\..."), where a path can
		// name a whole volume or share by forms that GetRootForm does not model, so every such path is refused
		DeviceNamespace
	};
	// How path names a root, by the text rules of every OS at once, so that a path refused on one OS is refused on all
	// and the Linux tests prove the Windows forms: '/' and '\' both separate, and "." and ".." segments are resolved as
	// text, never above the root. FileSystemRoot for "/" in every spelling ("//", "/x/..", "\", the current drive's
	// root on Windows), a drive root ("C:/", "c:\"), a share root ("//server/share", "//server", "\\server\share\") and
	// a "\\?\" path that ends at the root of the volume or share that its first segment names ("\\?\C:\", "\\?\C:",
	// "//?/c:/", "\\?\UNC\server\share\", "\\?\Volume{...}\"); DriveWorkingDirectory for a drive without a separator
	// whose last segment is empty, "." or ".." ("C:", "C:..", "C:x/."); DeviceNamespace for every path that starts with
	// "\\.\" or "\??\" (either separator), and for a "\\?\" path whose first segment is no drive ("C:"), no
	// "Volume{...}" and no "UNC" ("\\?\GLOBALROOT\...", "\\?\Global\...", "\\?\"), whatever follows. A relative path is
	// None: its absolute form decides (FileSystem.cpp). Pure; defined in FileSystem.cpp.
	RootForm GetRootForm(std::string_view path);

	// What a FileSystem function changes at a path, for the test write guard (CheckTreeChange)
	enum class TreeChange : uint8_t
	{
		// Creates, replaces or removes the entry at the path itself, never following a link there (unlink, rmdir,
		// rename, open with O_CREAT | O_EXCL): Remove, RemoveAll, Move, an atomic write's temporary file and its
		// replace, and the files of Termination::Install
		Entry = 0,
		// Creates the directory at the path (mkdir, which never follows a link there): CreateDirectories, which may
		// create the write root itself
		Directory,
		// Creates or appends to what the path names, following a link there, a dangling one too (open with O_CREAT
		// and without O_EXCL, CreateFileW with OPEN_ALWAYS): the log file's append hook
		FollowedEntry
	};
	// The test write guard (Design/Testing.md §2.3; Platform/TestWriteGuard.h): while the environment variable
	// ONYX_TEST_WRITE_ROOTS, read on every call, names a directory, a change outside it ends the process before the
	// change: one Critical line naming function, path as given, its resolved form and the root, a flush of the log and
	// std::abort(). The change is inside when ResolveTreeChange(path, change) lies below the resolved root by whole
	// segments, or is the root itself for a Directory change; a path or root that cannot be resolved counts as outside.
	// Unset or empty, nothing is checked; nothing in Dist. Thread-safe while no thread writes the environment.
	// Defined in TestWriteGuard.cpp.
	void CheckTreeChange(std::string_view function, std::string_view path, TreeChange change);
#ifndef OX_DIST
	// The physical form of the entry that change at path would create, replace or remove, resolved as the OS call
	// resolves it (Design/Testing.md §2.3): path made absolute (MakeAbsoluteForResolution), then its parent's longest
	// existing prefix resolved through every link (ResolveExistingPath) and the parent's other segments and the last
	// segment appended as text; a root, a last segment "." or ".." and a trailing '/' that the absolute form keeps name
	// a directory by an alias, so the whole path is resolved that way. A FollowedEntry that is a symbolic link resolves
	// to its target. An error, which the guard counts as outside, for a path holding U+0000, a "." or ".." segment
	// after the existing prefix, which the OS would resolve only once that prefix exists, a link at a FollowedEntry
	// whose target does not exist, and every failure of the OS calls but NotFound. Thread-safe. Defined in
	// TestWriteGuard.cpp.
	Result<std::string> ResolveTreeChange(std::string_view path, TreeChange change);
	// path made absolute without changing what the OS call resolves it to, '/'-separated. POSIX joins a relative path
	// to getcwd(), collapses repeated '/' and keeps every "." and ".." segment, which the kernel resolves through
	// links, and a trailing '/', which makes the kernel resolve a link at the last segment. Windows gives the '/' form
	// of exactly the path that every Windows call receives (Utils::ToExtendedPath), as MakeAbsolute(path) does: a
	// drive or share path with "." and ".." resolved as text, a rootless path resolved by GetFullPathNameW, which also
	// trims trailing dots and spaces, and an input already in the "\\?\" or "\\.\" form changed only in its
	// separators, so it keeps its "." and ".." segments, repeated separators and trailing separator as the Windows
	// call receives them (MakeAbsolute: a "\\?\" path is taken literally, a "\\.\" path normalized by Windows itself);
	// unlike MakeAbsolute, it keeps that trailing separator. Every other trailing separator is dropped as text before
	// any call, so on Windows the call acts on a link at the last segment itself ("C:/x/Link/" gives "C:/x/Link"), and
	// only a root keeps its '/'. Errors are those of MakeAbsolute.
	Result<std::string> MakeAbsoluteForResolution(std::string_view path);
	// The physical path of the existing entry at path, every link on it and at it followed and "." and ".." resolved as
	// the OS resolves them, '/'-separated: realpath (POSIX); CreateFileW with FILE_FLAG_BACKUP_SEMANTICS and
	// GetFinalPathNameByHandleW with VOLUME_NAME_DOS (Windows). NotFound when nothing is there or a directory on the
	// path is missing or a file (ENOENT, ENOTDIR; the Windows not-found errors), a dangling link included; IOError for
	// every other failure (EACCES, ELOOP, ENAMETOOLONG, a volume without a drive letter).
	Result<std::string> ResolveExistingPath(std::string_view path);
#endif

	// path in double quotes for a message: a control character or an ill-formed UTF-8 byte becomes \xNN, and a path
	// beyond 4,096 bytes is cut at a UTF-8 boundary with "...", so every message stays valid UTF-8 (log entries, RPC
	// errors). Defined in FileSystem.cpp.
	std::string QuotePath(std::string_view path);
	// The Error code with the message "Cannot <action> <QuotePath(path)>: <reason>", e.g. MakePathError(IOError,
	// "read", path, "Permission denied"). Defined in FileSystem.cpp.
	Error MakePathError(ErrorCode code, std::string_view action, std::string_view path, std::string_view reason);

}
