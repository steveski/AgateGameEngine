#include "oxpch.h"

#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Migrations.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Runtime/ProjectSettings.h"
#include "Onyx/Scene/Entity.h"
#include "Onyx/Scene/Prefab.h"
#include "Onyx/Scene/Scene.h"
#include "Onyx/Scene/SceneMigrations.h"
#include "Onyx/Scene/SceneSerializer.h"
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

		JSON ParseDocument(std::string_view text)
		{
			Result<JSON> document = ParseJSON(text);
			REQUIRE(document.IsOk());
			return std::move(document).GetValue();
		}

		// The text of the committed fixture repositoryPath (relative to the repository root), read through Platform as
		// every test after Core's reads fixtures (Design/Testing.md §3)
		std::string ReadFixture(const std::string& repositoryPath)
		{
			const Result<Buffer> bytes =
				FileSystem::ReadFile(JoinPath(Testing::GetRepositoryDirectory(), repositoryPath));
			REQUIRE(bytes.IsOk());
			return std::string(bytes.GetValue().GetText());
		}

		std::string WriteCanonical(const JSON& document)
		{
			Result<std::string> text = WriteJSON(document);
			REQUIRE(text.IsOk());
			return std::move(text).GetValue();
		}

		// A test-only Scene v0, in which the entity list was called "Objects"
		Result<JSON> MigrateObjectsToEntities(JSON document)
		{
			JSON entities = std::move(document["Objects"]);
			document.erase("Objects");
			document["Entities"] = std::move(entities);
			return document;
		}

		constexpr std::array<MigrationStep, 1> InjectedSceneSteps = { &MigrateObjectsToEntities };

		constexpr DocumentMigrations InjectedSceneMigrations = {
			.Type = "Scene", .CurrentVersion = 1, .OldestVersion = 0, .Steps = InjectedSceneSteps
		};

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE(
			"SceneMigrations: an injected Scene v0 -> v1 step runs through the serializer" * OX_TEST_PENDING("3.4"))
		{
			const JSON document = ParseDocument(R"({
				"FormatVersion": 0,
				"Name": "Old",
				"Objects": [{"ID": "0a9b8c7d6e5f4a3b", "Name": "Board"}],
				"Type": "Scene"
			})");
			SceneReadContext context;
			context.Migrations = &InjectedSceneMigrations;
			context.SourceName = "Assets/Scenes/Old.oxscene";
			Testing::LogCapture capture;
			capture.Expect(LogLevel::Info, "Migrated Assets/Scenes/Old.oxscene from v0 to v1");
			const Result<Scope<Scene>> scene = SceneSerializer::Deserialize(document, context);
			REQUIRE(scene.IsOk());
			const Entity board = scene.GetValue()->FindEntityByUUID(UUID(0x0a9b8c7d6e5f4a3b));
			REQUIRE(board.IsValid());
			CHECK(board.GetName() == "Board");
			CHECK(scene.GetValue()->GetName() == "Old");
			// The next save writes the current version
			CHECK(SceneSerializer::Serialize(*scene.GetValue()).value("FormatVersion", JSON()) == SceneFormatVersion);

			// The production table starts at v1, so it rejects the same document
			SceneReadContext production;
			production.SourceName = "Assets/Scenes/Old.oxscene";
			const Result<Scope<Scene>> rejected = SceneSerializer::Deserialize(document, production);
			REQUIRE_FALSE(rejected.IsOk());
			CHECK(rejected.GetError().Code == ErrorCode::ParseError);
			CHECK(rejected.GetError().Pointer == "/FormatVersion");
		}

		TEST_CASE("SceneMigrations: every production step has fixtures and newer versions fail with VersionTooNew"
			* OX_TEST_PENDING("3.4"))
		{
			const std::array<const DocumentMigrations*, 3> tables = { &GetSceneMigrations(), &GetPrefabMigrations(),
				&GetProjectMigrations() };
			CHECK(tables[0]->Type == "Scene");
			CHECK(tables[1]->Type == "Prefab");
			CHECK(tables[2]->Type == "Project");
			// Scene and Prefab share the entity schema and bump together
			CHECK(tables[0]->CurrentVersion == SceneFormatVersion);
			CHECK(tables[1]->CurrentVersion == SceneFormatVersion);

			// Every step ships the fixtures Tests/Data/Migrations/<Type>/V<N>.json and V<N+1>.json and turns the first
			// into the second
			for (const DocumentMigrations* migrations : tables)
			{
				CAPTURE(migrations->Type);
				REQUIRE(migrations->Steps.size() == migrations->CurrentVersion - migrations->OldestVersion);
				for (uint32_t version = migrations->OldestVersion; version < migrations->CurrentVersion; version++)
				{
					const std::string directory = "Tests/Data/Migrations/" + std::string(migrations->Type) + "/V";
					const std::string from = directory + std::to_string(version) + ".json";
					const std::string to = directory + std::to_string(version + 1) + ".json";
					CAPTURE(from);
					const DocumentMigrations oneStep = { .Type = migrations->Type,
						.CurrentVersion = version + 1,
						.OldestVersion = migrations->OldestVersion,
						.Steps = migrations->Steps.first(version + 1 - migrations->OldestVersion) };
					const Result<JSON> migrated = MigrateDocument(ParseDocument(ReadFixture(from)), oneStep, from);
					REQUIRE(migrated.IsOk());
					const std::string migratedText = WriteCanonical(migrated.GetValue());
					const std::string expectedText = ReadFixture(to);
					CHECK(migratedText == expectedText);
				}
			}

			// A newer FormatVersion fails with VersionTooNew at /FormatVersion for each document type
			JSON scene = ParseDocument(R"({"Entities": [], "Name": "Future", "Type": "Scene"})");
			scene["FormatVersion"] = tables[0]->CurrentVersion + 1;
			SceneReadContext sceneContext;
			const Result<Scope<Scene>> newerScene = SceneSerializer::Deserialize(scene, sceneContext);
			REQUIRE_FALSE(newerScene.IsOk());
			CHECK(newerScene.GetError().Code == ErrorCode::VersionTooNew);
			CHECK(newerScene.GetError().Pointer == "/FormatVersion");

			JSON prefab = ParseDocument(R"({"Entities": [{"ID": "0a9b8c7d6e5f4a3b", "Name": "Crate"}], "Name": "Crate",
				"Type": "Prefab"})");
			prefab["FormatVersion"] = tables[1]->CurrentVersion + 1;
			SceneReadContext prefabContext;
			const Result<Ref<const Prefab>> newerPrefab = Prefab::Load(prefab, prefabContext);
			REQUIRE_FALSE(newerPrefab.IsOk());
			CHECK(newerPrefab.GetError().Code == ErrorCode::VersionTooNew);

			JSON project = ProjectSettingsSerializer::Serialize(ProjectSettings());
			project["FormatVersion"] = tables[2]->CurrentVersion + 1;
			ReadDiagnostics projectDiagnostics;
			const Result<ProjectSettings> newerProject =
				ProjectSettingsSerializer::Deserialize(project, nullptr, projectDiagnostics);
			REQUIRE_FALSE(newerProject.IsOk());
			CHECK(newerProject.GetError().Code == ErrorCode::VersionTooNew);
		}
	}

}
