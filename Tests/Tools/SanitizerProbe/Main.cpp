#include "Tools/SanitizerProbe/SeededLeak.h"

#include <sys/resource.h>
#if defined(__linux__)
#include <sys/prctl.h>
#endif

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <string>
#include <system_error>

// OnyxSanitizerProbe (Design/Testing.md §8.4, §18; Arch D98): a host tool of the AddressSanitizer presets, linked with
// the compiled-in sanitizer defaults of host tools (detect_leaks=0), which no other executable can show. It leaks the
// allocation of SeededLeak.h and exits 0, which "Sanitizers: compiled-in defaults apply without the environment" checks
// after starting it with an empty environment, where only the compiled-in defaults apply. Exit code 1 when core dumps
// cannot be turned off.
namespace {

	// As in every test process (docs/Decisions.md, WP 2.4, G-a; Tests/Support/TestMain.cpp): no crash leaves a core
	// dump in the system's crash store, outside the repository. Linux: a soft core-file limit of 1, at which the kernel
	// also drops a dump piped to a program (core(5)), and a non-dumpable process (PR_SET_DUMPABLE 0), which covers a
	// hard limit of 0; macOS: a soft limit of 0.
	bool DisableCoreDumps()
	{
#if defined(__linux__)
		constexpr rlim_t CoreFileLimit = 1;
#else
		constexpr rlim_t CoreFileLimit = 0;
#endif
		rlimit coreLimit = {};
		if (getrlimit(RLIMIT_CORE, &coreLimit) != 0)
			return false;
		coreLimit.rlim_cur = std::min(CoreFileLimit, coreLimit.rlim_max);
		if (setrlimit(RLIMIT_CORE, &coreLimit) != 0)
			return false;
#if defined(__linux__)
		return prctl(PR_SET_DUMPABLE, 0, 0, 0, 0) == 0;
#else
		return true;
#endif
	}

}

int main()
{
	if (!DisableCoreDumps())
	{
		const std::string message =
			"OnyxSanitizerProbe: cannot disable core dumps: " + std::generic_category().message(errno);
		std::fprintf(stderr, "%s\n", message.c_str());
		return 1;
	}
	Onyx::Testing::LeakSeededAllocation();
	return 0;
}
