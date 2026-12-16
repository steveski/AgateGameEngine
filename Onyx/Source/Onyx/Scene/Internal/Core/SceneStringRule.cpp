#include "oxpch.h"

#include "Onyx/Scene/Internal/Core/SceneStringRule.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace Onyx::Utils {

	namespace {

		// One decoded sequence; Length 0 when the bytes at its offset are ill-formed or truncated
		struct DecodedCodePoint
		{
			char32_t Value = 0;
			size_t Length = 0;
		};

		uint8_t GetByte(std::string_view text, size_t index)
		{
			return static_cast<uint8_t>(text[index]);
		}

		// Decodes the shortest-form sequence at text[offset] (RFC 3629, Unicode Table 3-7): overlong forms, surrogates
		// (U+D800-U+DFFF), values above U+10FFFF and truncated sequences are ill-formed
		DecodedCodePoint DecodeUTF8(std::string_view text, size_t offset)
		{
			const uint8_t lead = GetByte(text, offset);
			if (lead < 0x80)
				return DecodedCodePoint{ .Value = lead, .Length = 1 };

			// The lead byte fixes the length and narrows the second byte's range, which rules out overlong forms (C0,
			// C1, E0, F0), surrogates (ED) and values above U+10FFFF (F4, F5-FF)
			size_t length = 0;
			char32_t value = 0;
			uint8_t secondMinimum = 0x80;
			uint8_t secondMaximum = 0xBF;
			if (lead >= 0xC2 && lead <= 0xDF)
			{
				length = 2;
				value = lead & 0x1Fu;
			}
			else if (lead >= 0xE0 && lead <= 0xEF)
			{
				length = 3;
				value = lead & 0x0Fu;
				if (lead == 0xE0)
					secondMinimum = 0xA0;
				else if (lead == 0xED)
					secondMaximum = 0x9F;
			}
			else if (lead >= 0xF0 && lead <= 0xF4)
			{
				length = 4;
				value = lead & 0x07u;
				if (lead == 0xF0)
					secondMinimum = 0x90;
				else if (lead == 0xF4)
					secondMaximum = 0x8F;
			}
			else
			{
				return {}; // A continuation byte, C0, C1 or F5-FF
			}

			if (text.size() - offset < length)
				return {};
			for (size_t index = 1; index < length; ++index)
			{
				const uint8_t continuation = GetByte(text, offset + index);
				const uint8_t minimum = index == 1 ? secondMinimum : uint8_t{ 0x80 };
				const uint8_t maximum = index == 1 ? secondMaximum : uint8_t{ 0xBF };
				if (continuation < minimum || continuation > maximum)
					return {};
				value = (value << 6u) | (continuation & 0x3Fu);
			}
			return DecodedCodePoint{ .Value = value, .Length = length };
		}

		// Unicode's Cc (general category Control): U+0000-U+001F and U+007F-U+009F
		bool IsControlCharacter(char32_t value)
		{
			return value <= 0x1F || (value >= 0x7F && value <= 0x9F);
		}

		// The unit of a code point count in a message: "1 code point", "2 code points"
		std::string_view GetCodePointUnit(size_t count)
		{
			return count == 1 ? "code point" : "code points";
		}

	}

	Result<void> ValidateSceneString(
		std::string_view text, const SceneStringRule& rule, std::string_view pointer, ErrorCode code)
	{
		const auto makeError = [&](std::string message) {
			return Error{ .Code = code,
				.Message = std::move(message),
				.Pointer = std::string(pointer),
				.Hint = std::string(rule.Hint) };
		};

		size_t length = 0;
		for (size_t offset = 0; offset < text.size();)
		{
			const DecodedCodePoint codePoint = DecodeUTF8(text, offset);
			if (codePoint.Length == 0)
			{
				return makeError(
					fmt::format("{} is not valid UTF-8: byte 0x{:02X} at offset {} starts no well-formed sequence",
						rule.Subject, GetByte(text, offset), offset));
			}
			if (IsControlCharacter(codePoint.Value) && !(rule.AllowsLineFeed && codePoint.Value == U'\n'))
			{
				return makeError(fmt::format("{} contains the control character U+{:04X} at offset {}", rule.Subject,
					static_cast<uint32_t>(codePoint.Value), offset));
			}
			offset += codePoint.Length;
			length++;
		}

		if (length < rule.MinimumLength)
		{
			return makeError(fmt::format(
				"{} has {} {}; at least {}", rule.Subject, length, GetCodePointUnit(length), rule.MinimumLength));
		}
		if (length > rule.MaximumLength)
		{
			return makeError(fmt::format(
				"{} has {} {}; at most {}", rule.Subject, length, GetCodePointUnit(length), rule.MaximumLength));
		}
		return {};
	}

}
