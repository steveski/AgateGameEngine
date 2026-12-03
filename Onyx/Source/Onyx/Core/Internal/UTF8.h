#pragma once

#include "Onyx/Core/Base.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

// UTF-8 helpers of Core's JSON code (RFC 3629): a well-formed sequence is the shortest encoding of a Unicode scalar
// value, so overlong forms, surrogates (U+D800-U+DFFF), values above U+10FFFF and truncated sequences are ill-formed.
// Pure functions; thread-safe.
namespace Onyx::Utils {

	// One decoded scalar value
	struct UTF8CodePoint
	{
		char32_t Value = 0; // U+0000-U+10FFFF without the surrogates
		size_t Length = 0;  // Bytes of its encoding: 1-4
	};

	// Decodes the sequence that starts at text[offset], or nullopt when the bytes there are ill-formed or truncated.
	// Asserts offset < text.size().
	std::optional<UTF8CodePoint> DecodeUTF8(std::string_view text, size_t offset);

	// True for a UTF-8 continuation byte (10xxxxxx), which never starts a sequence, so a cut before any other byte of
	// well-formed text splits no sequence
	bool IsUTF8ContinuationByte(char byte);

	// The offset of the first byte that starts no well-formed sequence, or std::string_view::npos when text is
	// well-formed UTF-8
	size_t FindInvalidUTF8(std::string_view text);

	// Appends the encoding of codePoint. Asserts a scalar value (at most U+10FFFF, not a surrogate).
	void AppendUTF8(std::string& text, char32_t codePoint);

}
