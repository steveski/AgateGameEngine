#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Result.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The read-only virtual file system (Core.md §3.2, Arch §8.1): virtual paths are "<Root>/<project path>" with the roots
// Assets (the project directory or the game's pak), Builtin (generated assets and engine resources in memory) and
// Engine (<exeDir>/Resources or the pak's Engine/).
namespace Onyx {

	class PakFile;

	// One file opened through the VFS: random-access reads at offsets that are thread-safe, so miniaudio's job thread
	// streams clips through it (Audio.md A6, Arch §6). Owned by the caller; the VirtualFileSystem, its mount and, for a
	// pak, the PakFile must outlive it.
	class VFSFile
	{
	public:
		VFSFile() = default;
		VFSFile(const VFSFile&) = delete;
		VFSFile& operator=(const VFSFile&) = delete;
		virtual ~VFSFile() = default;

		// Reads min(destination.size(), GetSize() - offset) bytes at offset into destination and returns their count:
		// fewer than requested only at the end, 0 at or beyond it. IOError when the OS read fails.
		virtual Result<size_t> ReadAt(uint64_t offset, std::span<std::byte> destination) const = 0;
		// The size in bytes, fixed when the file was opened
		virtual uint64_t GetSize() const = 0;
	};

	// One entry of VirtualFileSystem::List
	struct VFSEntry
	{
		std::string Path = {}; // Relative to the listed directory, '/'-separated
		bool IsDirectory = false;
		uint64_t Size = 0; // Bytes of a file; 0 for a directory
	};

	// Read-only virtual paths over directory, pak and memory mounts that behave identically (Core.md §3.2, C11, Arch
	// §8.1): lookups are exact-case on every mount and every OS (a path that differs from an existing one only in case
	// is NotFound, with a hint naming the existing path), listings are sorted by path bytes, and errors are the same
	// everywhere: ValidateProjectPath's codes for malformed paths, NotFound for an unknown root or a missing path. A
	// directory mount resolves each segment against a cached listing revalidated by the directory's modification time
	// and refuses symbolic links (PathOutsideProject), so no read leaves a mount through a link of the project (one
	// that another process swaps in for a directory during a lookup is followed: KI-2.4-6). A root is one path segment
	// (asserted). Mount and Unmount run on the main thread while no reader is active; every read is thread-safe (Arch
	// §6).
	class VirtualFileSystem
	{
	public:
		VirtualFileSystem();
		~VirtualFileSystem();

		VirtualFileSystem(const VirtualFileSystem&) = delete;
		VirtualFileSystem& operator=(const VirtualFileSystem&) = delete;

		// Mounts the absolute directory at root, one path segment ("Assets", "Engine"). Conflict when root is mounted;
		// NotFound when no directory is there; PathOutsideProject when directory itself is a symbolic link; any other
		// error of FileSystem::GetInfo as it is (InvalidArgument for a directory whose last segment is "." or "..").
		Result<void> MountDirectory(std::string_view root, std::string_view directory);
		// Mounts the entries of pak below prefix at root: entry "<prefix>/<path>" becomes "<root>/<path>" (prefix ""
		// mounts every entry). The VFS keeps pak alive. Conflict when root is mounted. InvalidArgument when an entry's
		// virtual path "<root>/<path>" fails ValidateProjectPath (more than 1,024 bytes).
		Result<void> MountPak(std::string_view root, Ref<const PakFile> pak, std::string_view prefix);
		// Mounts files (project path relative to root → bytes) at root: Builtin/ and tests. Every path must pass
		// ValidateProjectPath, and so must its virtual path "<root>/<path>"; paths must not collide (Conflict, as
		// ProjectPathSet), and no file may also be the directory of another (Conflict). Conflict when root is mounted.
		Result<void> MountMemory(std::string_view root, std::map<std::string, Buffer> files);
		// Removes the mount at root; NotFound when root is not mounted
		Result<void> Unmount(std::string_view root);

		// True when path names a file or directory of a mount
		bool Exists(std::string_view path) const;
		// The whole file at path. A file larger than maxSize fails with ParseError before anything is allocated; a pak
		// entry whose CRC-32 fails is ParseError.
		Result<Buffer> ReadFile(std::string_view path, uint64_t maxSize = UINT64_MAX) const;
		// The file at path for random access (a pak entry's CRC-32 is checked once, here)
		Result<Scope<VFSFile>> OpenFile(std::string_view path) const;
		// The files and directories below the virtual directory (a root alone lists its whole mount), sorted by Path
		// bytes; recursive also lists the contents of subdirectories
		Result<std::vector<VFSEntry>> List(std::string_view directory, bool recursive) const;
		// The modification time of a file or directory of a directory mount, as FileInfo::ModificationTime (hot-reload
		// polling, Arch §9.3); Unsupported for pak and memory mounts
		Result<int64_t> GetModificationTime(std::string_view path) const;
	private:
		struct Implementation; // Mounts and listing caches, defined by the implementation

		Scope<Implementation> m_Implementation;
	};

}
