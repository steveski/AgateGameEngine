#include "oxpch.h"

#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Migrations.h"
#include "Onyx/Core/Reflection.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Support/JSONSchemaValidator.h"
#include "Unit/Support/ChildProcess.h"

#include <doctest/doctest.h>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		enum class SchemaTestMode : uint8_t
		{
			Off = 0,
			Low,
			High
		};

		// The element of a struct list
		struct SchemaTestPoint
		{
			glm::vec2 Position = { 0.0f, 0.0f };
			std::string Name = "Point";
		};

		// One field of every FieldKind, Optional ones included, with a Required field and a cross-field rule, so every
		// form of schema that GenerateJSONSchema emits meets the validator
		struct SchemaTestRecord
		{
			bool Enabled = true;
			float Weight = 1.0f;
			int32_t Count = 0;
			int64_t Score = 0;
			uint32_t Layer = 1;
			uint64_t Seed = 0;
			glm::vec2 Size = { 1.0f, 1.0f };
			glm::vec3 Offset = { 0.0f, 0.0f, 0.0f };
			glm::vec4 Weights = { 0.0f, 0.0f, 0.0f, 0.0f };
			glm::bvec3 LockAxes = { false, false, false };
			glm::vec3 Color = { 1.0f, 1.0f, 1.0f };
			glm::vec4 Tint = { 1.0f, 1.0f, 1.0f, 1.0f };
			std::string Label = "Record";
			std::vector<std::string> Tags = {};
			SchemaTestMode Mode = SchemaTestMode::Off;
			AssetHandle Mesh = {};
			std::vector<AssetHandle> Materials = {};
			UUID Target = {};
			std::vector<UUID> Followers = {};
			SchemaTestPoint Anchor = {};
			std::vector<SchemaTestPoint> Path = {};
			JSON Fields = JSON::object();
			JSON Payload = {};
			std::optional<float> Speed = {};
			std::optional<SchemaTestMode> NextMode = {};
			std::optional<std::string> Note = {};
			std::optional<glm::vec3> Direction = {};
			std::string Source = "Input";
		};

	}

	template<>
	std::span<const std::string_view> GetEnumNames<SchemaTestMode>()
	{
		static constexpr std::array<std::string_view, 3> Names = { "Off", "Low", "High" };
		return Names;
	}

	template<>
	void DescribeType(TypeBuilder<SchemaTestPoint>& type)
	{
		type.Name("SchemaTestPoint").Documentation("A named point of a test path.");
		type.Field("Position", &SchemaTestPoint::Position, "Position in the plane.").Units("m");
		type.Field("Name", &SchemaTestPoint::Name, "Name of the point.").Length(1, 16);
	}

	template<>
	void DescribeType(TypeBuilder<SchemaTestRecord>& type)
	{
		type.Name("SchemaTestRecord").Documentation("A test record with one field of every field kind.");
		type.Field("Enabled", &SchemaTestRecord::Enabled, "Takes part in the test.");
		type.Field("Weight", &SchemaTestRecord::Weight, "Weight of the record.")
			.Units("kg")
			.Range(0.0, 100.0)
			.MinimumExclusive();
		type.Field("Count", &SchemaTestRecord::Count, "Number of uses.").Range(0.0, 10.0);
		type.Field("Score", &SchemaTestRecord::Score, "Score so far.");
		type.Field("Layer", &SchemaTestRecord::Layer, "Layer index.");
		type.Field("Seed", &SchemaTestRecord::Seed, "Random seed.");
		type.Field("Size", &SchemaTestRecord::Size, "Width and height.").Units("m").Range(0.0, 1000.0);
		type.Field("Offset", &SchemaTestRecord::Offset, "Offset from the origin.").Units("m");
		type.Field("Weights", &SchemaTestRecord::Weights, "Blend weights.").Range(-1.0, 1.0);
		type.Field("LockAxes", &SchemaTestRecord::LockAxes, "Axes that do not move.");
		type.Field("Color", &SchemaTestRecord::Color, "Base color.").Color();
		type.Field("Tint", &SchemaTestRecord::Tint, "Tint with linear alpha.").Color();
		type.Field("Label", &SchemaTestRecord::Label, "Display label.").Length(1, 16);
		type.Field("Tags", &SchemaTestRecord::Tags, "Distinct labels.").Length(1, 8).Count(0, 4).Unique();
		type.Field("Mode", &SchemaTestRecord::Mode, "Operating mode.");
		type.Field("Mesh", &SchemaTestRecord::Mesh, "Mesh to draw.").AssetType("Mesh");
		type.Field("Materials", &SchemaTestRecord::Materials, "Materials per submesh.")
			.AssetType("Material")
			.Count(0, 4)
			.Unique();
		type.Field("Target", &SchemaTestRecord::Target, "Entity to follow.");
		type.Field("Followers", &SchemaTestRecord::Followers, "Entities that follow this one.").Unique();
		type.Field("Anchor", &SchemaTestRecord::Anchor, "Point the record hangs from.");
		type.Field("Path", &SchemaTestRecord::Path, "Points to visit.").Count(0, 8).Unique();
		type.Field("Fields", &SchemaTestRecord::Fields, "Values by name.");
		type.Field("Payload", &SchemaTestRecord::Payload, "Any JSON value.");
		type.Field("Speed", &SchemaTestRecord::Speed, "New speed.").Units("m/s").Range(0.0, 50.0);
		type.Field("NextMode", &SchemaTestRecord::NextMode, "Mode to switch to.");
		type.Field("Note", &SchemaTestRecord::Note, "A remark.").Length(1, 32);
		type.Field("Direction", &SchemaTestRecord::Direction, "Direction to face.");
		type.Field("Source", &SchemaTestRecord::Source, "Where the record comes from.").Length(1, 64).Required();
		type.Constraint("Size.y must not exceed Size.x.", { "Size" },
			[](const SchemaTestRecord& record) { return record.Size.y <= record.Size.x; });
	}

}

