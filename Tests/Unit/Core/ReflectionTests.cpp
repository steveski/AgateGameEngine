#include "oxpch.h"

#include "Onyx/Core/CoverageDump.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONReader.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Reflection.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Support/FixtureFile.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cmath>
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

		enum class TestShape : uint8_t
		{
			Box = 0,
			Sphere,
			Capsule
		};

		// A 4-byte enum: Enum fields read and write every enum width
		enum class TestPriority : int32_t
		{
			Low = 0,
			Normal,
			High
		};

		// Vec3 fields with suggestion-only synonyms, as Scene.md §3.1 gives Transform
		struct TestTransform
		{
			glm::vec3 Translation = { 0.0f, 0.0f, 0.0f };
			glm::vec3 Rotation = { 0.0f, 0.0f, 0.0f };
			glm::vec3 Scale = { 1.0f, 1.0f, 1.0f };

			bool operator==(const TestTransform& other) const = default;
		};

		// Every scalar and vector kind, with units, ranges, an exclusive minimum and a length
		struct TestBody
		{
			TestShape Shape = TestShape::Box;
			float Mass = 1.0f;
			float Friction = 0.5f;
			int32_t Priority = 0;
			int64_t Score = 0;
			uint32_t Layer = 1;
			uint64_t Seed = 0;
			bool Enabled = true;
			glm::vec2 Size = { 1.0f, 1.0f };
			glm::vec4 Weights = { 0.0f, 0.0f, 0.0f, 0.0f };
			glm::bvec3 LockAxes = { false, false, false };
			std::string Label = "Body";
			TestPriority Importance = TestPriority::Normal;

			bool operator==(const TestBody& other) const = default;
		};

		// A cross-field rule, as Camera's FarClip > NearClip
		struct TestCamera
		{
			float NearClip = 0.1f;
			float FarClip = 1000.0f;

			bool operator==(const TestCamera& other) const = default;
		};

		// Code-point lengths, a count and distinct elements, as Tag.Tags
		struct TestTags
		{
			std::vector<std::string> Tags = {};

			bool operator==(const TestTags& other) const = default;
		};

		// Asset and entity references and their lists
		struct TestReferences
		{
			AssetHandle Mesh = {};
			std::vector<AssetHandle> Materials = {};
			UUID Target = {};
			std::vector<UUID> Followers = {};

			bool operator==(const TestReferences& other) const = default;
		};

		// Colors, one with a Range narrower than 0-1
		struct TestColors
		{
			glm::vec3 Color = { 1.0f, 1.0f, 1.0f };
			glm::vec4 Tint = { 1.0f, 1.0f, 1.0f, 1.0f };
			glm::vec3 Emission = { 0.25f, 0.25f, 0.25f };

			bool operator==(const TestColors& other) const = default;
		};

		// Every kind that a std::optional may wrap
		struct TestOptionals
		{
			std::optional<float> Speed = {};
			std::optional<int32_t> Count = {};
			std::optional<std::string> Label = {};
			std::optional<glm::vec3> Direction = {};
			std::optional<TestShape> Shape = {};
			std::optional<bool> Visible = {};
			std::optional<AssetHandle> Icon = {};
			std::optional<UUID> Owner = {};
			std::optional<glm::vec4> Tint = {};

			bool operator==(const TestOptionals& other) const = default;
		};

		// A nested struct whose default differs from its type's, a struct list and both JSON kinds
		struct TestNested
		{
			TestTransform Transform = { .Translation = { 0.0f, 2.0f, 0.0f } };
			std::vector<TestTransform> Waypoints = {};
			JSON Fields = JSON::object();
			JSON Payload = {};

			bool operator==(const TestNested& other) const = default;
		};

		// Command params with a Required field
		struct TestParams
		{
			std::string Sources = {};
			bool Overwrite = false;

			bool operator==(const TestParams& other) const = default;
		};

		// Names that write every kind of acronym in its listed casing (Scripts/Acronyms.json)
		struct TestAcronymNames
		{
			uint64_t UUIDSeed = 0;
			int32_t GPUError = 0;
			int32_t IOError = 0;
			std::string UIText = {};
			glm::vec3 SRGBColor = { 0.0f, 0.0f, 0.0f };
			std::string SHA256Digest = {};
		};

		// A type whose description each registration check writes itself; no description of it ever completes, so
		// GetTypeInfo<TestDescribed>() never caches one and every check builds it anew
		struct TestDescribed
		{
			float Number = 0.0f;
			int32_t Integer = 0;
			bool Flag = false;
			std::string Text = {};
			std::vector<std::string> Words = {};
			glm::vec3 Vector = { 0.0f, 0.0f, 0.0f };
			AssetHandle Asset = {};
		};

		// Enums whose names break the rules
		enum class TestLowercaseEnum : uint8_t
		{
			Good = 0,
			Bad
		};

		enum class TestRepeatedEnum : uint8_t
		{
			First = 0,
			Second
		};

		struct TestLowercaseEnumHolder
		{
			TestLowercaseEnum Value = TestLowercaseEnum::Good;
		};

		struct TestRepeatedEnumHolder
		{
			TestRepeatedEnum Value = TestRepeatedEnum::First;
		};

		using DescribeFunction = void (*)(TypeBuilder<TestDescribed>& type);

		// What DescribeType<TestDescribed> runs, and a name it may use
		DescribeFunction s_DescribeTestDescribed = nullptr;
		std::string s_DescribedName = {};

		// The valid description of every member of TestDescribed but those that skip names
		void DescribeTestDescribedFields(TypeBuilder<TestDescribed>& type, std::string_view skip = {})
		{
			if (skip != "Number")
				type.Field("Number", &TestDescribed::Number, "A number.");
			if (skip != "Integer")
				type.Field("Integer", &TestDescribed::Integer, "An integer.");
			if (skip != "Flag")
				type.Field("Flag", &TestDescribed::Flag, "A flag.");
			if (skip != "Text")
				type.Field("Text", &TestDescribed::Text, "A text.");
			if (skip != "Words")
				type.Field("Words", &TestDescribed::Words, "Some words.");
			if (skip != "Vector")
				type.Field("Vector", &TestDescribed::Vector, "A vector.");
			if (skip != "Asset")
				type.Field("Asset", &TestDescribed::Asset, "An asset.");
		}

	}

	template<>
	std::span<const std::string_view> GetEnumNames<TestShape>()
	{
		static constexpr std::array<std::string_view, 3> Names = { "Box", "Sphere", "Capsule" };
		return Names;
	}

	template<>
	std::span<const std::string_view> GetEnumNames<TestPriority>()
	{
		static constexpr std::array<std::string_view, 3> Names = { "Low", "Normal", "High" };
		return Names;
	}

	template<>
	std::span<const std::string_view> GetEnumNames<TestLowercaseEnum>()
	{
		static constexpr std::array<std::string_view, 2> Names = { "Good", "bad" };
		return Names;
	}

	template<>
	std::span<const std::string_view> GetEnumNames<TestRepeatedEnum>()
	{
		static constexpr std::array<std::string_view, 2> Names = { "Same", "Same" };
		return Names;
	}

	template<>
	void DescribeType(TypeBuilder<TestTransform>& type)
	{
		type.Name("TestTransform").Documentation("Position, orientation and size of a test object.");
		type.Field("Translation", &TestTransform::Translation, "Position relative to the parent.")
			.Units("m")
			.Synonyms({ "Position", "Location" });
		type.Field("Rotation", &TestTransform::Rotation, "Euler angles.")
			.Units("deg")
			.Synonyms({ "Orientation", "EulerAngles" });
		type.Field("Scale", &TestTransform::Scale, "Size factors per axis.").Synonyms({ "Size" });
	}

	template<>
	void DescribeType(TypeBuilder<TestBody>& type)
	{
		type.Name("TestBody").Documentation("A test body with one field of every scalar kind.");
		type.Field("Shape", &TestBody::Shape, "Collision shape.");
		type.Field("Mass", &TestBody::Mass, "Mass of a dynamic body.").Units("kg").Range(0.001, 1.0e6);
		type.Field("Friction", &TestBody::Friction, "Friction coefficient.").Range(0.0, 10.0);
		type.Field("Priority", &TestBody::Priority, "Update priority.").Range(-100.0, 100.0);
		type.Field("Score", &TestBody::Score, "Score so far.");
		type.Field("Layer", &TestBody::Layer, "Layer index.");
		type.Field("Seed", &TestBody::Seed, "Random seed.");
		type.Field("Enabled", &TestBody::Enabled, "Takes part in the simulation.");
		type.Field("Size", &TestBody::Size, "Width and height.")
			.Units("m")
			.Range(0.0, std::numeric_limits<double>::infinity())
			.MinimumExclusive();
		type.Field("Weights", &TestBody::Weights, "Blend weights.").Range(-1.0, 1.0);
		type.Field("LockAxes", &TestBody::LockAxes, "Axes that do not move.");
		type.Field("Label", &TestBody::Label, "Display label.").Length(1, 16);
		type.Field("Importance", &TestBody::Importance, "How much the body matters.");
	}

	template<>
	void DescribeType(TypeBuilder<TestCamera>& type)
	{
		type.Name("TestCamera").Documentation("A test camera.");
		type.Field("NearClip", &TestCamera::NearClip, "Distance to the near clipping plane.")
			.Units("m")
			.Range(0.0, std::numeric_limits<double>::infinity())
			.MinimumExclusive();
		type.Field("FarClip", &TestCamera::FarClip, "Distance to the far clipping plane.")
			.Units("m")
			.Range(0.0, std::numeric_limits<double>::infinity())
			.MinimumExclusive();
		type.Constraint("FarClip must be greater than NearClip.", { "FarClip", "NearClip" },
			[](const TestCamera& camera) { return camera.FarClip > camera.NearClip; });
	}

	template<>
	void DescribeType(TypeBuilder<TestTags>& type)
	{
		type.Name("TestTags").Documentation("Labels for lookups.");
		type.Field("Tags", &TestTags::Tags, "Distinct labels.").Length(1, 8).Count(0, 4).Unique();
	}

	template<>
	void DescribeType(TypeBuilder<TestReferences>& type)
	{
		type.Name("TestReferences").Documentation("References to assets and entities.");
		type.Field("Mesh", &TestReferences::Mesh, "Mesh to draw.").AssetType("Mesh");
		type.Field("Materials", &TestReferences::Materials, "Materials per submesh.").AssetType("Material").Unique();
		type.Field("Target", &TestReferences::Target, "Entity to follow.");
		type.Field("Followers", &TestReferences::Followers, "Entities that follow this one.").Unique();
	}

	template<>
	void DescribeType(TypeBuilder<TestColors>& type)
	{
		type.Name("TestColors").Documentation("Colors in sRGB.");
		type.Field("Color", &TestColors::Color, "Base color.").Color();
		type.Field("Tint", &TestColors::Tint, "Tint with linear alpha.").Color();
		type.Field("Emission", &TestColors::Emission, "Glow color.").Color().Range(0.25, 1.0);
	}

	template<>
	void DescribeType(TypeBuilder<TestOptionals>& type)
	{
		type.Name("TestOptionals").Documentation("Values that may be absent.");
		type.Field("Speed", &TestOptionals::Speed, "New speed.").Units("m/s").Range(0.0, 100.0);
		type.Field("Count", &TestOptionals::Count, "New count.").Range(0.0, 10.0);
		type.Field("Label", &TestOptionals::Label, "New label.").Length(1, 8);
		type.Field("Direction", &TestOptionals::Direction, "New direction.");
		type.Field("Shape", &TestOptionals::Shape, "New shape.");
		type.Field("Visible", &TestOptionals::Visible, "New visibility.");
		type.Field("Icon", &TestOptionals::Icon, "New icon.").AssetType("Texture");
		type.Field("Owner", &TestOptionals::Owner, "New owner.");
		type.Field("Tint", &TestOptionals::Tint, "New tint.").Color();
	}

	template<>
	void DescribeType(TypeBuilder<TestNested>& type)
	{
		type.Name("TestNested").Documentation("Nested objects, lists of objects and free JSON.");
		type.Field("Transform", &TestNested::Transform, "Placement.");
		type.Field("Waypoints", &TestNested::Waypoints, "Placements to visit.").Count(0, 8).Unique();
		type.Field("Fields", &TestNested::Fields, "Script values by name.");
		type.Field("Payload", &TestNested::Payload, "Any JSON value.");
	}

	template<>
	void DescribeType(TypeBuilder<TestParams>& type)
	{
		type.Name("TestParams").Documentation("Parameters of a test command.");
		type.Field("Sources", &TestParams::Sources, "Files to import.").Length(1, 256).Required();
		type.Field("Overwrite", &TestParams::Overwrite, "Replaces existing files.");
	}

	template<>
	void DescribeType(TypeBuilder<TestAcronymNames>& type)
	{
		type.Name("TestAcronymNames").Documentation("Acronyms in their listed casing.");
		type.Field("UUIDSeed", &TestAcronymNames::UUIDSeed, "Seed of the UUID generator.");
		type.Field("GPUError", &TestAcronymNames::GPUError, "A GPU error count.");
		type.Field("IOError", &TestAcronymNames::IOError, "An IO error count.");
		type.Field("UIText", &TestAcronymNames::UIText, "Text of a UI element.");
		type.Field("SRGBColor", &TestAcronymNames::SRGBColor, "An sRGB color.").Color();
		type.Field("SHA256Digest", &TestAcronymNames::SHA256Digest, "A SHA-256 digest.");
	}

	template<>
	void DescribeType(TypeBuilder<TestDescribed>& type)
	{
		s_DescribeTestDescribed(type);
	}

	template<>
	void DescribeType(TypeBuilder<TestLowercaseEnumHolder>& type)
	{
		type.Name("TestLowercaseEnumHolder").Documentation("Holds an enum with a lower-case name.");
		type.Field("Value", &TestLowercaseEnumHolder::Value, "The value.");
	}

	template<>
	void DescribeType(TypeBuilder<TestRepeatedEnumHolder>& type)
	{
		type.Name("TestRepeatedEnumHolder").Documentation("Holds an enum with a repeated name.");
		type.Field("Value", &TestRepeatedEnumHolder::Value, "The value.");
	}

	namespace {

		// The value, or a JSON string with the error in angle brackets, which equals no value a test expects; it never
		// throws, so a CHECK may compare it
		JSON Parse(std::string_view text)
		{
			Result<JSON> parsed = ParseJSON(text);
			if (!parsed.IsOk())
				return JSON("<" + parsed.GetError().ToString() + ">");
			return std::move(parsed).GetValue();
		}

		std::string Write(const JSON& value)
		{
			Result<std::string> text = WriteJSON(value);
			REQUIRE_MESSAGE(text.IsOk(), text.GetError().ToString());
			return std::move(text).GetValue();
		}

		// The compact canonical text of value, or the writer's error in angle brackets; it never throws, so an INFO may
		// call it
		std::string DescribeJSON(const JSON& value)
		{
			Result<std::string> text = WriteJSONCompact(value);
			if (!text.IsOk())
				return "<" + text.GetError().ToString() + ">";
			return std::move(text).GetValue();
		}

		// "N errors:" and each error on its own line, for the message of a failed check
		std::string DescribeErrors(const std::vector<Error>& errors)
		{
			std::string text = fmt::format("{} {}:", errors.size(), errors.size() == 1 ? "error" : "errors");
			for (const Error& error : errors)
				text += "\n" + error.ToString();
			return text;
		}

		void CheckError(const Error& error, ErrorCode code, std::string_view message, std::string_view pointer)
		{
			CHECK(error.Code == code);
			CHECK(error.Message == message);
			CHECK(error.Pointer == pointer);
		}

		// Reads text into instance and checks the one error FromJSON returns
		template<typename T>
		void CheckReadError(std::string_view text, T& instance, std::string_view message, std::string_view pointer,
			const JSONReadOptions& options = {})
		{
			const Result<void> result = FromJSON(GetTypeInfo<T>(), Parse(text), &instance, options);
			REQUIRE_FALSE(result.IsOk());
			CheckError(result.GetError(), options.Code, message, pointer);
		}

		// ValidateJSON(TestNested, text) reports exactly the expected repeats, each a pair (repeated index, index of
		// the first equal element), in index order. A failure logs the text itself: the canonical text would write 1.0
		// as 1 and the double 2^53 in float32 digits.
		void CheckRepeatedWaypoints(std::string_view text, const std::vector<std::pair<size_t, size_t>>& expected)
		{
			INFO("document ", std::string(text));
			const std::vector<Error> errors = ValidateJSON(GetTypeInfo<TestNested>(), Parse(text));
			REQUIRE_MESSAGE(errors.size() == expected.size(), DescribeErrors(errors));
			for (size_t index = 0; index < expected.size(); ++index)
			{
				const auto [repeated, first] = expected[index];
				CheckError(errors[index], ErrorCode::InvalidArgument,
					fmt::format("TestNested.Waypoints[{}] repeats element {}", repeated, first),
					fmt::format("/Waypoints/{}", repeated));
			}
		}

		// Reads text into a default instance of T and returns it; the read must succeed, and a failed one fails the
		// case with FAIL_CHECK. It never throws, so a CHECK may compare what it returns (Testing.md §3, S4).
		template<typename T>
		T Read(std::string_view text, const JSONReadOptions& options = {})
		{
			T instance = {};
			const Result<void> result = FromJSON(GetTypeInfo<T>(), Parse(text), &instance, options);
			if (!result.IsOk())
				FAIL_CHECK(result.GetError().ToString());
			return instance;
		}

		// Registering TestDescribed with describe asserts with a message that contains expected
		void CheckRegistrationAsserts(DescribeFunction describe, const std::string& expected)
		{
			s_DescribeTestDescribed = describe;
			CHECK_THROWS_WITH_AS(static_cast<void>(GetTypeInfo<TestDescribed>()), doctest::Contains(expected.c_str()),
				Testing::AssertionFailure);
		}

		// Registering TestDescribed under the type name s_DescribedName asserts with a message that contains expected
		void CheckTypeNameAsserts(std::string_view name, const std::string& expected)
		{
			INFO("type name '", std::string(name), "'");
			s_DescribedName = name;
			CheckRegistrationAsserts(
				[](TypeBuilder<TestDescribed>& builder) {
					builder.Name(s_DescribedName);
					DescribeTestDescribedFields(builder);
				},
				expected);
		}

		// Registering TestDescribed with the field name s_DescribedName asserts with a message that contains expected
		void CheckFieldNameAsserts(std::string_view name, const std::string& expected)
		{
			INFO("field name '", std::string(name), "'");
			s_DescribedName = name;
			CheckRegistrationAsserts(
				[](TypeBuilder<TestDescribed>& builder) {
					builder.Name("TestDescribed");
					builder.Field(s_DescribedName, &TestDescribed::Number, "A number.");
					DescribeTestDescribedFields(builder, "Number");
				},
				expected);
		}

		// FromJSON(ToJSON(value)) and the canonical text round trip give value back, and ToJSON(value) validates
		template<typename T>
		void CheckRoundTrip(const T& value)
		{
			const TypeInfo& type = GetTypeInfo<T>();
			const JSON json = ToJSON(type, &value);
			// Every failure below shows the JSON that ValidateJSON and FromJSON read
			INFO("ToJSON wrote ", DescribeJSON(json));
			const std::vector<Error> errors = ValidateJSON(type, json);
			for (const Error& error : errors)
				FAIL_CHECK(error.ToString());
			CHECK(errors.empty());

			T fromJSON = {};
			const Result<void> read = FromJSON(type, json, &fromJSON);
			REQUIRE_MESSAGE(read.IsOk(), read.GetError().ToString());
			CHECK(fromJSON == value);

			const JSON reparsed = Parse(Write(json));
			CHECK(ValidateJSON(type, reparsed).empty());
			T fromText = {};
			const Result<void> readText = FromJSON(type, reparsed, &fromText);
			REQUIRE_MESSAGE(readText.IsOk(), readText.GetError().ToString());
			CHECK(fromText == value);
		}

		// Values that differ from the defaults in every field
		TestBody MakeBody()
		{
			TestBody body;
			body.Shape = TestShape::Capsule;
			body.Mass = 0.25f;
			body.Friction = 0.1f;
			body.Priority = -100;
			body.Score = -9007199254740991;
			body.Layer = 4294967295u;
			body.Seed = 9007199254740991u;
			body.Enabled = false;
			body.Size = { 0.5f, 3.0f };
			body.Weights = { -1.0f, 0.5f, 1.0f / 3.0f, 1.0f };
			body.LockAxes = { true, false, true };
			body.Label = "Grüße, 世界";
			body.Importance = TestPriority::High;
			return body;
		}

		TestOptionals MakeOptionals()
		{
			TestOptionals optionals;
			optionals.Speed = 12.5f;
			optionals.Count = 3;
			optionals.Label = "Ready";
			optionals.Direction = glm::vec3(0.0f, -1.0f, 0.0f);
			optionals.Shape = TestShape::Sphere;
			optionals.Visible = false;
			optionals.Icon = AssetHandle(0x0123456789abcdefu);
			optionals.Owner = UUID(0xfedcba9876543210u);
			optionals.Tint = glm::vec4(1.0f, 0.5f, 0.0f, 0.25f);
			return optionals;
		}

		TestNested MakeNested()
		{
			TestNested nested;
			nested.Transform.Scale = { 2.0f, 2.0f, 2.0f };
			nested.Waypoints = { TestTransform{ .Translation = { 1.0f, 0.0f, 0.0f } },
				TestTransform{ .Rotation = { 0.0f, 90.0f, 0.0f } } };
			nested.Fields = Parse(R"({"Health": 100, "Name": "Hero", "Path": [1, 2.5]})");
			nested.Payload = Parse(R"([true, null, "x"])");
			return nested;
		}

	}

	TEST_SUITE("Core")
	{
		TEST_CASE("Reflection: {\"Postion\": ...} fails with pointer /Postion and suggests Translation through the "
				  "synonym Position")
		{
			TestTransform transform;
			CheckReadError(R"({"Postion": [1, 2, 3]})", transform,
				"TestTransform has no field 'Postion'; did you mean 'Translation'?", "/Postion");
			CHECK(transform == TestTransform{});

			// Only the synonym reaches Translation: no field name lies within distance 2 of "Postion"
			const std::array<std::string_view, 3> fieldNames = { "Translation", "Rotation", "Scale" };
			CHECK_FALSE(FindClosestName("Postion", fieldNames).has_value());

			// Command params carry InvalidArgument (the default), documents ParseError, and the prefix leads the
			// pointer
			const JSONReadOptions documentOptions = { .Code = ErrorCode::ParseError,
				.PointerPrefix = "/Entities/0/Components/TestTransform" };
			CheckReadError(R"({"Postion": [1, 2, 3]})", transform,
				"TestTransform has no field 'Postion'; did you mean 'Translation'?",
				"/Entities/0/Components/TestTransform/Postion", documentOptions);

			// The hint lists the fields, and ValidateJSON reports the same error
			const std::vector<Error> errors = ValidateJSON(GetTypeInfo<TestTransform>(), Parse(R"({"Postion": 1})"));
			REQUIRE(errors.size() == 1);
			CheckError(errors[0], ErrorCode::InvalidArgument,
				"TestTransform has no field 'Postion'; did you mean 'Translation'?", "/Postion");
			CHECK(errors[0].Hint == "The fields of TestTransform are Translation, Rotation, Scale.");
		}

		TEST_CASE("Reflection: a synonym suggests its field and is never accepted")
		{
			TestTransform transform;
			CheckReadError(R"({"Position": [1, 2, 3]})", transform,
				"TestTransform has no field 'Position'; did you mean 'Translation'?", "/Position");
			CheckReadError(R"({"Location": [1, 2, 3]})", transform,
				"TestTransform has no field 'Location'; did you mean 'Translation'?", "/Location");
			CheckReadError(R"({"EulerAngles": [0, 90, 0]})", transform,
				"TestTransform has no field 'EulerAngles'; did you mean 'Rotation'?", "/EulerAngles");
			CheckReadError(R"({"Size": [2, 2, 2]})", transform,
				"TestTransform has no field 'Size'; did you mean 'Scale'?", "/Size");
			// A field name wins a tie against another field's synonym, and case alone never makes a key valid
			CheckReadError(R"({"scale": [2, 2, 2]})", transform,
				"TestTransform has no field 'scale'; did you mean 'Scale'?", "/scale");
			CHECK(transform == TestTransform{});

			// The synonyms are recorded for suggestions only: the schema has no property for them
			const TypeInfo& type = GetTypeInfo<TestTransform>();
			REQUIRE(type.FindField("Translation") != nullptr);
			CHECK(type.FindField("Translation")->Synonyms == std::vector<std::string>{ "Position", "Location" });
			CHECK(type.FindField("Position") == nullptr);
			const JSON schema = GenerateJSONSchema(type);
			CHECK_FALSE(schema["properties"].contains("Position"));
			CHECK(schema["additionalProperties"] == JSON(false));

			// The field itself reads
			CHECK(Read<TestTransform>(R"({"Translation": [1, 2, 3]})").Translation == glm::vec3(1.0f, 2.0f, 3.0f));
		}

		TEST_CASE("Reflection: AssetHandle members are AssetRef and UUID members EntityRef")
		{
			const TypeInfo& type = GetTypeInfo<TestReferences>();
			REQUIRE(type.GetFields().size() == 4);
			CHECK(type.FindField("Mesh")->Kind == FieldKind::AssetRef);
			CHECK(type.FindField("Mesh")->AssetType == "Mesh");
			CHECK(type.FindField("Materials")->Kind == FieldKind::AssetRefList);
			CHECK(type.FindField("Materials")->AssetType == "Material");
			CHECK(type.FindField("Target")->Kind == FieldKind::EntityRef);
			CHECK(type.FindField("Followers")->Kind == FieldKind::EntityRefList);
			const TypeInfo& optionals = GetTypeInfo<TestOptionals>();
			CHECK(optionals.FindField("Icon")->Kind == FieldKind::Optional);
			CHECK(optionals.FindField("Icon")->OptionalKind == FieldKind::AssetRef);
			CHECK(optionals.FindField("Owner")->OptionalKind == FieldKind::EntityRef);

			// Both write 16 lowercase hex digits, null for 0
			TestReferences references;
			references.Mesh = AssetHandle(0x0123456789abcdefu);
			references.Materials = { AssetHandle(0x10000u), AssetHandle(0x2au) };
			references.Followers = { UUID(0xaau) };
			CHECK(ToJSON(type, &references)
				== Parse(R"({"Followers": ["00000000000000aa"], "Materials": ["0000000000010000", "000000000000002a"],
					"Mesh": "0123456789abcdef", "Target": null})"));
			CHECK(Read<TestReferences>(R"({"Mesh": "0123456789abcdef", "Target": "00000000000000aa"})").Target
				== UUID(0xaau));

			// Paths and "$name" references need their resolvers; each gets the field's asset type
			TestReferences read;
			CheckReadError(R"({"Mesh": "Assets/Crate.oxmesh"})", read,
				"TestReferences.Mesh names the asset path 'Assets/Crate.oxmesh', which cannot be resolved here; use "
				"the asset's 16-digit lowercase hex handle",
				"/Mesh");
			CheckReadError(R"({"Target": "$Player"})", read,
				"TestReferences.Target uses the batch reference '$Player', which cannot be resolved here", "/Target");
			std::vector<std::string> resolvedTypes;
			JSONReadOptions options;
			options.ResolveAssetPath = [&resolvedTypes](
										   std::string_view path, std::string_view assetType) -> Result<AssetHandle> {
				resolvedTypes.emplace_back(assetType);
				if (path == "Assets/Missing.oxmesh")
					return Error{ .Code = ErrorCode::NotFound, .Message = "No asset at Assets/Missing.oxmesh" };
				return AssetHandle(0x10001u);
			};
			options.ResolveEntityReference = [](std::string_view reference) -> Result<UUID> {
				if (reference == "$Player")
					return UUID(0x1234u);
				return Error{ .Code = ErrorCode::NotFound, .Message = "No entity is named Ghost in this batch" };
			};
			const TestReferences resolved = Read<TestReferences>(
				R"({"Materials": ["Assets/Wood.oxmat"], "Mesh": "Assets/Crate.oxmesh", "Target": "$Player",
					"Followers": ["$Player"]})",
				options);
			CHECK(resolved.Mesh == AssetHandle(0x10001u));
			CHECK(resolved.Materials == std::vector<AssetHandle>{ AssetHandle(0x10001u) });
			CHECK(resolved.Target == UUID(0x1234u));
			CHECK(resolved.Followers == std::vector<UUID>{ UUID(0x1234u) });
			// Fields read in declaration order
			CHECK(resolvedTypes == std::vector<std::string>{ "Mesh", "Material" });

			// A resolver's error keeps its own code (Arch D33) and gets the field's pointer
			Result<void> missing = FromJSON(type, Parse(R"({"Mesh": "Assets/Missing.oxmesh"})"), &read, options);
			REQUIRE_FALSE(missing.IsOk());
			CheckError(missing.GetError(), ErrorCode::NotFound, "No asset at Assets/Missing.oxmesh", "/Mesh");
			Result<void> ghost = FromJSON(type, Parse(R"({"Followers": ["$Ghost"]})"), &read, options);
			REQUIRE_FALSE(ghost.IsOk());
			CheckError(ghost.GetError(), ErrorCode::NotFound, "No entity is named Ghost in this batch", "/Followers/0");

			// An asset path never reaches an entity reference, and a malformed handle never reaches a resolver
			CheckReadError(R"({"Target": "Assets/Crate.oxmesh"})", read,
				"TestReferences.Target must be null, a 16-digit lowercase hex entity UUID or a \"$name\" reference, "
				"not 'Assets/Crate.oxmesh'",
				"/Target", options);
			CheckReadError(R"({"Mesh": "0123456789ABCDEF"})", read,
				"TestReferences.Mesh has the malformed handle '0123456789ABCDEF'; a handle is 16 lowercase hex "
				"digits, not all zeros (null for none)",
				"/Mesh", options);
			CheckReadError(R"({"Target": "0000000000000000"})", read,
				"TestReferences.Target has the malformed UUID '0000000000000000'; a UUID is 16 lowercase hex digits, "
				"not all zeros (null for none)",
				"/Target", options);
			CheckReadError(R"({"Mesh": 42})", read,
				"TestReferences.Mesh must be null, a 16-digit lowercase hex asset handle or an asset path, not an "
				"integer",
				"/Mesh");
			// List elements are never null
			CheckReadError(R"({"Materials": [null]})", read,
				"TestReferences.Materials[0] must be a 16-digit lowercase hex asset handle or an asset path, not null",
				"/Materials/0");
			CheckReadError(R"({"Followers": ["00000000000000aa", null]})", read,
				"TestReferences.Followers[1] must be a 16-digit lowercase hex entity UUID or a \"$name\" reference, "
				"not null",
				"/Followers/1");
			CHECK(Read<TestReferences>(R"({"Mesh": null, "Target": null})") == TestReferences{});
		}

		TEST_CASE("Reflection: optional fields read null and absent as nullopt")
		{
			const TypeInfo& type = GetTypeInfo<TestOptionals>();
			for (const FieldInfo& field : type.GetFields())
			{
				INFO(field.Name);
				CHECK(field.Kind == FieldKind::Optional);
				CHECK(field.Optional != nullptr);
				CHECK(field.List == nullptr);
			}
			CHECK(type.FindField("Speed")->OptionalKind == FieldKind::Float);
			CHECK(type.FindField("Count")->OptionalKind == FieldKind::Int);
			CHECK(type.FindField("Count")->ValueSize == sizeof(int32_t));
			CHECK(type.FindField("Label")->OptionalKind == FieldKind::String);
			CHECK(type.FindField("Direction")->OptionalKind == FieldKind::Vec3);
			CHECK(type.FindField("Shape")->OptionalKind == FieldKind::Enum);
			CHECK(type.FindField("Shape")->EnumNames == std::vector<std::string>{ "Box", "Sphere", "Capsule" });
			CHECK(type.FindField("Visible")->OptionalKind == FieldKind::Bool);
			CHECK(type.FindField("Tint")->OptionalKind == FieldKind::Color4);

			// Absent and null both read as nullopt into a default instance
			CHECK(Read<TestOptionals>("{}") == TestOptionals{});
			CHECK(Read<TestOptionals>(R"({"Count": null, "Direction": null, "Icon": null, "Label": null,
				"Owner": null, "Shape": null, "Speed": null, "Tint": null, "Visible": null})")
				== TestOptionals{});

			// Values read into the optionals; null resets one that has a value, absent keeps it
			const TestOptionals expected = MakeOptionals();
			TestOptionals optionals = Read<TestOptionals>(R"({"Count": 3, "Direction": [0, -1, 0],
				"Icon": "0123456789abcdef", "Label": "Ready", "Owner": "fedcba9876543210", "Shape": "Sphere",
				"Speed": 12.5, "Tint": "#FF800040", "Visible": false})");
			CHECK(optionals.Tint == glm::vec4(1.0f, 128.0f / 255.0f, 0.0f, 64.0f / 255.0f));
			optionals.Tint = expected.Tint;
			CHECK(optionals == expected);
			REQUIRE(FromJSON(type, Parse(R"({"Speed": null, "Shape": null})"), &optionals).IsOk());
			CHECK_FALSE(optionals.Speed.has_value());
			CHECK_FALSE(optionals.Shape.has_value());
			CHECK(optionals.Count == 3);
			CHECK(optionals.Label == "Ready");

			// ToJSON writes null for nullopt and every field, defaults included
			const TestOptionals empty;
			CHECK(ToJSON(type, &empty) == Parse(R"({"Count": null, "Direction": null, "Icon": null,
				"Label": null, "Owner": null, "Shape": null, "Speed": null, "Tint": null, "Visible": null})"));

			// A present value follows its kind's rules; a failed read leaves the optional as it was
			TestOptionals unchanged;
			CheckReadError(
				R"({"Speed": 101})", unchanged, "TestOptionals.Speed must be in 0–100 m/s, not 101", "/Speed");
			CheckReadError(R"({"Count": 1.5})", unchanged, "TestOptionals.Count must be an integer, not 1.5", "/Count");
			CheckReadError(R"({"Label": ""})", unchanged, "TestOptionals.Label has 0 characters; at least 1", "/Label");
			CheckReadError(R"({"Shape": "Cube"})", unchanged, "TestOptionals.Shape has no value 'Cube'", "/Shape");
			CHECK(unchanged == TestOptionals{});

			// The schema adds null to each type and enum
			const JSON schema = GenerateJSONSchema(type);
			CHECK(schema["properties"]["Speed"]["type"] == Parse(R"(["number", "null"])"));
			CHECK(schema["properties"]["Shape"]["enum"] == Parse(R"(["Box", "Sphere", "Capsule", null])"));
			CHECK(schema["properties"]["Icon"]["type"] == Parse(R"(["string", "null"])"));
			CHECK(schema["properties"]["Speed"]["default"] == JSON(nullptr));
		}

		TEST_CASE("Reflection: Length counts code points, while MinimumExclusive, Count and Unique fail with pointers")
		{
			// 8 code points in 16 bytes fit Length(1, 8); a code point outside the BMP counts once
			CHECK(
				Read<TestTags>(R"({"Tags": ["ÄÖÜäöüßé", "😀"]})").Tags == std::vector<std::string>{ "ÄÖÜäöüßé", "😀" });
			TestTags tags;
			CheckReadError(
				R"({"Tags": ["ok", "ÄÖÜäöüßéx"]})", tags, "TestTags.Tags[1] has 9 characters; at most 8", "/Tags/1");
			CheckReadError(R"({"Tags": [""]})", tags, "TestTags.Tags[0] has 0 characters; at least 1", "/Tags/0");
			CheckReadError(
				R"({"Tags": ["a", 5]})", tags, "TestTags.Tags[1] must be a string, not an integer", "/Tags/1");
			// Strings that are no JSON text (Lua, C++) are checked for UTF-8 too
			JSON invalid = JSON::object();
			invalid["Tags"] = JSON::array({ std::string("\xC3\x28") });
			Result<void> invalidRead = FromJSON(GetTypeInfo<TestTags>(), invalid, &tags);
			REQUIRE_FALSE(invalidRead.IsOk());
			CheckError(
				invalidRead.GetError(), ErrorCode::InvalidArgument, "TestTags.Tags[0] is not valid UTF-8", "/Tags/0");

			// Count and Unique
			CheckReadError(
				R"({"Tags": ["a", "b", "c", "d", "e"]})", tags, "TestTags.Tags has 5 elements; at most 4", "/Tags");
			CheckReadError(R"({"Tags": ["a", "b", "a"]})", tags, "TestTags.Tags[2] repeats element 0 ('a')", "/Tags/2");
			CHECK(tags == TestTags{});
			TestReferences references;
			CheckReadError(R"({"Materials": ["00000000000000aa", "00000000000000aa"]})", references,
				"TestReferences.Materials[1] repeats element 0 (00000000000000aa)", "/Materials/1");
			CheckReadError(R"({"Followers": ["00000000000000aa", "00000000000000bb", "00000000000000aa"]})", references,
				"TestReferences.Followers[2] repeats element 0 (00000000000000aa)", "/Followers/2");
			TestNested nested;
			CheckReadError(R"({"Waypoints": [{"Scale": [1, 1, 1]}, {}, {"Scale": [1, 1, 1]}]})", nested,
				"TestNested.Waypoints[2] repeats element 0", "/Waypoints/2");

			// MinimumExclusive: 0 fails "> 0", also per vector component and after rounding to float32
			TestCamera camera;
			CheckReadError(
				R"({"NearClip": 0})", camera, "TestCamera.NearClip must be greater than 0 m, not 0", "/NearClip");
			// 1e-50 rounds to the float32 0, which is not greater than 0 (KI-2.2-1)
			CheckReadError(R"({"NearClip": 1e-50})", camera, "TestCamera.NearClip must be greater than 0 m, not 1e-50",
				"/NearClip");
			TestBody body;
			CheckReadError(R"({"Size": [1, 0]})", body, "TestBody.Size[1] must be greater than 0 m, not 0", "/Size/1");
			CHECK(Read<TestCamera>(R"({"NearClip": 1e-30})").NearClip == 1e-30f);

			// ValidateJSON reports each of them with its pointer
			const std::vector<Error> errors =
				ValidateJSON(GetTypeInfo<TestTags>(), Parse(R"({"Tags": ["a", "a", "b", "b"]})"));
			REQUIRE(errors.size() == 2);
			CHECK(errors[0].Pointer == "/Tags/1");
			CHECK(errors[1].Pointer == "/Tags/3");

			// The schema states the same rules
			const JSON schema = GenerateJSONSchema(GetTypeInfo<TestTags>());
			CHECK(schema["properties"]["Tags"]["items"]
				== Parse(R"({"maxLength": 8, "minLength": 1, "type": "string"})"));
			CHECK(schema["properties"]["Tags"]["maxItems"] == JSON(4));
			CHECK(schema["properties"]["Tags"]["uniqueItems"] == JSON(true));
			CHECK(
				GenerateJSONSchema(GetTypeInfo<TestCamera>())["properties"]["NearClip"]["exclusiveMinimum"] == JSON(0));
		}

		TEST_CASE("Reflection: a Unique struct list repeats only elements that JSON Schema calls equal")
		{
			// Members that differ only in values of one JSON type tell elements apart on every standard library: where
			// __cpp_lib_three_way_comparison is missing (Xcode 16.0's libc++), nlohmann's own < compared them by type
			CheckRepeatedWaypoints(R"({"Waypoints": [{"Rotation": [0, 0, 0], "Translation": [1, 0, 0]},
				{"Rotation": [0, 90, 0], "Translation": [0, 0, 0]}, {"Rotation": [0, -90, 0]}, {"Scale": [1, 1, 2]}]})",
				{});

			// Numbers compare by their exact values, as uniqueItems compares them: no integer is converted with a loss,
			// where nlohmann's own comparisons call 18446744073709551615 and -1, or 2^53 + 1 and the double 2^53, equal
			CheckRepeatedWaypoints(R"({"Waypoints": [{"Scale": [18446744073709551615, 1, 1]}, {"Scale": [-1, 1, 1]},
				{"Scale": [9007199254740993, 1, 1]}, {"Scale": [9007199254740992.0, 1, 1]}]})",
				{});

			// 1 repeats 1.0 and 0 repeats -0, and each repeat names the first equal element
			CheckRepeatedWaypoints(R"({"Waypoints": [{"Scale": [1, 1, 1]}, {"Rotation": [0, 90, 0]},
				{"Scale": [1.0, 1, 1]}, {}, {"Rotation": [-0.0, 90.0, 0]}, {}]})",
				{ { 2, 0 }, { 4, 1 }, { 5, 3 } });

			// FromJSON accepts what ValidateJSON accepts and keeps every element
			const TestNested nested =
				Read<TestNested>(R"({"Waypoints": [{"Rotation": [0, 0, 0]}, {"Rotation": [0, 90, 0]}]})");
			INFO("FromJSON read ", DescribeJSON(ToJSON(GetTypeInfo<TestNested>(), &nested)));
			CHECK(nested.Waypoints
				== std::vector<TestTransform>{ TestTransform{}, TestTransform{ .Rotation = { 0.0f, 90.0f, 0.0f } } });
		}

		TEST_CASE("Reflection: a Constraint names its fields")
		{
			const TypeInfo& type = GetTypeInfo<TestCamera>();
			const std::span<const ConstraintInfo> constraints = type.GetConstraints();
			REQUIRE(constraints.size() == 1);
			const ConstraintInfo& constraint = constraints[0];
			CHECK(constraint.Rule == "FarClip must be greater than NearClip.");
			CHECK(constraint.Fields == std::vector<std::string>{ "FarClip", "NearClip" });
			const TestCamera valid;
			const TestCamera inverted{ .NearClip = 10.0f, .FarClip = 5.0f };
			CHECK(constraint.IsValid(&valid));
			CHECK_FALSE(constraint.IsValid(&inverted));

			// The first field gets the pointer, and the sentence is the error
			TestCamera camera;
			CheckReadError(R"({"FarClip": 5, "NearClip": 10})", camera,
				"TestCamera: FarClip must be greater than NearClip.", "/FarClip");
			const JSONReadOptions options = { .Code = ErrorCode::ParseError, .PointerPrefix = "/Cameras/2" };
			CheckReadError(R"({"FarClip": 0.05})", camera, "TestCamera: FarClip must be greater than NearClip.",
				"/Cameras/2/FarClip", options);

			// A rule is judged only when every field read: invalid fields report themselves, not the rule
			std::vector<Error> errors = ValidateJSON(type, Parse(R"({"FarClip": -2, "NearClip": -1})"));
			REQUIRE(errors.size() == 2);
			CHECK(errors[0].Message == "TestCamera.NearClip must be greater than 0 m, not -1");
			CHECK(errors[1].Message == "TestCamera.FarClip must be greater than 0 m, not -2");
			CHECK(ValidateJSON(type, Parse(R"({"FarClip": 10, "NearClip": 1})")).empty());

			// An unknown key is no field, so the rule is still judged and both errors come back in one call
			errors = ValidateJSON(type, Parse(R"({"FarClip": 5, "NearClip": 10, "Zoom": 1})"));
			REQUIRE(errors.size() == 2);
			CHECK(errors[0].Message == "TestCamera has no field 'Zoom'");
			CHECK(errors[0].Pointer == "/Zoom");
			CHECK(errors[1].Message == "TestCamera: FarClip must be greater than NearClip.");
			CHECK(errors[1].Pointer == "/FarClip");

			// The sentence joins the schema description of the field it points at
			const JSON schema = GenerateJSONSchema(type);
			CHECK(schema["properties"]["FarClip"]["description"]
				== JSON("Distance to the far clipping plane. Units: m. FarClip must be greater than NearClip."));
			CHECK(schema["properties"]["NearClip"]["description"]
				== JSON("Distance to the near clipping plane. Units: m."));

			// A rule that names no field of the type asserts at registration
			CheckRegistrationAsserts(
				[](TypeBuilder<TestDescribed>& builder) {
					builder.Name("TestDescribed");
					DescribeTestDescribedFields(builder);
					builder.Constraint(
						"Integer must not exceed Number.", { "Integer", "Numbr" }, [](const TestDescribed& described) {
							return static_cast<float>(described.Integer) <= described.Number;
						});
				},
				"The constraint 'Integer must not exceed Number.' of 'TestDescribed' names 'Numbr', which is no field");
		}

		TEST_CASE("Reflection: every test type is complete")
		{
			static_assert(CountAggregateMembers<TestTransform>() == 3);
			static_assert(CountAggregateMembers<TestBody>() == 13);
			static_assert(CountAggregateMembers<TestCamera>() == 2);
			static_assert(CountAggregateMembers<TestTags>() == 1);
			static_assert(CountAggregateMembers<TestReferences>() == 4);
			static_assert(CountAggregateMembers<TestColors>() == 3);
			static_assert(CountAggregateMembers<TestOptionals>() == 9);
			static_assert(CountAggregateMembers<TestNested>() == 4);
			static_assert(CountAggregateMembers<TestParams>() == 2);
			static_assert(CountAggregateMembers<TestAcronymNames>() == 6);
			static_assert(CountAggregateMembers<TestDescribed>() == 7);
			static_assert(CountAggregateMembers<CoverageDump>() == 9);

			const auto checkComplete = []<typename T>(const TypeInfo& type) {
				INFO(type.GetName());
				const std::span<const FieldInfo> fields = type.GetFields();
				CHECK(fields.size() == CountAggregateMembers<T>());
				CHECK(type.GetAggregateMemberCount() == CountAggregateMembers<T>());
				// Every member is described once: distinct names and offsets, each inside the aggregate
				for (size_t index = 0; index < fields.size(); ++index)
				{
					const FieldInfo& field = fields[index];
					CHECK(field.Offset < sizeof(T));
					CHECK(type.FindField(field.Name) == &field);
					for (size_t other = 0; other < index; ++other)
						CHECK(fields[other].Offset != field.Offset);
				}
			};
			checkComplete.operator()<TestTransform>(GetTypeInfo<TestTransform>());
			checkComplete.operator()<TestBody>(GetTypeInfo<TestBody>());
			checkComplete.operator()<TestCamera>(GetTypeInfo<TestCamera>());
			checkComplete.operator()<TestTags>(GetTypeInfo<TestTags>());
			checkComplete.operator()<TestReferences>(GetTypeInfo<TestReferences>());
			checkComplete.operator()<TestColors>(GetTypeInfo<TestColors>());
			checkComplete.operator()<TestOptionals>(GetTypeInfo<TestOptionals>());
			checkComplete.operator()<TestNested>(GetTypeInfo<TestNested>());
			checkComplete.operator()<TestParams>(GetTypeInfo<TestParams>());
			checkComplete.operator()<TestAcronymNames>(GetTypeInfo<TestAcronymNames>());
			checkComplete.operator()<CoverageDump>(GetTypeInfo<CoverageDump>());

			// A member left out, a field described twice and two fields on one member assert at registration
			CheckRegistrationAsserts(
				[](TypeBuilder<TestDescribed>& builder) {
					builder.Name("TestDescribed");
					DescribeTestDescribedFields(builder, "Asset");
				},
				"'TestDescribed' describes 6 of its 7 aggregate members");
			CheckRegistrationAsserts(
				[](TypeBuilder<TestDescribed>& builder) {
					builder.Name("TestDescribed");
					DescribeTestDescribedFields(builder);
					builder.Field("Flag", &TestDescribed::Flag, "The flag again.");
				},
				"'TestDescribed' describes the field 'Flag' twice");
			CheckRegistrationAsserts(
				[](TypeBuilder<TestDescribed>& builder) {
					builder.Name("TestDescribed");
					DescribeTestDescribedFields(builder);
					builder.Field("Again", &TestDescribed::Text, "The text again.");
				},
				"'TestDescribed' describes the member at offset");
		}

		TEST_CASE("Reflection: missing keys keep defaults, while type, range, enum and Required errors carry pointers")
		{
			// Missing keys keep the instance's values, defaults or not
			TestBody body = Read<TestBody>(R"({"Mass": 5})");
			TestBody expected;
			expected.Mass = 5.0f;
			CHECK(body == expected);
			body.Friction = 2.0f;
			REQUIRE(FromJSON(GetTypeInfo<TestBody>(), Parse(R"({"Shape": "Sphere"})"), &body).IsOk());
			CHECK(body.Friction == 2.0f);
			CHECK(body.Shape == TestShape::Sphere);
			CHECK(body.Mass == 5.0f);

			// Type errors
			TestBody failed;
			CheckReadError(R"({"Mass": "heavy"})", failed, "TestBody.Mass must be a number, not 'heavy'", "/Mass");
			CheckReadError(
				R"({"Enabled": 1})", failed, "TestBody.Enabled must be true or false, not an integer", "/Enabled");
			CheckReadError(R"({"Size": [1]})", failed, "TestBody.Size must have 2 elements, not 1", "/Size");
			CheckReadError(
				R"({"Size": {"X": 1}})", failed, "TestBody.Size must be an array of 2 numbers, not an object", "/Size");
			CheckReadError(R"({"Weights": [0, 0, "x", 0]})", failed, "TestBody.Weights[2] must be a number, not 'x'",
				"/Weights/2");
			CheckReadError(R"({"LockAxes": [true, 0, false]})", failed,
				"TestBody.LockAxes[1] must be true or false, not an integer", "/LockAxes/1");
			CheckReadError(R"({"Label": null})", failed, "TestBody.Label must be a string, not null", "/Label");
			CheckReadError(R"({"Shape": 1})", failed, "TestBody.Shape must be a string, not an integer", "/Shape");
			CheckReadError(R"([1, 2])", failed, "TestBody must be an object, not an array", "");

			// Range errors name the declared range and units, or the side that failed and the type's limit
			CheckReadError(R"({"Mass": 0})", failed, "TestBody.Mass must be in 0.001–1000000 kg, not 0", "/Mass");
			CheckReadError(R"({"Friction": 10.5})", failed, "TestBody.Friction must be in 0–10, not 10.5", "/Friction");
			CheckReadError(
				R"({"Priority": 101})", failed, "TestBody.Priority must be in -100–100, not 101", "/Priority");
			CheckReadError(
				R"({"Priority": 2.5})", failed, "TestBody.Priority must be an integer, not 2.5", "/Priority");
			CheckReadError(R"({"Layer": -1})", failed, "TestBody.Layer must be at least 0, not -1", "/Layer");
			CheckReadError(R"({"Layer": 4294967296})", failed,
				"TestBody.Layer must be at most 4294967295, not 4294967296", "/Layer");
			CheckReadError(R"({"Seed": 9007199254740992})", failed,
				"TestBody.Seed must be at most 9007199254740991, not 9007199254740992", "/Seed");
			CheckReadError(R"({"Seed": 18446744073709551615})", failed,
				"TestBody.Seed must be at most 9007199254740991, not 18446744073709551615", "/Seed");
			CheckReadError(R"({"Score": -9007199254740992})", failed,
				"TestBody.Score must be at least -9007199254740991, not -9007199254740992", "/Score");
			CheckReadError(
				R"({"Weights": [0, 0, 0, 1.5]})", failed, "TestBody.Weights[3] must be in -1–1, not 1.5", "/Weights/3");
			CheckReadError(R"({"Size": [1, 1e39]})", failed,
				"TestBody.Size[1] must be at most 3.4028235e+38 m, not 1e+39", "/Size/1");
			CheckReadError(R"({"Label": ""})", failed, "TestBody.Label has 0 characters; at least 1", "/Label");
			CheckReadError(
				R"({"Label": "Seventeen letters"})", failed, "TestBody.Label has 17 characters; at most 16", "/Label");
			// Integral numbers are integers (JSON Schema 2020-12), and every number is rounded to float32
			CHECK(Read<TestBody>(R"({"Priority": 2.0})").Priority == 2);
			CHECK(
				Read<TestBody>(R"({"Seed": 9007199254740991, "Score": -9007199254740991})").Seed == 9007199254740991u);
			CHECK(Read<TestBody>(R"({"Friction": 0.1})").Friction == 0.1f);
			CHECK(Read<TestBody>(R"({"Mass": 1000000})").Mass == 1.0e6f);
			// Bounds apply to the float32 value, so every stored value stays inside them: a number just below an
			// inclusive minimum that rounds onto it reads (KI-2.2-1)
			CHECK(Read<TestBody>(R"({"Mass": 0.00099999999})").Mass == 0.001f);

			// Non-finite numbers exist only in JSON built in code, and fail
			JSON infinite = JSON::object();
			infinite["Mass"] = std::numeric_limits<double>::infinity();
			Result<void> infiniteRead = FromJSON(GetTypeInfo<TestBody>(), infinite, &failed);
			REQUIRE_FALSE(infiniteRead.IsOk());
			CheckError(infiniteRead.GetError(), ErrorCode::InvalidArgument,
				"TestBody.Mass must be a finite number, not inf", "/Mass");

			// Enum errors suggest the closest name and list them all
			CheckReadError(R"({"Shape": "Sphear"})", failed,
				"TestBody.Shape has no value 'Sphear'; did you mean 'Sphere'?", "/Shape");
			const std::vector<Error> enumErrors =
				ValidateJSON(GetTypeInfo<TestBody>(), Parse(R"({"Importance": "Hihg"})"));
			REQUIRE(enumErrors.size() == 1);
			CheckError(enumErrors[0], ErrorCode::InvalidArgument,
				"TestBody.Importance has no value 'Hihg'; did you mean 'High'?", "/Importance");
			CHECK(enumErrors[0].Hint == "The values of TestBody.Importance are Low, Normal, High.");
			CHECK(Read<TestBody>(R"({"Importance": "Low"})").Importance == TestPriority::Low);
			CHECK(failed == TestBody{});

			// Required fields fail when absent; documents report ParseError
			TestParams params;
			CheckReadError(R"({"Overwrite": true})", params, "TestParams needs 'Sources'", "/Sources");
			const JSONReadOptions options = { .Code = ErrorCode::ParseError, .PointerPrefix = "/Params" };
			CheckReadError("{}", params, "TestParams needs 'Sources'", "/Params/Sources", options);
			CHECK(Read<TestParams>(R"({"Sources": "Assets/Crate.gltf"})").Sources == "Assets/Crate.gltf");

			// Nested objects and list elements carry their full pointers
			TestNested nested;
			CheckReadError(R"({"Transform": {"Scale": [1, 2]}})", nested,
				"TestTransform.Scale must have 3 elements, not 2", "/Transform/Scale");
			CheckReadError(R"({"Waypoints": [{}, {"Rotation": "x"}]})", nested,
				"TestTransform.Rotation must be an array of 3 numbers, not 'x'", "/Waypoints/1/Rotation");
			CheckReadError(R"({"Waypoints": [{}, 5]})", nested,
				"TestNested.Waypoints[1] must be an object, not an integer", "/Waypoints/1");
			CheckReadError(R"({"Transform": [1, 2, 3]})", nested,
				"TestNested.Transform must be an object, not an array", "/Transform");
			CheckReadError(R"({"Fields": []})", nested, "TestNested.Fields must be an object, not an array", "/Fields");
			CheckReadError(R"({"Waypoints": [{"Postion": [0, 0, 0]}]})", nested,
				"TestTransform has no field 'Postion'; did you mean 'Translation'?", "/Waypoints/0/Postion");

			// A nested object keeps the values its keys leave out; a list element starts from its type's defaults
			nested = Read<TestNested>(R"({"Transform": {"Scale": [3, 3, 3]}, "Waypoints": [{"Scale": [2, 2, 2]}]})");
			CHECK(nested.Transform.Translation == glm::vec3(0.0f, 2.0f, 0.0f));
			CHECK(nested.Transform.Scale == glm::vec3(3.0f));
			REQUIRE(nested.Waypoints.size() == 1);
			CHECK(nested.Waypoints[0] == TestTransform{ .Scale = { 2.0f, 2.0f, 2.0f } });
			CHECK(Read<TestNested>(R"({"Payload": [1, "two"]})").Payload == Parse(R"([1, "two"])"));

			// ValidateJSON lists every error in reading order: unknown keys, then fields, nested ones in place
			const std::vector<Error> errors = ValidateJSON(GetTypeInfo<TestBody>(),
				Parse(R"({"Mass": -1, "Shape": "Cube", "Zeta": 1, "Size": [0, 0], "Alpha": true})"));
			REQUIRE(errors.size() == 6);
			CHECK(errors[0].Pointer == "/Alpha");
			CHECK(errors[1].Pointer == "/Zeta");
			CHECK(errors[2].Pointer == "/Shape");
			CHECK(errors[3].Pointer == "/Mass");
			CHECK(errors[4].Pointer == "/Size/0");
			CHECK(errors[5].Pointer == "/Size/1");
		}

		TEST_CASE("Reflection: colors accept arrays and #RRGGBB[AA]")
		{
			const TypeInfo& type = GetTypeInfo<TestColors>();
			CHECK(type.FindField("Color")->Kind == FieldKind::Color3);
			CHECK(type.FindField("Tint")->Kind == FieldKind::Color4);
			CHECK(type.FindField("Color")->Minimum == 0.0);
			CHECK(type.FindField("Color")->Maximum == 1.0);

			const glm::vec3 orange = { 1.0f, 128.0f / 255.0f, 0.0f };
			CHECK(Read<TestColors>(R"({"Color": [1, 0.5, 0]})").Color == glm::vec3(1.0f, 0.5f, 0.0f));
			CHECK(Read<TestColors>(R"({"Color": "#FF8000"})").Color == orange);
			CHECK(Read<TestColors>(R"({"Color": "#ff8000"})").Color == orange);
			CHECK(Read<TestColors>(R"({"Tint": "#Ff8000"})").Tint == glm::vec4(orange, 1.0f));
			CHECK(Read<TestColors>(R"({"Tint": "#FF800080"})").Tint == glm::vec4(orange, 128.0f / 255.0f));
			CHECK(Read<TestColors>(R"({"Tint": [0, 0, 0, 0]})").Tint == glm::vec4(0.0f));

			TestColors colors;
			CheckReadError(R"({"Color": "#FF800080"})", colors,
				"TestColors.Color must be an array of 3 numbers or a \"#RRGGBB\" string, not '#FF800080'", "/Color");
			CheckReadError(R"({"Color": "#GG0000"})", colors,
				"TestColors.Color must be an array of 3 numbers or a \"#RRGGBB\" string, not '#GG0000'", "/Color");
			CheckReadError(R"({"Color": "FF8000"})", colors,
				"TestColors.Color must be an array of 3 numbers or a \"#RRGGBB\" string, not 'FF8000'", "/Color");
			CheckReadError(R"({"Tint": "#FF80"})", colors,
				"TestColors.Tint must be an array of 4 numbers or a \"#RRGGBB\" or \"#RRGGBBAA\" string, not '#FF80'",
				"/Tint");
			CheckReadError(
				R"({"Color": [1.5, 0, 0]})", colors, "TestColors.Color[0] must be in 0–1, not 1.5", "/Color/0");
			CheckReadError(R"({"Tint": [1, 1, 1]})", colors, "TestColors.Tint must have 4 elements, not 3", "/Tint");
			CheckReadError(R"({"Color": 1})", colors,
				"TestColors.Color must be an array of 3 numbers or a \"#RRGGBB\" string, not an integer", "/Color");
			// A Range narrows a color, for arrays and hex strings alike
			CheckReadError(R"({"Emission": [0.5, 0.1, 0.5]})", colors,
				"TestColors.Emission[1] must be in 0.25–1, not 0.1", "/Emission/1");
			CheckReadError(
				R"({"Emission": "#000000"})", colors, "TestColors.Emission[0] must be in 0.25–1, not 0", "/Emission");
			CHECK(colors == TestColors{});

			// Writers emit arrays; the schema gives the array form and names the hex form in its description
			CHECK(ToJSON(type, &colors) == Parse(R"({"Color": [1, 1, 1], "Emission": [0.25, 0.25, 0.25],
				"Tint": [1, 1, 1, 1]})"));
			const JSON schema = GenerateJSONSchema(type);
			CHECK(schema["properties"]["Color"]["items"] == Parse(R"({"maximum": 1, "minimum": 0, "type": "number"})"));
			CHECK(schema["properties"]["Color"]["description"]
				== JSON("Base color. Also a \"#RRGGBB\" string in any hex case."));
		}

		TEST_CASE("Reflection: GenerateJSONSchema equals the fixtures in Tests/Data/Core/Schemas")
		{
			const auto checkSchema = [](const TypeInfo& type) {
				const std::string path = "Tests/Data/Core/Schemas/" + type.GetName() + ".json";
				INFO(path);
				const Result<std::string> expected = Testing::ReadFixtureFile(path);
				REQUIRE_MESSAGE(expected.IsOk(), expected.GetError().ToString());
				const std::string actual = Write(GenerateJSONSchema(type));
				CHECK_MESSAGE(actual == expected.GetValue(), "the generated schema:\n", actual);
			};
			checkSchema(GetTypeInfo<TestTransform>());
			checkSchema(GetTypeInfo<TestBody>());
			checkSchema(GetTypeInfo<TestCamera>());
			checkSchema(GetTypeInfo<TestTags>());
			checkSchema(GetTypeInfo<TestReferences>());
			checkSchema(GetTypeInfo<TestColors>());
			checkSchema(GetTypeInfo<TestOptionals>());
			checkSchema(GetTypeInfo<TestNested>());
			checkSchema(GetTypeInfo<TestParams>());
			checkSchema(GetTypeInfo<CoverageDump>());
		}

		TEST_CASE("Reflection: ToJSON output passes ValidateJSON")
		{
			// Default instances and instances that differ in every field
			CheckRoundTrip(TestTransform{});
			CheckRoundTrip(TestTransform{ .Translation = { 1.0f, -2.5f, 1.0e-7f },
				.Rotation = { 0.0f, 90.0f, -45.0f },
				.Scale = { 0.1f, 1.0f, 3.0f } });
			CheckRoundTrip(TestBody{});
			CheckRoundTrip(MakeBody());
			CheckRoundTrip(TestCamera{});
			CheckRoundTrip(TestCamera{ .NearClip = 0.001f, .FarClip = 0.002f });
			CheckRoundTrip(TestTags{});
			CheckRoundTrip(TestTags{ .Tags = { "Enemy", "Boss", "Ärger", "😀" } });
			CheckRoundTrip(TestReferences{});
			CheckRoundTrip(TestReferences{ .Mesh = AssetHandle(0x01u),
				.Materials = { AssetHandle(0x10000u), AssetHandle(0xffffffffffffffffu) },
				.Target = UUID(0x8000000000000000u),
				.Followers = { UUID(0x1u), UUID(0x2u) } });
			CheckRoundTrip(TestColors{});
			CheckRoundTrip(TestColors{ .Color = { 0.0f, 0.5f, 1.0f / 3.0f },
				.Tint = { 0.2f, 0.4f, 0.6f, 0.0f },
				.Emission = { 0.25f, 1.0f, 0.5f } });
			CheckRoundTrip(TestOptionals{});
			CheckRoundTrip(MakeOptionals());
			CheckRoundTrip(TestNested{});
			CheckRoundTrip(MakeNested());
			CheckRoundTrip(TestParams{ .Sources = "Assets/Crate.gltf", .Overwrite = true });

			// Every field is written, defaults included, and -0 stays a float32 that reads back as 0
			const TestBody defaultBody;
			const JSON body = ToJSON(GetTypeInfo<TestBody>(), &defaultBody);
			CHECK(body.size() == GetTypeInfo<TestBody>().GetFields().size());
			const TestTransform negativeZero{ .Translation = { -0.0f, 0.0f, 0.0f } };
			const std::string negativeZeroText = Write(ToJSON(GetTypeInfo<TestTransform>(), &negativeZero));
			CHECK(negativeZeroText.find("\"Translation\": [0, 0, 0]") != std::string::npos);
			const TestTransform reread = Read<TestTransform>(negativeZeroText);
			CHECK(reread == negativeZero);
			CHECK_FALSE(std::signbit(reread.Translation.x));
		}

		TEST_CASE("Reflection: name rules assert")
		{
			// Type and field names match ^[A-Z][A-Za-z0-9]*$
			for (const std::string_view name :
				{ "lowercase", "Has Space", "With_Underscore", "Dash-Name", "1Digit", "Ümlaut", "Dotted.Name" })
			{
				CheckTypeNameAsserts(name, "is not PascalCase: it must match ^[A-Z][A-Za-z0-9]*$");
				CheckFieldNameAsserts(name, "is not PascalCase: it must match ^[A-Z][A-Za-z0-9]*$");
			}
			CheckTypeNameAsserts("", "The reflected type name '' is empty");
			CheckFieldNameAsserts("", "The field name '' of 'TestDescribed' is empty");
			CheckRegistrationAsserts(
				[](TypeBuilder<TestDescribed>& builder) { DescribeTestDescribedFields(builder); }, "has no name");

			// Enumerator names follow the same rules and are distinct
			CHECK_THROWS_WITH_AS(static_cast<void>(GetTypeInfo<TestLowercaseEnumHolder>()),
				doctest::Contains("The enumerator name 'bad' of 'TestLowercaseEnumHolder.Value' is not PascalCase"),
				Testing::AssertionFailure);
			CHECK_THROWS_WITH_AS(static_cast<void>(GetTypeInfo<TestRepeatedEnumHolder>()),
				doctest::Contains("The enum of 'TestRepeatedEnumHolder.Value' names 'Same' twice"),
				Testing::AssertionFailure);

			// Synonyms are valid names of no field, each used once in a type
			CheckRegistrationAsserts(
				[](TypeBuilder<TestDescribed>& builder) {
					builder.Name("TestDescribed");
					builder.Field("Number", &TestDescribed::Number, "A number.").Synonyms({ "Value", "lower" });
				},
				"The synonym 'lower' of 'TestDescribed.Number' is not PascalCase");
			CheckRegistrationAsserts(
				[](TypeBuilder<TestDescribed>& builder) {
					builder.Name("TestDescribed");
					DescribeTestDescribedFields(builder, "Number");
					builder.Field("Number", &TestDescribed::Number, "A number.").Synonyms({ "Integer" });
				},
				"The synonym 'Integer' of 'TestDescribed.Number' is a field of 'TestDescribed'");
			CheckRegistrationAsserts(
				[](TypeBuilder<TestDescribed>& builder) {
					builder.Name("TestDescribed");
					DescribeTestDescribedFields(builder, "Number");
					builder.Field("Number", &TestDescribed::Number, "A number.").Synonyms({ "Amount", "Amount" });
				},
				"The synonym 'Amount' of 'TestDescribed.Number' is used twice in 'TestDescribed'");

			// Valid names register, and MakeDisplayName splits them into inspector labels
			CHECK(GetTypeInfo<TestAcronymNames>().GetName() == "TestAcronymNames");
			CHECK(MakeDisplayName("VerticalFieldOfView", "deg") == "Vertical Field Of View (deg)");
			CHECK(MakeDisplayName("UIText", "") == "UI Text");
			CHECK(MakeDisplayName("GPUError", "") == "GPU Error");
			CHECK(MakeDisplayName("SHA256Digest", "") == "SHA256 Digest");
			CHECK(MakeDisplayName("AutoExposureMinEV100", "EV") == "Auto Exposure Min EV100 (EV)");
			CHECK(MakeDisplayName("ID", "") == "ID");
			CHECK(MakeDisplayName("FNV1a64", "") == "FNV1a64");
			CHECK(MakeDisplayName("Mass", "kg") == "Mass (kg)");
		}

		TEST_CASE("Reflection: a mis-cased acronym from Acronyms.json (UuidSeed, GpuError) asserts and the listed "
				  "casing passes")
		{
			CheckTypeNameAsserts("UuidSeed", "writes the acronym UUID as 'Uuid' (Scripts/Acronyms.json, Arch D87)");
			CheckFieldNameAsserts("GpuError", "writes the acronym GPU as 'Gpu' (Scripts/Acronyms.json, Arch D87)");
			CheckFieldNameAsserts("IoError", "writes the acronym IO as 'Io'");
			CheckTypeNameAsserts("SceneJson", "writes the acronym JSON as 'Json'");
			CHECK(GetTypeInfo<TestAcronymNames>().FindField("UUIDSeed") != nullptr);
			CHECK(GetTypeInfo<TestAcronymNames>().FindField("GPUError") != nullptr);

			// Every acronym of the list the lint reads (rule F14) is enforced in every position, so the generated
			// Acronyms.inc holds exactly the list of Scripts/Acronyms.json
			const Result<std::string> text = Testing::ReadFixtureFile("Scripts/Acronyms.json");
			REQUIRE_MESSAGE(text.IsOk(), text.GetError().ToString());
			const JSON acronyms = Parse(text.GetValue())["Acronyms"];
			REQUIRE(acronyms.is_array());
			CHECK(acronyms.size() >= 40);
			for (const JSON& entry : acronyms)
			{
				const std::string acronym = entry.get<std::string>();
				std::string miscased = acronym;
				for (size_t index = 1; index < miscased.size(); ++index)
					miscased[index] = static_cast<char>(miscased[index] - 'A' + 'a');
				const std::string expected = fmt::format("writes the acronym {} as '{}'", acronym, miscased);
				CheckTypeNameAsserts(fmt::format("{}Seed", miscased), expected);
				CheckFieldNameAsserts(fmt::format("Max{}Count", miscased), expected);
				CheckFieldNameAsserts(fmt::format("Scene{}", miscased), expected);
				for (const std::string& valid : { fmt::format("{}Seed", acronym), fmt::format("Max{}Count", acronym),
						 fmt::format("Scene{}", acronym) })
				{
					INFO(valid);
					CHECK(Detail::GetReflectedNameViolation(valid).empty());
				}
			}

			// Words split as F14 splits them, so names that are no acronyms pass, and third-party proper names keep
			// their spelling (CodeStyle §1)
			for (const std::string_view valid :
				{ "Identifier", "Uint32", "Ids", "UUIDs", "FNV1a64", "EV100", "ImGuiLayout", "NlohmannJson", "Lua" })
			{
				INFO(std::string(valid));
				CHECK(Detail::GetReflectedNameViolation(valid).empty());
			}
			CHECK(Detail::GetReflectedNameViolation("ImGuiJsonDump")
				== "writes the acronym JSON as 'Json' (Scripts/Acronyms.json, Arch D87)");
		}

		TEST_CASE("Reflection: a modifier that does not fit the field kind asserts")
		{
			CheckRegistrationAsserts(
				[](TypeBuilder<TestDescribed>& builder) {
					builder.Name("TestDescribed");
					builder.Field("Flag", &TestDescribed::Flag, "A flag.").Range(0.0, 1.0);
				},
				"Range fits Int, UInt, Float, Vec2-4 and Color3/4 fields, not 'TestDescribed.Flag'");
			CheckRegistrationAsserts(
				[](TypeBuilder<TestDescribed>& builder) {
					builder.Name("TestDescribed");
					builder.Field("Integer", &TestDescribed::Integer, "An integer.").Range(0.5, 10.0);
				},
				"The Range bound 0.5 of the integer field 'TestDescribed.Integer' is no integer of its type");
			CheckRegistrationAsserts(
				[](TypeBuilder<TestDescribed>& builder) {
					builder.Name("TestDescribed");
					builder.Field("Integer", &TestDescribed::Integer, "An integer.").Range(0.0, 1.0e10);
				},
				"The Range bound 10000000000 of the integer field 'TestDescribed.Integer' is no integer of its type");
			CheckRegistrationAsserts(
				[](TypeBuilder<TestDescribed>& builder) {
					builder.Name("TestDescribed");
					builder.Field("Number", &TestDescribed::Number, "A number.").Range(2.0, 1.0);
				},
				"Range(2, 1) of 'TestDescribed.Number' is no interval");
			CheckRegistrationAsserts(
				[](TypeBuilder<TestDescribed>& builder) {
					builder.Name("TestDescribed");
					builder.Field("Number", &TestDescribed::Number, "A number.").MinimumExclusive();
				},
				"MinimumExclusive of 'TestDescribed.Number' needs a Range with a minimum");
			CheckRegistrationAsserts(
				[](TypeBuilder<TestDescribed>& builder) {
					builder.Name("TestDescribed");
					builder.Field("Number", &TestDescribed::Number, "A number.").Length(1, 2);
				},
				"Length fits String and StringList fields, not 'TestDescribed.Number'");
			CheckRegistrationAsserts(
				[](TypeBuilder<TestDescribed>& builder) {
					builder.Name("TestDescribed");
					builder.Field("Text", &TestDescribed::Text, "A text.").Count(1, 2);
				},
				"Count fits the list kinds, not 'TestDescribed.Text'");
			CheckRegistrationAsserts(
				[](TypeBuilder<TestDescribed>& builder) {
					builder.Name("TestDescribed");
					builder.Field("Vector", &TestDescribed::Vector, "A vector.").Unique();
				},
				"Unique fits the list kinds, not 'TestDescribed.Vector'");
			CheckRegistrationAsserts(
				[](TypeBuilder<TestDescribed>& builder) {
					builder.Name("TestDescribed");
					builder.Field("Number", &TestDescribed::Number, "A number.").Color();
				},
				"Color fits Vec3 and Vec4 fields, not 'TestDescribed.Number'");
			CheckRegistrationAsserts(
				[](TypeBuilder<TestDescribed>& builder) {
					builder.Name("TestDescribed");
					builder.Field("Vector", &TestDescribed::Vector, "A vector.").Range(0.0, 2.0).Color();
				},
				"The color 'TestDescribed.Vector' has no units and a Range within 0-1");
			CheckRegistrationAsserts(
				[](TypeBuilder<TestDescribed>& builder) {
					builder.Name("TestDescribed");
					builder.Field("Text", &TestDescribed::Text, "A text.").AssetType("Mesh");
				},
				"AssetType fits AssetRef and AssetRefList fields, not 'TestDescribed.Text'");
			CheckRegistrationAsserts(
				[](TypeBuilder<TestDescribed>& builder) {
					builder.Name("TestDescribed");
					builder.Field("Asset", &TestDescribed::Asset, "An asset.").AssetType("mesh");
				},
				"The asset type 'mesh' of 'TestDescribed.Asset' is not PascalCase");
			CheckRegistrationAsserts(
				[](TypeBuilder<TestDescribed>& builder) {
					builder.Name("TestDescribed");
					builder.Field("Words", &TestDescribed::Words, "Some words.").Units("m");
				},
				"Units fit Float, Int, UInt and Vec2-4 fields");

			// The modifiers record what they set, and an infinite bound leaves its side open
			const FieldInfo* size = GetTypeInfo<TestBody>().FindField("Size");
			REQUIRE(size != nullptr);
			CHECK(size->Minimum == 0.0);
			CHECK_FALSE(size->Maximum.has_value());
			CHECK(size->MinimumExclusive);
			CHECK(size->Units == "m");
			const FieldInfo* tags = GetTypeInfo<TestTags>().FindField("Tags");
			REQUIRE(tags != nullptr);
			CHECK(tags->MinimumLength == 1u);
			CHECK(tags->MaximumLength == 8u);
			CHECK_FALSE(tags->MinimumCount.has_value());
			CHECK(tags->MaximumCount == 4u);
			CHECK(tags->Unique);
			CHECK(GetTypeInfo<TestParams>().FindField("Sources")->Required);
		}

		TEST_CASE("Reflection: CreateInstance, CloneInstance and CopyInstance copy whole instances")
		{
			const TypeInfo& type = GetTypeInfo<TestNested>();
			const ReflectedInstance created = type.CreateInstance();
			REQUIRE(created != nullptr);
			CHECK(*static_cast<const TestNested*>(created.get()) == TestNested{});
			CHECK(*static_cast<const TestNested*>(type.GetDefaultInstance()) == TestNested{});

			const TestNested source = MakeNested();
			const ReflectedInstance clone = type.CloneInstance(&source);
			CHECK(*static_cast<const TestNested*>(clone.get()) == source);
			TestNested destination;
			type.CopyInstance(&source, &destination);
			CHECK(destination == source);
			type.CopyInstance(type.GetDefaultInstance(), &destination);
			CHECK(destination == TestNested{});
		}

		TEST_CASE("Reflection: list and optional operations reach the members")
		{
			TestNested nested = MakeNested();
			const FieldInfo* waypoints = GetTypeInfo<TestNested>().FindField("Waypoints");
			REQUIRE(waypoints != nullptr);
			REQUIRE(waypoints->List != nullptr);
			CHECK(waypoints->Kind == FieldKind::StructList);
			CHECK(waypoints->StructType == &GetTypeInfo<TestTransform>());
			void* list = reinterpret_cast<std::byte*>(&nested) + waypoints->Offset;
			CHECK(list == &nested.Waypoints);
			CHECK(waypoints->List->GetSize(list) == 2);
			CHECK(waypoints->List->GetElement(list, 1) == &nested.Waypoints[1]);
			CHECK(waypoints->List->GetConstElement(list, 0) == &nested.Waypoints[0]);
			waypoints->List->Resize(list, 3);
			REQUIRE(nested.Waypoints.size() == 3);
			CHECK(nested.Waypoints[2] == TestTransform{});
			CHECK_THROWS_AS(waypoints->List->GetElement(list, 3), Testing::AssertionFailure);

			TestOptionals optionals;
			const FieldInfo* speed = GetTypeInfo<TestOptionals>().FindField("Speed");
			REQUIRE(speed != nullptr);
			REQUIRE(speed->Optional != nullptr);
			void* optional = reinterpret_cast<std::byte*>(&optionals) + speed->Offset;
			CHECK_FALSE(speed->Optional->HasValue(optional));
			CHECK(speed->Optional->GetValue(optional) == nullptr);
			*static_cast<float*>(speed->Optional->Emplace(optional)) = 4.0f;
			REQUIRE(optionals.Speed.has_value());
			CHECK(optionals.Speed == 4.0f);
			const float* value = optionals.Speed.has_value() ? &*optionals.Speed : nullptr;
			CHECK(speed->Optional->GetValue(optional) == value);
			speed->Optional->Reset(optional);
			CHECK_FALSE(optionals.Speed.has_value());

			// Kinds and widths come from the member types
			const TypeInfo& body = GetTypeInfo<TestBody>();
			CHECK(body.FindField("Priority")->Kind == FieldKind::Int);
			CHECK(body.FindField("Priority")->ValueSize == 4);
			CHECK(body.FindField("Score")->ValueSize == 8);
			CHECK(body.FindField("Layer")->Kind == FieldKind::UInt);
			CHECK(body.FindField("Seed")->ValueSize == 8);
			CHECK(body.FindField("Shape")->ValueSize == 1);
			CHECK(body.FindField("Importance")->ValueSize == 4);
			CHECK(body.FindField("LockAxes")->Kind == FieldKind::BVec3);
			CHECK(GetTypeInfo<TestNested>().FindField("Fields")->Kind == FieldKind::JSONObject);
			CHECK(GetTypeInfo<TestNested>().FindField("Payload")->Kind == FieldKind::JSONValue);
			CHECK(GetTypeInfo<TestNested>().FindField("Transform")->StructType == &GetTypeInfo<TestTransform>());
		}

		TEST_CASE("Reflection: ValidateJSON reports at most 32 errors")
		{
			JSON json = JSON::object();
			for (int index = 0; index < 40; ++index)
				json[fmt::format("Unknown{:02}", index)] = index;
			const std::vector<Error> errors = ValidateJSON(GetTypeInfo<TestTransform>(), json);
			REQUIRE(errors.size() == 32);
			CHECK(errors.front().Pointer == "/Unknown00");
			CHECK(errors.back().Pointer == "/Unknown31");
			CHECK(errors.front().Message == "TestTransform has no field 'Unknown00'");
		}
	}

}
