#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"

#include <string>
#include <string_view>

// The executable's location and the per-user configuration directory (Core.md §3.3, §6; Arch §8.1, D38). Paths are
// absolute UTF-8 strings with '/' on every OS. Thread-safe while no thread writes the environment.
//
// WP 2.0 ships stub definitions (Arch D109) that WP 2.4 replaces: until then every function that returns a Result
// returns Unsupported and DisableUserConfig records nothing.
namespace Onyx::Paths {

	// The environment variable that replaces the OS configuration directory (Arch §3.2, §8.1): CTest sets it for every
	// test, and Tests/Support's TestMain gives each doctest process its own (Testing.md §2.3)
	inline constexpr std::string_view SettingsDirectoryVariable = "ONYX_SETTINGS_DIR";

	// The absolute path of the running executable with symbolic links resolved, never derived from the working
	// directory (Assets §6.1): readlink("/proc/self/exe"), GetModuleFileNameW with a growing buffer,
	// _NSGetExecutablePath + realpath
	Result<std::string> GetExecutablePath();
	// The directory of GetExecutablePath(), which holds Resources/ beside every dev and runtime executable (Arch §8.1)
	Result<std::string> GetExecutableDirectory();

	// "<base>/<applicationName>", not created: <base> is ONYX_SETTINGS_DIR when it is set (tests), else the OS
	// configuration directory ($XDG_CONFIG_HOME, else $HOME/.config; FOLDERID_RoamingAppData; $HOME/Library/Application
	// Support). applicationName is "Onyx" for the editor and tools and the sanitized game name for OnyxPlayer (Arch
	// D38); it is one valid path segment (asserted). A relative ONYX_SETTINGS_DIR fails with InvalidArgument, a missing
	// OS directory with NotFound, and every call after DisableUserConfig with Unsupported.
	Result<std::string> GetUserConfigDirectory(std::string_view applicationName);
	// Headless modes read and write no user configuration (Arch §8.1): every later GetUserConfigDirectory call of the
	// process returns Unsupported. Permanent; thread-safe.
	void DisableUserConfig();

}
