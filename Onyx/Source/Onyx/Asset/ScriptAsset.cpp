#include "oxpch.h"

#include "Onyx/Asset/ScriptAsset.h"

#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Core/Log.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace Onyx {

	namespace {

		constexpr std::string_view ByteOrderMark = "\xEF\xBB\xBF";
		// Lua's precompiled chunks begin with LUA_SIGNATURE, "\x1bLua"; source text never starts with ESC
		constexpr char BinaryChunkMark = '\x1B';

		// The first ill-formed UTF-8 sequence of a text: where it starts and why
		struct UTF8Violation
		{
			size_t Offset = 0;       // Of the sequence's first byte
			std::string Reason = {}; // "an encoded surrogate (U+D800-U+DFFF)"
		};

		bool IsContinuationByte(uint8_t byte)
		{
			return (byte & 0xC0u) == 0x80u;
		}

		// The first ill-formed sequence of text by Unicode's Table 3-7 (well-formed UTF-8 byte sequences), or nullopt
		// when text is well-formed: no stray continuation byte, no C0, C1 or F5-FF, no overlong encoding, no surrogate,
		// nothing above U+10FFFF and no sequence cut short
		std::optional<UTF8Violation> FindUTF8Violation(std::string_view text)
		{
			// Indexed through a pointer, so the loop over a script of MaxScriptFileSize bytes stays fast in Debug
			const auto* bytes = reinterpret_cast<const uint8_t*>(text.data());
			size_t offset = 0;
			while (offset < text.size())
			{
				const uint8_t lead = bytes[offset];
				if (lead < 0x80u)
				{
					++offset;
					continue;
				}

				// The sequence's length and the range of its second byte, which rules out overlong encodings,
				// surrogates and code points above U+10FFFF; every later byte is 80-BF
				size_t length = 0;
				uint8_t secondMinimum = 0x80u;
				uint8_t secondMaximum = 0xBFu;
				if (IsContinuationByte(lead))
				{
					return UTF8Violation{ .Offset = offset,
						.Reason = fmt::format("the continuation byte 0x{:02X} starts no sequence", lead) };
				}
				if (lead == 0xC0u || lead == 0xC1u)
				{
					return UTF8Violation{ .Offset = offset,
						.Reason =
							fmt::format("the byte 0x{:02X} starts an overlong encoding of an ASCII character", lead) };
				}
				if (lead >= 0xF5u)
				{
					return UTF8Violation{ .Offset = offset,
						.Reason = fmt::format("the byte 0x{:02X} never occurs in UTF-8", lead) };
				}
				if (lead < 0xE0u)
					length = 2;
				else if (lead < 0xF0u)
				{
					length = 3;
					if (lead == 0xE0u)
						secondMinimum = 0xA0u;
					else if (lead == 0xEDu)
						secondMaximum = 0x9Fu;
				}
				else
				{
					length = 4;
					if (lead == 0xF0u)
						secondMinimum = 0x90u;
					else if (lead == 0xF4u)
						secondMaximum = 0x8Fu;
				}

				for (size_t index = 1; index < length; ++index)
				{
					if (offset + index >= text.size())
					{
						return UTF8Violation{ .Offset = offset,
							.Reason = fmt::format(
								"the {}-byte sequence that starts with 0x{:02X} is cut off by the end of the file",
								length, lead) };
					}
					const uint8_t byte = bytes[offset + index];
					if (!IsContinuationByte(byte))
					{
						return UTF8Violation{ .Offset = offset,
							.Reason = fmt::format(
								"the {}-byte sequence that starts with 0x{:02X} is cut off by the byte 0x{:02X}",
								length, lead, byte) };
					}
					if (index > 1 || (byte >= secondMinimum && byte <= secondMaximum))
						continue;
					if (lead == 0xEDu)
					{
						return UTF8Violation{ .Offset = offset,
							.Reason = fmt::format("the bytes 0xED 0x{:02X} encode a surrogate (U+D800-U+DFFF)", byte) };
					}
					if (lead == 0xF4u)
					{
						return UTF8Violation{ .Offset = offset,
							.Reason = fmt::format("the bytes 0xF4 0x{:02X} encode a code point above U+10FFFF", byte) };
					}
					return UTF8Violation{ .Offset = offset,
						.Reason = fmt::format("the bytes 0x{:02X} 0x{:02X} start an overlong encoding", lead, byte) };
				}
				offset += length;
			}
			return std::nullopt;
		}

		// The 1-based line and byte column of offset in text; lines end at LF
		struct TextPosition
		{
			size_t Line = 1;
			size_t Column = 1;
		};

		TextPosition GetTextPosition(std::string_view text, size_t offset)
		{
			TextPosition position;
			size_t lineStart = 0;
			for (size_t index = 0; index < offset; ++index)
			{
				if (text[index] == '\n')
				{
					++position.Line;
					lineStart = index + 1;
				}
			}
			position.Column = offset - lineStart + 1;
			return position;
		}

	}

	Result<ScriptAsset> ReadScriptAsset(const Buffer& bytes, std::string_view path)
	{
		if (bytes.GetSize() > MaxScriptFileSize)
		{
			return Error{ .Code = ErrorCode::ParseError,
				.Message = fmt::format("{}: the script has {} bytes, more than the {} bytes that a script may have",
					path, bytes.GetSize(), MaxScriptFileSize),
				.Hint = "Split the script into modules that require each other" };
		}

		std::string_view text = bytes.GetText();
		if (text.starts_with(ByteOrderMark))
			text.remove_prefix(ByteOrderMark.size());
		if (!text.empty() && text.front() == BinaryChunkMark)
		{
			return Error{ .Code = ErrorCode::ParseError,
				.Message = fmt::format("{}: the script is a precompiled Lua chunk (its first byte is 0x1B), and Onyx "
									   "loads Lua source text only",
					path),
				.Hint = "Add the .lua source file instead of luac's output" };
		}
		if (const std::optional<UTF8Violation> violation = FindUTF8Violation(text); violation.has_value())
		{
			// Positions count from the text after the byte order mark, as editors show them
			const TextPosition position = GetTextPosition(text, violation->Offset);
			return Error{ .Code = ErrorCode::ParseError,
				.Message = fmt::format("{}:{}:{}: the script is not well-formed UTF-8: {}", path, position.Line,
					position.Column, violation->Reason),
				.Hint = "Save the script as UTF-8 text" };
		}

		return ScriptAsset{ .Source = std::string(text), .ChunkName = fmt::format("@{}", path) };
	}

}
