#include "oxpch.h"

#include "Onyx/Platform/Internal/VFS/Mount.h"

#include "Onyx/Platform/Internal/NativeFileSystem.h"

#include <cstdint>
#include <optional>
#include <string_view>

namespace Onyx::Utils {

	Error MakeMissingPathError(const VirtualPath& path, std::optional<std::string_view> equivalent)
	{
		Error error = { .Code = ErrorCode::NotFound,
			.Message = fmt::format("The virtual path {} does not exist", NativeFileSystem::QuotePath(path.Full)) };
		if (equivalent.has_value())
			error.Hint = fmt::format("Virtual paths are case-sensitive: did you mean {}?",
				NativeFileSystem::QuotePath(fmt::format("{}/{}", path.Root, *equivalent)));
		return error;
	}

	Error MakeDirectoryReadError(const VirtualPath& path)
	{
		return Error{ .Code = ErrorCode::NotFound,
			.Message =
				fmt::format("The virtual path {} is a directory, not a file", NativeFileSystem::QuotePath(path.Full)),
			.Hint = "List a directory with VirtualFileSystem::List" };
	}

	Error MakeFileListError(const VirtualPath& path)
	{
		return Error{ .Code = ErrorCode::NotFound,
			.Message =
				fmt::format("The virtual path {} is a file, not a directory", NativeFileSystem::QuotePath(path.Full)),
			.Hint = "Read a file with VirtualFileSystem::ReadFile or OpenFile" };
	}

	Error MakeFileTooLargeError(const VirtualPath& path, uint64_t size, uint64_t maxSize)
	{
		return Error{ .Code = ErrorCode::ParseError,
			.Message = fmt::format("The virtual file {} has {} bytes, more than the limit of {} bytes",
				NativeFileSystem::QuotePath(path.Full), size, maxSize) };
	}

}
