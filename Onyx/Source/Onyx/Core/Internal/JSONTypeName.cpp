#include "oxpch.h"

#include "Onyx/Core/Internal/JSONTypeName.h"

#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Internal/UTF8.h"

#include <spdlog/fmt/fmt.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace Onyx::Utils {

	std::string_view DescribeJSONType(const JSON& value)
	{
		switch (value.type())
		{
			case JSON::value_t::null:
				return "null";
			case JSON::value_t::boolean:
				return "a boolean";
			case JSON::value_t::number_integer:
			case JSON::value_t::number_unsigned:
				return "an integer";
			case JSON::value_t::number_float:
				return "a number";
			case JSON::value_t::string:
				return "a string";
			case JSON::value_t::array:
				return "an array";
			case JSON::value_t::object:
				return "an object";
			case JSON::value_t::binary:
				return "binary data";
			case JSON::value_t::discarded:
			default:
				return "a discarded value";
		}
	}

	std::string FormatJSONNumber(const JSON& value)
	{
		OX_CORE_ASSERT(value.is_number(), "FormatJSONNumber needs a number, not {}", DescribeJSONType(value));
		if (value.is_number_unsigned())
			return fmt::format("{}", value.get<uint64_t>());
		if (value.is_number_integer())
			return fmt::format("{}", value.get<int64_t>());
		return fmt::format("{}", value.get<double>());
	}

	std::string QuoteText(std::string_view text)
	{
		if (FindInvalidUTF8(text) != std::string_view::npos)
			return "a string that is not valid UTF-8";
		if (text.size() <= MaxQuotedBytes)
			return fmt::format("'{}'", text);
		// Well-formed text: the cut moves back over continuation bytes to the start of the sequence it would split
		size_t end = MaxQuotedBytes;
		while (end > 0 && IsUTF8ContinuationByte(text[end]))
			--end;
		return fmt::format("'{}...'", text.substr(0, end));
	}

}
