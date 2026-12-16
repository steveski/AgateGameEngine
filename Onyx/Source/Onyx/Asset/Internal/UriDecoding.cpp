#include "oxpch.h"

#include "Onyx/Asset/Internal/UriDecoding.h"

#include "Onyx/Core/Log.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace Onyx::Utils {

	namespace {

		// QuoteUri keeps at most this many bytes of a URI
		constexpr size_t MaxQuotedUriBytes = 256;

		// cgltf_unhex: the value of an ASCII hex digit in either case, nullopt for every other byte
		std::optional<uint8_t> GetHexDigitValue(char character)
		{
			if (character >= '0' && character <= '9')
				return static_cast<uint8_t>(character - '0');
			if (character >= 'A' && character <= 'F')
				return static_cast<uint8_t>(character - 'A' + 10);
			if (character >= 'a' && character <= 'f')
				return static_cast<uint8_t>(character - 'a' + 10);
			return std::nullopt;
		}

		bool IsASCIILetter(char character)
		{
			return (character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z');
		}

		uint8_t GetByte(std::string_view text, size_t offset)
		{
			return static_cast<uint8_t>(text[offset]);
		}

		// The length of the well-formed UTF-8 sequence (Unicode Table 3-7) that starts at offset, 0 when the bytes
		// there are not one
		size_t GetUTF8SequenceLength(std::string_view text, size_t offset)
		{
			const uint8_t first = GetByte(text, offset);
			if (first < 0x80)
				return 1;

			size_t length = 0;
			uint8_t secondMinimum = 0x80;
			uint8_t secondMaximum = 0xBF;
			if (first >= 0xC2 && first <= 0xDF)
				length = 2;
			else if (first >= 0xE0 && first <= 0xEF)
			{
				length = 3;
				secondMinimum = first == 0xE0 ? 0xA0 : 0x80; // No overlong form
				secondMaximum = first == 0xED ? 0x9F : 0xBF; // No surrogate
			}
			else if (first >= 0xF0 && first <= 0xF4)
			{
				length = 4;
				secondMinimum = first == 0xF0 ? 0x90 : 0x80; // No overlong form
				secondMaximum = first == 0xF4 ? 0x8F : 0xBF; // Nothing above U+10FFFF
			}
			else
				return 0;

			if (length > text.size() - offset)
				return 0;
			const uint8_t second = GetByte(text, offset + 1);
			if (second < secondMinimum || second > secondMaximum)
				return 0;
			for (size_t index = 2; index < length; ++index)
			{
				const uint8_t continuation = GetByte(text, offset + index);
				if (continuation < 0x80 || continuation > 0xBF)
					return 0;
			}
			return length;
		}

	}

	bool IsDataUri(std::string_view uri)
	{
		return uri.starts_with("data:");
	}

	std::string DecodeUri(std::string_view uri)
	{
		std::string decoded;
		decoded.reserve(uri.size());
		size_t offset = 0;
		while (offset < uri.size())
		{
			if (uri[offset] == '%' && uri.size() - offset >= 3)
			{
				const std::optional<uint8_t> high = GetHexDigitValue(uri[offset + 1]);
				const std::optional<uint8_t> low = GetHexDigitValue(uri[offset + 2]);
				if (high.has_value() && low.has_value())
				{
					decoded.push_back(static_cast<char>((uint32_t{ *high } << 4u) | uint32_t{ *low }));
					offset += 3;
					continue;
				}
			}
			decoded.push_back(uri[offset]);
			++offset;
		}
		return decoded;
	}

	UriEscape GetUriEscape(std::string_view decodedUri)
	{
		if (decodedUri.find("://") != std::string_view::npos)
			return UriEscape::URL;
		if (decodedUri.starts_with('/') || decodedUri.starts_with('\\'))
			return UriEscape::AbsolutePath;
		if (decodedUri.size() >= 2 && IsASCIILetter(decodedUri[0]) && decodedUri[1] == ':')
			return UriEscape::AbsolutePath;

		size_t start = 0;
		while (true)
		{
			const size_t end = decodedUri.find_first_of("/\\", start);
			const std::string_view segment =
				decodedUri.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
			if (segment == "..")
				return UriEscape::ParentSegment;
			if (end == std::string_view::npos)
				return UriEscape::None;
			start = end + 1;
		}
	}

	std::string QuoteUri(std::string_view uri)
	{
		std::string quoted = "\"";
		size_t offset = 0;
		while (offset < uri.size())
		{
			if (offset >= MaxQuotedUriBytes)
			{
				quoted += "...";
				break;
			}
			const uint8_t first = GetByte(uri, offset);
			const size_t length = GetUTF8SequenceLength(uri, offset);
			if (length == 0 || first < 0x20 || first == 0x7F)
			{
				quoted += fmt::format("\\x{:02X}", first);
				++offset;
				continue;
			}
			quoted.append(uri.substr(offset, length));
			offset += length;
		}
		quoted += '"';
		return quoted;
	}

}
