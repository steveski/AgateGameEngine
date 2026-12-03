#include "oxpch.h"

#include "Onyx/Core/Internal/UTF8.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <string_view>

namespace Onyx {

	TEST_SUITE("Core")
	{
		TEST_CASE("DecodeUTF8: well-formed sequences decode, while overlong forms, surrogates and truncation fail")
		{
			struct WellFormed
			{
				std::string_view Bytes = {};
				char32_t Value = 0;
			};
			for (const WellFormed& sequence : { WellFormed{ "A", U'A' }, WellFormed{ "\x7F", 0x7F },
					 WellFormed{ "\xC2\x80", 0x80 }, WellFormed{ "\xC3\xA9", 0xE9 }, WellFormed{ "\xDF\xBF", 0x7FF },
					 WellFormed{ "\xE0\xA0\x80", 0x800 }, WellFormed{ "\xED\x9F\xBF", 0xD7FF },
					 WellFormed{ "\xEE\x80\x80", 0xE000 }, WellFormed{ "\xEF\xBF\xBF", 0xFFFF },
					 WellFormed{ "\xF0\x90\x80\x80", 0x10000 }, WellFormed{ "\xF0\x9F\x98\x80", 0x1F600 },
					 WellFormed{ "\xF4\x8F\xBF\xBF", 0x10FFFF } })
			{
				CAPTURE(sequence.Value);
				const std::optional<Utils::UTF8CodePoint> decoded = Utils::DecodeUTF8(sequence.Bytes, 0);
				REQUIRE(decoded.has_value());
				const Utils::UTF8CodePoint codePoint = decoded.value_or(Utils::UTF8CodePoint{});
				CHECK(codePoint.Value == sequence.Value);
				CHECK(codePoint.Length == sequence.Bytes.size());

				std::string encoded;
				Utils::AppendUTF8(encoded, sequence.Value);
				CHECK(encoded == sequence.Bytes);
			}

			for (const std::string_view bytes : { std::string_view("\x80"), std::string_view("\xBF"),
					 std::string_view("\xC0\x80"), std::string_view("\xC1\xBF"), std::string_view("\xE0\x80\x80"),
					 std::string_view("\xED\xA0\x80"), std::string_view("\xED\xBF\xBF"),
					 std::string_view("\xF0\x80\x80\x80"), std::string_view("\xF4\x90\x80\x80"),
					 std::string_view("\xF5\x80\x80\x80"), std::string_view("\xFF"), std::string_view("\xC3"),
					 std::string_view("\xE2\x82"), std::string_view("\xF0\x9F\x98"), std::string_view("\xC3\x28") })
			{
				CAPTURE(bytes.size());
				CHECK_FALSE(Utils::DecodeUTF8(bytes, 0).has_value());
			}

			CHECK_THROWS_AS(static_cast<void>(Utils::DecodeUTF8("", 0)), Testing::AssertionFailure);
			std::string text;
			CHECK_THROWS_AS(Utils::AppendUTF8(text, 0xD800), Testing::AssertionFailure);
			CHECK_THROWS_AS(Utils::AppendUTF8(text, 0x110000), Testing::AssertionFailure);
		}

		TEST_CASE("FindInvalidUTF8: the offset of the first ill-formed byte")
		{
			CHECK(Utils::FindInvalidUTF8("") == std::string_view::npos);
			CHECK(Utils::FindInvalidUTF8("plain ASCII") == std::string_view::npos);
			CHECK(Utils::FindInvalidUTF8("Gr\xC3\xBC\xC3\x9F\x65 \xF0\x9F\x8E\xAE") == std::string_view::npos);
			CHECK(Utils::FindInvalidUTF8("ab\xFF") == 2);
			CHECK(Utils::FindInvalidUTF8("\xC3\xA9\xC3") == 2);
			CHECK(Utils::FindInvalidUTF8("x\xED\xA0\x80y") == 1);
			CHECK(Utils::FindInvalidUTF8(std::string_view("a\0b", 3)) == std::string_view::npos);
		}
	}

}
