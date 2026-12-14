#include "oxpch.h"

#include "Onyx/Core/PlatformHooks.h"

#include <sys/sysctl.h>
#include <sys/types.h>
#include <unistd.h>

#include <array>
#include <cstddef>

// Core's debugger hooks on macOS (Arch D29, Core.md C1, §6): the P_TRACED flag that sysctl reports for this process,
// and __builtin_debugtrap. OpenFileForAppend is POSIX code shared with Linux (Platform/Posix/PlatformHooksPosix.cpp).
// Thread-safe.
namespace Onyx::Detail {

	bool IsDebuggerAttached()
	{
		std::array<int, 4> query = { CTL_KERN, KERN_PROC, KERN_PROC_PID, ::getpid() };
		kinfo_proc information = {};
		size_t size = sizeof(information);
		if (::sysctl(query.data(), static_cast<u_int>(query.size()), &information, &size, nullptr, 0) != 0)
			return false;
		return (information.kp_proc.p_flag & P_TRACED) != 0;
	}

	void BreakIntoDebugger()
	{
		__builtin_debugtrap();
	}

}
