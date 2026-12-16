#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Result.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Files and project paths (Core.md §3.1, Arch §8.1). Paths are UTF-8 strings with '/' on every OS ("C:\x" input becomes
// "C:/x"). No Platform file builds a std::filesystem::path: FileSystem.cpp holds the rules that every OS shares, and
// Platform/Posix/FileSystemPosix.cpp and Platform/Windows/FileSystemWindows.cpp make the OS calls, the latter with
// every path in its "\\?\" extended-length form (Core.md §6), so nothing here throws. Errors name the path, and IOError
// carries the OS message. GetInfo, Exists, ListDirectory, Remove, RemoveAll and Move act on the entry that a path
// names: a trailing '/' is ignored ("Link/" names the link, which only ListDirectory follows), and a path whose last
// segment is "." or ".." names no entry of its own and fails with InvalidArgument on every OS (Exists is false).
// Remove, RemoveAll and Move also refuse with InvalidArgument, by the text rules of every OS at once, a path that names
// the root of a file system ("/", "//", "/x/..", "C:/", "//server/share", "\\?\C:\", "\\?\UNC\server\share\",
// "\\?\Volume{...}\"), a drive without a separator whose last segment is empty, "." or ".." ("C:", "C:.", "C:x/.."),
// every path in the Windows device or NT namespace ("\\.\...", "\??\...", and a "\\?\" path that names no drive,
// share or volume first, such as "\\?\GLOBALROOT\..."), and a relative path whose absolute form is one of these. The
// refusal comes before any OS call changes anything: a relative path is first made absolute, which reads the working
// directory, and an error of that read is returned (Core.md §3.1; docs/Decisions.md, 2.amend-4, I-a). Outside Dist,
// WriteFileAtomic, Copy, CreateDirectories, Remove, RemoveAll, Move and AtomicFileWriter's Create and Commit, which
// create, replace or remove entries, first pass the test write guard (Platform/TestWriteGuard.h): while the
// environment variable ONYX_TEST_WRITE_ROOTS names a directory, a change outside it, the path resolved as the OS
// call will resolve it, ends the process with std::abort() before it happens. Every function and every reading
// member is thread-safe unless its comment says otherwise. Never setlocale (Assets A1).
namespace Onyx {

	// Permissions of a file Onyx creates
	enum class FilePermissions : uint8_t
	{
		Default = 0, // Mode 0644; the inherited ACL on Windows
		OwnerOnly,   // Mode 0600; an owner-only DACL on Windows (.onyx/EditorSession.json, Arch §12.2)
		Executable   // Mode 0755 (exported players, Export.md); on Windows the same as Default
	};

	// What a path names. Symbolic links (and, on Windows, junctions and other name-surrogate reparse points) are
	// reported as Symlink and never followed.
	enum class FileType : uint8_t
	{
		File = 0,
		Directory,
		Symlink,
		Other // Devices, sockets, pipes
	};

	// The metadata of one path, read without following a final symbolic link
	struct FileInfo
	{
		FileType Type = FileType::File;
		uint64_t Size = 0;            // Bytes of a file; 0 for the other types
		int64_t ModificationTime = 0; // Last write, in nanoseconds since 1970-01-01 UTC at the file system's resolution
	};

	// One entry of FileSystem::ListDirectory
	struct DirectoryEntry
	{
		std::string Path = {}; // Relative to the listed directory, '/'-separated ("Textures/Wall.png")
		FileType Type = FileType::File;
		uint64_t Size = 0;            // As FileInfo::Size
		int64_t ModificationTime = 0; // As FileInfo::ModificationTime; compare values of one file system only
	};

	namespace FileSystem {

		// The whole file at path. A file larger than maxSize fails with ParseError, naming both sizes, before anything
		// is allocated.
		Result<Buffer> ReadFile(std::string_view path, uint64_t maxSize = UINT64_MAX);

