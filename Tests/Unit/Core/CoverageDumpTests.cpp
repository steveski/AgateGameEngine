#include "oxpch.h"

#include "Onyx/Core/CoverageDump.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Migrations.h"
#include "Onyx/Core/Reflection.h"
#include "Onyx/Core/Result.h"
#include "Support/FixtureFile.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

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

		// The text, or the error in angle brackets; it never throws, so a CHECK may compare it
		std::string Write(const JSON& value)
		{
			Result<std::string> text = WriteJSON(value);
			if (!text.IsOk())
				return "<" + text.GetError().ToString() + ">";
			return std::move(text).GetValue();
		}

		// The Lua bindings dump of Testing.md §6.2's example, with one zero entry
		CoverageDump MakeDump()
		{
			CoverageDump dump;
			dump.Kind = CoverageKind::LuaBindings;
			dump.Producer = "OnyxPlayer";
			dump.Project = "FeatureTest";
			dump.TestCase = "FeatureTest: OnyxPlayer --project run passes";
			dump.BuildID = "3f2a9c1";
			dump.Pid = 48211;
			dump.Entries =
				Parse(R"({"Callback.OnUpdate": 2999, "Physics.Raycast": 4, "Vec3.__mul#2": 1, "Vec3.Zero@Get": 0})");
			dump.Asserted = Parse(R"({"Physics.Raycast": 3, "Vec3.__mul#2": 1})");
			dump.UniverseHash = ComputeCoverageUniverseHash(dump.Entries);
			return dump;
		}

		void CheckEqual(const CoverageDump& actual, const CoverageDump& expected)
		{
			CHECK(actual.Kind == expected.Kind);
			CHECK(actual.Producer == expected.Producer);
			CHECK(actual.Project == expected.Project);
			CHECK(actual.TestCase == expected.TestCase);
			CHECK(actual.BuildID == expected.BuildID);
			CHECK(actual.Pid == expected.Pid);
			CHECK(actual.Entries == expected.Entries);
			CHECK(actual.Asserted == expected.Asserted);
			CHECK(actual.UniverseHash == expected.UniverseHash);
		}

	}

	TEST_SUITE("Core")
	{
		TEST_CASE("CoverageDump: canonical round trip, Asserted included")
		{
			const TypeInfo& type = GetTypeInfo<CoverageDump>();
			const DocumentMigrations& migrations = GetCoverageDumpMigrations();
			CHECK(migrations.Type == "CoverageDump");
			CHECK(migrations.CurrentVersion == 1);
			CHECK(migrations.OldestVersion == 1);
			CHECK(migrations.Steps.empty());

			// The reflected fields are the dump's members; the document envelope adds FormatVersion and Type
			REQUIRE(type.GetFields().size() == 9);
			CHECK(type.GetName() == "CoverageDump");
			CHECK(type.FindField("Kind")->EnumNames
				== std::vector<std::string>{ "Commands", "LuaBindings", "ComponentFields", "Components" });
			CHECK(type.FindField("Entries")->Kind == FieldKind::JSONObject);
			CHECK(type.FindField("Asserted")->Kind == FieldKind::JSONObject);
			CHECK(type.FindField("Pid")->Kind == FieldKind::UInt);
			CHECK(type.FindField("FormatVersion") == nullptr);

			// UniverseHash is FNV-1a 64 over the IDs in key order joined by "\n" (Testing.md §6.2), computed
			// independently with Python's integers
			const CoverageDump dump = MakeDump();
			CHECK(dump.UniverseHash == "565d8e3ed23b0869");
			CHECK(ComputeCoverageUniverseHash(JSON::object()) == "cbf29ce484222325");
			CHECK(ComputeCoverageUniverseHash(Parse(R"({"A": 0})")) == "af63fc4c860222ec");
			// Counts never enter the hash: every producer of one universe reports the same value
			CHECK(ComputeCoverageUniverseHash(Parse(R"({"A": 7})")) == "af63fc4c860222ec");

			// ToDocument and WriteJSON give the committed canonical bytes, Asserted included
			const std::string text = Write(ToDocument(type, &dump, migrations));
			const Result<std::string> fixture = Testing::ReadFixtureFile("Tests/Data/Core/CoverageDump.json");
			REQUIRE_MESSAGE(fixture.IsOk(), fixture.GetError().ToString());
			CHECK(text == fixture.GetValue());

			// FromDocument reads them back into an equal dump, which writes the same bytes again
			CoverageDump readBack;
			const Result<void> read = FromDocument(type, Parse(text), &readBack, migrations, "CoverageDump.json");
			REQUIRE_MESSAGE(read.IsOk(), read.GetError().ToString());
			CheckEqual(readBack, dump);
			CHECK(Write(ToDocument(type, &readBack, migrations)) == text);

			// A Commands dump has an empty Asserted object, which round-trips as {}
			CoverageDump commands;
			commands.Producer = "OnyxEditorTests";
			commands.Pid = 7;
			commands.Entries = Parse(R"({"scene.create_entity": 3, "scene.delete_entity": 0})");
			commands.UniverseHash = ComputeCoverageUniverseHash(commands.Entries);
			const std::string commandsText = Write(ToDocument(type, &commands, migrations));
			CHECK(commandsText.find("\t\"Asserted\": {},\n") != std::string::npos);
			CoverageDump commandsBack;
			const Result<void> commandsRead =
				FromDocument(type, Parse(commandsText), &commandsBack, migrations, "Commands.json");
			REQUIRE_MESSAGE(commandsRead.IsOk(), commandsRead.GetError().ToString());
			CheckEqual(commandsBack, commands);

			// The strict reader rejects what no dump holds: an unknown key, a kind name in another casing, and
			// Entries that is no object
			CoverageDump rejected;
			const JSON unknownKey = Parse(R"({"Entrys": {}, "FormatVersion": 1, "Type": "CoverageDump"})");
			const Result<void> unknownRead = FromDocument(type, unknownKey, &rejected, migrations, "Bad.json");
			REQUIRE_FALSE(unknownRead.IsOk());
			CHECK(unknownRead.GetError().Code == ErrorCode::ParseError);
			CHECK(unknownRead.GetError().Message
				== "Bad.json: CoverageDump has no field 'Entrys'; did you mean 'Entries'?");
			CHECK(unknownRead.GetError().Pointer == "/Entrys");
			const JSON badKind = Parse(R"({"FormatVersion": 1, "Kind": "luaBindings", "Type": "CoverageDump"})");
			const Result<void> kindRead = FromDocument(type, badKind, &rejected, migrations, "Bad.json");
			REQUIRE_FALSE(kindRead.IsOk());
			CHECK(kindRead.GetError().Message
				== "Bad.json: CoverageDump.Kind has no value 'luaBindings'; did you mean 'LuaBindings'?");
			const JSON badEntries = Parse(R"({"Entries": [], "FormatVersion": 1, "Type": "CoverageDump"})");
			const Result<void> entriesRead = FromDocument(type, badEntries, &rejected, migrations, "Bad.json");
			REQUIRE_FALSE(entriesRead.IsOk());
			CHECK(entriesRead.GetError().Message == "Bad.json: CoverageDump.Entries must be an object, not an array");
			CHECK(entriesRead.GetError().Pointer == "/Entries");
		}
	}

}