namespace Onyx::Testing {

	namespace {

		// The JSON of text, which must parse. It REQUIREs, so a case calls it as a statement, never inside a CHECK
		// (Design/Testing.md §3, S4).
		JSON ParseText(std::string_view text)
		{
			Result<JSON> parsed = ParseJSON(text);
			REQUIRE_MESSAGE(parsed.IsOk(), DescribeError(parsed));
			return std::move(parsed).GetValue();
		}

		// What the canonical text of value parses to: the value as a file or an agent sees it. A statement (S4).
		JSON ReparseCanonicalText(const JSON& value)
		{
			const Result<std::string> text = WriteJSON(value);
			REQUIRE_MESSAGE(text.IsOk(), DescribeError(text));
			return ParseText(text.GetValue());
		}

		// The validator of schema, which must stay inside the subset. A statement (S4).
		JSONSchemaValidator CreateValidator(JSON schema)
		{
			Result<JSONSchemaValidator> created = JSONSchemaValidator::Create(std::move(schema));
			REQUIRE_MESSAGE(created.IsOk(), DescribeError(created));
			return std::move(created).GetValue();
		}

		// "[<instance pointer>] [<schema pointer>]" per violation, one per line, so a failed CHECK shows every
		// location; never throws
		std::string ListLocations(const std::vector<JSONSchemaViolation>& violations)
		{
			std::string text;
			for (const JSONSchemaViolation& violation : violations)
				text += fmt::format("[{}] [{}]\n", violation.InstancePointer, violation.SchemaPointer);
			return text;
		}

		// "<index>: [<instance pointer>] [<schema pointer>]" for each violation of each value; never throws
		std::string ListLocationsOfEach(const JSONSchemaValidator& validator, const std::vector<JSON>& values)
		{
			std::string text;
			for (size_t index = 0; index < values.size(); ++index)
			{
				for (const JSONSchemaViolation& violation : validator.Validate(values[index]))
					text += fmt::format("{}: [{}] [{}]\n", index, violation.InstancePointer, violation.SchemaPointer);
			}
			return text;
		}

		// "Ok" when schema stays inside the subset, else "<Code> [<pointer>]" of the first problem; never throws
		std::string DescribeCreation(const JSON& schema)
		{
			const Result<JSONSchemaValidator> created = JSONSchemaValidator::Create(schema);
			if (created.IsOk())
				return "Ok";
			return fmt::format("{} [{}]", GetErrorCodeName(created.GetError().Code), created.GetError().Pointer);
		}

		// A record whose every field differs from its default, the Optional ones set, all of it valid
		SchemaTestRecord MakeFullRecord()
		{
			SchemaTestRecord record;
			record.Enabled = false;
			record.Weight = 0.5f;
			record.Count = 10;
			record.Score = -9007199254740991;
			record.Layer = std::numeric_limits<uint32_t>::max();
			record.Seed = 9007199254740991;
			record.Size = { 4.0f, 2.0f };
			record.Offset = { 1.5f, -2.25f, 3.0f };
			record.Weights = { -1.0f, 0.25f, 0.5f, 1.0f };
			record.LockAxes = { true, false, true };
			record.Color = { 0.25f, 0.5f, 1.0f };
			record.Tint = { 0.5f, 0.5f, 0.5f, 0.75f };
			record.Label = "Grüße ✓";
			record.Tags = { "a", "Grüße" };
			record.Mode = SchemaTestMode::High;
			record.Mesh = AssetHandle(0x1234abcd);
			record.Materials = { AssetHandle(1), AssetHandle(2) };
			record.Target = UUID(0xabcdef);
			record.Followers = { UUID(3), UUID(4) };
			record.Anchor = SchemaTestPoint{ .Position = { 1.0f, 2.0f }, .Name = "Top" };
			record.Path = { SchemaTestPoint{ .Position = { 0.0f, 1.0f }, .Name = "A" },
				SchemaTestPoint{ .Position = { 1.0f, 0.0f }, .Name = "B" } };
			record.Fields["Lives"] = 3;
			record.Fields["Name"] = "Hero";
			record.Payload = JSON::array({ 1, "two", JSON::object() });
			record.Speed = 12.5f;
			record.NextMode = SchemaTestMode::Low;
			record.Note = "Checked";
			record.Direction = glm::vec3(0.0f, 1.0f, 0.0f);
			record.Source = "Import";
			return record;
		}

	}

