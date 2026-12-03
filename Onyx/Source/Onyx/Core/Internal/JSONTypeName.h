#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/JSON.h"

#include <cstddef>
#include <string>
#include <string_view>

// Names of JSON value types, numbers and input text for the messages of Core's strict readers. Thread-safe.
namespace Onyx::Utils {

	// The most bytes of input text that a message quotes (QuoteText)
	inline constexpr size_t MaxQuotedBytes = 64;

	// "null", "a boolean", "an integer", "a number", "a string", "an array" or "an object", as Scripts/OnyxJSON.py
	// names them in its errors ("Scene.Name must be a string, not an integer"); "binary data" and "a discarded value"
	// for the nlohmann types that no parsed document holds
	std::string_view DescribeJSONType(const JSON& value);

	// A JSON number as message text: integers verbatim ("-12", "18446744073709551615"), other numbers in fmt's
	// shortest double form ("0.5", "1e+300"); asserts that value is a number
	std::string FormatJSONNumber(const JSON& value);

	// Input text in single quotes for a message, cut to MaxQuotedBytes at a UTF-8 boundary with "..." where it was cut,
	// so a message stays one short sentence however long its input ("'Postion'", "'aaaa...'"). Text that is not valid
	// UTF-8 becomes "a string that is not valid UTF-8": a message never copies ill-formed bytes, which the canonical
	// writer would refuse.
	std::string QuoteText(std::string_view text);

}
