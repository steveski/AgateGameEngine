#include "oxpch.h"

#include "Onyx/Platform/Internal/ProcessPosix.h"
#include "Onyx/Platform/Process.h"

#include <fcntl.h>
#include <gnu/libc-version.h>
#include <signal.h>
#include <spawn.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstddef>
#include <ctime>
#include <string>

// The Linux side of Process.h (Design/Core.md §3.3, §6): the C library's version and the spawn details of
// Internal/ProcessPosix.h. glibc only: the minimum distribution is Ubuntu 24.04 with glibc 2.39 (Arch §1), and
// posix_spawn_file_actions_addclosefrom_np needs 2.34.
namespace Onyx {

	namespace Utils {

		char** GetProcessEnvironment()
		{
			return environ;
		}

		int CreateCloseOnExecPipe(std::array<int, 2>& pipeEnds)
		{
			return ::pipe2(pipeEnds.data(), O_CLOEXEC) == 0 ? 0 : errno;
		}

		int RestrictInheritance(posix_spawn_file_actions_t& actions, unsigned int&)
		{
			return ::posix_spawn_file_actions_addclosefrom_np(&actions, 3);
		}

		ssize_t WriteToPipe(int pipe, const char* data, size_t size)
		{
			// A write to a pipe without a reader raises SIGPIPE in the writing thread (pipe(7)). Blocking it for this
			// call keeps the signal pending instead of killing the process; it is consumed below unless it was pending
			// before, which would be someone else's.
			sigset_t pipeSignal;
			::sigemptyset(&pipeSignal);
			::sigaddset(&pipeSignal, SIGPIPE);
			sigset_t previousMask;
			::pthread_sigmask(SIG_BLOCK, &pipeSignal, &previousMask);
			sigset_t pending;
			::sigpending(&pending);
			const bool wasPending = ::sigismember(&pending, SIGPIPE) == 1;

			const ssize_t written = ::write(pipe, data, size);
			const int writeError = errno;
			if (written < 0 && writeError == EPIPE && !wasPending)
			{
				const timespec noWait = {};
				while (::sigtimedwait(&pipeSignal, nullptr, &noWait) < 0 && errno == EINTR)
				{
				}
			}
			::pthread_sigmask(SIG_SETMASK, &previousMask, nullptr);
			errno = writeError;
			return written;
		}

	}

	std::string GetMathLibraryVersion()
	{
		// libm is part of the C library, so its version is the running glibc's (Arch D94)
		return fmt::format("glibc {}", ::gnu_get_libc_version());
	}

}
