#include "oxpch.h"

#include "OnyxTools/Import/Internal/JSONStringDecoding.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace Onyx::Utils {

	namespace {

		// The value of an ASCII hex digit in either case, nullopt for every other byte
		std::optional<uint32_t> GetHexDigitValue(char character)
		{
			if (character >= '0' && character <= '9')
				return static_cast<uint32_t>(character - '0');
			if (character >= 'A' && character <= 'F')
				return static_cast<uint32_t>(character - 'A' + 10);
			if (character >= 'a' && character <= 'f')
				return static_cast<uint32_t>(character - 'a' + 10);
			return std::nullopt;
		}

		// The code unit of the \uXXXX escape at offset of raw (offset names its backslash); nullopt unless raw holds a
		// complete one there
		std::optional<uint32_t> ReadUnicodeEscape(std::string_view raw, size_t offset)
		{
			constexpr size_t EscapeLength = 6; // \uXXXX
			if (raw.size() - offset < EscapeLength || raw[offset] != '\\' || raw[offset + 1] != 'u')
				return std::nullopt;
			uint32_t unit = 0;
			for (size_t digit = offset + 2; digit < offset + EscapeLength; ++digit)
			{
				const std::optional<uint32_t> value = GetHexDigitValue(raw[digit]);
				if (!value)
					return std::nullopt;
				unit = unit * 16 + *value;
			}
			return unit;
		}

		// Appends the UTF-8 form of codePoint, a Unicode scalar value, to text
		void AppendUTF8(std::string& text, uint32_t codePoint)
		{
			if (codePoint < 0x80u)
			{
				text.push_back(static_cast<char>(codePoint));
			}
			else if (codePoint < 0x800u)
			{
				text.push_back(static_cast<char>(0xC0u | (codePoint >> 6u)));
				text.push_back(static_cast<char>(0x80u | (codePoint & 0x3Fu)));
			}
			else if (codePoint < 0x10000u)
			{
				text.push_back(static_cast<char>(0xE0u | (codePoint >> 12u)));
				text.push_back(static_cast<char>(0x80u | ((codePoint >> 6u) & 0x3Fu)));
				text.push_back(static_cast<char>(0x80u | (codePoint & 0x3Fu)));
			}
			else
			{
				text.push_back(static_cast<char>(0xF0u | (codePoint >> 18u)));
				text.push_back(static_cast<char>(0x80u | ((codePoint >> 12u) & 0x3Fu)));
				text.push_back(static_cast<char>(0x80u | ((codePoint >> 6u) & 0x3Fu)));
				text.push_back(static_cast<char>(0x80u | (codePoint & 0x3Fu)));
			}
		}

	}

	std::optional<std::string> DecodeJSONString(std::string_view raw)
	{
		std::string text;
		text.reserve(raw.size());
		size_t offset = 0;
		while (offset < raw.size())
		{
			const size_t escape = raw.find('\\', offset);
			if (escape == std::string_view::npos)
			{
				text.append(raw.substr(offset));
				break;
			}
			text.append(raw.substr(offset, escape - offset));
			if (escape + 1 == raw.size())
				return std::nullopt;

			offset = escape + 2;
			switch (raw[escape + 1])
			{
				case '"':
					text.push_back('"');
					break;
				case '\\':
					text.push_back('\\');
					break;
				case '/':
					text.push_back('/');
					break;
				case 'b':
					text.push_back('\b');
					break;
				case 'f':
					text.push_back('\f');
					break;
				case 'n':
					text.push_back('\n');
					break;
				case 'r':
					text.push_back('\r');
					break;
				case 't':
					text.push_back('\t');
					break;
				case 'u':
				{
					constexpr size_t EscapeLength = 6;
					const std::optional<uint32_t> unit = ReadUnicodeEscape(raw, escape);
					if (!unit || (*unit >= 0xDC00 && *unit <= 0xDFFF))
						return std::nullopt;
					offset = escape + EscapeLength;
					if (*unit < 0xD800 || *unit > 0xDBFF)
					{
						AppendUTF8(text, *unit);
						break;
					}

					// A high surrogate encodes a character above U+FFFF only with the low surrogate that follows it
					const std::optional<uint32_t> low = ReadUnicodeEscape(raw, offset);
					if (!low || *low < 0xDC00 || *low > 0xDFFF)
						return std::nullopt;
					offset += EscapeLength;
					AppendUTF8(text, 0x10000u + ((*unit - 0xD800u) << 10u) + (*low - 0xDC00u));
					break;
				}
				default:
					return std::nullopt;
			}
		}
		return text;
	}

}
