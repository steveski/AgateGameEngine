#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Platform/VirtualFileSystem.h"

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

// The mounts behind VirtualFileSystem (Core.md §3.2, C11): directory, pak and memory mounts implement one interface and
// build their errors with the functions below, so a lookup fails alike, message included, on every mount kind.
// Module-private (Arch D28).
namespace Onyx::Utils {

	// A virtual path that passed ValidateProjectPath, split at its first '/'
	struct VirtualPath
	{
		std::string_view Full = {};     // "Assets/Textures/Wall.png"
		std::string_view Root = {};     // "Assets"
		std::string_view Relative = {}; // "Textures/Wall.png"; empty for the root, which is a directory
	};

	// One mounted tree, answering VirtualFileSystem's operations for the paths below its root. Every member is
	// thread-safe (Arch §6); the VirtualFileSystem creates and destroys mounts on the main thread while no reader is
	// active.
	class Mount
	{
	public:
		Mount() = default;
		Mount(const Mount&) = delete;
		Mount& operator=(const Mount&) = delete;
		virtual ~Mount() = default;

		virtual bool Exists(const VirtualPath& path) const = 0;
		virtual Result<Buffer> ReadFile(const VirtualPath& path, uint64_t maxSize) const = 0;
		virtual Result<Scope<VFSFile>> OpenFile(const VirtualPath& path) const = 0;
		virtual Result<std::vector<VFSEntry>> List(const VirtualPath& path, bool recursive) const = 0;
		virtual Result<int64_t> GetModificationTime(const VirtualPath& path) const = 0;
	};

	// NotFound: nothing is at path. equivalent, the existing path below the root that path folds equal to (Core.md
	// C11), becomes the hint.
	Error MakeMissingPathError(const VirtualPath& path, std::optional<std::string_view> equivalent);
	// NotFound: path names a directory, which ReadFile and OpenFile do not read
	Error MakeDirectoryReadError(const VirtualPath& path);
	// NotFound: path names a file, which List does not list
	Error MakeFileListError(const VirtualPath& path);
	// ParseError: the file at path has size bytes, more than maxSize
	Error MakeFileTooLargeError(const VirtualPath& path, uint64_t size, uint64_t maxSize);

}
