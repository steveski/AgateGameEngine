#include "oxpch.h"

#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Result.h"
#include "OnyxTools/Import/Internal/JSONStringDecoding.h"
#include "Unit/Tools/Import/GltfDocument.h"

#include <cgltf.h>
#include <doctest/doctest.h>

#include <array>
#include <optional>
#include <string>
#include <string_view>

// DecodeJSONString, the decoder of the glTF strings that cgltf keeps raw (Design/Assets.md §3.2 step 1). Raw JSON is
// spelled with '~' for each backslash (Testing::MakeJSONEscapes).
namespace Onyx {

	namespace {

		// DecodeJSONString of the raw JSON text spelled as text
		std::optional<std::string> Decode(std::string_view text)
		{
			return Utils::DecodeJSONString(Testing::MakeJSONEscapes(text));
		}

	}

	TEST_SUITE("Tools")
	{
		TEST_CASE("JSONStringDecoding: every RFC 8259 escape decodes, and other bytes stay as they are")
		{
			CHECK(Decode("") == std::optional<std::string>(""));
			CHECK(Decode("Plain text: caf\xC3\xA9") == std::optional<std::string>("Plain text: caf\xC3\xA9"));
			CHECK(Decode("~\"~~~/~b~f~n~r~t") == std::optional<std::string>("\"\\/\b\f\n\r\t"));
			// A u escape, in either case, becomes UTF-8 of one, two or three bytes
			CHECK(Decode("~u0041~u00e9~u00E9~u20AC") == std::optional<std::string>("A\xC3\xA9\xC3\xA9\xE2\x82\xAC"));
			// A surrogate pair is one character of four bytes, U+1F600 and U+10FFFF here
			CHECK(Decode("~ud83d~ude00.bin") == std::optional<std::string>("\xF0\x9F\x98\x80.bin"));
			CHECK(Decode("~uDBFF~uDFFF") == std::optional<std::string>("\xF4\x8F\xBF\xBF"));
			// U+0000 is a NUL byte inside the text
			CHECK(Decode("a~u0000b") == std::optional<std::string>(std::string("a\0b", 3)));
		}

		TEST_CASE("JSONStringDecoding: what ParseJSON refuses is nullopt")
		{
			// A lone backslash, an unknown escape, short and non-hex u escapes, and surrogates without their partners
			constexpr std::array<std::string_view, 9> Refused = { "~", "abc~", "~x41", "~u12", "~u12G4", "~ud83d",
				"~ud83dx", "~ud83d~u0041", "~ude00" };
			for (const std::string_view text : Refused)
			{
				const std::string raw = Testing::MakeJSONEscapes(text);
				CAPTURE(raw);
				CHECK_FALSE(Utils::DecodeJSONString(raw).has_value());
				// nlohmann agrees: the string is no valid JSON
				CHECK_FALSE(ParseJSON("\"" + raw + "\"").IsOk());
			}
		}

		TEST_CASE("JSONStringDecoding: decodes as ParseJSON does where cgltf_decode_string writes CESU-8")
		{
			// The reason the importer does not decode with cgltf: cgltf v1.15 encodes each u escape on its own, so the
			// escaped U+1F600 becomes two three-byte surrogate sequences, while ParseJSON, and so FindGltfDependencies,
			// reads the one four-byte character
			const std::string raw = Testing::MakeJSONEscapes("~ud83d~ude00.bin");
			const Result<JSON> parsed = ParseJSON("\"" + raw + "\"");
			REQUIRE(parsed.IsOk());
			REQUIRE(parsed.GetValue().is_string());
			const std::string expected = parsed.GetValue().get<std::string>();
			CHECK(expected == "\xF0\x9F\x98\x80.bin");
			CHECK(Utils::DecodeJSONString(raw) == std::optional<std::string>(expected));

			std::string cgltfText = raw;
			cgltfText.resize(cgltf_decode_string(cgltfText.data()));
			CHECK(cgltfText == "\xED\xA0\xBD\xED\xB8\x80.bin");
		}
	}

}
