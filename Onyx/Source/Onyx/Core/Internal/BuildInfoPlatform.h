#pragma once

#include "Onyx/Core/Base.h"

#include <string_view>

// The operating system that BuildInfo::Platform names. Core may not test an OS macro in an #if (Arch §4, lint L5), so
// each OS has its own definition in Core/BuildInfo<OS>.cpp, which ox_filter_platform_sources compiles only for that OS
// (Arch D88).
namespace Onyx::Detail {

	// "Linux", "Windows" or "macOS", static storage. Thread-safe.
	std::string_view GetBuildPlatform();

}
