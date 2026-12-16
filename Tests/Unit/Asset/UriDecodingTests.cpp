#include "oxpch.h"

#include "Onyx/Asset/Internal/UriDecoding.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <string>
#include <string_view>

namespace Onyx {

	TEST_SUITE("Asset")
	{
		TEST_CASE("UriDecoding: DecodeUri decodes only a percent sign with two hex digits and keeps NUL bytes")
		{
			CHECK(Utils::DecodeUri("Wood%20Grain.png") == "Wood Grain.png");
			CHECK(Utils::DecodeUri("%2F%2f%41%62") == "//Ab");
			CHECK(Utils::DecodeUri("bad%zz%g1%1g") == "bad%zz%g1%1g");
			CHECK(Utils::DecodeUri("%%41") == "%A");
			CHECK(Utils::DecodeUri("%4") == "%4");
			CHECK(Utils::DecodeUri("%") == "%");
			CHECK(Utils::DecodeUri("%ff") == "\xff");
			CHECK(Utils::DecodeUri("a%00b") == std::string("a\0b", 3));
			CHECK(Utils::DecodeUri(std::string_view("a\0%41", 5)) == std::string("a\0A", 3));
			CHECK(Utils::DecodeUri("").empty());

			// cgltf's data: test is a case-sensitive prefix
			CHECK(Utils::IsDataUri("data:application/octet-stream;base64,AAAA"));
			CHECK(Utils::IsDataUri("data:"));
			CHECK_FALSE(Utils::IsDataUri("DATA:image/png;base64,AA=="));
			CHECK_FALSE(Utils::IsDataUri("data"));
			CHECK_FALSE(Utils::IsDataUri(" data:x"));
			CHECK_FALSE(Utils::IsDataUri("Textures/data:x"));
			CHECK_FALSE(Utils::IsDataUri("data%3Ax"));
		}

		TEST_CASE("UriDecoding: GetUriEscape finds URLs, absolute paths and parent segments in that order")
		{
			for (const std::string_view uri : { "Wood.png", "Textures/Wood.png", "a..b/c", "...", "./Wood.png",
					 "Wood..png", "Textures\\Wood.png", "", "%2e%2e/x", "1:x", ":x", "Textures/C:x" })
			{
				CAPTURE(uri);
				CHECK(Utils::GetUriEscape(uri) == Utils::UriEscape::None);
			}
			for (const std::string_view uri :
				{ "https://example.com/a.bin", "file:///etc/passwd", "a://b", "Textures/x://y", "../https://x" })
			{
				CAPTURE(uri);
				CHECK(Utils::GetUriEscape(uri) == Utils::UriEscape::URL);
			}
			for (const std::string_view uri : { "/etc/passwd", "//server/share", "\\\\server\\share", "\\x",
					 "C:/Windows", "c:", "Z:x", "a:b", "/../x" })
			{
				CAPTURE(uri);
				CHECK(Utils::GetUriEscape(uri) == Utils::UriEscape::AbsolutePath);
			}
			for (const std::string_view uri : { "..", "../x", "a/../b", "a/..", "a\\..\\b", "..\\x", "a/b/../../.." })
			{
				CAPTURE(uri);
				CHECK(Utils::GetUriEscape(uri) == Utils::UriEscape::ParentSegment);
			}
		}

		TEST_CASE("UriDecoding: QuoteUri escapes control characters and ill-formed UTF-8 and cuts long URIs")
		{
			CHECK(Utils::QuoteUri("Wood.png") == "\"Wood.png\"");
			CHECK(Utils::QuoteUri("") == "\"\"");
			CHECK(Utils::QuoteUri("a\nb\tc") == "\"a\\x0Ab\\x09c\"");
			CHECK(Utils::QuoteUri(std::string_view("\0\x7f", 2)) == "\"\\x00\\x7F\"");
			CHECK(Utils::QuoteUri("\xe2\x82\xac.png") == "\"\xe2\x82\xac.png\"");
			CHECK(Utils::QuoteUri("\xf0\x9f\x98\x80") == "\"\xf0\x9f\x98\x80\"");

			// Stray, truncated, overlong, surrogate and out-of-range sequences byte by byte
			CHECK(Utils::QuoteUri("\xff") == "\"\\xFF\"");
			CHECK(Utils::QuoteUri("\x80x") == "\"\\x80x\"");
			CHECK(Utils::QuoteUri("\xe2\x82") == "\"\\xE2\\x82\"");
			CHECK(Utils::QuoteUri("\xc0\xaf") == "\"\\xC0\\xAF\"");
			CHECK(Utils::QuoteUri("\xe0\x80\xaf") == "\"\\xE0\\x80\\xAF\"");
			CHECK(Utils::QuoteUri("\xed\xa0\x80") == "\"\\xED\\xA0\\x80\"");
			CHECK(Utils::QuoteUri("\xf4\x90\x80\x80") == "\"\\xF4\\x90\\x80\\x80\"");

			// At most 256 bytes, cut at a code point boundary
			CHECK(Utils::QuoteUri(std::string(300, 'a')) == "\"" + std::string(256, 'a') + "...\"");
			CHECK(Utils::QuoteUri(std::string(256, 'a')) == "\"" + std::string(256, 'a') + "\"");
			CHECK(Utils::QuoteUri(std::string(255, 'a') + "\xe2\x82\xac" + "tail")
				== "\"" + std::string(255, 'a') + "\xe2\x82\xac...\"");
		}
	}

}
