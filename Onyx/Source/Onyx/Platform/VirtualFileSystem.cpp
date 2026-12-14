#include "oxpch.h"

#include "Onyx/Platform/VirtualFileSystem.h"

#include "Onyx/Core/Assert.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/Internal/NativeFileSystem.h"
#include "Onyx/Platform/Internal/VFS/DirectoryMount.h"
#include "Onyx/Platform/Internal/VFS/MemoryMount.h"
#include "Onyx/Platform/Internal/VFS/Mount.h"
#include "Onyx/Platform/Internal/VFS/PakMount.h"
#include "Onyx/Platform/PakFile.h"

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The virtual file system (Core.md §3.2, Arch §8.1): a path is validated as a project path, its first segment selects
// the mount, and the mount answers for the rest. The mount table changes only in Mount and Unmount, on the main thread
// while no reader is active, so reads take no lock here; each mount is thread-safe itself.
namespace Onyx {

	namespace {

		using MountTable = std::map<std::string, Scope<Utils::Mount>, std::less<>>;

		// A virtual path and the mount that answers for it
		struct MountedPath
		{
			Utils::VirtualPath Path = {};
			const Utils::Mount* Target = nullptr;
		};

		// One path segment that is a valid project path ("Assets"), as every root must be. Only assertions call it, and
		// Dist compiles them out.
		[[maybe_unused]] bool IsMountRoot(std::string_view root)
		{
			return !root.empty() && root.find('/') == std::string_view::npos && ValidateProjectPath(root).IsOk();
		}

		Error MakeMountedRootError(std::string_view root)
		{
			return Error{ .Code = ErrorCode::Conflict,
				.Message =
					fmt::format("The virtual file system already has a mount at {}", NativeFileSystem::QuotePath(root)),
				.Hint = "Unmount it first" };
		}

		Error MakeUnknownRootError(const MountTable& mounts, const Utils::VirtualPath& path)
		{
			std::string roots;
			for (const auto& mount : mounts)
				roots += fmt::format("{}{}", roots.empty() ? "" : ", ", NativeFileSystem::QuotePath(mount.first));
			return Error{ .Code = ErrorCode::NotFound,
				.Message = fmt::format("The virtual path {} does not exist: no mount has the root {}",
					NativeFileSystem::QuotePath(path.Full), NativeFileSystem::QuotePath(path.Root)),
				.Hint = roots.empty()
					? std::string("Nothing is mounted")
					: fmt::format("Virtual paths are case-sensitive; the mounted roots are {}", roots) };
		}

		// Validates path and finds its mount: ValidateProjectPath's error, or NotFound for an unknown root
		Result<MountedPath> FindMountedPath(const MountTable& mounts, std::string_view path)
		{
			OX_TRY(ValidateProjectPath(path));
			const size_t separator = path.find('/');
			const Utils::VirtualPath virtualPath = { .Full = path,
				.Root = path.substr(0, separator),
				.Relative = separator == std::string_view::npos ? std::string_view() : path.substr(separator + 1) };
			const auto mount = mounts.find(virtualPath.Root);
			if (mount == mounts.end())
				return MakeUnknownRootError(mounts, virtualPath);
			return MountedPath{ .Path = virtualPath, .Target = mount->second.get() };
		}

	}

	struct VirtualFileSystem::Implementation
	{
		MountTable Mounts;
	};

	VirtualFileSystem::VirtualFileSystem()
		: m_Implementation(CreateScope<Implementation>())
	{}

	VirtualFileSystem::~VirtualFileSystem() = default;

	Result<void> VirtualFileSystem::MountDirectory(std::string_view root, std::string_view directory)
	{
		OX_CORE_ASSERT(IsMountRoot(root), "A virtual file system root is one path segment such as Assets, not {}",
			NativeFileSystem::QuotePath(root));
		OX_CORE_ASSERT(NativeFileSystem::IsAbsolutePath(directory),
			"VirtualFileSystem::MountDirectory takes an absolute directory, not {}",
			NativeFileSystem::QuotePath(directory));
		if (m_Implementation->Mounts.contains(root))
			return MakeMountedRootError(root);

		const Result<FileInfo> info = FileSystem::GetInfo(directory);
		if (!info.IsOk())
		{
			if (info.GetError().Code != ErrorCode::NotFound)
				return info.GetError();
			return Error{ .Code = ErrorCode::NotFound,
				.Message = fmt::format("Cannot mount {} at {}: the directory does not exist",
					NativeFileSystem::QuotePath(directory), NativeFileSystem::QuotePath(root)) };
		}
		if (info.GetValue().Type == FileType::Symlink)
		{
			return Error{ .Code = ErrorCode::PathOutsideProject,
				.Message = fmt::format(
					"Cannot mount {} at {}: it is a symbolic link, which the virtual file system never follows",
					NativeFileSystem::QuotePath(directory), NativeFileSystem::QuotePath(root)),
				.Hint = "Mount the directory that the link points to" };
		}
		if (info.GetValue().Type != FileType::Directory)
		{
			return Error{ .Code = ErrorCode::NotFound,
				.Message = fmt::format("Cannot mount {} at {}: it is no directory",
					NativeFileSystem::QuotePath(directory), NativeFileSystem::QuotePath(root)) };
		}

		// '/'-separated, like every path that the mount joins to it ("C:\Game" becomes "C:/Game")
		m_Implementation->Mounts.emplace(
			std::string(root), CreateScope<Utils::DirectoryMount>(NativeFileSystem::ToGenericPath(directory)));
		return {};
	}

