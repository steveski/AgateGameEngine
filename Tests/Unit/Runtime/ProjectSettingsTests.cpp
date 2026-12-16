#include "oxpch.h"

#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Log.h"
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

		// The default document with the Publishing members of publishing merged into it
		JSON PatchPublishing(const JSON& publishing)
		{
			JSON document = ProjectSettingsSerializer::Serialize(ProjectSettings());
			document.merge_patch(JSON{ { "Publishing", publishing } });
			return document;
		}

		std::vector<std::string> GetPointers(const std::vector<Error>& errors)
		{
			std::vector<std::string> pointers;
			pointers.reserve(errors.size());
			for (const Error& error : errors)
				pointers.push_back(error.Pointer);
			return pointers;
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

		// The registry of the StartScene cases: MainSceneHandle is a Scene and CratePrefabHandle a Prefab
		void RegisterStartSceneAssets(AssetRegistry& registry)
		{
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
		}

	}

	TEST_SUITE("Runtime")
	{
		TEST_CASE(
			"ProjectSettings: defaults round-trip byte-identically and layer, Name and Publishing rules fail with "
			"pointers")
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

		TEST_CASE("ProjectSettings: StartScene resolves paths to Scene handles and warns for unknown handles")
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

		TEST_CASE(
			"ProjectSettings: with InvalidArgument an unknown StartScene handle fails only when the patch sets it")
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

		TEST_CASE("ProjectSettings: every Publishing rule edge passes, or fails alone at its field")
		{
			// 155 bytes is the longest identifier; the pattern is ASCII, so its bytes and code points agree
			const std::string longestIdentifier = "com." + std::string(151, 'a');
			REQUIRE(longestIdentifier.size() == 155);
			const std::vector<JSON> passing = { JSON{ { "BundleIdentifier", "" } },
				JSON{ { "BundleIdentifier", "a.b" } }, JSON{ { "BundleIdentifier", "-.-" } },
				JSON{ { "BundleIdentifier", "Com.Example-2.Game-3" } },
				JSON{ { "BundleIdentifier", longestIdentifier } }, JSON{ { "Version", "0" } },
				JSON{ { "Version", "1.2" } }, JSON{ { "Version", "007.10.4294967296" } }, JSON{ { "Build", 1 } },
				JSON{ { "Build", 4294967295u } }, JSON{ { "Build", 2.0 } } };
			for (const JSON& publishing : passing)
			{
				const std::string patch = WriteCanonical(publishing);
				CAPTURE(patch);
				ReadDiagnostics diagnostics;
				const Result<ProjectSettings> result =
					ProjectSettingsSerializer::Deserialize(PatchPublishing(publishing), nullptr, diagnostics);
				REQUIRE(result.IsOk());
				CHECK(diagnostics.Errors.empty());
				// The value reads as written: the canonical writer gives back the patched members
				const JSON written = ProjectSettingsSerializer::Serialize(result.GetValue());
				for (const auto& [key, value] : publishing.items())
					CHECK(written[JSON::json_pointer("/Publishing")][key] == value);
			}

			// One rule broken at a time: one error, at the field
			const std::vector<JSON> failing = { JSON{ { "BundleIdentifier", "a" } },
				JSON{ { "BundleIdentifier", "a." } }, JSON{ { "BundleIdentifier", ".a" } },
				JSON{ { "BundleIdentifier", "a..b" } }, JSON{ { "BundleIdentifier", "com.exa mple" } },
				// U+00E4 in UTF-8; the last one has 155 code points, but 156 bytes
				JSON{ { "BundleIdentifier", "com.ex\xC3\xA4mple" } },
				JSON{ { "BundleIdentifier", longestIdentifier + "a" } },
				JSON{ { "BundleIdentifier", "com." + std::string(150, 'a') + "\xC3\xA4" } },
				JSON{ { "BundleIdentifier", 5 } }, JSON{ { "Version", "" } }, JSON{ { "Version", "1." } },
				JSON{ { "Version", ".1" } }, JSON{ { "Version", "1..2" } }, JSON{ { "Version", "1.2.3.4" } },
				JSON{ { "Version", "1.a" } }, JSON{ { "Version", "-1" } }, JSON{ { "Version", "1 " } },
				// U+FF11, a fullwidth digit one, in UTF-8
				JSON{ { "Version", "\xEF\xBC\x91" } }, JSON{ { "Version", 1 } }, JSON{ { "Build", 0 } },
				JSON{ { "Build", 4294967296u } }, JSON{ { "Build", -1 } }, JSON{ { "Build", 1.5 } },
				JSON{ { "Build", "1" } } };
			for (const JSON& publishing : failing)
			{
				const std::string patch = WriteCanonical(publishing);
				CAPTURE(patch);
				const std::string pointer = AppendJSONPointer("/Publishing", publishing.begin().key());
				ReadDiagnostics diagnostics;
				const Result<ProjectSettings> result =
					ProjectSettingsSerializer::Deserialize(PatchPublishing(publishing), nullptr, diagnostics);
				REQUIRE_FALSE(result.IsOk());
				CHECK(result.GetError().Code == ErrorCode::ParseError);
				CHECK(result.GetError().Pointer == pointer);
				CHECK(GetPointers(diagnostics.Errors) == std::vector<std::string>{ pointer });
			}
		}

		TEST_CASE("ProjectSettings: device names fail in any case, and the names around them pass")
		{
			for (const std::string_view name : { "con", "Lpt9", "CON", "nul", "Aux", "pRn", "COM1", "com9", "LPT1" })
			{
				CAPTURE(name);
				ReadDiagnostics diagnostics;
				const Result<ProjectSettings> result = ProjectSettingsSerializer::Deserialize(
					PatchDefaults(fmt::format(R"({{"Name": "{}"}})", name)), nullptr, diagnostics);
				REQUIRE_FALSE(result.IsOk());
				REQUIRE(diagnostics.Errors.size() == 1);
				CHECK(diagnostics.Errors[0].Pointer == "/Name");
				CHECK(diagnostics.Errors[0].Message.starts_with("Project.oxproj: "));
				CHECK(diagnostics.Errors[0].Message.find("device name") != std::string::npos);
			}
			for (const std::string_view name : { "Cons", "COM10", "LPT10", "NULL", "AUX 2", "Com1x", "LPT" })
			{
				CAPTURE(name);
				ReadDiagnostics diagnostics;
				const Result<ProjectSettings> result = ProjectSettingsSerializer::Deserialize(
					PatchDefaults(fmt::format(R"({{"Name": "{}"}})", name)), nullptr, diagnostics);
				REQUIRE(result.IsOk());
				CHECK(result.GetValue().Name == name);
				CHECK(diagnostics.Errors.empty());
			}
		}

		TEST_CASE("ProjectSettings: unknown keys in nested sections fail at their pointer with a suggestion")
		{
			struct UnknownKeyCase
			{
				std::string_view Patch;
				std::string_view Pointer;
				std::string_view Suggestion;
			};
			constexpr std::array<UnknownKeyCase, 8> Cases = { {
				{ R"({"StartScen": "5c5c5c5c5c5c5c5c"})", "/StartScen", "did you mean 'StartScene'?" },
				{ R"({"Window": {"Widht": 1280}})", "/Window/Widht", "did you mean 'Width'?" },
				{ R"({"Simulation": {"FixedTimeStep": 0.02}})", "/Simulation/FixedTimeStep",
					"did you mean 'FixedTimestep'?" },
				{ R"({"Physics": {"Gravty": [0, -1, 0]}})", "/Physics/Gravty", "did you mean 'Gravity'?" },
				{ R"({"Physics": {"Layers": [{"ColidesWith": ["Default"], "Name": "Default"}]}})",
					"/Physics/Layers/0/ColidesWith", "did you mean 'CollidesWith'?" },
				{ R"({"Audio": {"MasterVolum": 0.5}})", "/Audio/MasterVolum", "did you mean 'MasterVolume'?" },
				{ R"({"Scripting": {"MemoryLimitMB": 64}})", "/Scripting/MemoryLimitMB",
					"did you mean 'MemoryLimitMiB'?" },
				{ R"({"Publishing": {"Buld": 2}})", "/Publishing/Buld", "did you mean 'Build'?" },
			} };
			for (const UnknownKeyCase& unknownKey : Cases)
			{
				CAPTURE(unknownKey.Patch);
				ReadDiagnostics diagnostics;
				const Result<ProjectSettings> result =
					ProjectSettingsSerializer::Deserialize(PatchDefaults(unknownKey.Patch), nullptr, diagnostics);
				REQUIRE_FALSE(result.IsOk());
				CHECK(result.GetError().Code == ErrorCode::ParseError);
				REQUIRE(diagnostics.Errors.size() == 1);
				const Error& error = diagnostics.Errors[0];
				CHECK(error.Pointer == unknownKey.Pointer);
				CHECK(error.Message.starts_with("Project.oxproj: "));
				CHECK(error.Message.find(unknownKey.Suggestion) != std::string::npos);
			}
		}

		TEST_CASE("ProjectSettings: the first error carries the count of the others, and at most 50 are kept")
		{
			// One error per broken rule, in field order; the result is the first with the count of the others
			ReadDiagnostics threeDiagnostics;
			const Result<ProjectSettings> three = ProjectSettingsSerializer::Deserialize(
				PatchDefaults(R"({"Audio": {"MasterVolume": 2}, "Name": "", "Window": {"Width": 1}})"), nullptr,
				threeDiagnostics);
			REQUIRE_FALSE(three.IsOk());
			CHECK(GetPointers(threeDiagnostics.Errors)
				== std::vector<std::string>{ "/Name", "/Window/Width", "/Audio/MasterVolume" });
			CHECK(three.GetError().Pointer == "/Name");
			CHECK(three.GetError().Message.starts_with("Project.oxproj: "));
			CHECK(three.GetError().Message.ends_with(" (and 2 more)"));

			// A single error has no count
			ReadDiagnostics oneDiagnostics;
			const Result<ProjectSettings> one =
				ProjectSettingsSerializer::Deserialize(PatchDefaults(R"({"Name": ""})"), nullptr, oneDiagnostics);
			REQUIRE_FALSE(one.IsOk());
			CHECK(one.GetError().Message.find(" more)") == std::string::npos);

			// 60 layers that do not exist: the first 50 errors are kept
			JSON missingLayers = ProjectSettingsSerializer::Serialize(ProjectSettings());
			JSON collidesWith = JSON::array({ "Default" });
			for (uint32_t index = 0; index < 60; index++)
				collidesWith.push_back("Missing" + std::to_string(index));
			missingLayers[JSON::json_pointer("/Physics/Layers/0/CollidesWith")] = std::move(collidesWith);
			ReadDiagnostics manyDiagnostics;
			const Result<ProjectSettings> many =
				ProjectSettingsSerializer::Deserialize(missingLayers, nullptr, manyDiagnostics);
			REQUIRE_FALSE(many.IsOk());
			REQUIRE(manyDiagnostics.Errors.size() == ReadDiagnostics::MaxErrors);
			CHECK(manyDiagnostics.Errors.front().Pointer == "/Physics/Layers/0/CollidesWith/1");
			CHECK(manyDiagnostics.Errors.front().Hint == "The layers are 'Default'");
			CHECK(manyDiagnostics.Errors.back().Pointer == "/Physics/Layers/0/CollidesWith/50");
			CHECK(many.GetError().Pointer == "/Physics/Layers/0/CollidesWith/1");
			CHECK(many.GetError().Message.ends_with(" (and 49 more)"));
		}

		TEST_CASE("ProjectSettings: the layer rules run only on a Physics section that reads cleanly")
		{
			// An error elsewhere leaves the clean Physics section checked: the unknown layer fails too
			ReadDiagnostics elsewhereDiagnostics;
			const Result<ProjectSettings> elsewhere = ProjectSettingsSerializer::Deserialize(
				PatchDefaults(
					R"({"Name": "", "Physics": {"Layers": [{"CollidesWith": ["Ghost"], "Name": "Default"}]}})"),
				nullptr, elsewhereDiagnostics);
			REQUIRE_FALSE(elsewhere.IsOk());
			CHECK(GetPointers(elsewhereDiagnostics.Errors)
				== std::vector<std::string>{ "/Name", "/Physics/Layers/0/CollidesWith/0" });

			// A Physics section with an error of its own reports only that one: its layers are not compared, so the
			// missing Default layer and the unknown Ghost add nothing
			ReadDiagnostics physicsDiagnostics;
			const Result<ProjectSettings> physics = ProjectSettingsSerializer::Deserialize(
				PatchDefaults(R"({"Physics": {"Layers": [{"CollidesWith": ["Ghost"], "Name": "2Default"}]}})"), nullptr,
				physicsDiagnostics);
			REQUIRE_FALSE(physics.IsOk());
			CHECK(GetPointers(physicsDiagnostics.Errors) == std::vector<std::string>{ "/Physics/Layers/0/Name" });

			// Every missing side of a symmetric pair fails once, at the layer that lacks it
			ReadDiagnostics symmetryDiagnostics;
			const Result<ProjectSettings> symmetry = ProjectSettingsSerializer::Deserialize(
				PatchDefaults(
					R"({"Physics": {"Layers": [{"CollidesWith": ["Default", "Enemy", "Player"], "Name": "Default"},
					{"CollidesWith": [], "Name": "Player"}, {"CollidesWith": ["Player"], "Name": "Enemy"}]}})"),
				nullptr, symmetryDiagnostics);
			REQUIRE_FALSE(symmetry.IsOk());
			REQUIRE(GetPointers(symmetryDiagnostics.Errors)
				== std::vector<std::string>{ "/Physics/Layers/2/CollidesWith", "/Physics/Layers/1/CollidesWith",
					"/Physics/Layers/1/CollidesWith" });
			CHECK(symmetryDiagnostics.Errors[0].Hint == "add 'Default' to Enemy.CollidesWith");
			CHECK(symmetryDiagnostics.Errors[1].Hint == "add 'Default' to Player.CollidesWith");
			CHECK(symmetryDiagnostics.Errors[2].Hint == "add 'Enemy' to Player.CollidesWith");
		}

		TEST_CASE("ProjectSettings: a StartScene handle that the registry knows must name a Scene")
		{
			AssetRegistry registry;
			RegisterStartSceneAssets(registry);

			// The defaults have no start scene, which needs no asset
			ReadDiagnostics defaultDiagnostics;
			const Result<ProjectSettings> defaults = ProjectSettingsSerializer::Deserialize(
				ProjectSettingsSerializer::Serialize(ProjectSettings()), &registry, defaultDiagnostics);
			REQUIRE(defaults.IsOk());
			CHECK_FALSE(defaults.GetValue().StartScene.IsValid());
			CHECK(defaultDiagnostics.Warnings.empty());

			// The handle of the registered Scene reads as itself, without a diagnostic
			ReadDiagnostics sceneDiagnostics;
			const Result<ProjectSettings> scene = ProjectSettingsSerializer::Deserialize(
				PatchDefaults(R"({"StartScene": "5c5c5c5c5c5c5c5c"})"), &registry, sceneDiagnostics);
			REQUIRE(scene.IsOk());
			CHECK(scene.GetValue().StartScene == MainSceneHandle);
			CHECK(sceneDiagnostics.Errors.empty());
			CHECK(sceneDiagnostics.Warnings.empty());

			// The handle of a Prefab fails the type check at /StartScene, with the caller's code
			const JSON prefabDocument = PatchDefaults(R"({"StartScene": "c1c1c1c1c1c1c1c1"})");
			for (const ErrorCode code : { ErrorCode::ParseError, ErrorCode::InvalidArgument })
			{
				ReadDiagnostics prefabDiagnostics;
				const Result<ProjectSettings> prefab =
					ProjectSettingsSerializer::Deserialize(prefabDocument, &registry, prefabDiagnostics, code);
				REQUIRE_FALSE(prefab.IsOk());
				CHECK(prefab.GetError().Code == code);
				CHECK(prefab.GetError().Pointer == "/StartScene");
				CHECK(prefab.GetError().Message.starts_with("Project.oxproj: ProjectSettings.StartScene: "));
				CHECK(prefabDiagnostics.Errors.size() == 1);
				CHECK(prefabDiagnostics.Warnings.empty());
			}
			// Without a registry the handle is read unchecked
			ReadDiagnostics uncheckedDiagnostics;
			const Result<ProjectSettings> unchecked =
				ProjectSettingsSerializer::Deserialize(prefabDocument, nullptr, uncheckedDiagnostics);
			REQUIRE(unchecked.IsOk());
			CHECK(unchecked.GetValue().StartScene == CratePrefabHandle);

			// An unknown handle is a NotFound warning that says why the handle stays
			ReadDiagnostics unknownDiagnostics;
			const Result<ProjectSettings> unknown = ProjectSettingsSerializer::Deserialize(
				PatchDefaults(R"({"StartScene": "0123456789abcdef"})"), &registry, unknownDiagnostics);
			REQUIRE(unknown.IsOk());
			REQUIRE(unknownDiagnostics.Warnings.size() == 1);
			const Error& warning = unknownDiagnostics.Warnings[0];
			CHECK(warning.Code == ErrorCode::NotFound);
			CHECK(warning.Pointer == "/StartScene");
			CHECK(warning.Message.starts_with("Project.oxproj: ProjectSettings.StartScene: "));
			CHECK(warning.Message.ends_with("; the handle is kept until a scene with it is registered"));
		}
	}

}
