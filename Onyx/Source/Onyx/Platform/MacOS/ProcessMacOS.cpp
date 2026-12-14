#include "oxpch.h"

#include "Onyx/Platform/Internal/ProcessPosix.h"
#include "Onyx/Platform/Process.h"

#include <crt_externs.h>
#include <fcntl.h>
#include <spawn.h>
#include <sys/sysctl.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstring>
#include <string>
#include <string_view>

// The macOS side of Process.h (Design/Core.md §3.3, §6): the OS version, which names the math library, and the spawn
// details of Internal/ProcessPosix.h.
namespace Onyx {

	namespace Utils {

		char** GetProcessEnvironment()
		{
			// environ is not visible to every image on macOS; _NSGetEnviron() is the supported way to reach it
			return *::_NSGetEnviron();
		}

		int CreateCloseOnExecPipe(std::array<int, 2>& pipeEnds)
		{
			if (::pipe(pipeEnds.data()) != 0)
				return errno;
			for (const int end : pipeEnds)
			{
				if (::fcntl(end, F_SETFD, FD_CLOEXEC) != 0)
				{
					const int error = errno;
					::close(pipeEnds[0]);
					::close(pipeEnds[1]);
					return error;
				}
			}
			return 0;
		}

		int RestrictInheritance(posix_spawn_file_actions_t&, unsigned int& flags)
		{
			// Apple's extension closes every descriptor that no file action names in the child
			flags |= static_cast<unsigned int>(POSIX_SPAWN_CLOEXEC_DEFAULT);
			return 0;
		}

		ssize_t WriteToPipe(int pipe, const char* data, size_t size)
		{
			// macOS raises SIGPIPE for the process, not only the writing thread, so blocking it per thread cannot keep
			// it from another thread; with F_SETNOSIGPIPE the write fails with EPIPE alone
			if (::fcntl(pipe, F_SETNOSIGPIPE, 1) != 0)
				return -1;
			return ::write(pipe, data, size);
		}

	}

	std::string GetMathLibraryVersion()
	{
		// libm is part of libSystem, which ships with the OS, so the OS version names it (Arch D94)
		std::array<char, 64> version = {};
		size_t size = version.size();
		if (::sysctlbyname("kern.osproductversion", version.data(), &size, nullptr, 0) != 0 || size == 0)
			return "macOS unknown";
		return fmt::format("macOS {}", std::string_view(version.data(), ::strnlen(version.data(), size)));
	}

}
