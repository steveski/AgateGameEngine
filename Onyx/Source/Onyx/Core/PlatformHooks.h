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
		// the path and carries the OS message.
		Result<FileHandle> OpenFileForAppend(std::string_view path, uint64_t rolloverBytes);

	}

}
