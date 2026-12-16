#include "oxpch.h"

#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Asset/ScriptAsset.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Result.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <cstddef>
#include <string>
#include <string_view>

namespace Onyx {

	namespace {

		using namespace std::string_view_literals;

		constexpr std::string_view ScriptPath = "Assets/Scripts/Player.lua";

		Result<ScriptAsset> ReadScript(std::string_view bytes)
		{
			return ReadScriptAsset(Buffer::Copy(bytes), ScriptPath);
		}

		bool Contains(std::string_view text, std::string_view part)
		{
			return text.find(part) != std::string_view::npos;
		}

	}

	TEST_SUITE("Asset")
	{
		TEST_CASE("ScriptAsset: a byte order mark is removed and the chunk name is @ plus the path")
		{
			struct Row
			{
				std::string_view Bytes = {};
				std::string_view Source = {};
			};
			for (const Row& row : {
					 Row{ "local speed = 4\nprint(speed)\n", "local speed = 4\nprint(speed)\n" },
					 Row{ "\xEF\xBB\xBF"
						  "local speed = 4\n",
						 "local speed = 4\n" },
					 // Only the first mark is removed; a second one is text, U+FEFF
					 Row{ "\xEF\xBB\xBF\xEF\xBB\xBF"
						  "x",
						 "\xEF\xBB\xBF"
						 "x" },
					 // Well-formed text keeps every byte: NUL, CR and sequences of two, three and four bytes up to the
					 // largest code point, U+10FFFF
					 Row{ "a\0b\r\n'\xC3\xBC \xE2\x82\xAC \xF0\x9F\x8E\xAE \xF4\x8F\xBF\xBF'"sv,
						 "a\0b\r\n'\xC3\xBC \xE2\x82\xAC \xF0\x9F\x8E\xAE \xF4\x8F\xBF\xBF'"sv },
					 // Lua's precompiled chunks start with ESC; later in the text it is a control character like any
					 Row{ "print('\x1B[0m')", "print('\x1B[0m')" },
					 Row{ "", "" },
					 Row{ "\xEF\xBB\xBF", "" },
				 })
			{
				CAPTURE(row.Bytes);
				const Result<ScriptAsset> script = ReadScript(row.Bytes);
				REQUIRE(script.IsOk());
				CHECK(script.GetValue().Source == row.Source);
				CHECK(script.GetValue().ChunkName == "@Assets/Scripts/Player.lua");
			}
		}

		TEST_CASE("ScriptAsset: ill-formed UTF-8, a binary chunk and an oversized file are ParseError naming the path")
		{
			// Each ill-formed sequence fails at its first byte, as "<path>:<line>:<column>:" with byte columns counted
			// after the byte order mark, and names what is wrong
			struct Row
			{
				std::string_view Bytes = {};
				std::string_view Position = {};
				std::string_view Reason = {};
			};
			for (const Row& row : {
					 Row{ "local name = '\xC3", ":1:15: ", "cut off by the end of the file" },
					 Row{ "local name = '\xC3'", ":1:15: ", "cut off by the byte 0x27" },
					 Row{ "\n\nlocal slash = '\xC0\xAF'\n", ":3:16: ", "overlong" },
					 Row{ "local slash = '\xE0\x80\xAF'", ":1:16: ", "overlong" },
					 Row{ "local slash = '\xF0\x80\x80\xAF'", ":1:16: ", "overlong" },
					 Row{ "local surrogate = '\xED\xA0\x80'", ":1:20: ", "surrogate" },
					 Row{ "local big = '\xF4\x90\x80\x80'", ":1:14: ", "above U+10FFFF" },
					 Row{ "local byte = '\xFF'", ":1:15: ", "never occurs in UTF-8" },
					 Row{ "local byte = '\x80'", ":1:15: ", "the continuation byte 0x80 starts no sequence" },
					 Row{ "\xEF\xBB\xBF\xC3", ":1:1: ", "cut off" },
				 })
			{
				CAPTURE(row.Bytes);
				const Result<ScriptAsset> script = ReadScript(row.Bytes);
				REQUIRE_FALSE(script.IsOk());
				CHECK(script.GetError().Code == ErrorCode::ParseError);
				CHECK(script.GetError().Message.starts_with(std::string(ScriptPath).append(row.Position)));
				CHECK(Contains(script.GetError().Message, "not well-formed UTF-8"));
				CHECK(Contains(script.GetError().Message, row.Reason));
			}

			// A binary chunk (LUA_SIGNATURE "\x1BLua", then the version byte 0x54 of Lua 5.4) fails, behind a byte
			// order mark too
			for (const std::string_view bytes : { "\x1BLua\x54"sv, "\xEF\xBB\xBF\x1BLua\x54"sv })
			{
				CAPTURE(bytes);
				const Result<ScriptAsset> script = ReadScript(bytes);
				REQUIRE_FALSE(script.IsOk());
				CHECK(script.GetError().Code == ErrorCode::ParseError);
				CHECK(script.GetError().Message.starts_with("Assets/Scripts/Player.lua: "));
				CHECK(Contains(script.GetError().Message, "precompiled Lua chunk"));
			}

			// The file may have MaxScriptFileSize bytes, the byte order mark included, and no more
			std::string text = "--";
			text.resize(static_cast<size_t>(MaxScriptFileSize), '-');
			CHECK(ReadScriptAsset(Buffer::Copy(text), ScriptPath).IsOk());
			text.push_back('-');
			const Result<ScriptAsset> oversized = ReadScriptAsset(Buffer::Copy(text), ScriptPath);
			REQUIRE_FALSE(oversized.IsOk());
			CHECK(oversized.GetError().Code == ErrorCode::ParseError);
			CHECK(oversized.GetError().Message.starts_with("Assets/Scripts/Player.lua: "));
			CHECK(Contains(oversized.GetError().Message, "16777217 bytes"));
			text.replace(0, 3, "\xEF\xBB\xBF");
			CHECK_FALSE(ReadScriptAsset(Buffer::Copy(text), ScriptPath).IsOk());
			text.pop_back();
			CHECK(ReadScriptAsset(Buffer::Copy(text), ScriptPath).IsOk());
		}
	}

}