		// Replaces the file at path with data atomically (Core.md §3.1): a temporary file ".<name>.<pid>-<counter>.tmp"
		// beside it (dot-prefixed, so scanners skip it) is created with permissions, written, flushed and renamed over
		// path, and the rename is made durable (fsync of the directory; on Windows the rename writes through). Readers
		// and crashes see the old or the new bytes, never a mix, and a reader that holds the old file open, sharing
		// deletion as every Onyx reader does, keeps reading it: Windows renames by handle with POSIX semantics
		// (SetFileInformationByHandle, FileRenameInfoEx), and on a volume without them (FAT32) it falls back to
		// MoveFileExW, so replacing a file that a reader holds open fails there with IOError after the retries
		// (KI-2.4-4). A failure before the rename removes the temporary file and leaves the old file untouched; when
		// only making the rename durable fails, path already holds the new bytes and the error is returned. The parent
		// directory must exist. Bytes are written as given (Onyx writes LF). Windows retries the rename 20 times 50 ms
		// apart on sharing, access and lock violations (indexers, antivirus), then fails with IOError.
		Result<void> WriteFileAtomic(std::string_view path, std::span<const std::byte> data,
			FilePermissions permissions = FilePermissions::Default);

		// The entries of the directory at path, sorted by Path bytes; a symbolic link at path itself is followed.
		// recursive also lists the contents of subdirectories, never through a symbolic link, which is listed as
		// Symlink, nor through a directory that another process swaps for a link during the listing (on Windows only
		// one that the listing has not entered yet, KI-2.4-6).
		Result<std::vector<DirectoryEntry>> ListDirectory(std::string_view path, bool recursive);

		// The metadata of path itself; a symbolic link is reported, not followed. NotFound when nothing is there.
		Result<FileInfo> GetInfo(std::string_view path);
		// True when anything is at path, a dangling symbolic link included; nothing is followed
		bool Exists(std::string_view path);
		// Creates the directory at path and its missing parents. An existing directory, or a symbolic link to one (as
		// mkdir -p accepts it), succeeds; any other existing entry fails with IOError.
		Result<void> CreateDirectories(std::string_view path);
		// Removes the file, symbolic link (never its target) or empty directory at path; NotFound when nothing is
		// there, InvalidArgument for a file-system root or a Windows device path (above). The name is gone when Remove
		// returns, also while a reader holds the file open sharing deletion, as every Onyx reader does, and the reader
		// keeps reading the file: Windows deletes by handle with POSIX semantics (SetFileInformationByHandle,
		// FileDispositionInfoEx), and on a volume without them (FAT32) the name stays until the reader closes the file
		// (KI-2.4-4). Windows does not retry Remove: a holder that does not share deletion fails it with IOError.
		Result<void> Remove(std::string_view path);
		// Removes path and, for a directory, everything below it, never following a symbolic link (the link is removed,
		// its target is kept). Nothing at path succeeds. A file-system root or a Windows device path fails with
		// InvalidArgument before anything is removed (above). Each entry goes as Remove removes it, so a reader that
		// holds a file below path open keeps reading it while the file's directories go too; on a Windows volume
		// without POSIX semantics (FAT32) the directory of a held file stays until the reader closes the file, so
		// RemoveAll fails there with IOError after the retries (KI-2.4-4). Windows retries each removal 20 times
		// 50 ms apart on sharing, access and lock violations (a holder that does not share deletion), then fails with
		// IOError.
		Result<void> RemoveAll(std::string_view path);
		// Renames from to to on one volume: a file replaces a file at to atomically, as WriteFileAtomic replaces its
		// target, so a reader that holds to open keeps the old file (on a Windows volume without POSIX rename semantics
		// that replace fails with IOError after the retries, KI-2.4-4); a directory needs to to be absent. A
		// file-system root or a Windows device path at either path fails with InvalidArgument (above). Windows
		// retries 20 times 50 ms apart on sharing, access and lock violations (a running game holding files, Export.md
		// §2.1), then fails with IOError.
		Result<void> Move(std::string_view from, std::string_view to);
		// Copies the regular file from to to, atomically as WriteFileAtomic does and with permissions (the source's
		// mode is not copied); the parent directory of to must exist. A directory, symbolic link (never followed) or
		// other entry at from fails with IOError.
		Result<void> Copy(
			std::string_view from, std::string_view to, FilePermissions permissions = FilePermissions::Default);
		// The absolute, lexically normalized form of path, resolved against the working directory ("C:\x" becomes
		// "C:/x"); nothing has to exist. For command-line arguments only: data lookups never depend on the working
		// directory (Assets §6.1).
		Result<std::string> MakeAbsolute(std::string_view path);

	}

	// Pure string helpers on '/'-separated paths: they never touch the file system, and the views they return point
	// into their argument.