	TEST_SUITE("Support")
	{
		TEST_CASE("JSONSchemaValidator: type accepts the JSON types it names and counts integral numbers as integers")
		{
			// null, a boolean, a signed, an unsigned and a floating-point integer, a fraction, a string, an array, an
			// object
			const std::vector<JSON> values = { JSON(nullptr), JSON(true), JSON(int64_t{ -3 }), JSON(uint64_t{ 3 }),
				JSON(2.0), JSON(2.5), JSON("text"), JSON::array({ 1, 2 }), JSON::object() };
			const std::vector<std::pair<std::string, std::array<bool, 9>>> accepted = {
				{ "null", { true, false, false, false, false, false, false, false, false } },
				{ "boolean", { false, true, false, false, false, false, false, false, false } },
				{ "integer", { false, false, true, true, true, false, false, false, false } },
				{ "number", { false, false, true, true, true, true, false, false, false } },
				{ "string", { false, false, false, false, false, false, true, false, false } },
				{ "array", { false, false, false, false, false, false, false, true, false } },
				{ "object", { false, false, false, false, false, false, false, false, true } },
			};
			for (const auto& [name, accepts] : accepted)
			{
				CAPTURE(name);
				JSON schema = JSON::object();
				schema["type"] = name;
				const JSONSchemaValidator validator = CreateValidator(std::move(schema));
				std::string expected;
				for (size_t index = 0; index < values.size(); ++index)
				{
					if (!accepts[index])
						expected += fmt::format("{}: [] [/type]\n", index);
				}
				CHECK(ListLocationsOfEach(validator, values) == expected);
			}

			// An array of names accepts a value of any of them
			const JSONSchemaValidator optional = CreateValidator(ParseText(R"({"type": ["string", "null"]})"));
			CHECK(ListLocationsOfEach(optional, { JSON("text"), JSON(nullptr), JSON(3) }) == "2: [] [/type]\n");
			const std::vector<JSONSchemaViolation> violations = optional.Validate(JSON(3));
			REQUIRE(violations.size() == 1);
			CHECK(violations[0].Message == "3 is not a string or null");
			CHECK(violations[0].ToString() == "3 is not a string or null (at the root, keyword /type)");
		}

		TEST_CASE("JSONSchemaValidator: enum accepts exactly the values it lists, in any number representation")
		{
			JSON schema = JSON::object();
			schema["enum"] = JSON::array({ JSON("Low"), JSON(int64_t{ 1 }), JSON(9007199254740992.0), JSON(nullptr),
				JSON::array({ 1, "a" }), JSON{ { "A", true } } });
			const JSONSchemaValidator validator = CreateValidator(std::move(schema));

			// Equal values pass whatever their number representation, inside arrays and objects too. Other values fail,
			// among them 9007199254740993, which nlohmann's == would call equal to 9007199254740992.0 through its cast
			// to double.
			CHECK(ListLocationsOfEach(validator,
					  { JSON("Low"), JSON(uint64_t{ 1 }), JSON(1.0), JSON(uint64_t{ 9007199254740992 }), JSON(nullptr),
						  JSON::array({ 1.0, "a" }), JSON{ { "A", true } }, JSON("low"),
						  JSON(uint64_t{ 9007199254740993 }), JSON(2), JSON::array({ 1 }), JSON{ { "A", false } },
						  JSON(false) })
				== "7: [] [/enum]\n8: [] [/enum]\n9: [] [/enum]\n10: [] [/enum]\n11: [] [/enum]\n12: [] [/enum]\n");

			const JSONSchemaValidator levels = CreateValidator(ParseText(R"({"enum": ["Low", "Normal", "High"]})"));
			const std::vector<JSONSchemaViolation> violations = levels.Validate(JSON("Medium"));
			REQUIRE(violations.size() == 1);
			CHECK(violations[0].Message == R"("Medium" is not one of the enum values "Low", "Normal" or "High")");
		}

		TEST_CASE("JSONSchemaValidator: minimum, exclusiveMinimum and maximum compare exact numeric values")
		{
			// Each bound passes in every number representation, while beyond it fails; the keywords judge numbers only
			const JSONSchemaValidator range = CreateValidator(ParseText(R"({"minimum": 0, "maximum": 10})"));
			CHECK(ListLocationsOfEach(range,
					  { JSON(int64_t{ 0 }), JSON(-0.0), JSON(uint64_t{ 10 }), JSON(10.0), JSON(5.5),
						  JSON(int64_t{ -1 }), JSON(-0.5), JSON(10.5), JSON(uint64_t{ 11 }), JSON("text"),
						  JSON(nullptr), JSON::array({ -1 }) })
				== "5: [] [/minimum]\n6: [] [/minimum]\n7: [] [/maximum]\n8: [] [/maximum]\n");
			const std::vector<JSONSchemaViolation> below = range.Validate(JSON(int64_t{ -1 }));
			REQUIRE(below.size() == 1);
			CHECK(below[0].Message == "-1 is below the minimum 0");
			const std::vector<JSONSchemaViolation> above = range.Validate(JSON(10.5));
			REQUIRE(above.size() == 1);
			CHECK(above[0].Message == "10.5 is above the maximum 10");

			// exclusiveMinimum rejects its bound, -0 included, and accepts any number above it as written: 1e-50
			// passes, although the reader, which rounds to float32 first, reads it as 0 (Arch D39, KI-2.2-1)
			const JSONSchemaValidator positive = CreateValidator(ParseText(R"({"exclusiveMinimum": 0})"));
			CHECK(ListLocationsOfEach(positive, { JSON(0), JSON(-0.0), JSON(1e-50), JSON(uint64_t{ 1 }), JSON(-1e-50) })
				== "0: [] [/exclusiveMinimum]\n1: [] [/exclusiveMinimum]\n4: [] [/exclusiveMinimum]\n");
			const std::vector<JSONSchemaViolation> atBound = positive.Validate(JSON(0));
			REQUIRE(atBound.size() == 1);
			CHECK(atBound[0].Message == "0 is not above the exclusive minimum 0");

			// Exact across representations: 9007199254740993 lies above the maximum 9007199254740992.0, to which a cast
			// to double would round it, and 18446744073709551615 above the maximum -1, to which a cast to int64 would
			// wrap it
			JSON doubleBound = JSON::object();
			doubleBound["maximum"] = 9007199254740992.0;
			const JSONSchemaValidator belowDouble = CreateValidator(std::move(doubleBound));
			CHECK(ListLocationsOfEach(
					  belowDouble, { JSON(uint64_t{ 9007199254740992 }), JSON(uint64_t{ 9007199254740993 }) })
				== "1: [] [/maximum]\n");
			JSON negativeBound = JSON::object();
			negativeBound["maximum"] = int64_t{ -1 };
			const JSONSchemaValidator belowNegative = CreateValidator(std::move(negativeBound));
			CHECK(
				ListLocationsOfEach(belowNegative, { JSON(int64_t{ -1 }), JSON(std::numeric_limits<uint64_t>::max()) })
				== "1: [] [/maximum]\n");
		}

		TEST_CASE("JSONSchemaValidator: minLength and maxLength count code points")
		{
			// "Grüße ✓" has 7 code points in 11 bytes and an emoji 1 code point in 4 bytes; the keywords judge strings
			// only
			REQUIRE(std::string_view("Grüße ✓").size() == 11);
			const JSONSchemaValidator validator = CreateValidator(ParseText(R"({"minLength": 2, "maxLength": 7})"));
			CHECK(ListLocationsOfEach(validator,
					  { JSON("ab"), JSON("Grüße ✓"), JSON("😀😀"), JSON("a"), JSON("Grüße ✓!"), JSON(""),
						  JSON(12345678), JSON::array({ "a" }) })
				== "3: [] [/minLength]\n4: [] [/maxLength]\n5: [] [/minLength]\n");
			const std::vector<JSONSchemaViolation> shorter = validator.Validate(JSON("a"));
			REQUIRE(shorter.size() == 1);
			CHECK(shorter[0].Message == R"("a" has 1 code point, fewer than the minLength 2)");
			const std::vector<JSONSchemaViolation> longer = validator.Validate(JSON("Grüße ✓!"));
			REQUIRE(longer.size() == 1);
			CHECK(longer[0].Message == R"("Grüße ✓!" has 8 code points, more than the maxLength 7)");

			// A byte count would refuse a single emoji under maxLength 1
			const JSONSchemaValidator single = CreateValidator(ParseText(R"({"maxLength": 1})"));
			CHECK(ListLocationsOfEach(single, { JSON("😀"), JSON("😀😀") }) == "1: [] [/maxLength]\n");
		}

		TEST_CASE("JSONSchemaValidator: minItems, maxItems and items check arrays element by element")
		{
			const JSONSchemaValidator validator = CreateValidator(ParseText(
				R"({"type": "array", "minItems": 1, "maxItems": 3, "items": {"type": "integer", "minimum": 0}})"));
			const JSON valid = ParseText("[1, 2, 3]");
			CHECK(validator.Validate(valid).empty());
			// The array's own keywords first, then each element in order at its index
			const JSON invalid = ParseText(R"([1, -1, "x", 2.5])");
			const std::vector<JSONSchemaViolation> violations = validator.Validate(invalid);
			CHECK(ListLocations(violations)
				== "[] [/maxItems]\n[/1] [/items/minimum]\n[/2] [/items/type]\n[/3] [/items/type]\n");
			REQUIRE(violations.size() == 4);
			CHECK(violations[0].Message == "The array has 4 items, more than the maxItems 3");
			CHECK(violations[2].Message == R"("x" is not an integer)");
			const std::vector<JSONSchemaViolation> empty = validator.Validate(JSON::array());
			REQUIRE(empty.size() == 1);
			CHECK(empty[0].SchemaPointer == "/minItems");
			CHECK(empty[0].Message == "The array has 0 items, fewer than the minItems 1");

			// The array keywords judge arrays only
			const JSONSchemaValidator untyped =
				CreateValidator(ParseText(R"({"minItems": 2, "items": {"type": "string"}})"));
			CHECK(ListLocationsOfEach(untyped, { JSON("x"), JSON::object(), JSON(3), JSON::array({ 1 }) })
				== "3: [] [/minItems]\n3: [/0] [/items/type]\n");
		}

		TEST_CASE("JSONSchemaValidator: uniqueItems finds 1, 1u and 1.0 equal but not 9007199254740993 and "
				  "9007199254740992.0")
		{
			// uniqueItems compares through Utils::CompareJSON, exactly (docs/Decisions.md Q-u)
			const JSONSchemaValidator validator = CreateValidator(ParseText(R"({"uniqueItems": true})"));

			// 1, 1u and 1.0 are one number in nlohmann's three representations: the second and third repeat the first
			const JSON ones = JSON::array({ JSON(int64_t{ 1 }), JSON(uint64_t{ 1 }), JSON(1.0) });
			REQUIRE(ones[0].is_number_integer());
			REQUIRE_FALSE(ones[0].is_number_unsigned());
			REQUIRE(ones[1].is_number_unsigned());
			REQUIRE(ones[2].is_number_float());
			const std::vector<JSONSchemaViolation> repeats = validator.Validate(ones);
			CHECK(ListLocations(repeats) == "[/1] [/uniqueItems]\n[/2] [/uniqueItems]\n");
			REQUIRE(repeats.size() == 2);
			CHECK(repeats[0].Message == "Item 1 equals item 0, and uniqueItems is true");
			CHECK(repeats[1].Message == "Item 2 equals item 0, and uniqueItems is true");

			// 9007199254740993 (2^53 + 1) and 9007199254740992.0 (2^53) differ, although nlohmann's == casts the first
			// to the double 2^53 and calls them equal; so do 18446744073709551615 and -1, which its == casts to one
			// int64
			const JSON nearby = JSON::array({ JSON(uint64_t{ 9007199254740993 }), JSON(9007199254740992.0) });
			REQUIRE(nearby[0].is_number_unsigned());
			REQUIRE(nearby[1].is_number_float());
			CHECK(ListLocations(validator.Validate(nearby)).empty());
			const JSON extremes = JSON::array({ JSON(std::numeric_limits<uint64_t>::max()), JSON(int64_t{ -1 }) });
			CHECK(ListLocations(validator.Validate(extremes)).empty());

			// -0 equals 0, and containers are equal when their elements and members are, in any representation
			const JSON nested = JSON::array({ JSON(0), JSON(-0.0), JSON::array({ 1, JSON{ { "A", 2 } } }),
				JSON::array({ 1.0, JSON{ { "A", 2.0 } } }), JSON::array({ 1, JSON{ { "A", 3 } } }) });
			CHECK(ListLocations(validator.Validate(nested)) == "[/1] [/uniqueItems]\n[/3] [/uniqueItems]\n");

			// uniqueItems false judges nothing, and uniqueItems judges arrays only
			const JSONSchemaValidator repeatable = CreateValidator(ParseText(R"({"uniqueItems": false})"));
			CHECK(ListLocations(repeatable.Validate(ones)).empty());
			CHECK(ListLocationsOfEach(validator, { JSON("aa"), JSON{ { "A", 1 }, { "B", 1 } } }).empty());
		}

		TEST_CASE("JSONSchemaValidator: properties, required and additionalProperties check objects member by member")
		{
			const JSONSchemaValidator validator = CreateValidator(ParseText(R"({
				"type": "object",
				"additionalProperties": false,
				"required": ["Name", "Size"],
				"properties": {
					"Name": {"type": "string", "minLength": 1},
					"Size": {"type": "integer"},
					"a/b~c": {"type": "boolean"}
				}
			})"));
			const JSON valid = ParseText(R"({"Name": "Box", "Size": 2, "a/b~c": true})");
			CHECK(validator.Validate(valid).empty());

			// required reports at the object and points at the missing name. Then each member, in key order, meets its
			// properties schema or additionalProperties; pointers escape '/' as ~1 and '~' as ~0 (RFC 6901).
			const JSON invalid = ParseText(R"({"Name": "", "Extra": 1, "a/b~c": "yes"})");
			const std::vector<JSONSchemaViolation> violations = validator.Validate(invalid);
			CHECK(ListLocations(violations)
				== "[] [/required/1]\n[/Extra] [/additionalProperties]\n[/Name] [/properties/Name/minLength]\n"
				   "[/a~1b~0c] [/properties/a~1b~0c/type]\n");
			REQUIRE(violations.size() == 4);
			CHECK(violations[0].ToString()
				== "The object lacks the required property 'Size' (at the root, keyword /required/1)");
			CHECK(violations[1].Message
				== "The property 'Extra' is not in properties, and additionalProperties is false");

			// additionalProperties true, like its absence, lets other members pass, and the object keywords judge
			// objects only
			const JSONSchemaValidator open = CreateValidator(ParseText(
				R"({"additionalProperties": true, "required": ["A"], "properties": {"A": {"type": "integer"}}})"));
			const JSONSchemaValidator unstated =
				CreateValidator(ParseText(R"({"required": ["A"], "properties": {"A": {"type": "integer"}}})"));
			const JSON extra = ParseText(R"({"A": 1, "B": "x"})");
			CHECK(open.Validate(extra).empty());
			CHECK(unstated.Validate(extra).empty());
			CHECK(ListLocationsOfEach(unstated, { JSON("A"), JSON::array({ 1 }), JSON(nullptr), JSON::object() })
				== "3: [] [/required/0]\n");
		}

		TEST_CASE("JSONSchemaValidator: description and default never fail a value")
		{
			// They annotate: a default that breaks its own schema still creates a validator, and neither keyword fails
			// a value
			const JSONSchemaValidator validator =
				CreateValidator(ParseText(R"({"type": "string", "description": "A label.", "default": 3})"));
			CHECK(ListLocationsOfEach(validator, { JSON("x"), JSON(3) }) == "1: [] [/type]\n");

			// The empty schema accepts every value
			const JSONSchemaValidator anything = CreateValidator(JSON::object());
			CHECK(ListLocationsOfEach(anything,
				{ JSON(nullptr), JSON(false), JSON(1), JSON(1.5), JSON("a"), JSON::array({ 1 }), JSON::object() })
					.empty());
		}

		TEST_CASE("JSONSchemaValidator: every violation of a nested value is reported at its pointer")
		{
			const JSONSchemaValidator validator = CreateValidator(ParseText(R"({
				"type": "object",
				"properties": {
					"Entities": {
						"type": "array",
						"items": {
							"type": "object",
							"additionalProperties": false,
							"properties": {
								"Mass": {"type": "number", "exclusiveMinimum": 0},
								"Name": {"type": "string", "maxLength": 4},
								"Tags": {"type": "array", "uniqueItems": true, "items": {"type": "string"}}
							}
						}
					}
				}
			})"));
			const JSON instance = ParseText(R"({"Entities": [
				{"Name": "Crate", "Mass": 0, "Tags": ["a", "b", "a"]},
				{"Name": "Rock", "Mass": 2},
				{"Mass": -1, "Tags": [1], "Size": 3}
			]})");
			const std::vector<JSONSchemaViolation> violations = validator.Validate(instance);
			CHECK(ListLocations(violations)
				== "[/Entities/0/Mass] [/properties/Entities/items/properties/Mass/exclusiveMinimum]\n"
				   "[/Entities/0/Name] [/properties/Entities/items/properties/Name/maxLength]\n"
				   "[/Entities/0/Tags/2] [/properties/Entities/items/properties/Tags/uniqueItems]\n"
				   "[/Entities/2/Mass] [/properties/Entities/items/properties/Mass/exclusiveMinimum]\n"
				   "[/Entities/2/Size] [/properties/Entities/items/additionalProperties]\n"
				   "[/Entities/2/Tags/0] [/properties/Entities/items/properties/Tags/items/type]\n");
			REQUIRE(violations.size() == 6);
			CHECK(violations[0].ToString()
				== "0 is not above the exclusive minimum 0 (at /Entities/0/Mass, keyword "
				   "/properties/Entities/items/properties/Mass/exclusiveMinimum)");
			CHECK(violations[1].Message == R"("Crate" has 5 code points, more than the maxLength 4)");
			CHECK(violations[2].Message == "Item 2 equals item 0, and uniqueItems is true");
			CHECK(violations[3].Message == "-1 is not above the exclusive minimum 0");
			CHECK(
				violations[4].Message == "The property 'Size' is not in properties, and additionalProperties is false");
			CHECK(violations[5].Message == "1 is not a string");
		}

		TEST_CASE("JSONSchemaValidator: a keyword outside the subset fails, wherever it appears")
		{
			// What JSON Schema has and the subset leaves out fails with Unsupported at its pointer into the schema,
			// also where no instance value would reach it
			const std::vector<std::pair<std::string, std::string>> cases = {
				{ R"({"pattern": "^A"})", "Unsupported [/pattern]" },
				{ R"({"$schema": "https://json-schema.org/draft/2020-12/schema"})", "Unsupported [/$schema]" },
				{ R"({"$defs": {}, "properties": {"A": {"$ref": "#/$defs/A"}}})", "Unsupported [/$defs]" },
				{ R"({"properties": {"A": {"$ref": "#/A"}}})", "Unsupported [/properties/A/$ref]" },
				{ R"({"items": {"oneOf": [{"type": "string"}]}})", "Unsupported [/items/oneOf]" },
				{ R"({"properties": {"A": {"properties": {"B": {"const": 1}}}}})",
					"Unsupported [/properties/A/properties/B/const]" },
				{ R"({"allOf": [], "anyOf": [], "not": {}})", "Unsupported [/allOf]" },
				{ R"({"type": "string", "format": "date"})", "Unsupported [/format]" },
				{ R"({"title": "A", "examples": [1]})", "Unsupported [/examples]" },
				{ R"({"type": "array", "prefixItems": [{"type": "string"}]})", "Unsupported [/prefixItems]" },
				// A boolean schema and a schema as additionalProperties are JSON Schema, but outside the subset
				{ "true", "Unsupported []" },
				{ R"({"properties": {"A": true}})", "Unsupported [/properties/A]" },
				{ R"({"items": false})", "Unsupported [/items]" },
				{ R"({"additionalProperties": {"type": "string"}})", "Unsupported [/additionalProperties]" },
			};
			for (const auto& [text, expected] : cases)
			{
				CAPTURE(text);
				const JSON schema = ParseText(text);
				CHECK(DescribeCreation(schema) == expected);
			}

			// The first problem in key order, depth first, with the count of the others and the subset as the hint
			const Result<JSONSchemaValidator> created = JSONSchemaValidator::Create(
				ParseText(R"({"pattern": "x", "format": "date", "properties": {"A": {"const": 1}}})"));
			REQUIRE_FALSE(created.IsOk());
			const Error& error = created.GetError();
			CHECK(error.Code == ErrorCode::Unsupported);
			CHECK(error.Pointer == "/format");
			CHECK(error.Message == "The keyword 'format' is outside the Arch D39 subset (and 2 more)");
			CHECK(error.Hint
				== "The subset has the keywords type, properties, required, additionalProperties, enum, minimum, "
				   "maximum, exclusiveMinimum, items, minItems, maxItems, minLength, maxLength, uniqueItems, "
				   "description, default.");

			// All sixteen keywords of the subset together pass
			const JSON everyKeyword = ParseText(R"({
				"type": "object",
				"description": "Every keyword of the subset.",
				"additionalProperties": false,
				"required": ["List"],
				"properties": {
					"List": {"type": "array", "minItems": 0, "maxItems": 2, "uniqueItems": true, "default": [],
						"items": {"type": ["integer", "null"], "enum": [1, null], "minimum": 0,
							"exclusiveMinimum": -1, "maximum": 5}},
					"Text": {"type": "string", "minLength": 1, "maxLength": 4, "default": "Text"}
				}
			})");
			CHECK(DescribeCreation(everyKeyword) == "Ok");
		}

		TEST_CASE("JSONSchemaValidator: a subset keyword whose value has the wrong form fails")
		{
			const std::vector<std::pair<std::string, std::string>> cases = {
				{ R"("object")", "InvalidArgument []" },
				{ R"({"type": "int"})", "InvalidArgument [/type]" },
				{ R"({"type": 3})", "InvalidArgument [/type]" },
				{ R"({"type": []})", "InvalidArgument [/type]" },
				{ R"({"type": ["string", "string"]})", "InvalidArgument [/type/1]" },
				{ R"({"type": ["string", 1]})", "InvalidArgument [/type/1]" },
				{ R"({"properties": ["A"]})", "InvalidArgument [/properties]" },
				{ R"({"properties": {"A": 3}})", "InvalidArgument [/properties/A]" },
				{ R"({"required": "A"})", "InvalidArgument [/required]" },
				{ R"({"required": ["A", "A"]})", "InvalidArgument [/required/1]" },
				{ R"({"required": [1]})", "InvalidArgument [/required/0]" },
				{ R"({"additionalProperties": "no"})", "InvalidArgument [/additionalProperties]" },
				{ R"({"enum": "A"})", "InvalidArgument [/enum]" },
				{ R"({"enum": []})", "InvalidArgument [/enum]" },
				{ R"({"minimum": "0"})", "InvalidArgument [/minimum]" },
				{ R"({"maximum": null})", "InvalidArgument [/maximum]" },
				{ R"({"exclusiveMinimum": true})", "InvalidArgument [/exclusiveMinimum]" },
				{ R"({"items": [{"type": "string"}]})", "InvalidArgument [/items]" },
				{ R"({"minItems": -1})", "InvalidArgument [/minItems]" },
				{ R"({"maxItems": 1.5})", "InvalidArgument [/maxItems]" },
				{ R"({"minLength": "1"})", "InvalidArgument [/minLength]" },
				{ R"({"maxLength": true})", "InvalidArgument [/maxLength]" },
				{ R"({"uniqueItems": 1})", "InvalidArgument [/uniqueItems]" },
				{ R"({"description": 3})", "InvalidArgument [/description]" },
				// What JSON Schema allows passes: a count written as 2.0, fractional and large bounds, any default
				{ R"({"maxItems": 2.0, "minLength": 0, "minimum": -1.5, "maximum": 1e300, "default": {"A": [1]}})",
					"Ok" },
			};
			for (const auto& [text, expected] : cases)
			{
				CAPTURE(text);
				const JSON schema = ParseText(text);
				CHECK(DescribeCreation(schema) == expected);
			}

			// Bounds that only a JSON value built in C++ can hold are no JSON numbers
			JSON notANumber = JSON::object();
			notANumber["minimum"] = std::numeric_limits<double>::quiet_NaN();
			CHECK(DescribeCreation(notANumber) == "InvalidArgument [/minimum]");
			JSON infinite = JSON::object();
			infinite["maximum"] = std::numeric_limits<double>::infinity();
			CHECK(DescribeCreation(infinite) == "InvalidArgument [/maximum]");

			// Messages name the keyword, the form it takes and the value; type names its types in the hint
			const Result<JSONSchemaValidator> minimum = JSONSchemaValidator::Create(ParseText(R"({"minimum": "0"})"));
			REQUIRE_FALSE(minimum.IsOk());
			CHECK(minimum.GetError().Message == R"('minimum' must be a finite number, not "0")");
			const Result<JSONSchemaValidator> type = JSONSchemaValidator::Create(ParseText(R"({"type": "int"})"));
			REQUIRE_FALSE(type.IsOk());
			CHECK(type.GetError().Message == R"('type' names "int", which is no type of JSON Schema)");
			CHECK(type.GetError().Hint == "The type names are null, boolean, object, array, number, string, integer.");
		}

		TEST_CASE("JSONSchemaValidator: values that JSON text cannot hold are violations, whatever the schema")
		{
			// Only a JSON value built in C++ holds them. Each is reported once, without a keyword, and no keyword
			// judges it.
			JSON instance = JSON::object();
			instance["Speed"] = std::numeric_limits<double>::quiet_NaN();
			instance["Limits"] =
				JSON::array({ 1.0, std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity() });
			// A lead byte without its continuation byte, and a byte that starts no UTF-8 sequence
			instance["Label"] = std::string("\xC3\x28");
			instance["Fields"] = JSON::object();
			instance["Fields"][std::string("\xFF")] = 1;
			instance["Blob"] = JSON::binary(std::vector<uint8_t>{ 1, 2, 3 });
			instance["Gone"] = JSON(JSON::value_t::discarded);
			instance["Count"] = 2;
			const std::string expected = "[/Blob] []\n[/Fields] []\n[/Gone] []\n[/Label] []\n[/Limits/1] []\n"
										 "[/Limits/2] []\n[/Speed] []\n";

			const JSONSchemaValidator anything = CreateValidator(JSON::object());
			const std::vector<JSONSchemaViolation> violations = anything.Validate(instance);
			CHECK(ListLocations(violations) == expected);
			REQUIRE(violations.size() == 7);
			CHECK(violations[0].Message == "A binary value has no JSON text");
			CHECK(violations[1].Message == "A key of the object is not well-formed UTF-8, as JSON text must be");
			CHECK(violations[2].Message == "A discarded value has no JSON text");
			CHECK(violations[3].Message == "The string is not well-formed UTF-8, as JSON text must be");
			CHECK(violations[4].Message == "Infinity is not a JSON number, since JSON numbers are finite");
			CHECK(violations[5].Message == "-Infinity is not a JSON number, since JSON numbers are finite");
			CHECK(violations[6].ToString() == "NaN is not a JSON number, since JSON numbers are finite (at /Speed)");

			// Keywords that would judge these values add nothing
			const JSONSchemaValidator typed = CreateValidator(ParseText(R"({
				"type": "object",
				"properties": {
					"Speed": {"type": "number", "maximum": 1},
					"Limits": {"type": "array", "items": {"type": "number", "maximum": 1}},
					"Label": {"type": "string", "maxLength": 1},
					"Fields": {"type": "object", "additionalProperties": false},
					"Blob": {"type": "array"},
					"Gone": {"type": "null"},
					"Count": {"type": "integer"}
				}
			})"));
			CHECK(ListLocations(typed.Validate(instance)) == expected);
			CHECK(ListLocationsOfEach(typed, { JSON(std::numeric_limits<double>::quiet_NaN()) }) == "0: [] []\n");
		}

		TEST_CASE("JSONSchemaValidator: the generated schema of every field kind accepts what ToJSON writes and "
				  "reports the rest")
		{
			const TypeInfo& type = GetTypeInfo<SchemaTestRecord>();
			const JSONSchemaValidator validator = CreateValidator(GenerateJSONSchema(type));

			// The canonical text of the default record and of one that sets every field, as files and agents see them
			const SchemaTestRecord defaults = {};
			const JSON defaultJSON = ReparseCanonicalText(ToJSON(type, &defaults));
			CHECK(ListLocations(validator.Validate(defaultJSON)).empty());
			const SchemaTestRecord record = MakeFullRecord();
			const JSON recordJSON = ReparseCanonicalText(ToJSON(type, &record));
			CHECK(ListLocations(validator.Validate(recordJSON)).empty());
			CHECK(ValidateJSON(type, recordJSON).empty());

			// What the schema expresses fails at the value that breaks it
			JSON invalid = recordJSON;
			invalid.erase("Source");
			invalid["Weight"] = 0;
			invalid["NextMode"] = "Medium";
			invalid["Tags"] = JSON::array({ "a", "a" });
			invalid["Anchor"]["Position"] = JSON::array({ 1.0 });
			invalid["Mesh"] = 5;
			invalid["Extra"] = true;
			CHECK(ListLocations(validator.Validate(invalid))
				== "[] [/required/0]\n[/Anchor/Position] [/properties/Anchor/properties/Position/minItems]\n"
				   "[/Extra] [/additionalProperties]\n[/Mesh] [/properties/Mesh/type]\n"
				   "[/NextMode] [/properties/NextMode/enum]\n[/Tags/1] [/properties/Tags/uniqueItems]\n"
				   "[/Weight] [/properties/Weight/exclusiveMinimum]\n");

			// A document schema adds the envelope that ToDocument writes
			constexpr DocumentMigrations RecordMigrations = { .Type = "SchemaTestRecord" };
			const JSONSchemaValidator documentValidator =
				CreateValidator(GenerateDocumentSchema(type, RecordMigrations));
			const JSON document = ReparseCanonicalText(ToDocument(type, &record, RecordMigrations));
			CHECK(ListLocations(documentValidator.Validate(document)).empty());
			JSON otherEnvelope = document;
			otherEnvelope["FormatVersion"] = 2;
			otherEnvelope["Type"] = "Scene";
			CHECK(ListLocations(documentValidator.Validate(otherEnvelope))
				== "[/FormatVersion] [/properties/FormatVersion/maximum]\n[/Type] [/properties/Type/enum]\n");
			JSON unversioned = document;
			unversioned.erase("FormatVersion");
			CHECK(ListLocations(documentValidator.Validate(unversioned)) == "[] [/required/0]\n");
		}
	}

}
