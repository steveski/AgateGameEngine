#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"

#include <cstdint>
#include <limits>
#include <string_view>

// The string rule of Scene (Design/Scene.md §3.3, Arch D39, §10.3): well-formed UTF-8 (RFC 3629) without Unicode's Cc
// controls (U+0000-U+001F and U+007F-U+009F), its length counted in Unicode code points. Scene::ValidateEntityName and
// Scene::ValidateTag check it, and so does every descriptor read of a string field (WP 3.4), so one decoder judges
// every Scene string. Scene keeps its own decoder, because Core's (Core/Internal/UTF8.h) is Core-private (Arch D28),
// as Platform's FileSystem.cpp keeps its own. Pure functions; any thread.
namespace Onyx::Utils {

	// What one string must be: MinimumLength to MaximumLength code points of well-formed UTF-8 without a control
	// character, except U+000A where AllowsLineFeed is set (UIText.Text breaks lines at '\n', Arch §10.3)
	struct SceneStringRule
	{
		std::string_view Subject = {};                                 // How messages name the string: "The tag"
		std::string_view Hint = {};                                    // Error::Hint of a failure; may be empty
		uint32_t MinimumLength = 0;                                    // Code points
		uint32_t MaximumLength = std::numeric_limits<uint32_t>::max(); // Code points
		bool AllowsLineFeed = false;                                   // U+000A passes
	};

	// Checks text against rule, reporting the first problem in text order. A failure carries code and pointer (the
	// caller's, Arch D33: InvalidArgument for commands and Lua, ParseError for documents), rule.Hint and a message that
	// starts with rule.Subject and names the broken rule with its place: the offset of the first byte that starts no
	// well-formed sequence (a truncated sequence, an overlong form, a surrogate or a value above U+10FFFF), the first
	// control character as U+XXXX with its byte offset, or the code point count against the bound. Never logs.
	Result<void> ValidateSceneString(
		std::string_view text, const SceneStringRule& rule, std::string_view pointer, ErrorCode code);

}
