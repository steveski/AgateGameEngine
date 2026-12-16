#include "oxpch.h"

#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONReader.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <bit>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace Onyx {

	namespace {

		JSON Parse(std::string_view text)
		{
			Result<JSON> parsed = ParseJSON(text);
			REQUIRE_MESSAGE(parsed.IsOk(), parsed.GetError().ToString());
			return std::move(parsed).GetValue();
		}

		void CheckError(const Result<void>& result, ErrorCode code, std::string_view message, std::string_view pointer)
		{
			REQUIRE_FALSE(result.IsOk());
			CHECK(result.GetError().Code == code);
			CHECK(result.GetError().Message == message);
			CHECK(result.GetError().Pointer == pointer);
		}

		std::optional<std::string_view> FindClosest(std::string_view name, std::span<const std::string_view> candidates)
		{
			return FindClosestName(name, candidates);
		}

	}

	TEST_SUITE("Core")
	{
		TEST_CASE("JSONObjectReader: an unknown key fails with pointer and suggestion")
		{
			const JSON entity = Parse(R"({"ID": "0123456789abcdef", "Name": "Crate", "Postion": [1, 2, 3]})");
			JSONObjectReader reader(entity, "/Entities/3", "Entity", ErrorCode::ParseError);
			UUID id;
			std::string name;
			CHECK(reader.Require("ID").IsOk());
			CHECK(reader.Read("ID", id).IsOk());
			CHECK(reader.Read("Name", name).IsOk());
			CHECK(reader.Take("Position") == nullptr);
			CHECK(reader.Take("Components") == nullptr);
			CheckError(reader.Finish(), ErrorCode::ParseError,
				"Entity has no field 'Postion'; did you mean 'Position'?", "/Entities/3/Postion");
			CHECK(id == UUID(0x0123456789abcdefu));
			CHECK(name == "Crate");

			// The first unknown key in key order, without a suggestion when no known key is close; command params
			// carry InvalidArgument (Arch D33)
			const JSON params = Parse(R"({"Zeta": 1, "Alpha": 2, "Scale": 3})");
			JSONObjectReader paramsReader(params, "", "transform.set", ErrorCode::InvalidArgument);
			float scale = 1.0f;
			CHECK(paramsReader.Read("Scale", scale).IsOk());
			CheckError(
				paramsReader.Finish(), ErrorCode::InvalidArgument, "transform.set has no field 'Alpha'", "/Alpha");

			// A long unknown key is quoted by its first 64 bytes, so the message stays one short sentence
			const std::string longKey(1000, 'k');
			JSON longKeyObject = JSON::object();
			longKeyObject[longKey] = 1;
			JSONObjectReader longKeyReader(longKeyObject, "", "Owner", ErrorCode::ParseError);
			CheckError(longKeyReader.Finish(), ErrorCode::ParseError,
				"Owner has no field '" + std::string(64, 'k') + "...'", "/" + longKey);

			// Every key named counts as known, present or not, and Finish passes once all are known
			const JSON known = Parse(R"({"A": 1, "B": {"C": 2}})");
			JSONObjectReader knownReader(known, "", "Owner", ErrorCode::ParseError);
			int64_t a = 0;
			CHECK(knownReader.Read("A", a).IsOk());
			CHECK(knownReader.Take("B") != nullptr);
			CHECK(knownReader.Finish().IsOk());
		}

		TEST_CASE("JSONObjectReader: typed reads keep missing keys and fail on wrong types with pointers")
		{
			const JSON object = Parse(R"({"Flag": true, "Count": 7, "Whole": 2.0, "Half": 2.5, "Huge": 9007199254740992,
				"Ratio": 0.25, "Big": 1e39, "Text": "x", "ID": null, "Other": "0123456789ABCDEF",
				"Number": 16777217})");
			JSONObjectReader reader(object, "/Root", "Owner", ErrorCode::ParseError);

			bool flag = false;
			CHECK(reader.Read("Flag", flag).IsOk());
			CHECK(flag);
			int64_t count = 0;
			CHECK(reader.Read("Count", count).IsOk());
			CHECK(count == 7);
			CHECK(reader.Read("Whole", count).IsOk());
			CHECK(count == 2);
			float ratio = 0.0f;
			CHECK(reader.Read("Ratio", ratio).IsOk());
			CHECK(ratio == 0.25f);
			CHECK(reader.Read("Number", ratio).IsOk());
			CHECK(ratio == 16777216.0f); // Rounded to float32
			std::string text;
			CHECK(reader.Read("Text", text).IsOk());
			CHECK(text == "x");
			UUID id(42);
			CHECK(reader.Read("ID", id).IsOk());
			CHECK(id.IsNull());

			// Missing keys keep the caller's values
			bool missingFlag = true;
			int64_t missingCount = 5;
			float missingRatio = 1.5f;
			std::string missingText = "kept";
			UUID missingID(9);
			CHECK(reader.Read("MissingFlag", missingFlag).IsOk());
			CHECK(reader.Read("MissingCount", missingCount).IsOk());
			CHECK(reader.Read("MissingRatio", missingRatio).IsOk());
			CHECK(reader.Read("MissingText", missingText).IsOk());
			CHECK(reader.Read("MissingID", missingID).IsOk());
			CHECK(missingFlag);
			CHECK(missingCount == 5);
			CHECK(missingRatio == 1.5f);
			CHECK(missingText == "kept");
			CHECK(missingID == UUID(9));

			// Wrong types and ranges fail with the key's pointer and leave the value unchanged
			count = 11;
			CheckError(reader.Read("Half", count), ErrorCode::ParseError, "Owner.Half must be an integer, not 2.5",
				"/Root/Half");
			CheckError(reader.Read("Huge", count), ErrorCode::ParseError,
				"Owner.Huge must be in -9007199254740991–9007199254740991, not 9007199254740992", "/Root/Huge");
			CheckError(reader.Read("Count", count, 8, 100), ErrorCode::ParseError,
				"Owner.Count must be in 8–100, not 7", "/Root/Count");
			CheckError(reader.Read("Text", count), ErrorCode::ParseError, "Owner.Text must be an integer, not a string",
				"/Root/Text");
			CHECK(count == 11);
			CheckError(reader.Read("Count", flag), ErrorCode::ParseError,
				"Owner.Count must be true or false, not an integer", "/Root/Count");
			CheckError(reader.Read("Flag", text), ErrorCode::ParseError, "Owner.Flag must be a string, not a boolean",
				"/Root/Flag");
			CheckError(reader.Read("Big", ratio), ErrorCode::ParseError,
				"Owner.Big must be within the float range, not 1e+39", "/Root/Big");
			CheckError(reader.Read("Ratio", ratio, 0.5, 1.0), ErrorCode::ParseError,
				"Owner.Ratio must be in 0.5–1, not 0.25", "/Root/Ratio");
			CheckError(reader.Read("Text", ratio), ErrorCode::ParseError, "Owner.Text must be a number, not a string",
				"/Root/Text");
			CHECK(ratio == 16777216.0f);
			CheckError(reader.Read("Other", id), ErrorCode::ParseError,
				"Owner.Other must be null or 16 lowercase hex digits, not '0123456789ABCDEF'", "/Root/Other");
			CheckError(reader.Read("Count", id), ErrorCode::ParseError,
				"Owner.Count must be null or 16 lowercase hex digits, not an integer", "/Root/Count");
			CHECK(reader.Finish().IsOk());

			// A long string is quoted by its first 64 bytes
			const JSON longText = { { "ID", std::string(500, 'f') } };
			JSONObjectReader longTextReader(longText, "", "Owner", ErrorCode::ParseError);
			CheckError(longTextReader.Read("ID", id), ErrorCode::ParseError,
				"Owner.ID must be null or 16 lowercase hex digits, not '" + std::string(64, 'f') + "...'", "/ID");

			// Non-finite numbers, which a parsed document cannot hold but C++ code can
			JSON infinite = JSON::object();
			infinite["Value"] = std::numeric_limits<double>::infinity();
			JSONObjectReader infiniteReader(infinite, "", "Owner", ErrorCode::InvalidArgument);
			CheckError(infiniteReader.Read("Value", ratio), ErrorCode::InvalidArgument,
				"Owner.Value must be a finite number", "/Value");
			CheckError(infiniteReader.Read("Value", count), ErrorCode::InvalidArgument,
				"Owner.Value must be an integer, not inf", "/Value");
		}

		TEST_CASE(
			"JSONObjectReader: the canonical text of every float reads back bit-exactly, the range limits included")
		{
			// Core.md §4 invariant 2 through the envelope reader: the writer gives ±FLT_MAX as 3.4028235e+38, which
			// reads back as a double just above FLT_MAX and still rounds to it
			constexpr float Max = std::numeric_limits<float>::max();
			constexpr float Lowest = std::numeric_limits<float>::lowest();
			constexpr double Infinity = std::numeric_limits<double>::infinity();
			JSON values = JSON::object();
			values["Max"] = static_cast<double>(Max);
			values["Lowest"] = static_cast<double>(Lowest);
			values["Tenth"] = static_cast<double>(0.1f);
			values["Tiny"] = static_cast<double>(std::numeric_limits<float>::denorm_min());
			values["Big"] = 1e39;
			const Result<std::string> written = WriteJSON(values);
			REQUIRE_MESSAGE(written.IsOk(), written.GetError().ToString());
			CHECK(written.GetValue()
				== "{\n\t\"Big\": 1e+39,\n\t\"Lowest\": -3.4028235e+38,\n\t\"Max\": 3.4028235e+38,\n\t\"Tenth\": 0.1,\n"
				   "\t\"Tiny\": 1e-45\n}\n");
			const JSON parsed = Parse(written.GetValue());
			JSONObjectReader reader(parsed, "", "Owner", ErrorCode::ParseError);

			// The bits read, or nullopt after a failed check: it never throws, so a CHECK may compare it
			const auto readBits = [&reader](
									  std::string_view key, double minimum, double maximum) -> std::optional<uint32_t> {
				float value = 0.0f;
				const Result<void> read = reader.Read(key, value, minimum, maximum);
				if (!read.IsOk())
				{
					FAIL_CHECK(read.GetError().ToString());
					return std::nullopt;
				}
				return std::bit_cast<uint32_t>(value);
			};
			float value = 0.0f;
			for (const auto& [key, expected] : { std::pair<std::string_view, float>{ "Max", Max },
					 std::pair<std::string_view, float>{ "Lowest", Lowest },
					 std::pair<std::string_view, float>{ "Tenth", 0.1f },
					 std::pair<std::string_view, float>{ "Tiny", std::numeric_limits<float>::denorm_min() } })
			{
				CAPTURE(key);
				REQUIRE(reader.Read(key, value).IsOk());
				CHECK(std::bit_cast<uint32_t>(value) == std::bit_cast<uint32_t>(expected));
				CHECK(readBits(key, -Infinity, Infinity) == std::bit_cast<uint32_t>(expected));
				CHECK(readBits(key, Lowest, Max) == std::bit_cast<uint32_t>(expected));
			}

			// Bounds are judged after rounding to float32, as the reflected reader judges a Range: the text 0.1 of the
			// float 0.1f meets the bound 0.1f, and the text of FLT_MAX the bound FLT_MAX
			CHECK(readBits("Tenth", 0.1f, 1.0) == std::bit_cast<uint32_t>(0.1f));
			CHECK(readBits("Tenth", 0.0, 0.1f) == std::bit_cast<uint32_t>(0.1f));
			CHECK(readBits("Max", 1.0, Max) == std::bit_cast<uint32_t>(Max));
			CHECK(readBits("Lowest", Lowest, -1.0) == std::bit_cast<uint32_t>(Lowest));

			// Out of bounds: both bounds when both are finite, else the side that failed
			value = 2.0f;
			CheckError(reader.Read("Tenth", value, 0.2, 1.0), ErrorCode::ParseError,
				"Owner.Tenth must be in 0.2–1, not 0.1", "/Tenth");
			CheckError(reader.Read("Tenth", value, 0.5, Infinity), ErrorCode::ParseError,
				"Owner.Tenth must be at least 0.5, not 0.1", "/Tenth");
			CheckError(reader.Read("Max", value, -Infinity, 1.0), ErrorCode::ParseError,
				"Owner.Max must be at most 1, not 3.4028235e+38", "/Max");
			CheckError(reader.Read("Tenth", value, 1e39, Infinity), ErrorCode::ParseError,
				"Owner.Tenth must be at least 1e+39, not 0.1", "/Tenth");
			CHECK(value == 2.0f);

			// Beyond the float range fails with every overload
			CheckError(reader.Read("Big", value), ErrorCode::ParseError,
				"Owner.Big must be within the float range, not 1e+39", "/Big");
			CheckError(reader.Read("Big", value, -Infinity, Infinity), ErrorCode::ParseError,
				"Owner.Big must be within the float range, not 1e+39", "/Big");
			const JSON beyond = Parse(R"({"Above": 3.4028236e38, "Below": -3.4028236e38})");
			JSONObjectReader beyondReader(beyond, "", "Owner", ErrorCode::InvalidArgument);
			CheckError(beyondReader.Read("Above", value), ErrorCode::InvalidArgument,
				"Owner.Above must be within the float range, not 3.4028236e+38", "/Above");
			CheckError(beyondReader.Read("Below", value, Lowest, Max), ErrorCode::InvalidArgument,
				"Owner.Below must be within the float range, not -3.4028236e+38", "/Below");
			CHECK(value == 2.0f);
		}

		TEST_CASE("JSONObjectReader: colors accept arrays and hex strings")
		{
			const JSON object = Parse(R"({"Array3": [0.5, 0.25, 1], "Hex": "#FF8000", "Lower": "#ff8000",
				"Alpha": "#FF800080", "Array4": [0, 0, 0, 0.5], "TooBig": [1, 2, 0], "Short": [1, 0], "Bad": "#GG0000",
				"Word": "red", "Number": 3})");
			JSONObjectReader reader(object, "", "Light", ErrorCode::ParseError);

			glm::vec3 color3 = { 0.0f, 0.0f, 0.0f };
			CHECK(reader.ReadColor("Array3", color3).IsOk());
			CHECK(color3 == glm::vec3(0.5f, 0.25f, 1.0f));
			CHECK(reader.ReadColor("Hex", color3).IsOk());
			CHECK(color3 == glm::vec3(1.0f, 128.0f / 255.0f, 0.0f));
			color3 = {};
			CHECK(reader.ReadColor("Lower", color3).IsOk());
			CHECK(color3 == glm::vec3(1.0f, 128.0f / 255.0f, 0.0f));

			glm::vec4 color4 = { 0.0f, 0.0f, 0.0f, 0.0f };
			CHECK(reader.ReadColor("Hex", color4).IsOk());
			CHECK(color4 == glm::vec4(1.0f, 128.0f / 255.0f, 0.0f, 1.0f));
			CHECK(reader.ReadColor("Alpha", color4).IsOk());
			CHECK(color4 == glm::vec4(1.0f, 128.0f / 255.0f, 0.0f, 128.0f / 255.0f));
			CHECK(reader.ReadColor("Array4", color4).IsOk());
			CHECK(color4 == glm::vec4(0.0f, 0.0f, 0.0f, 0.5f));

			// Failures point at the member or the offending element and leave the color unchanged
			color3 = { 0.1f, 0.2f, 0.3f };
			CheckError(reader.ReadColor("TooBig", color3), ErrorCode::ParseError,
				"Light.TooBig[1] must be in 0–1, not 2", "/TooBig/1");
			CheckError(reader.ReadColor("Short", color3), ErrorCode::ParseError,
				"Light.Short must have 3 elements, not 2", "/Short");
			CheckError(reader.ReadColor("Alpha", color3), ErrorCode::ParseError,
				"Light.Alpha must be an array of 3 numbers in 0–1 or \"#RRGGBB\", not '#FF800080'", "/Alpha");
			CheckError(reader.ReadColor("Bad", color3), ErrorCode::ParseError,
				"Light.Bad must be an array of 3 numbers in 0–1 or \"#RRGGBB\", not '#GG0000'", "/Bad");
			CheckError(reader.ReadColor("Word", color4), ErrorCode::ParseError,
				"Light.Word must be an array of 4 numbers in 0–1, \"#RRGGBB\" or \"#RRGGBBAA\", not 'red'", "/Word");
			CheckError(reader.ReadColor("Number", color4), ErrorCode::ParseError,
				"Light.Number must be an array of 4 numbers in 0–1, \"#RRGGBB\" or \"#RRGGBBAA\", not an integer",
				"/Number");
			CheckError(reader.ReadColor("Array3", color4), ErrorCode::ParseError,
				"Light.Array3 must have 4 elements, not 3", "/Array3");
			CHECK(color3 == glm::vec3(0.1f, 0.2f, 0.3f));

			// A long string is quoted by its first 64 bytes
			const JSON longColor = { { "Long", "#" + std::string(300, '0') } };
			JSONObjectReader longReader(longColor, "", "Light", ErrorCode::ParseError);
			CheckError(longReader.ReadColor("Long", color3), ErrorCode::ParseError,
				"Light.Long must be an array of 3 numbers in 0–1 or \"#RRGGBB\", not '#" + std::string(63, '0')
					+ "...'",
				"/Long");
		}

		TEST_CASE("JSONObjectReader: Require, Take and a value that is not an object")
		{
			const JSON object = Parse(R"({"Child": {"A": 1}, "List": [1, 2]})");
			JSONObjectReader reader(object, "/Entities/0", "Entity", ErrorCode::ParseError);
			CheckError(reader.Require("ID"), ErrorCode::ParseError, "Entity needs 'ID'", "/Entities/0/ID");
			const JSON* child = reader.Take("Child");
			REQUIRE(child != nullptr);
			CHECK((*child)["A"].get<int>() == 1);
			CHECK(reader.Require("List").IsOk());
			CHECK(reader.Finish().IsOk());

			// Every read of a value that is not an object fails, and Take returns nullptr
			const JSON array = Parse("[1, 2]");
			JSONObjectReader arrayReader(array, "/Settings", "Settings", ErrorCode::InvalidArgument);
			bool flag = false;
			glm::vec3 color = {};
			CheckError(
				arrayReader.Read("Flag", flag), ErrorCode::InvalidArgument, "Settings must be an object", "/Settings");
			CheckError(arrayReader.ReadColor("Color", color), ErrorCode::InvalidArgument, "Settings must be an object",
				"/Settings");
			CheckError(
				arrayReader.Require("ID"), ErrorCode::InvalidArgument, "Settings must be an object", "/Settings");
			CHECK(arrayReader.Take("Flag") == nullptr);
			CheckError(arrayReader.Finish(), ErrorCode::InvalidArgument, "Settings must be an object", "/Settings");
		}

		TEST_CASE("FindClosestName: the closest name within distance 2, ties to the earlier candidate")
		{
			const std::array<std::string_view, 4> fields = { "Translation", "Rotation", "Scale", "Position" };
			CHECK(FindClosest("Postion", fields) == "Position");  // A deletion
			CHECK(FindClosest("Rotaiton", fields) == "Rotation"); // A transposition counts once (OSA)
			CHECK(FindClosest("SCALE", fields) == "Scale");       // ASCII case is ignored
			CHECK(FindClosest("Scael", fields) == "Scale");
			CHECK(FindClosest("Translatoin", fields) == "Translation");
			CHECK(FindClosest("Size", fields) == std::nullopt); // Distance 3 and more
			CHECK(FindClosest("", fields) == std::nullopt);
			CHECK(FindClosest("Scale", std::span<const std::string_view>()) == std::nullopt);

			const std::array<std::string_view, 3> animals = { "Bat", "Hat", "Cat" };
			CHECK(FindClosest("Rat", animals) == "Bat"); // Ties go to the earlier candidate
			CHECK(FindClosest("cat", animals) == "Cat"); // Distance 0 wins

			// Distances count code points, not bytes: "é" for "e" is one substitution
			const std::array<std::string_view, 1> accented = { "Ch\xC3\xA2teau" };
			CHECK(FindClosest("Chateau", accented) == "Ch\xC3\xA2teau");
			CHECK(FindClosest("Chteau", accented) == "Ch\xC3\xA2teau");
		}
	}

}
