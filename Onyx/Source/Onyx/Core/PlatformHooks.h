#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"

#include <cstdint>
#include <cstdio>
#include <memory>
#include <string_view>

// The only Core → Platform edge, made at link time (Arch D29, Core.md C1): Core declares its OS needs here and
// Platform/{Linux,Windows,MacOS}/PlatformHooks*.cpp define them, so Core includes no Platform header and no main()
// installs anything. WP 2.0 ships stub definitions (false, nothing, Unsupported) that WP 2.4 replaces. Every hook is
// thread-safe.
namespace Onyx {

	namespace Detail {

		// The deleter of FileHandle
		struct FileCloser
		{
			void operator()(std::FILE* file) const { std::fclose(file); }
		};

		// An open C stream, closed when the handle is destroyed
		using FileHandle = std::unique_ptr<std::FILE, FileCloser>;

		// True while a debugger is attached to this process (stub: false)
		bool IsDebuggerAttached();

		// Stops in the attached debugger; resuming continues after the call (stub: does nothing)
		void BreakIntoDebugger();

		// Opens the UTF-8 path for appending: binary mode, close-on-exec, parent directories created. When
		// rolloverBytes is not 0 and the file already holds rolloverBytes or more, it is first renamed to "<path>.old",
		// replacing an older one, so Core's log rollover needs no OS call of its own (Log::SetFile). IOError names the
		// path and carries the OS message (stub: Unsupported).
		Result<FileHandle> OpenFileForAppend(std::string_view path, uint64_t rolloverBytes);

	}

}
