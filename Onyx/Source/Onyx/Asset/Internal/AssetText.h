#pragma once

#include "Onyx/Core/Base.h"

#include <string_view>

// ASCII case-insensitive comparison of the Asset module (Design/Assets.md §2.1, §2.2): file classification compares
// extensions and the names a scan ignores this way, as Windows and macOS compare those letters. Independent of the C
// locale, unlike std::tolower; the bytes of UTF-8 sequences compare as they are. Module-private (Arch D28); pure;
// thread-safe.
namespace Onyx::Utils {

	// 'A'-'Z' as 'a'-'z'; every other byte as it is
	constexpr char ToASCIILower(char character)
	{
		return character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a') : character;
	}

	// True when left and right have equal lengths and equal bytes after ToASCIILower ("Ship.GLB" and "ship.glb")
	bool EqualsIgnoringASCIICase(std::string_view left, std::string_view right);
	// True when text ends with suffix, compared as EqualsIgnoringASCIICase ("Wall.png.META" ends with ".meta")
	bool EndsWithIgnoringASCIICase(std::string_view text, std::string_view suffix);

}
