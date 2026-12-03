#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Result.h"

#include <string>

// The canonical writer (Arch §8.2, Core.md §2.5, C5, C6): one function writes every Onyx document, and the same JSON
// always gives the same bytes. Scripts/OnyxJSON.py writes the same layout for the Python tools.
namespace Onyx {

	// Canonical text: one tab per level; "Key": value; members and multi-line elements end with "," LF except the last;
	// one LF after the root. Object keys in ascending UTF-8 byte order; "{}" when empty, else always multi-line.
	// Arrays: "[]" when empty, one line "[1, 0.5, "a"]" when every element is a scalar, else multi-line. Integers
	// verbatim. Numbers exactly representable as float32 in fmt's shortest float32 form ("{}" of the float: 0.1f → 0.1,
	// 1e7f → 1e+07), other numbers in fmt's shortest double form; -0 → 0; the float32 magnitude 0x15AE43FD
	// (7.038531e-26) with 9 significant digits. Strings are UTF-8 verbatim with the escapes \" \\ \b \f \n \r \t and
	// \u00xx (lowercase) for the other U+0000-U+001F. NaN, infinity or ill-formed UTF-8 → InvalidArgument with the
	// value's JSON Pointer. Thread-safe.
	Result<std::string> WriteJSON(const JSON& value);

	// The same rules on one line without whitespace and without a final LF (NDJSON lines, hashes such as CommandsHash)
	Result<std::string> WriteJSONCompact(const JSON& value);

}
