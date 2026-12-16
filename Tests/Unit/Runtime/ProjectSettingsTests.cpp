#include "oxpch.h"

#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/RenderTypes.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Runtime/ProjectSettings.h"
#include "Onyx/Scene/SceneMigrations.h"
#include "Onyx/Scene/SceneSerializer.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		JSON ParseDocument(std::string_view text)
		{
			Result<JSON> document = ParseJSON(text);
			REQUIRE(document.IsOk());
			return std::move(document).GetValue();
		}

		std::string WriteCanonical(const JSON& document)
		{
			Result<std::string> text = WriteJSON(document);
			REQUIRE(text.IsOk());
			return std::move(text).GetValue();
		}

		// The default document with patch merged into it (RFC 7396: an array replaces the old one whole)
		JSON PatchDefaults(std::string_view patch)
		{
			JSON document = ProjectSettingsSerializer::Serialize(ProjectSettings());
			document.merge_patch(ParseDocument(patch));
			return document;
		}

		// One rule violation: the only error is at Pointer, and its hint contains Hint
		struct RuleCase
		{
			std::string_view Patch;
			std::string_view Pointer;
			std::string_view Hint = {};
		};

		constexpr std::array<RuleCase, 17> RuleCases = { {
			{ R"({"Name": ""})", "/Name" },
			{ R"({"Name": "-Dash"})", "/Name" },
			{ R"({"Name": "Trailing "})", "/Name" },
			{ R"({"Name": "Slash/Name"})", "/Name" },
			{ R"({"Name": "CON"})", "/Name" },
			{ R"({"Name": "lpt1"})", "/Name" },
			{ R"({"Physics": {"Layers": [{"CollidesWith": ["Player"], "Name": "Player"}]}})", "/Physics/Layers" },
			{ R"({"Physics": {"Layers": [{"CollidesWith": ["Default", "Enemy"], "Name": "Default"}]}})",
				"/Physics/Layers/0/CollidesWith/1" },
			{ R"({"Physics": {"Layers": [{"CollidesWith": ["Default", "Default"], "Name": "Default"}]}})",
				"/Physics/Layers/0/CollidesWith/1" },
			{ R"({"Physics": {"Layers": [{"CollidesWith": ["Default", "Player"], "Name": "Default"},
				{"CollidesWith": ["Player"], "Name": "Player"}]}})",
				"/Physics/Layers/1/CollidesWith", "add 'Default' to Player.CollidesWith" },
			{ R"({"Physics": {"Layers": [{"CollidesWith": ["Default"], "Name": "Default"},
				{"CollidesWith": [], "Name": "Player"}, {"CollidesWith": [], "Name": "Player"}]}})",
				"/Physics/Layers/2/Name" },
			{ R"({"Physics": {"Layers": [{"CollidesWith": ["Default"], "Name": "Default"},
				{"CollidesWith": [], "Name": "2Fast"}]}})",
				"/Physics/Layers/1/Name" },
			{ R"({"Publishing": {"BundleIdentifier": "spacerace"}})", "/Publishing/BundleIdentifier" },
			{ R"({"Publishing": {"BundleIdentifier": "com.onyx.space_race"}})", "/Publishing/BundleIdentifier" },
			{ R"({"Publishing": {"Version": "1.0.0.0"}})", "/Publishing/Version" },
			{ R"({"Publishing": {"Version": "v1"}})", "/Publishing/Version" },
			{ R"({"Publishing": {"Build": 0}})", "/Publishing/Build" },
		} };

		constexpr AssetHandle MainSceneHandle = AssetHandle(0x5c5c5c5c5c5c5c5c);
		constexpr AssetHandle CratePrefabHandle = AssetHandle(0xc1c1c1c1c1c1c1c1);

	}

	TEST_SUITE("Runtime")
	{
		TEST_CASE(
			"ProjectSettings: defaults round-trip byte-identically and layer, Name and Publishing rules fail with "
			"pointers"
			* OX_TEST_PENDING("3.4"))
		{
			// The writer writes every section in full, and reading it back writes the same bytes
			const JSON defaults = ProjectSettingsSerializer::Serialize(ProjectSettings());
			CHECK(defaults.value("Type", JSON()) == "Project");
			CHECK(defaults.value("FormatVersion", JSON()) == GetProjectMigrations().CurrentVersion);
			for (const std::string_view section : { "Audio", "Name", "Physics", "Publishing", "Rendering", "Scripting",
					 "Simulation", "StartScene", "UI", "Window" })
			{
				CAPTURE(section);
				CHECK(defaults.contains(section));
			}
			CHECK(defaults.size() == 12);
			ReadDiagnostics diagnostics;
			const Result<ProjectSettings> read = ProjectSettingsSerializer::Deserialize(defaults, nullptr, diagnostics);
			REQUIRE(read.IsOk());
			CHECK(diagnostics.Errors.empty());
			CHECK(diagnostics.Warnings.empty());
			const std::string defaultText = WriteCanonical(defaults);
			const std::string rewrittenText = WriteCanonical(ProjectSettingsSerializer::Serialize(read.GetValue()));
			CHECK(rewrittenText == defaultText);

			// Non-default values survive as well
			ProjectSettings custom;
			custom.Name = "Space Race";
			custom.StartScene = MainSceneHandle;
			custom.Window = { .Title = "Space Race!", .Width = 1920, .Height = 1080, .Fullscreen = true };
			custom.Simulation.FixedTimestep = 0.01f;
			custom.Physics.Gravity = { 0.0f, -1.62f, 0.0f };
			custom.Physics.Layers = { { .Name = "Default", .CollidesWith = { "Default", "Player" } },
				{ .Name = "Player", .CollidesWith = { "Default" } } };
			custom.Rendering.Quality = QualityPreset::Low;
			custom.Audio.MasterVolume = 0.5f;
			custom.UI.ReferenceHeight = 720;
			custom.Scripting.MemoryLimitMiB = 64;
			custom.Publishing = { .BundleIdentifier = "com.onyx.space-race", .Version = "2.1", .Build = 42 };
			const JSON customDocument = ProjectSettingsSerializer::Serialize(custom);
			ReadDiagnostics customDiagnostics;
			const Result<ProjectSettings> customRead =
				ProjectSettingsSerializer::Deserialize(customDocument, nullptr, customDiagnostics);
			REQUIRE(customRead.IsOk());
			CHECK(customDiagnostics.Warnings.empty());
			const std::string customText = WriteCanonical(customDocument);
			const std::string customRewrittenText =
				WriteCanonical(ProjectSettingsSerializer::Serialize(customRead.GetValue()));
			CHECK(customRewrittenText == customText);
			CHECK(customRead.GetValue().Physics.Layers.size() == 2);
			CHECK(customRead.GetValue().Publishing.Build == 42);

			// Each rule fails alone at its pointer
			for (const RuleCase& ruleCase : RuleCases)
			{
				CAPTURE(ruleCase.Patch);
				ReadDiagnostics caseDiagnostics;
				const Result<ProjectSettings> result =
					ProjectSettingsSerializer::Deserialize(PatchDefaults(ruleCase.Patch), nullptr, caseDiagnostics);
				REQUIRE_FALSE(result.IsOk());
				CHECK(result.GetError().Code == ErrorCode::ParseError);
				CHECK(result.GetError().Pointer == ruleCase.Pointer);
				REQUIRE(caseDiagnostics.Errors.size() == 1);
				CHECK(caseDiagnostics.Errors[0].Pointer == ruleCase.Pointer);
				CHECK(caseDiagnostics.Errors[0].Hint.find(ruleCase.Hint) != std::string::npos);
			}

			// 17 layers, and a bundle identifier of 156 bytes, are one too many
			JSON tooManyLayers = ProjectSettingsSerializer::Serialize(ProjectSettings());
			JSON& layers = tooManyLayers[JSON::json_pointer("/Physics/Layers")];
			for (uint32_t index = 0; index < 16; index++)
				layers.push_back(
					JSON{ { "CollidesWith", JSON::array() }, { "Name", "Layer" + std::to_string(index) } });
			REQUIRE(layers.size() == 17);
			ReadDiagnostics layerDiagnostics;
			const Result<ProjectSettings> layerResult =
				ProjectSettingsSerializer::Deserialize(tooManyLayers, nullptr, layerDiagnostics);
			REQUIRE_FALSE(layerResult.IsOk());
			CHECK(layerResult.GetError().Pointer == "/Physics/Layers");
			JSON longIdentifier = ProjectSettingsSerializer::Serialize(ProjectSettings());
			longIdentifier[JSON::json_pointer("/Publishing/BundleIdentifier")] = "com." + std::string(152, 'a');
			ReadDiagnostics identifierDiagnostics;
			const Result<ProjectSettings> identifierResult =
				ProjectSettingsSerializer::Deserialize(longIdentifier, nullptr, identifierDiagnostics);
			REQUIRE_FALSE(identifierResult.IsOk());
			CHECK(identifierResult.GetError().Pointer == "/Publishing/BundleIdentifier");

			// The edges that pass
			for (const std::string_view patch : { R"({"Name": "a"})", R"({"Name": "Game_2 - Final"})",
					 R"({"Name": "Console"})", R"({"Publishing": {"BundleIdentifier": "com.example.Game"}})",
					 R"({"Publishing": {"Build": 4294967295, "Version": "10"}})" })
			{
				CAPTURE(patch);
				ReadDiagnostics edgeDiagnostics;
				const Result<ProjectSettings> edge =
					ProjectSettingsSerializer::Deserialize(PatchDefaults(patch), nullptr, edgeDiagnostics);
				CHECK(edge.IsOk());
				CHECK(edgeDiagnostics.Errors.empty());
			}
		}

		TEST_CASE("ProjectSettings: StartScene resolves paths to Scene handles and warns for unknown handles"
			* OX_TEST_PENDING("3.4"))
		{
			AssetRegistry registry;
			AssetMetadata scene;
			scene.Handle = MainSceneHandle;
			scene.Type = AssetType::Scene;
			scene.Path = "Assets/Scenes/Main.oxscene";
			const Result<void> sceneAdded = registry.Add(std::move(scene));
			REQUIRE(sceneAdded.IsOk());
			AssetMetadata prefab;
			prefab.Handle = CratePrefabHandle;
			prefab.Type = AssetType::Prefab;
			prefab.Path = "Assets/Prefabs/Crate.oxprefab";
			const Result<void> prefabAdded = registry.Add(std::move(prefab));
			REQUIRE(prefabAdded.IsOk());

			// A path becomes the handle it names, and the writer writes the handle
			ReadDiagnostics pathDiagnostics;
			const Result<ProjectSettings> byPath = ProjectSettingsSerializer::Deserialize(
				PatchDefaults(R"({"StartScene": "Assets/Scenes/Main.oxscene"})"), &registry, pathDiagnostics);
			REQUIRE(byPath.IsOk());
			CHECK(byPath.GetValue().StartScene == MainSceneHandle);
			CHECK(ProjectSettingsSerializer::Serialize(byPath.GetValue()).value("StartScene", JSON())
				== MainSceneHandle.ToString());

			// The document rule of AssetReference.h (Assets.md section 2.4): another asset type and malformed text are
			// ParseError, and a path that names no registered asset is NotFound, each at the field's pointer
			ReadDiagnostics prefabDiagnostics;
			const Result<ProjectSettings> byPrefabPath = ProjectSettingsSerializer::Deserialize(
				PatchDefaults(R"({"StartScene": "Assets/Prefabs/Crate.oxprefab"})"), &registry, prefabDiagnostics);
			REQUIRE_FALSE(byPrefabPath.IsOk());
			CHECK(byPrefabPath.GetError().Code == ErrorCode::ParseError);
			CHECK(byPrefabPath.GetError().Pointer == "/StartScene");
			ReadDiagnostics malformedDiagnostics;
			const Result<ProjectSettings> malformed = ProjectSettingsSerializer::Deserialize(
				PatchDefaults(R"({"StartScene": "Main scene"})"), &registry, malformedDiagnostics);
			REQUIRE_FALSE(malformed.IsOk());
			CHECK(malformed.GetError().Code == ErrorCode::ParseError);
			CHECK(malformed.GetError().Pointer == "/StartScene");
			ReadDiagnostics missingDiagnostics;
			const Result<ProjectSettings> missing = ProjectSettingsSerializer::Deserialize(
				PatchDefaults(R"({"StartScene": "Assets/Scenes/Missing.oxscene"})"), &registry, missingDiagnostics);
			REQUIRE_FALSE(missing.IsOk());
			CHECK(missing.GetError().Code == ErrorCode::NotFound);
			CHECK(missing.GetError().Pointer == "/StartScene");

			// An unknown handle is kept with a warning; without a registry it is not checked
			const JSON unknownDocument = PatchDefaults(R"({"StartScene": "0123456789abcdef"})");
			ReadDiagnostics unknownDiagnostics;
			const Result<ProjectSettings> unknown =
				ProjectSettingsSerializer::Deserialize(unknownDocument, &registry, unknownDiagnostics);
			REQUIRE(unknown.IsOk());
			CHECK(unknown.GetValue().StartScene == AssetHandle(0x0123456789abcdef));
			REQUIRE(unknownDiagnostics.Warnings.size() == 1);
			CHECK(unknownDiagnostics.Warnings[0].Pointer == "/StartScene");
			ReadDiagnostics handlesOnly;
			const Result<ProjectSettings> unchecked =
				ProjectSettingsSerializer::Deserialize(unknownDocument, nullptr, handlesOnly);
			REQUIRE(unchecked.IsOk());
			CHECK(handlesOnly.Warnings.empty());
		}

		TEST_CASE("ProjectSettings: with InvalidArgument an unknown StartScene handle fails only when the patch sets it"
			* OX_TEST_PENDING("3.4"))
		{
			// project.set_settings reads its patched copy with InvalidArgument (Scene.md section 9): an unknown handle
			// that its patch sets is NotFound, while a stored one whose asset is gone never fails an unrelated patch,
			// because the copy is then read with null assets
			AssetRegistry registry;
			AssetMetadata scene;
			scene.Handle = MainSceneHandle;
			scene.Type = AssetType::Scene;
			scene.Path = "Assets/Scenes/Main.oxscene";
			const Result<void> sceneAdded = registry.Add(std::move(scene));
			REQUIRE(sceneAdded.IsOk());
			const JSON unknownDocument = PatchDefaults(R"({"StartScene": "0123456789abcdef"})");

			// The patch sets StartScene: NotFound at /StartScene
			ReadDiagnostics setDiagnostics;
			const Result<ProjectSettings> set = ProjectSettingsSerializer::Deserialize(
				unknownDocument, &registry, setDiagnostics, ErrorCode::InvalidArgument);
			REQUIRE_FALSE(set.IsOk());
			CHECK(set.GetError().Code == ErrorCode::NotFound);
			CHECK(set.GetError().Pointer == "/StartScene");

			// The stored handle under an unrelated patch: the copy is read with null assets, and nothing is reported
			JSON windowDocument = unknownDocument;
			windowDocument.merge_patch(ParseDocument(R"({"Window": {"Width": 1600}})"));
			ReadDiagnostics windowDiagnostics;
			const Result<ProjectSettings> window = ProjectSettingsSerializer::Deserialize(
				windowDocument, nullptr, windowDiagnostics, ErrorCode::InvalidArgument);
			REQUIRE(window.IsOk());
			CHECK(window.GetValue().Window.Width == 1600);
			CHECK(window.GetValue().StartScene == AssetHandle(0x0123456789abcdef));
			CHECK(windowDiagnostics.Errors.empty());
			CHECK(windowDiagnostics.Warnings.empty());

			// Project.oxproj itself, read with ParseError, keeps the unknown handle with a warning
			ReadDiagnostics fileDiagnostics;
			const Result<ProjectSettings> file =
				ProjectSettingsSerializer::Deserialize(unknownDocument, &registry, fileDiagnostics);
			REQUIRE(file.IsOk());
			REQUIRE(fileDiagnostics.Warnings.size() == 1);
			CHECK(fileDiagnostics.Warnings[0].Pointer == "/StartScene");

			// The other content errors carry the caller's code, and a path that names no registered asset is NotFound
			ReadDiagnostics nameDiagnostics;
			const Result<ProjectSettings> name = ProjectSettingsSerializer::Deserialize(
				PatchDefaults(R"({"Name": ""})"), &registry, nameDiagnostics, ErrorCode::InvalidArgument);
			REQUIRE_FALSE(name.IsOk());
			CHECK(name.GetError().Code == ErrorCode::InvalidArgument);
			CHECK(name.GetError().Pointer == "/Name");
			ReadDiagnostics pathDiagnostics;
			const Result<ProjectSettings> path = ProjectSettingsSerializer::Deserialize(
				PatchDefaults(R"({"StartScene": "Assets/Scenes/Missing.oxscene"})"), &registry, pathDiagnostics,
				ErrorCode::InvalidArgument);
			REQUIRE_FALSE(path.IsOk());
			CHECK(path.GetError().Code == ErrorCode::NotFound);
			CHECK(path.GetError().Pointer == "/StartScene");

			// The registered scene reads as its handle under InvalidArgument too
			ReadDiagnostics knownDiagnostics;
			const Result<ProjectSettings> known =
				ProjectSettingsSerializer::Deserialize(PatchDefaults(R"({"StartScene": "Assets/Scenes/Main.oxscene"})"),
					&registry, knownDiagnostics, ErrorCode::InvalidArgument);
			REQUIRE(known.IsOk());
			CHECK(known.GetValue().StartScene == MainSceneHandle);
		}
	}

}