	Result<void> VirtualFileSystem::MountPak(std::string_view root, Ref<const PakFile> pak, std::string_view prefix)
	{
		OX_CORE_ASSERT(IsMountRoot(root), "A virtual file system root is one path segment such as Assets, not {}",
			NativeFileSystem::QuotePath(root));
		OX_CORE_ASSERT(pak != nullptr, "VirtualFileSystem::MountPak needs a pak");
		OX_CORE_ASSERT(prefix.empty() || ValidateProjectPath(prefix).IsOk(),
			"VirtualFileSystem::MountPak takes a project path or \"\" as its prefix, not {}",
			NativeFileSystem::QuotePath(prefix));
		if (m_Implementation->Mounts.contains(root))
			return MakeMountedRootError(root);

		Result<Scope<Utils::PakMount>> mount = Utils::PakMount::Create(root, std::move(pak), prefix);
		if (!mount.IsOk())
			return mount.GetError();
		m_Implementation->Mounts.emplace(std::string(root), std::move(mount).GetValue());
		return {};
	}

	Result<void> VirtualFileSystem::MountMemory(std::string_view root, std::map<std::string, Buffer> files)
	{
		OX_CORE_ASSERT(IsMountRoot(root), "A virtual file system root is one path segment such as Assets, not {}",
			NativeFileSystem::QuotePath(root));
		if (m_Implementation->Mounts.contains(root))
			return MakeMountedRootError(root);

		Result<Scope<Utils::MemoryMount>> mount = Utils::MemoryMount::Create(root, std::move(files));
		if (!mount.IsOk())
			return mount.GetError();
		m_Implementation->Mounts.emplace(std::string(root), std::move(mount).GetValue());
		return {};
	}

	Result<void> VirtualFileSystem::Unmount(std::string_view root)
	{
		const auto mount = m_Implementation->Mounts.find(root);
		if (mount == m_Implementation->Mounts.end())
		{
			return Error{ .Code = ErrorCode::NotFound,
				.Message = fmt::format("Cannot unmount {}: the virtual file system has no mount there",
					NativeFileSystem::QuotePath(root)) };
		}
		m_Implementation->Mounts.erase(mount);
		return {};
	}

	bool VirtualFileSystem::Exists(std::string_view path) const
	{
		const Result<MountedPath> mounted = FindMountedPath(m_Implementation->Mounts, path);
		return mounted.IsOk() && mounted.GetValue().Target->Exists(mounted.GetValue().Path);
	}

	Result<Buffer> VirtualFileSystem::ReadFile(std::string_view path, uint64_t maxSize) const
	{
		const Result<MountedPath> mounted = FindMountedPath(m_Implementation->Mounts, path);
		if (!mounted.IsOk())
			return mounted.GetError();
		return mounted.GetValue().Target->ReadFile(mounted.GetValue().Path, maxSize);
	}

	Result<Scope<VFSFile>> VirtualFileSystem::OpenFile(std::string_view path) const
	{
		const Result<MountedPath> mounted = FindMountedPath(m_Implementation->Mounts, path);
		if (!mounted.IsOk())
			return mounted.GetError();
		return mounted.GetValue().Target->OpenFile(mounted.GetValue().Path);
	}

	Result<std::vector<VFSEntry>> VirtualFileSystem::List(std::string_view directory, bool recursive) const
	{
		const Result<MountedPath> mounted = FindMountedPath(m_Implementation->Mounts, directory);
		if (!mounted.IsOk())
			return mounted.GetError();
		return mounted.GetValue().Target->List(mounted.GetValue().Path, recursive);
	}

	Result<int64_t> VirtualFileSystem::GetModificationTime(std::string_view path) const
	{
		const Result<MountedPath> mounted = FindMountedPath(m_Implementation->Mounts, path);
		if (!mounted.IsOk())
			return mounted.GetError();
		return mounted.GetValue().Target->GetModificationTime(mounted.GetValue().Path);
	}

}
