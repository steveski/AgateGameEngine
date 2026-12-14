#include "oxpch.h"

#include "Onyx/Platform/Internal/ExtendedLengthPath.h"

#include <doctest/doctest.h>

#include <optional>
#include <string>

namespace Onyx {

	TEST_SUITE("Platform")
	{
		TEST_CASE("ExtendedLengthPath: drive and share paths gain the extended-length prefix, normalized, and lose it")
		{
			using Utils::MakeExtendedLengthPath;
			using Utils::RemoveExtendedLengthPrefix;

			// "." and ".." segments, repeated separators and both separator kinds are resolved as text, never above the
			// root, because the "\\?\" form takes every segment literally
			CHECK(MakeExtendedLengthPath("C:/x/../y") == std::optional<std::string>("\\\\?\\C:\\y"));
			CHECK(MakeExtendedLengthPath("C:\\Games\\.\\Trifall\\")
				== std::optional<std::string>("\\\\?\\C:\\Games\\Trifall"));
			CHECK(MakeExtendedLengthPath("C:/a//b") == std::optional<std::string>("\\\\?\\C:\\a\\b"));
			CHECK(MakeExtendedLengthPath("c:/") == std::optional<std::string>("\\\\?\\c:\\"));
			CHECK(MakeExtendedLengthPath("C:/../..") == std::optional<std::string>("\\\\?\\C:\\"));
			CHECK(MakeExtendedLengthPath("//server/share/x/../y")
				== std::optional<std::string>("\\\\?\\UNC\\server\\share\\y"));
			CHECK(MakeExtendedLengthPath("\\\\server\\share")
				== std::optional<std::string>("\\\\?\\UNC\\server\\share\\"));
			CHECK(MakeExtendedLengthPath("//server/share/../..")
				== std::optional<std::string>("\\\\?\\UNC\\server\\share\\"));

			// Segments are opaque: names keep a trailing '.' or space, and UTF-8 passes through
			CHECK(MakeExtendedLengthPath("C:/a./b ") == std::optional<std::string>("\\\\?\\C:\\a.\\b "));
			CHECK(MakeExtendedLengthPath("C:/Château/日本語/🎮")
				== std::optional<std::string>("\\\\?\\C:\\Château\\日本語\\🎮"));

			// A path in the extended-length form or the device namespace keeps its segments
			CHECK(MakeExtendedLengthPath("\\\\?\\C:\\a\\..\\b") == std::optional<std::string>("\\\\?\\C:\\a\\..\\b"));
			CHECK(MakeExtendedLengthPath("//?/C:/x") == std::optional<std::string>("\\\\?\\C:\\x"));
			CHECK(MakeExtendedLengthPath("\\\\.\\pipe\\Onyx") == std::optional<std::string>("\\\\.\\pipe\\Onyx"));

			// Windows resolves these against a working directory, which GetFullPathNameW reads first
			for (const std::string_view path : { "", "relative/x", "x", "/x", "\\x", "C:", "C:x", "..\\x" })
			{
				CAPTURE(path);
				CHECK_FALSE(MakeExtendedLengthPath(path).has_value());
			}

			// A path beyond MAX_PATH keeps every segment
			std::string deep = "D:/Build";
			std::string expected = "\\\\?\\D:\\Build";
			for (int level = 0; level < 12; ++level)
			{
				deep += "/Level_abcdefghijklmnopqrstuvwxyz";
				expected += "\\Level_abcdefghijklmnopqrstuvwxyz";
			}
			REQUIRE(deep.size() > 300);
			CHECK(MakeExtendedLengthPath(deep) == std::optional<std::string>(expected));

			// The Onyx form of what Win32 returns, and the round trip
			CHECK(RemoveExtendedLengthPrefix("\\\\?\\C:\\x\\y") == "C:/x/y");
			CHECK(RemoveExtendedLengthPrefix("\\\\?\\C:\\") == "C:/");
			CHECK(RemoveExtendedLengthPrefix("\\\\?\\UNC\\server\\share\\x") == "//server/share/x");
			CHECK(RemoveExtendedLengthPrefix("C:\\Users\\Onyx") == "C:/Users/Onyx");
			CHECK(RemoveExtendedLengthPrefix(MakeExtendedLengthPath(deep).value_or("")) == deep);
			CHECK(RemoveExtendedLengthPrefix(MakeExtendedLengthPath("//server/share/x").value_or(""))
				== "//server/share/x");
		}
	}

}
