#include "oxpch.h"

#include "Onyx/Core/Result.h"
#include "Onyx/Scene/Internal/Core/SceneStringRule.h"

#include <doctest/doctest.h>

#include <string>

namespace Onyx {

	TEST_SUITE("Scene")
	{
		TEST_CASE("SceneStringRule: a line feed passes only where the rule allows it, and bounds apply only where set")
		{
			// UIText.Text's rule (Arch section 10.3): any length, and '\n' breaks lines
			constexpr Utils::SceneStringRule MultilineRule = { .Subject = "UIText.Text",
				.Hint = "Text is UTF-8 without control characters; only a line feed breaks lines",
				.AllowsLineFeed = true };
			CHECK(
				Utils::ValidateSceneString("Line\nBreak\n", MultilineRule, "/Text", ErrorCode::InvalidArgument).IsOk());
			CHECK(Utils::ValidateSceneString("", MultilineRule, "/Text", ErrorCode::InvalidArgument).IsOk());
			const std::string longText(100'000, 'x');
			CHECK(Utils::ValidateSceneString(longText, MultilineRule, "/Text", ErrorCode::InvalidArgument).IsOk());

			// Only U+000A passes: a carriage return, a tab and NEL (U+0085, Unicode's next line) are still controls
			const Result<void> carriageReturn =
				Utils::ValidateSceneString("Line\r\nBreak", MultilineRule, "/Text", ErrorCode::ParseError);
			REQUIRE_FALSE(carriageReturn.IsOk());
			const Error& error = carriageReturn.GetError();
			CHECK(error.Code == ErrorCode::ParseError);
			CHECK(error.Pointer == "/Text");
			CHECK(error.Message == "UIText.Text contains the control character U+000D at offset 4");
			CHECK(error.Hint == MultilineRule.Hint);
			CHECK_FALSE(Utils::ValidateSceneString("Tab\t", MultilineRule, {}, ErrorCode::InvalidArgument).IsOk());
			CHECK_FALSE(Utils::ValidateSceneString("\xC2\x85", MultilineRule, {}, ErrorCode::InvalidArgument).IsOk());

			// Without AllowsLineFeed a line feed is a control like any other
			constexpr Utils::SceneStringRule SingleLineRule = { .Subject = "RigidBody.Layer" };
			const Result<void> lineFeed =
				Utils::ValidateSceneString("Line\nBreak", SingleLineRule, "/Layer", ErrorCode::InvalidArgument);
			REQUIRE_FALSE(lineFeed.IsOk());
			CHECK(lineFeed.GetError().Message == "RigidBody.Layer contains the control character U+000A at offset 4");
			CHECK(lineFeed.GetError().Hint.empty());
			CHECK(Utils::ValidateSceneString(longText, SingleLineRule, {}, ErrorCode::InvalidArgument).IsOk());

			// Bounds count code points, the counted unit is singular for one, and MinimumLength 0 admits ""
			constexpr Utils::SceneStringRule BoundedRule = {
				.Subject = "The label", .MinimumLength = 2, .MaximumLength = 3
			};
			const Result<void> tooShort =
				Utils::ValidateSceneString("\xC3\xA9", BoundedRule, {}, ErrorCode::ParseError);
			REQUIRE_FALSE(tooShort.IsOk());
			CHECK(tooShort.GetError().Message == "The label has 1 code point; at least 2");
			CHECK(Utils::ValidateSceneString("\xC3\xA9\xC3\xA9", BoundedRule, {}, ErrorCode::ParseError).IsOk());
			CHECK(Utils::ValidateSceneString("abc", BoundedRule, {}, ErrorCode::ParseError).IsOk());
			const Result<void> tooLong = Utils::ValidateSceneString("abcd", BoundedRule, {}, ErrorCode::ParseError);
			REQUIRE_FALSE(tooLong.IsOk());
			CHECK(tooLong.GetError().Message == "The label has 4 code points; at most 3");
			CHECK(Utils::ValidateSceneString("", SingleLineRule, {}, ErrorCode::InvalidArgument).IsOk());

			// Ill-formed UTF-8 fails under every rule, before any bound is judged
			const Result<void> truncated =
				Utils::ValidateSceneString("abcd\xE2\x82", BoundedRule, "/Label", ErrorCode::ParseError);
			REQUIRE_FALSE(truncated.IsOk());
			CHECK(truncated.GetError().Message
				== "The label is not valid UTF-8: byte 0xE2 at offset 4 starts no well-formed sequence");
			CHECK(truncated.GetError().Pointer == "/Label");
		}
	}

}
