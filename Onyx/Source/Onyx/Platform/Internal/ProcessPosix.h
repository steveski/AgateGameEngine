#pragma once

#include "Onyx/Core/Base.h"

#include <spawn.h>
#include <sys/types.h>

#include <array>
#include <cstddef>

// The parts of Platform/Posix/ProcessPosix.cpp in which Linux and macOS differ (Design/Core.md §3.3, §6), defined in
// Platform/Linux/ProcessLinux.cpp and Platform/MacOS/ProcessMacOS.cpp, so the shared POSIX code needs no OS #if
// (Arch D88). Thread-safe.
namespace Onyx::Utils {

	// This process's environment, "NAME=VALUE" strings ending with nullptr: environ on Linux, *_NSGetEnviron() on
	// macOS. Valid until the environment changes (WriteEnvironmentVariable).
	char** GetProcessEnvironment();

	// Creates a pipe whose two ends are close-on-exec: pipeEnds[0] reads, pipeEnds[1] writes. Linux sets the flag
	// atomically (pipe2 with O_CLOEXEC); macOS, which has no pipe2, sets it right after pipe(), and a descriptor that
	// another thread's fork inherits meanwhile never reaches a Process child (RestrictInheritance). 0, or the errno
	// value of the failure.
	int CreateCloseOnExecPipe(std::array<int, 2>& pipeEnds);

	// Makes the child that posix_spawn starts with actions and the posix_spawnattr_setflags bits flags keep no
	// descriptor but 0, 1 and 2, whatever the parent left inheritable (third-party code may open descriptors without
	// O_CLOEXEC): a closefrom(3) action on Linux (posix_spawn_file_actions_addclosefrom_np, glibc 2.34),
	// POSIX_SPAWN_CLOEXEC_DEFAULT in flags on macOS. Call it after the dup2 actions that place the pipes on 0, 1 and 2.
	// 0, or the errno value of the failure.
	int RestrictInheritance(posix_spawn_file_actions_t& actions, unsigned int& flags);

	// One write(2) of size bytes of data to the pipe descriptor that never raises SIGPIPE: when the reader has closed
	// its end the write fails with EPIPE instead of killing this process. Linux blocks SIGPIPE in the calling thread
	// for the call and consumes the signal that the failed write left pending; macOS sets F_SETNOSIGPIPE, because its
	// pipes signal the process rather than the thread. Returns write(2)'s result with errno set.
	ssize_t WriteToPipe(int pipe, const char* data, size_t size);

}
