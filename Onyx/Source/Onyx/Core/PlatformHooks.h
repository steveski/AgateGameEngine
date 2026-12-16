#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"

#include <cstdint>
#include <cstdio>
#include <memory>
#include <string_view>

// The only Core → Platform edge, made at link time (Arch D29, Core.md C1): Core declares its OS needs here and
// Platform/{Linux,Windows,MacOS,Posix}/PlatformHooks*.cpp define them, so Core includes no Platform header and no
// main() installs anything. Every hook is thread-safe.
namespace Onyx {

	namespace Detail {

		// The deleter of FileHandle
		struct FileCloser
		{
			void operator()(std::FILE* file) const { std::fclose(file); }
		};

		// An open C stream, closed when the handle is destroyed
		using FileHandle = std::unique_ptr<std::FILE, FileCloser>;

		// True while a debugger is attached to this process
		bool IsDebuggerAttached();

		// Stops in the attached debugger; resuming continues after the call
		void BreakIntoDebugger();

		// Opens the UTF-8 path for appending: binary mode, close-on-exec, parent directories created. When
		// rolloverBytes is not 0 and the file already holds rolloverBytes or more, it is first renamed to "<path>.old",
		// replacing an older one, so Core's log rollover needs no OS call of its own (Log::SetFile). Two processes that
		// open one path at the same moment may both roll it over, which loses the first "<path>.old". IOError names
		// the path and carries the OS message. The checks come in this order. First an empty path fails with IOError,
		// as does one that holds U+0000 on POSIX, while on Windows a path that is not well-formed UTF-8 or holds U+0000
		// is InvalidArgument. Then, in every build but Dist, while the environment variable ONYX_TEST_WRITE_ROOTS
		// names a directory, Platform's test write guard (TestWriteGuard.h) checks path, following a link there,
		// before anything is created or renamed, and a path that does not lie inside that directory, or that the guard
		// cannot resolve, ends the process instead of failing: one Critical log line, a flush of the log and
		// std::abort(). Then the parent directories are created and the file is rolled over: a NotFound from GetInfo
		// (no file yet) or Move (another process rolled the file over first) is no error, and every other error of
		// FileSystem::CreateDirectories, GetInfo and Move is returned as it is, so while rolloverBytes is not 0 a path
		// whose last segment is "." or ".." fails with InvalidArgument (FileSystem.h).
		Result<FileHandle> OpenFileForAppend(std::string_view path, uint64_t rolloverBytes);

	}

}
