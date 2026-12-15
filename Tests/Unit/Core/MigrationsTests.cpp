#include "oxpch.h"

#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Migrations.h"
#include "Onyx/Core/Reflection.h"
#include "Onyx/Core/Result.h"
#include "Support/FixtureFile.h"
#include "Support/LogCapture.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace Onyx {

	namespace {

		// MigrationTest, a test-only document type (Arch §8.2): v0 has a uniform "Size", v1 replaces it with a
		// "Scale" vector, v2 moves "Name" into a "Label" object. Each step is pure and fails with ParseError on a
		// document it cannot upgrade.
		Result<JSON> MigrateSizeToScale(JSON document)
		{
			const auto size = document.find("Size");
			if (size == document.end() || !size->is_number())
			{
				return Error{ .Code = ErrorCode::ParseError,
					.Message = "A v0 MigrationTest needs a numeric 'Size'",
					.Pointer = "/Size" };
			}
			JSON scale = JSON::array({ *size, *size, *size });
			document.erase("Size");
			document["Scale"] = std::move(scale);
			return document;
		}

		Result<JSON> MigrateNameToLabel(JSON document)
		{
			const auto name = document.find("Name");
			if (name == document.end() || !name->is_string())
			{
				return Error{ .Code = ErrorCode::ParseError,
					.Message = "A v1 MigrationTest needs a string 'Name'",
					.Pointer = "/Name" };
			}
			JSON label = { { "Text", *name }, { "Visible", true } };
			document.erase("Name");
			document["Label"] = std::move(label);
			return document;
		}

		constexpr std::array<MigrationStep, 2> MigrationTestSteps = { &MigrateSizeToScale, &MigrateNameToLabel };

		constexpr DocumentMigrations MigrationTestMigrations = {
			.Type = "MigrationTest", .CurrentVersion = 2, .OldestVersion = 0, .Steps = MigrationTestSteps
		};

		// The same type when v1 was current: only the first step
		constexpr DocumentMigrations MigrationTestV1Migrations = { .Type = "MigrationTest",
			.CurrentVersion = 1,
			.OldestVersion = 0,
			.Steps = std::span<const MigrationStep>(MigrationTestSteps).first(1) };

		struct Fixture
		{
			std::string Path = {};
			std::string Text = {};
			JSON Value = {};
		};

		Fixture ReadFixture(std::string_view path)
		{
			Result<std::string> text = Testing::ReadFixtureFile(path);
			REQUIRE_MESSAGE(text.IsOk(), text.GetError().ToString());
			JSONParseOptions options;
			options.SourceName = path;
			Result<JSON> value = ParseJSON(text.GetValue(), options);
			REQUIRE_MESSAGE(value.IsOk(), value.GetError().ToString());
			return Fixture{
				.Path = std::string(path), .Text = std::move(text).GetValue(), .Value = std::move(value).GetValue()
			};
		}

		JSON Migrate(const Fixture& fixture, const DocumentMigrations& migrations)
		{
			Result<JSON> migrated = MigrateDocument(fixture.Value, migrations, fixture.Path);
			REQUIRE_MESSAGE(migrated.IsOk(), migrated.GetError().ToString());
			return std::move(migrated).GetValue();
		}

		Error MigrateInvalid(JSON document, const DocumentMigrations& migrations = MigrationTestMigrations)
		{
			Result<JSON> migrated = MigrateDocument(std::move(document), migrations, "Test.json");
			REQUIRE_FALSE(migrated.IsOk());
			return migrated.GetError();
		}

		// The text, or the error in angle brackets; it never throws, so a CHECK may compare it
		std::string Write(const JSON& value)
		{
			Result<std::string> written = WriteJSON(value);
			if (!written.IsOk())
				return "<" + written.GetError().ToString() + ">";
			return std::move(written).GetValue();
		}

		// A reflected document type of the envelope tests
		struct EnvelopeTestDocument
		{
			int32_t Count = 3;
			std::string Name = {};
		};

		Result<JSON> MigrateRenameTitle(JSON document)
		{
			const auto title = document.find("Title");
			if (title != document.end())
			{
				JSON name = *title;
				document.erase("Title");
				document["Name"] = std::move(name);
			}
			return document;
		}

		constexpr std::array<MigrationStep, 1> EnvelopeTestSteps = { &MigrateRenameTitle };

		constexpr DocumentMigrations EnvelopeTestMigrations = {
			.Type = "EnvelopeTest", .CurrentVersion = 2, .OldestVersion = 1, .Steps = EnvelopeTestSteps
		};

	}

	template<>
	void DescribeType(TypeBuilder<EnvelopeTestDocument>& type)
	{
		type.Name("EnvelopeTestDocument").Documentation("A reflected document of the envelope tests.");
		type.Field("Count", &EnvelopeTestDocument::Count, "How many there are.");
		type.Field("Name", &EnvelopeTestDocument::Name, "What it is called.");
	}

	TEST_SUITE("Core")
	{
		TEST_CASE(
			"MigrateDocument: the MigrationTest V0 -> V1 -> V2 fixtures migrate, a missing Type is ParseError and a "
			"newer version is VersionTooNew")
		{
			const Fixture v0 = ReadFixture("Tests/Data/Migrations/MigrationTest/V0.json");
			const Fixture v1 = ReadFixture("Tests/Data/Migrations/MigrationTest/V1.json");
			const Fixture v2 = ReadFixture("Tests/Data/Migrations/MigrationTest/V2.json");

			{
				// Each step on its own: V0 → V1 with the table of v1, then V1 → V2
				Testing::LogCapture capture;
				capture.Expect(LogLevel::Info, "Migrated Tests/Data/Migrations/MigrationTest/V0.json from v0 to v1");
				const JSON migrated = Migrate(v0, MigrationTestV1Migrations);
				CHECK(migrated == v1.Value);
				CHECK(Write(migrated) == v1.Text);
			}
			{
				Testing::LogCapture capture;
				capture.Expect(LogLevel::Info, "Migrated Tests/Data/Migrations/MigrationTest/V1.json from v1 to v2");
				const JSON migrated = Migrate(v1, MigrationTestMigrations);
				CHECK(migrated == v2.Value);
				CHECK(Write(migrated) == v2.Text);
			}
			{
				// Both steps in order, one log line each
				Testing::LogCapture capture;
				capture.Expect(LogLevel::Info, "from v0 to v1");
				capture.Expect(LogLevel::Info, "from v1 to v2");
				capture.Expect(LogLevel::Info, "Migrated Tests/Data/Migrations/MigrationTest/V0.json", 2);
				const JSON migrated = Migrate(v0, MigrationTestMigrations);
				CHECK(migrated == v2.Value);
				CHECK(Write(migrated) == v2.Text);
			}
			{
				// A current document passes unchanged, without a log line
				Testing::LogCapture capture;
				const JSON migrated = Migrate(v2, MigrationTestMigrations);
				CHECK(migrated == v2.Value);
				CHECK(capture.GetEntries().empty());
			}

			JSON untyped = v0.Value;
			untyped.erase("Type");
			Error error = MigrateInvalid(std::move(untyped));
			CHECK(error.Code == ErrorCode::ParseError);
			CHECK(error.Message == "Test.json has no 'Type'; expected 'MigrationTest'");
			CHECK(error.Pointer == "/Type");

			JSON newer = v2.Value;
			newer["FormatVersion"] = 3;
			error = MigrateInvalid(std::move(newer));
			CHECK(error.Code == ErrorCode::VersionTooNew);
			CHECK(error.Message == "Test.json has FormatVersion 3, newer than the version 2 this build reads");
			CHECK(error.Pointer == "/FormatVersion");
			CHECK_FALSE(error.Hint.empty());
		}

		TEST_CASE("MigrateDocument: FormatVersion, Type and step failures")
		{
			const JSON v0 = { { "FormatVersion", 0 }, { "Name", "Crate" }, { "Size", 1 }, { "Type", "MigrationTest" } };

			JSON document = v0;
			document.erase("FormatVersion");
			Error error = MigrateInvalid(document);
			CHECK(error.Code == ErrorCode::ParseError);
			CHECK(
				error.Message == "Test.json has no 'FormatVersion'; a 'MigrationTest' document needs one from 0 to 2");
			CHECK(error.Pointer == "/FormatVersion");

			for (const JSON& version : { JSON("1"), JSON(1.5), JSON(nullptr), JSON::array({ 1 }) })
			{
				CAPTURE(version.type_name());
				document = v0;
				document["FormatVersion"] = version;
				error = MigrateInvalid(document);
				CHECK(error.Code == ErrorCode::ParseError);
				CHECK(error.Message.starts_with("Test.json has a FormatVersion that is not an integer"));
				CHECK(error.Pointer == "/FormatVersion");
			}

			// An integral number counts as an integer (JSON Schema 2020-12); FormatVersion is written back as one
			document = v0;
			document["FormatVersion"] = 1.0;
			document["Scale"] = JSON::array({ 1, 1, 1 });
			document.erase("Size");
			Result<JSON> migrated = MigrateDocument(document, MigrationTestMigrations, "Test.json");
			REQUIRE(migrated.IsOk());
			CHECK(migrated.GetValue()["FormatVersion"].is_number_unsigned());
			CHECK(migrated.GetValue()["FormatVersion"].get<uint32_t>() == 2);

			const DocumentMigrations fromOne = { .Type = "MigrationTest",
				.CurrentVersion = 2,
				.OldestVersion = 1,
				.Steps = std::span<const MigrationStep>(MigrationTestSteps).subspan(1) };
			error = MigrateInvalid(v0, fromOne);
			CHECK(error.Code == ErrorCode::ParseError);
			CHECK(error.Message == "Test.json has FormatVersion 0, older than the oldest version 1 this build reads");
			document = v0;
			document["FormatVersion"] = -1;
			const Error negative = MigrateInvalid(document);
			CHECK(negative.Code == ErrorCode::ParseError);

			document = v0;
			document["Type"] = "Scene";
			error = MigrateInvalid(document);
			CHECK(error.Code == ErrorCode::ParseError);
			CHECK(error.Message == "Test.json has the Type 'Scene', not 'MigrationTest'");
			CHECK(error.Pointer == "/Type");
			// A long Type is quoted by its first 64 bytes
			document["Type"] = std::string(200, 'T');
			error = MigrateInvalid(document);
			CHECK(error.Message == "Test.json has the Type '" + std::string(64, 'T') + "...', not 'MigrationTest'");
			document["Type"] = 7;
			error = MigrateInvalid(document);
			CHECK(error.Message == "Test.json has a Type that is an integer, not 'MigrationTest'");

			error = MigrateInvalid(JSON::array({ 1, 2 }));
			CHECK(error.Code == ErrorCode::ParseError);
			CHECK(error.Message == "Test.json must be a JSON object, not an array");

			// A failing step's error comes back unchanged, and the steps before it have logged
			document = v0;
			document.erase("Size");
			error = MigrateInvalid(document);
			CHECK(error.Code == ErrorCode::ParseError);
			CHECK(error.Message == "A v0 MigrationTest needs a numeric 'Size'");
			CHECK(error.Pointer == "/Size");
			{
				Testing::LogCapture capture;
				capture.Expect(LogLevel::Info, "Migrated Test.json from v0 to v1");
				document = v0;
				document["Name"] = 5;
				error = MigrateInvalid(document);
				CHECK(error.Message == "A v1 MigrationTest needs a string 'Name'");
			}

			// A table with the wrong number of steps is a programmer error
			const DocumentMigrations broken = {
				.Type = "MigrationTest", .CurrentVersion = 3, .OldestVersion = 0, .Steps = MigrationTestSteps
			};
			CHECK_THROWS_AS(static_cast<void>(MigrateDocument(v0, broken, "Test.json")), Testing::AssertionFailure);
		}

		TEST_CASE("ToDocument: the envelope surrounds every field and FromDocument strips it")
		{
			const TypeInfo& type = GetTypeInfo<EnvelopeTestDocument>();
			const EnvelopeTestDocument original = { .Count = 7, .Name = "Seven" };
			const JSON document = ToDocument(type, &original, EnvelopeTestMigrations);
			CHECK(Write(document)
				== "{\n\t\"Count\": 7,\n\t\"FormatVersion\": 2,\n\t\"Name\": \"Seven\",\n\t\"Type\": "
				   "\"EnvelopeTest\"\n}\n");

			EnvelopeTestDocument read = {};
			REQUIRE(FromDocument(type, document, &read, EnvelopeTestMigrations, "Envelope.json").IsOk());
			CHECK(read.Count == 7);
			CHECK(read.Name == "Seven");

			// Old versions migrate first; missing fields keep the instance's values
			EnvelopeTestDocument migrated = {};
			const JSON v1 = { { "FormatVersion", 1 }, { "Title", "Old" }, { "Type", "EnvelopeTest" } };
			{
				Testing::LogCapture capture;
				capture.Expect(LogLevel::Info, "Migrated Old.json from v1 to v2");
				REQUIRE(FromDocument(type, v1, &migrated, EnvelopeTestMigrations, "Old.json").IsOk());
			}
			CHECK(migrated.Name == "Old");
			CHECK(migrated.Count == 3);

			// Document errors are ParseError and name the document, also when the caller asks for InvalidArgument
			JSON unknown = document;
			unknown["Cont"] = 1;
			JSONReadOptions options;
			options.Code = ErrorCode::InvalidArgument;
			Result<void> failed = FromDocument(type, unknown, &read, EnvelopeTestMigrations, "Envelope.json", options);
			REQUIRE_FALSE(failed.IsOk());
			CHECK(failed.GetError().Code == ErrorCode::ParseError);
			CHECK(failed.GetError().Message.starts_with("Envelope.json: "));
			CHECK(failed.GetError().Pointer == "/Cont");

			JSON newer = document;
			newer["FormatVersion"] = 3;
			failed = FromDocument(type, newer, &read, EnvelopeTestMigrations, "Envelope.json");
			REQUIRE_FALSE(failed.IsOk());
			CHECK(failed.GetError().Code == ErrorCode::VersionTooNew);
		}

		TEST_CASE("GenerateDocumentSchema: the type's schema requires FormatVersion and Type")
		{
			const TypeInfo& type = GetTypeInfo<EnvelopeTestDocument>();
			const JSON fieldsSchema = GenerateJSONSchema(type);
			const JSON schema = GenerateDocumentSchema(type, EnvelopeTestMigrations);

			// at() throws on a missing key, which fails the case
			const JSON& formatVersion = schema.at("properties").at("FormatVersion");
			CHECK(formatVersion.at("type") == "integer");
			CHECK(formatVersion.at("minimum") == 1);
			CHECK(formatVersion.at("maximum") == 2);
			CHECK(formatVersion.at("description").is_string());
			const JSON& documentType = schema.at("properties").at("Type");
			CHECK(documentType.at("type") == "string");
			CHECK(documentType.at("enum") == JSON::array({ "EnvelopeTest" }));
			CHECK(documentType.at("description").is_string());

			// The envelope keys come first in required, then the type's own; everything else is the type's schema
			const JSON& required = schema.at("required");
			REQUIRE(required.is_array());
			REQUIRE(required.size() >= 2);
			CHECK(required[0] == "FormatVersion");
			CHECK(required[1] == "Type");
			JSON stripped = schema;
			stripped["properties"].erase("FormatVersion");
			stripped["properties"].erase("Type");
			JSON fieldsRequired = stripped["required"];
			fieldsRequired.erase(fieldsRequired.begin(), fieldsRequired.begin() + 2);
			if (fieldsRequired.empty())
				stripped.erase("required");
			else
				stripped["required"] = fieldsRequired;
			CHECK(stripped == fieldsSchema);
			CHECK(schema.at("properties").contains("Count"));
			CHECK(schema.at("properties").contains("Name"));
		}
	}

}