	// "Assets" + "Player.lua" is "Assets/Player.lua"; an empty side yields the other side; a '/' that ends base is kept
	// single ("/" + "x" is "/x")
	std::string JoinPath(std::string_view base, std::string_view path);
	// The part before the last '/' ("Assets/Models/Ship.glb" gives "Assets/Models", "Ship.glb" gives ""); the root of
	// an absolute path keeps its '/' ("/x" gives "/", "C:/x" gives "C:/")
	std::string_view GetParentPath(std::string_view path);
	// The part after the last '/' ("Assets/Ship.glb" gives "Ship.glb")
	std::string_view GetFileName(std::string_view path);
	// The file name from its last '.' on ("Ship.glb" gives ".glb", "Scene.oxscene.meta" gives ".meta"); "" when the
	// name has no '.' or starts with its only one (".gitignore")
	std::string_view GetExtension(std::string_view path);
	// The file name without GetExtension ("Assets/Ship.glb" gives "Ship", ".gitignore" stays ".gitignore")
	std::string_view GetStem(std::string_view path);

	// Writes one file atomically in steps (Core.md §3.1): Create opens a temporary file beside path as WriteFileAtomic
	// does, Write appends to it, the optional Close runs the Flush step early and closes the temporary file, which
	// stays for Commit, and Commit runs the steps that remain: it flushes the file unless Close did, renames it over
	// path and makes the rename durable. A caller that stages many files before it commits them (AssetCooker) closes
	// each once it is written, so it holds one open at a time. Destroyed before Commit has renamed the temporary file,
	// open or closed, it removes that file, so path keeps its old bytes. One owning thread.
	class AtomicFileWriter
	{
	public:
		// Creates the temporary file; the parent directory of path must exist
		static Result<Scope<AtomicFileWriter>> Create(
			std::string_view path, FilePermissions permissions = FilePermissions::Default);
		// Removes the temporary file unless Commit has renamed it, after Close too
		~AtomicFileWriter();

		AtomicFileWriter(const AtomicFileWriter&) = delete;
		AtomicFileWriter& operator=(const AtomicFileWriter&) = delete;

		// Appends data to the temporary file; asserts that neither Close nor Commit has been called. After any failure,
		// Write, Close and Commit return that first error, and destroying the writer removes the temporary file unless
		// Commit has renamed it.
		Result<void> Write(std::span<const std::byte> data);
		// Runs the Flush step now (the fault hook's Flush step, then the data flushed to the device: fsync,
		// FlushFileBuffers) and closes the temporary file, which stays beside path for Commit; Commit then runs only
		// the Replace and SyncDirectory steps. Called at most once and before Commit (both asserted). After Close the
		// writer holds no open file, whatever Close returns: a failure, the Flush step's IOError or the first error of
		// an earlier Write, which Close returns, also removes the temporary file, so path keeps its old bytes, and
		// Commit returns that error.
		Result<void> Close();
		// Flushes unless Close did, replaces path as WriteFileAtomic does (a reader that holds path keeps the old file;
		// the Windows retries) and makes the rename durable; called at most once (asserted). A failure before the
		// rename removes the temporary file and leaves path untouched; when only making the rename durable fails, path
		// already holds the new bytes and the error is returned.
		Result<void> Commit();

		// The target path
		const std::string& GetPath() const { return m_Path; }
	private:
		struct Implementation; // The temporary file and the write state, defined by the implementation

		AtomicFileWriter();
	private:
		std::string m_Path;
		Scope<Implementation> m_Implementation;
	};

	// A file opened for reading. ReadAt is thread-safe (positional reads: pread, ReadFile with OVERLAPPED offsets), so
	// one File serves several threads (pak reads, miniaudio streams through the VFS, Arch §6). The size is the one at
	// open; writing the file meanwhile is not supported.
	class File
	{
	public:
		// NotFound when nothing is at path; IOError for a directory or when the OS refuses
		static Result<Scope<File>> OpenRead(std::string_view path);
		// Closes the file
		~File();

		File(const File&) = delete;
		File& operator=(const File&) = delete;

		// Reads min(destination.size(), GetSize() - offset) bytes at offset into destination and returns their count:
		// fewer than requested only at the end of the file, 0 at or beyond it. Short OS reads are repeated.
		Result<size_t> ReadAt(uint64_t offset, std::span<std::byte> destination) const;

		// The size in bytes at open
		uint64_t GetSize() const { return m_Size; }
		// The path as opened
		const std::string& GetPath() const { return m_Path; }
	private:
		struct Implementation; // The OS file handle, defined by the implementation

