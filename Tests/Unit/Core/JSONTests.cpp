#include "oxpch.h"

#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Result.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>
#include <spdlog/fmt/fmt.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace Onyx {

	namespace {

		// The value, or a JSON string with the error in angle brackets, which equals no value a test expects; it never
		// throws, so a CHECK may compare it
		JSON ParseValid(std::string_view text)
		{
			Result<JSON> parsed = ParseJSON(text);
			if (!parsed.IsOk())
				return JSON("<" + parsed.GetError().ToString() + ">");
			return std::move(parsed).GetValue();
		}

		Error ParseInvalid(std::string_view text, const JSONParseOptions& options = {})
		{
			Result<JSON> parsed = ParseJSON(text, options);
			REQUIRE_FALSE(parsed.IsOk());
			const Error& error = parsed.GetError();
			CHECK(error.Code == ErrorCode::ParseError);
			return error;
		}

		std::string Repeat(std::string_view text, size_t count)
		{
			std::string result;
			for (size_t index = 0; index < count; ++index)
				result += text;
			return result;
		}

	}

	TEST_SUITE("Core")
	{
		TEST_CASE("ParseJSON: depth 64 parses, 65 fails with line, column and pointer")
		{
			// Arrays: the root container is depth 1, so the 65th "[" is the first too deep
			CHECK(ParseValid(Repeat("[", 64) + Repeat("]", 64)).is_array());
			Error error = ParseInvalid(Repeat("[", 65) + Repeat("]", 65));
			CHECK(error.Message == "input:1:65: nesting is deeper than 64 levels");
			CHECK(error.Pointer == Repeat("/0", 64));

			// Objects, one per line: the 65th object opens on line 65 after a tab
			const std::string nestedObjects = Repeat("{\"A\":\n\t", 64) + "{}" + Repeat("}", 64);
			CHECK(ParseValid(Repeat("{\"A\":\n\t", 63) + "{}" + Repeat("}", 63)).is_object());
			error = ParseInvalid(nestedObjects);
			CHECK(error.Message == "input:65:2: nesting is deeper than 64 levels");
			CHECK(error.Pointer == Repeat("/A", 64));

			// Mixed nesting at a later index, a custom limit and the source name
			JSONParseOptions options;
			options.SourceName = "Assets/Scenes/Main.oxscene";
			options.MaxDepth = 3;
			CHECK(ParseJSON("{\"A\": [1, {\"B\": 2}]}", options).IsOk());
			error = ParseInvalid("{\"A\": [1, {\"B\": [3]}]}", options);
			CHECK(error.Message == "Assets/Scenes/Main.oxscene:1:17: nesting is deeper than 3 levels");
			CHECK(error.Pointer == "/A/1/B");
		}

		TEST_CASE("ParseJSON: a duplicate key fails with its pointer")
		{
			Error error = ParseInvalid("{\n\t\"A\": 1,\n\t\"B\": {\"C\": 1, \"C\": 2}\n}");
			CHECK(error.Message == "input:3:16: repeated key 'C'");
			CHECK(error.Pointer == "/B/C");

			// Keys compare unescaped, and the pointer escapes "~" and "/"
			error = ParseInvalid("{\"a\": 1, \"\\u0061\": 2}");
			CHECK(error.Message == "input:1:10: repeated key 'a'");
			CHECK(error.Pointer == "/a");
			error = ParseInvalid("[{}, {\"x/~y\": 1, \"x\\/~y\": 2}]");
			CHECK(error.Pointer == "/1/x~1~0y");
			error = ParseInvalid("{\"\\ud83d\\ude00\": 1, \"\xF0\x9F\x98\x80\": 2}");
			CHECK(error.Pointer == "/\xF0\x9F\x98\x80");

			// The same key in different objects is no repetition, and nlohmann alone would keep the last value
			const JSON valid = ParseValid("{\"A\": {\"X\": 1}, \"B\": {\"X\": 2}, \"C\": [{\"X\": 3}, {\"X\": 4}]}");
			CHECK(valid["C"][1]["X"].get<int>() == 4);
		}

		TEST_CASE("ParseJSON: the size limit fails before parsing")
		{
			JSONParseOptions options;
			options.MaxBytes = 12;
			CHECK(ParseJSON("[1, 2, 3, 4]", options).IsOk());

			// Thirteen bytes fail on their size, not on the syntax error or the depth they hold
			Error error = ParseInvalid("[[[[[[[[[[[[[", options);
			CHECK(error.Message == "input:1:1: the text has 13 bytes; the limit is 12");
			CHECK(error.Pointer.empty());

			options.SourceName = "params";
			options.MaxBytes = 0;
			error = ParseInvalid("{}", options);
			CHECK(error.Message == "params:1:1: the text has 2 bytes; the limit is 0");
			CHECK(JSONParseOptions().MaxBytes == 64ull * 1024 * 1024);
			CHECK(JSONParseOptions().MaxDepth == 64);
		}

		TEST_CASE("ParseJSON: syntax errors report line and column")
		{
			Error error = ParseInvalid("{\n\t\"A\": tru\n}");
			CHECK(error.Message.starts_with("input:2:10: syntax error while parsing value - invalid literal"));
			CHECK(error.Pointer.empty());

			error = ParseInvalid("[1, 2,]");
			CHECK(error.Message.starts_with("input:1:7: syntax error while parsing value"));

			error = ParseInvalid("[1 2]");
			CHECK(error.Message.starts_with("input:1:4: syntax error while parsing array"));

			error = ParseInvalid("{\"A\": 1}\n  x");
			CHECK(error.Message.starts_with("input:2:3: syntax error while parsing value"));

			error = ParseInvalid("{\"A\": \"unterminated");
			CHECK(error.Message.starts_with("input:1:20: syntax error while parsing value"));

			error = ParseInvalid("");
			CHECK(error.Message.starts_with("input:1:1: "));
			CHECK(error.Message.find("empty input") != std::string::npos);

			JSONParseOptions options;
			options.SourceName = "Project.oxproj";
			error = ParseInvalid("{\"Name\": 01}", options);
			CHECK(error.Message.starts_with("Project.oxproj:1:11: "));
		}

		TEST_CASE("ParseJSON: a BOM is skipped, while comments, bad UTF-8, lone surrogates and overflow fail")
		{
			CHECK(ParseValid("\xEF\xBB\xBF{\"A\": 1}")["A"].get<int>() == 1);
			// Columns count bytes, the BOM's included
			Error error = ParseInvalid("\xEF\xBB\xBF{\"A\":1,\"A\":2}");
			CHECK(error.Message == "input:1:11: repeated key 'A'");

			error = ParseInvalid("{\"A\": 1 /* comment */}");
			CHECK(error.Message.starts_with("input:1:9: "));
			error = ParseInvalid("[\"\xC3\x28\"]");
			CHECK(error.Message.starts_with("input:1:"));
			// The message quotes the input, and ill-formed bytes become text, so it stays valid UTF-8
			CHECK(error.Message.find("<0xC3>") != std::string::npos);
			error = ParseInvalid("[\"\\ud800\"]");
			CHECK(error.Message.find("surrogate") != std::string::npos);
			error = ParseInvalid("[\"\\udc00\"]");
			CHECK(error.Message.find("surrogate") != std::string::npos);
			error = ParseInvalid("[1e999]");
			CHECK(error.Message.find("1e999") != std::string::npos);

			// An integer literal beyond int64_t and uint64_t fails at its first byte, where nlohmann would read a
			// rounded double and change its digits on the next write
			constexpr std::string_view IntegerRange =
				"the integer is outside the range -9223372036854775808 to 18446744073709551615";
			error = ParseInvalid("[18446744073709551616]");
			CHECK(error.Message == fmt::format("input:1:2: {}", IntegerRange));
			CHECK(error.Pointer == "/0");
			error = ParseInvalid("{\"A\": {\"B\": -9223372036854775809}}");
			CHECK(error.Message == fmt::format("input:1:13: {}", IntegerRange));
			CHECK(error.Pointer == "/A/B");
			error = ParseInvalid("184467440737095511615");
			CHECK(error.Message == fmt::format("input:1:1: {}", IntegerRange));
			CHECK(error.Pointer.empty());
			// The range's ends, -0 and the same digits as a float parse
			const JSON limits = ParseValid("[-9223372036854775808, 18446744073709551615, -0, 18446744073709551616.0]");
			CHECK(limits[0].get<int64_t>() == INT64_MIN);
			CHECK(limits[1].get<uint64_t>() == UINT64_MAX);
			CHECK(limits[2].get<int64_t>() == 0);
			CHECK(limits[3].is_number_float());
			error = ParseInvalid("[\"tab\tinside\"]");
			CHECK(error.Message.starts_with("input:1:6: "));

			// nlohmann ends its input at a NUL byte; the strict reader rejects what follows the value
			error = ParseInvalid(std::string_view("[1]\0{\"A\": 1}", 12));
			CHECK(error.Message == "input:1:4: unexpected byte 0x00");
			error = ParseInvalid(std::string_view("[1, \0]", 6));
			CHECK(error.Message.starts_with("input:1:5: "));

			// Errors come in document order: a syntax error before a repeated key wins
			error = ParseInvalid("{\"A\": 01, \"A\": 2}");
			CHECK(error.Message.starts_with("input:1:8: "));

			// What does parse: escapes, every number form, literals and large integers
			const JSON value = ParseValid("{\"S\": \"\\\" \\\\ \\/ \\b \\f \\n \\r \\t \\u00e9 \\ud83d\\ude00\", "
										  "\"N\": [-0, 1.5e3, -2E-2, 0.25], "
										  "\"L\": [true, false, null], \"U\": 18446744073709551615}");
			CHECK(value["S"].get<std::string>() == "\" \\ / \b \f \n \r \t \xC3\xA9 \xF0\x9F\x98\x80");
			CHECK(value["N"][1].get<double>() == 1500.0);
			CHECK(value["U"].get<uint64_t>() == UINT64_MAX);
		}

		TEST_CASE("ParseJSON: a long malformed token or key is quoted by 64 bytes")
		{
			// The message quotes the last 64 bytes of nlohmann's last read token, where the error is, after "..."
			const std::string run(size_t{ 1024 } * 1024, 'a');
			Error error = ParseInvalid("[\"" + run);
			CHECK(error.Message
				== "input:1:1048579: syntax error while parsing value - invalid string: missing closing quote; last "
				   "read: "
				   "'..."
					+ std::string(64, 'a') + "'");

			error = ParseInvalid("[\"" + run + "\\x\"]");
			CHECK(error.Message.size() < 300);
			CHECK(error.Message.find("last read: '..." + std::string(62, 'a') + "\\x'") != std::string::npos);

			// A number too large for a double, quoted by nlohmann's overflow message
			error = ParseInvalid("[" + std::string(1000, '9') + "e9]");
			CHECK(error.Message.size() < 200);
			CHECK(error.Message.ends_with("number overflow parsing '..." + std::string(62, '9') + "e9'"));

			// The excerpt starts at a UTF-8 boundary: where 64 bytes would start inside a two-byte character, 63 remain
			std::string accents = "[\"" + std::string(100, 'a');
			for (int index = 0; index < 50; ++index)
				accents += "\xC3\xA9";
			accents += 'b';
			error = ParseInvalid(accents);
			std::string expectedTail;
			for (int index = 0; index < 31; ++index)
				expectedTail += "\xC3\xA9";
			CHECK(error.Message.ends_with("last read: '..." + expectedTail + "b'"));

			// A repeated key is quoted by its first 64 bytes
			const std::string key(1000, 'k');
			error = ParseInvalid("{\"" + key + "\": 1, \"" + key + "\": 2}");
			CHECK(error.Message == "input:1:1009: repeated key '" + std::string(64, 'k') + "...'");
			CHECK(error.Pointer == "/" + key);
		}

		TEST_CASE("AppendJSONPointer: escapes ~ and / and appends indices")
		{
			CHECK(AppendJSONPointer("/A", "b/c") == "/A/b~1c");
			CHECK(AppendJSONPointer("", "~1") == "/~01");
			CHECK(AppendJSONPointer("", "") == "/");
			CHECK(AppendJSONPointer("/Entities", 7) == "/Entities/7");
			CHECK(AppendJSONPointer("", size_t{ 0 }) == "/0");
		}
	}

}
