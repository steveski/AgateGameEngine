#include "oxpch.h"

#include "Onyx/Core/Internal/UTF8.h"

#include "Onyx/Core/Assert.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace Onyx::Utils {

	namespace {

		constexpr char32_t MaxCodePoint = 0x10FFFF;
		constexpr char32_t FirstSurrogate = 0xD800;
		constexpr char32_t LastSurrogate = 0xDFFF;

		uint8_t GetByte(std::string_view text, size_t index)
		{
			return static_cast<uint8_t>(text[index]);
		}

	}

	std::optional<UTF8CodePoint> DecodeUTF8(std::string_view text, size_t offset)
	{
		OX_CORE_ASSERT(offset < text.size(), "DecodeUTF8 at offset {} of a {}-byte text", offset, text.size());
		const uint8_t lead = GetByte(text, offset);
		if (lead < 0x80)
			return UTF8CodePoint{ .Value = lead, .Length = 1 };

		// Unicode Table 3-7 (well-formed byte sequences): the lead byte fixes the length and narrows the range of the
		// second byte, which rules out overlong forms (E0, F0), surrogates (ED) and values above U+10FFFF (F4)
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
			return std::nullopt; // A continuation byte, C0, C1 or F5-FF
		}

		if (text.size() - offset < length)
			return std::nullopt;
		for (size_t index = 1; index < length; ++index)
		{
			const uint8_t continuation = GetByte(text, offset + index);
			const uint8_t minimum = index == 1 ? secondMinimum : uint8_t{ 0x80 };
			const uint8_t maximum = index == 1 ? secondMaximum : uint8_t{ 0xBF };
			if (continuation < minimum || continuation > maximum)
				return std::nullopt;
			value = (value << 6u) | (continuation & 0x3Fu);
		}
		return UTF8CodePoint{ .Value = value, .Length = length };
	}

	bool IsUTF8ContinuationByte(char byte)
	{
		return (static_cast<uint32_t>(static_cast<uint8_t>(byte)) & 0xC0u) == 0x80u;
	}

	size_t FindInvalidUTF8(std::string_view text)
	{
		size_t offset = 0;
		while (offset < text.size())
		{
			if (GetByte(text, offset) < 0x80)
			{
				++offset;
				continue;
			}
			const std::optional<UTF8CodePoint> codePoint = DecodeUTF8(text, offset);
			if (!codePoint)
				return offset;
			offset += codePoint->Length;
		}
		return std::string_view::npos;
	}

	void AppendUTF8(std::string& text, char32_t codePoint)
	{
		OX_CORE_ASSERT(codePoint <= MaxCodePoint && (codePoint < FirstSurrogate || codePoint > LastSurrogate),
			"AppendUTF8 of U+{:X}, which is no Unicode scalar value", static_cast<uint32_t>(codePoint));
		if (codePoint < 0x80)
		{
			text += static_cast<char>(codePoint);
		}
		else if (codePoint < 0x800)
		{
			text += static_cast<char>(0xC0u | (codePoint >> 6u));
			text += static_cast<char>(0x80u | (codePoint & 0x3Fu));
		}
		else if (codePoint < 0x10000)
		{
			text += static_cast<char>(0xE0u | (codePoint >> 12u));
			text += static_cast<char>(0x80u | ((codePoint >> 6u) & 0x3Fu));
			text += static_cast<char>(0x80u | (codePoint & 0x3Fu));
		}
		else
		{
			text += static_cast<char>(0xF0u | (codePoint >> 18u));
			text += static_cast<char>(0x80u | ((codePoint >> 12u) & 0x3Fu));
			text += static_cast<char>(0x80u | ((codePoint >> 6u) & 0x3Fu));
			text += static_cast<char>(0x80u | (codePoint & 0x3Fu));
		}
	}

}