		File();
	private:
		std::string m_Path;
		uint64_t m_Size = 0;
		Scope<Implementation> m_Implementation;
	};

	// A set of project paths that refuses case collisions (Core.md C11): two spellings collide when they differ but are
	// equal after folding upper case to lower case in ASCII, Latin-1 Supplement, Greek (U+0391-U+03A9) and Cyrillic
	// (U+0400-U+042F), as NTFS and APFS compare names by default, so a project made on Linux opens on Windows and
	// macOS. Every directory of an inserted path takes part in the comparison ("Textures" of "Textures/A.png"), since
	// such a volume holds one directory for both spellings: "textures/B.png" collides with "Textures/A.png" there,
	// while "Textures/B.png" does not. A path spelled exactly like a directory of the set passes: whether a path may
	// also be the directory of another is the caller's to decide (PakFile::Open, MountMemory and PakWriter refuse it).
	// A value type; thread-compatible.
	class ProjectPathSet
	{
	public:
		// Adds path, which must pass ValidateProjectPath (its error is returned). A path inserted before fails with
		// Conflict, and so does a path that, or a directory of which, folds equal to a different spelling of an
		// inserted path or of one of its directories; the error names both spellings ("Assets/A.lua" and
		// "assets/a.LUA"; the directories "Textures" and "textures"). A failed Insert adds nothing.
		Result<void> Insert(std::string_view path);
		// True when path itself, byte for byte, was inserted; a directory of an inserted path is not
		bool Contains(std::string_view path) const;
		// How the set spells path itself, as an inserted path or a directory of one (path itself when the spellings
		// agree); else how it spells the longest directory of path that it holds in either way, when that spelling
		// differs: the directory that collides ("Textures" for "textures/B.png" beside "Textures/A.png"); else nullopt,
		// also for a path that fails ValidateProjectPath. The view stays valid while the set is unchanged.
		std::optional<std::string_view> FindEquivalent(std::string_view path) const;
	private:
		// Folded path → path as inserted; folded directory with a '/' appended → the directory as spelled in the set
		std::map<std::string, std::string, std::less<>> m_Paths;
	};

	// Checks one project path (Core.md §3.1): relative, with no leading '/', drive ("C:") or "//" and no "." or ".."
	// segment (PathOutsideProject); non-empty, at most 1,024 bytes, segments of at most 255 bytes, '/' as the only
	// separator, no empty segment or trailing '/', well-formed UTF-8 without U+0000-U+001F, U+007F or < > : " | ? *, no
	// segment ending in '.' or ' ', no device name (CON, PRN, AUX, NUL, COM1-COM9, COM¹-COM³, LPT1-LPT9 and LPT¹-LPT³
	// in any case and with any extension) (InvalidArgument). The errors name the path and the rule.
	Result<void> ValidateProjectPath(std::string_view path);
	// ValidateProjectPath, plus Conflict when path, or a directory of it, folds equal to a different spelling of a path
	// of paths or of one of its directories, naming both spellings (Core.md C11); a path that paths holds byte for
	// byte, as an inserted path or a directory of one, passes
	Result<void> ValidateProjectPath(std::string_view path, const ProjectPathSet& paths);

#ifndef OX_DIST
	namespace Detail {

		// The steps of every atomic write (WriteFileAtomic, AtomicFileWriter, Copy), in order; AtomicFileWriter::Close
		// runs the Flush step before Commit runs the others. SyncDirectory makes the rename durable; on Windows, whose
		// Replace writes through, it does nothing.
		enum class AtomicWriteStep : uint8_t
		{
			Create = 0,
			Write,
			Flush,
			Replace,
			SyncDirectory
		};

		// Test-only fault injection (Core.md §3.1, §9; absent in Dist): runs before each step of every atomic write on
		// every OS. Returning true fails that step with IOError: a step before the rename then removes the temporary
		// file, while a failed SyncDirectory step leaves the new bytes at the target. A helper child may call
		// std::_Exit inside it to interrupt the write as a crash would.
		using AtomicWriteFaultHook = bool (*)(AtomicWriteStep step);

		// Installs hook (nullptr removes it) for every later atomic write of the process. Set it while no other thread
		// writes files.
		void SetAtomicWriteFaultHook(AtomicWriteFaultHook hook);

	}
#endif

}
