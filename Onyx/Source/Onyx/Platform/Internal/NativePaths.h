#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"

#include <string>

// The OS lookup under Paths::GetUserConfigDirectory (Design/Core.md §3.3, §6; Arch §8.1, D38), defined beside
// Paths::GetExecutablePath in Platform/Linux/PathsLinux.cpp, Platform/Windows/PathsWindows.cpp and
// Platform/MacOS/PathsMacOS.cpp.
namespace Onyx::NativePaths {

	// The OS configuration directory, absolute and '/'-separated, not created: $XDG_CONFIG_HOME, else $HOME/.config
	// (Linux; a relative value counts as unset, as the XDG Base Directory specification says);
	// FOLDERID_RoamingAppData (Windows); $HOME/Library/Application Support (macOS). NotFound when the OS has none.
	// Thread-safe while no thread writes the environment.
	Result<std::string> GetOSConfigDirectory();

}
