#include "oxpch.h"

#include "Onyx/Core/PlatformHooks.h"

// WP 2.0's stub definitions of Core's platform hooks on Linux (Arch D29, D109; Core.md C1), so Core links before WP 2.4
// replaces this file with the real hooks (TracerPid in /proc/self/status, raise(SIGTRAP), Core.md §6): no debugger is
// ever attached, breaking does nothing and no log file can be opened.
namespace Onyx::Detail {

	bool IsDebuggerAttached()
	{
		return false;
	}

	void BreakIntoDebugger()
	{}

	Result<FileHandle> OpenFileForAppend(std::string_view path, uint64_t)
	{
		return Error{ .Code = ErrorCode::Unsupported,
			.Message = fmt::format("Cannot open the log file {}: the Linux platform hooks are a stub", path),
			.Hint = "WP 2.4 implements Platform's OS services (Arch D109)" };
	}

}
