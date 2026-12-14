#pragma once

#include "Onyx/Core/Base.h"

#include <optional>
#include <string>
#include <string_view>

// The Windows extended-length path form (Design/Core.md §6) as pure UTF-8 string functions, so that the rules that
// Platform/Windows/UTF16.cpp applies before every Win32 file call are tested on every OS. Both separators, '/' and '\',
// are accepted; path segments are never interpreted. Pure functions; thread-safe.
namespace Onyx::Utils {

	// The "\\?\" form of an absolute Windows path: separators become '\', empty and "." segments go and ".." removes
	// the segment before it (never the root), because the "\\?\" form would take them literally, and the prefix comes
	// first: "C:/x/../y" becomes "\\?\C:\y", "//server/share/x" becomes "\\?\UNC\server\share\x", and a root keeps its
	// '\' ("C:/" becomes "\\?\C:\"). A path that already starts with "\\?\" or names the device namespace ("\\.\") only
	// gets '\' separators. nullopt for a path that Windows resolves against a working directory: a relative one, "\x"
	// (the current drive) and "C:x" (the drive's working directory).
	std::optional<std::string> MakeExtendedLengthPath(std::string_view path);
	// The Onyx form of a Windows path: '/' separators and no extended-length prefix ("\\?\C:\x" becomes "C:/x",
	// "\\?\UNC\server\share" becomes "//server/share")
	std::string RemoveExtendedLengthPrefix(std::string_view path);

}
