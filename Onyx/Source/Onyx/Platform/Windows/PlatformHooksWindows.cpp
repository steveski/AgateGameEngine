#include "oxpch.h"

#include "Onyx/Core/PlatformHooks.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/Internal/NativeFileSystem.h"
#include "Onyx/Platform/Windows/UTF16.h"

#include <fcntl.h>
#include <intrin.h>
#include <io.h>
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

// Core's platform hooks on Windows (Arch D29, Core.md C1, §2.2, §6): IsDebuggerPresent, __debugbreak, and the log file
// opened with CreateFileW for appending under a C stream. The handle shares reading, writing and deletion, so another
// process can follow the log and an editor that starts meanwhile can roll it over; it is not inheritable, the Windows
// form of close-on-exec. Thread-safe.
namespace Onyx::Detail {

	namespace {

		Error MakeOpenError(std::string_view path, std::string_view reason)
		{
			return Error{ .Code = ErrorCode::IOError,
				.Message = fmt::format("Cannot open the log file \"{}\" for appending: {}", path, reason) };
		}

	}

	bool IsDebuggerAttached()
	{
		return ::IsDebuggerPresent() != FALSE;
	}

	void BreakIntoDebugger()
	{
		__debugbreak();
	}

	Result<FileHandle> OpenFileForAppend(std::string_view path, uint64_t rolloverBytes)
	{
		if (path.empty())
			return MakeOpenError(path, "the path is empty");
		// A path that no Windows call can take (U+0000, ill-formed UTF-8) fails here, before the test write guard
		// (Platform/TestWriteGuard.h), which would count it as outside the write root
		const Result<std::wstring> widePath = Utils::ToExtendedPath(path);
		if (!widePath.IsOk())
			return widePath.GetError();
		// CreateFileW with OPEN_ALWAYS follows a link at path
		NativeFileSystem::CheckTreeChange(
			"Detail::OpenFileForAppend", path, NativeFileSystem::TreeChange::FollowedEntry);
		if (const std::string_view parent = GetParentPath(path); !parent.empty())
			OX_TRY(FileSystem::CreateDirectories(parent));
		if (rolloverBytes != 0)
		{
			// A file that reached the limit becomes "<path>.old", replacing an older one (Core.md §2.2); Move retries
			// the sharing violations of indexers and virus scanners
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

		// FILE_APPEND_DATA without FILE_WRITE_DATA: every write lands at the end of the file, also when several
		// processes append to it
		const HANDLE handle = ::CreateFileW(widePath.GetValue().c_str(), FILE_APPEND_DATA,
			FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL,
			nullptr);
		if (handle == INVALID_HANDLE_VALUE)
			return MakeOpenError(path, Utils::GetWindowsErrorMessage(::GetLastError()));
		// The descriptor owns the handle from here; without _O_TEXT it is binary
		const int descriptor = ::_open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_APPEND);
		if (descriptor < 0)
		{
			::CloseHandle(handle);
			return MakeOpenError(path, "the C runtime has no free descriptor");
		}
		std::FILE* file = ::_fdopen(descriptor, "ab");
		if (file == nullptr)
		{
			::_close(descriptor);
			return MakeOpenError(path, "the C runtime cannot open a stream on it");
		}
		return FileHandle(file);
	}

}
