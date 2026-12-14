#include "oxpch.h"

#include "Onyx/Core/PlatformHooks.h"

#include <fcntl.h>
#include <signal.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstddef>
#include <string>
#include <string_view>

// Core's debugger hooks on Linux (Arch D29, Core.md C1, §6): the TracerPid line of /proc/self/status and SIGTRAP.
// OpenFileForAppend is POSIX code shared with macOS (Platform/Posix/PlatformHooksPosix.cpp). Thread-safe.
namespace Onyx::Detail {

	namespace {

		// The text of /proc/self/status, empty when it cannot be read
		std::string ReadProcessStatus()
		{
			const int file = ::open("/proc/self/status", O_RDONLY | O_CLOEXEC);
			if (file < 0)
				return {};
			std::string status;
			std::array<char, 4096> chunk = {};
			while (true)
			{
				const ssize_t count = ::read(file, chunk.data(), chunk.size());
				if (count > 0)
				{
					status.append(chunk.data(), static_cast<size_t>(count));
					continue;
				}
				if (count < 0 && errno == EINTR)
					continue;
				break;
			}
			::close(file);
			return status;
		}

	}

	bool IsDebuggerAttached()
	{
		// "TracerPid:\t<pid>" names the process that traces this one, 0 when none does (proc(5))
		const std::string status = ReadProcessStatus();
		constexpr std::string_view Key = "TracerPid:";
		const size_t key = status.find(Key);
		if (key == std::string::npos)
			return false;
		const size_t value = status.find_first_not_of(" \t", key + Key.size());
		return value != std::string::npos && status[value] >= '1' && status[value] <= '9';
	}

	void BreakIntoDebugger()
	{
		::raise(SIGTRAP);
	}

}
