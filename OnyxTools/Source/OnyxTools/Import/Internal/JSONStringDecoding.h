#pragma once

#include "Onyx/Core/Base.h"

#include <optional>
#include <string>
#include <string_view>

// The text of a JSON string as cgltf keeps it. cgltf v1.15 copies a string's raw bytes from the document, escapes
// included, and its cgltf_decode_string turns each \uXXXX into UTF-8 on its own, so an escaped surrogate pair becomes
// two 3-byte sequences (CESU-8) where nlohmann, and so Core's ParseJSON and FindGltfDependencies, read one 4-byte
// character. The importer decodes glTF names and URIs here instead, as nlohmann does, so the files that its sandbox
// serves equal the dependency list and the names it writes are the document's (Design/Assets.md §3.2 step 1).
// Private to OnyxTools' Import area (Arch D28); pure; thread-safe.
namespace Onyx::Utils {

	// raw, the bytes between a JSON string's quotes, with its escapes decoded as RFC 8259 §7 and nlohmann decode them:
	// \" \\ \/ \b \f \n \r \t, \uXXXX (either case) as UTF-8, and a high and a low surrogate escape as the one
	// character they encode; every other byte is kept as it is. nullopt for what ParseJSON refuses: an unknown escape,
	// a truncated one, or a surrogate escape without its partner. \u0000 becomes a NUL byte in the result.
	std::optional<std::string> DecodeJSONString(std::string_view raw);

}
