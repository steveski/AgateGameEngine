#include "oxpch.h"

#include "Onyx/Platform/VirtualFileSystem.h"

// WP 2.0's stub definitions (Arch D109): the engine and the test executables link before WP 2.4 replaces this file with
// the virtual file system. Every operation that returns a Result reports Unsupported and Exists returns false.
namespace Onyx {

	namespace {

		// The result of every stubbed operation; operation names it with its path
		Error MakeStubError(std::string_view operation)
		{
			return Error{ .Code = ErrorCode::Unsupported,
				.Message = fmt::format("{} is unsupported: the Platform virtual file system is a stub", operation),
				.Hint = "WP 2.4 implements Platform's OS services (Arch D109)" };
		}

	}

	struct VirtualFileSystem::Implementation
	{};

	VirtualFileSystem::VirtualFileSystem() = default;

	VirtualFileSystem::~VirtualFileSystem() = default;

	Result<void> VirtualFileSystem::MountDirectory(std::string_view root, std::string_view directory)
	{
		return MakeStubError(fmt::format("VirtualFileSystem::MountDirectory(\"{}\", \"{}\")", root, directory));
	}

	// NOLINTNEXTLINE(performance-unnecessary-value-param): a sink of the frozen interface; WP 2.4 keeps the pak
	Result<void> VirtualFileSystem::MountPak(std::string_view root, Ref<const PakFile>, std::string_view prefix)
	{
		return MakeStubError(fmt::format("VirtualFileSystem::MountPak(\"{}\", \"{}\")", root, prefix));
	}

	// NOLINTNEXTLINE(performance-unnecessary-value-param): a sink of move-only buffers; WP 2.4 keeps them
	Result<void> VirtualFileSystem::MountMemory(std::string_view root, std::map<std::string, Buffer>)
	{
		return MakeStubError(fmt::format("VirtualFileSystem::MountMemory(\"{}\")", root));
	}

	Result<void> VirtualFileSystem::Unmount(std::string_view root)
	{
		return MakeStubError(fmt::format("VirtualFileSystem::Unmount(\"{}\")", root));
	}

	bool VirtualFileSystem::Exists(std::string_view) const
	{
		return false;
	}

	Result<Buffer> VirtualFileSystem::ReadFile(std::string_view path, uint64_t) const
	{
		return MakeStubError(fmt::format("VirtualFileSystem::ReadFile(\"{}\")", path));
	}

	Result<Scope<VFSFile>> VirtualFileSystem::OpenFile(std::string_view path) const
	{
		return MakeStubError(fmt::format("VirtualFileSystem::OpenFile(\"{}\")", path));
	}

	Result<std::vector<VFSEntry>> VirtualFileSystem::List(std::string_view directory, bool) const
	{
		return MakeStubError(fmt::format("VirtualFileSystem::List(\"{}\")", directory));
	}

	Result<int64_t> VirtualFileSystem::GetModificationTime(std::string_view path) const
	{
		return MakeStubError(fmt::format("VirtualFileSystem::GetModificationTime(\"{}\")", path));
	}

}
