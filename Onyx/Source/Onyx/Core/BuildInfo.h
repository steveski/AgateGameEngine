#pragma once

#include "Onyx/Core/Base.h"

#include <string_view>

namespace Onyx {

	// What was built and how (Core.md §2.7): --version, editor.get_status, reports, manifests and the Environment of
	// recorded StateHash expectations (Arch D94: Platform, Architecture and Compiler, plus Platform's
	// GetMathLibraryVersion()). Compiled from <build>/Generated/BuildInfo.inc (Arch D40, generated at build time) and
	// the compiler's predefined macros. The views refer to static storage.
	struct BuildInfo
	{
		std::string_view EngineVersion = {}; // OX_VERSION, the project version ("0.1.0")
		std::string_view BuildID = {};       // "<12-hex commit>[-dirty]", "unknown", or OX_BUILD_ID (Arch D40)
		std::string_view Configuration = {}; // "Debug", "Release", "RelWithDebInfo" or "Dist"
		std::string_view Platform = {};      // "Linux", "Windows" or "macOS"
		std::string_view Architecture = {};  // "x86-64" or "arm64"
		std::string_view Compiler = {};      // ID and major version: "GCC 16", "Clang 23", "AppleClang 16", "MSVC 1938"
	};

	// This build's information; constant for the process. Thread-safe.
	const BuildInfo& GetBuildInfo();

}
