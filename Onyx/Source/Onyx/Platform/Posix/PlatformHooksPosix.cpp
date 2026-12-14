#include "oxpch.h"

#include "Onyx/Core/PlatformHooks.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/Internal/NativeFileSystem.h"

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <string>
#include <string_view>
#include <system_error>

// Core's log-file hook on Linux and macOS (Arch D29, Core.md C1, §2.2): the parent directories and the rollover through
// Platform's FileSystem, then open(2) with O_APPEND and O_CLOEXEC under a C stream. The debugger hooks are per OS
// (Platform/{Linux,MacOS}/PlatformHooks<OS>.cpp). Thread-safe.
namespace Onyx::Detail {

	namespace {

		Error MakeOpenError(std::string_view path, std::string_view reason)
		{
			return Error{ .Code = ErrorCode::IOError,
				.Message = fmt::format("Cannot open the log file \"{}\" for appending: {}", path, reason) };
		}

	}

	Result<FileHandle> OpenFileForAppend(std::string_view path, uint64_t rolloverBytes)
	{
		if (path.empty() || path.find('\0') != std::string_view::npos)
			return MakeOpenError(path, "the path is empty or holds a NUL byte");
		// The test write guard (Platform/TestWriteGuard.h): open(2) with O_CREAT follows a link at path
		NativeFileSystem::CheckTreeChange(
			"Detail::OpenFileForAppend", path, NativeFileSystem::TreeChange::FollowedEntry);
		if (const std::string_view parent = GetParentPath(path); !parent.empty())
			OX_TRY(FileSystem::CreateDirectories(parent));
		if (rolloverBytes != 0)
		{
			// A file that reached the limit becomes "<path>.old", replacing an older one (Core.md §2.2)
			const Result<FileInfo> information = FileSystem::GetInfo(path);
			if (information.IsOk())
			{
				const FileInfo& file = information.GetValue();
				if (file.Type == FileType::File && file.Size >= rolloverBytes)
				{
					// Nothing at path any more: another process that opened the same log at the same moment rolled it
					// over first, which leaves nothing to do
					const Result<void> moved = FileSystem::Move(path, fmt::format("{}.old", path));
					if (!moved.IsOk() && moved.GetError().Code != ErrorCode::NotFound)
						return moved.GetError();
				}
			}
			else if (information.GetError().Code != ErrorCode::NotFound)
			{
				return information.GetError();
			}
		}

		const std::string pathText(path);
		int descriptor = -1;
		do
		{
			descriptor = ::open(pathText.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
		} while (descriptor < 0 && errno == EINTR);
		if (descriptor < 0)
			return MakeOpenError(path, std::generic_category().message(errno));
		std::FILE* file = ::fdopen(descriptor, "ab");
		if (file == nullptr)
		{
			const int error = errno;
			::close(descriptor);
			return MakeOpenError(path, std::generic_category().message(error));
		}
		return FileHandle(file);
	}

}
