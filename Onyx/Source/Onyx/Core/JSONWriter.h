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
	// verbatim. Numbers exactly representable as float32 take fmt's shortest float32 digits ("{}" of the float), other
	// numbers fmt's shortest double digits; both are written as fmt writes a double, in fixed notation for decimal
	// exponents -4 to 15 and in exponent form otherwise (0.1f → 0.1, 1e7f → 10000000, 123456792f → 123456790,
	// 1e16f → 1e+16, 1.5e-5f → 1.5e-05), so the text of every number, parsed and written again, stays the same; -0 → 0;
	// the float32 magnitude 0x15AE43FD (7.038531e-26) with 9 significant digits. Strings are UTF-8 verbatim with the
	// escapes \" \\ \b \f \n \r \t and \u00xx (lowercase) for the other U+0000-U+001F. NaN, infinity or ill-formed
	// UTF-8 → InvalidArgument with the value's JSON Pointer. Thread-safe.
	Result<std::string> WriteJSON(const JSON& value);

	// The same rules on one line without whitespace and without a final LF (NDJSON lines, hashes such as CommandsHash)
	Result<std::string> WriteJSONCompact(const JSON& value);

}
