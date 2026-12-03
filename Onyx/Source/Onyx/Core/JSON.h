#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

// The only public nlohmann include (Arch §4). Onyx writes JSON only through Core/JSONWriter.h (never dump(), Core.md
// C5) and parses it only through ParseJSON (non-throwing, Core.md C4).
namespace Onyx {

	// nlohmann's JSON value. Objects are std::map, so their keys iterate in ascending byte order (canonical writing).
	// The build defines JSON_USE_IMPLICIT_CONVERSIONS=0 for every TU (Dependencies §5).
	using JSON = nlohmann::json;

	// Parameters of ParseJSON
	struct JSONParseOptions
	{
		std::string SourceName = "input"; // Prefix of every message: the file's path, or "params" for command params
		uint64_t MaxBytes = 64ull * 1024 * 1024; // Longer text fails before parsing (RPC lines use 16 MiB)
		uint32_t MaxDepth = 64;                  // Deepest nesting of arrays and objects; the root container is depth 1
	};

	// Parses text without throwing (Core.md C4): (1) the size check; (2) a pre-scan that skips one UTF-8 BOM and fails
	// on nesting deeper than MaxDepth or a key repeated in one object (compared unescaped; nlohmann would keep the
	// last); (3) nlohmann's non-throwing parse, which rejects comments, ill-formed UTF-8, lone surrogates and
	// out-of-range numbers; (4) on failure, a SAX pass that recovers the position and reason. Every failure is
	// ParseError "<SourceName>:<line>:<column>: <reason>" (1-based, columns in bytes) with a Pointer when known.
	// Thread-safe.
	Result<JSON> ParseJSON(std::string_view text, const JSONParseOptions& options = {});

	// RFC 6901: pointer + "/" + the escaped key ("~" → "~0", "/" → "~1"); AppendJSONPointer("/A", "b/c") is "/A/b~1c"
	std::string AppendJSONPointer(std::string_view pointer, std::string_view key);
	// RFC 6901: pointer + "/" + the decimal array index; AppendJSONPointer("/Entities", 7) is "/Entities/7"
	std::string AppendJSONPointer(std::string_view pointer, size_t index);

}
