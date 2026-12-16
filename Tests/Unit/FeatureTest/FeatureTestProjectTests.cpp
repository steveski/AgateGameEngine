#include "oxpch.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetManager.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/MaterialAsset.h"
#include "Onyx/Asset/SubAssets.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Core/RenderTypes.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Runtime/ProjectSettings.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/Entity.h"
#include "Onyx/Scene/Prefab.h"
#include "Onyx/Scene/Scene.h"
#include "Onyx/Scene/SceneSerializer.h"
#include "Unit/FeatureTest/FeatureTestProject.h"

#include <doctest/doctest.h>
#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <cstddef>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The unit cases of the Feature Test project's documents (Design/Testing.md §5.1, Arch §16.4): Project.oxproj, the
// materials, Crate.oxprefab, Second.oxscene and every .meta file read without a diagnostic and write back as their
// committed bytes, and a read-only scan of a copy registers every committed asset under its committed handle. Every
// expectation about the asset files comes from the files themselves, since WPs 9.5 and 10.4 extend the project.
namespace Onyx {

	namespace {

		// The value of result; an error fails the case with its text, so call it as a statement (S4)
		template<typename T>
		T RequireValue(Result<T> result)
		{
			if (!result.IsOk())
				FAIL(result.GetError().ToString());
			return std::move(result).GetValue();
		}

		// The canonical text of document (Core/JSONWriter.h); REQUIREs, so call it as a statement (S4)
		std::string WriteCanonical(const JSON& document)
		{
			return RequireValue(WriteJSON(document));
		}

		// text parsed with sourceName as the SourceName of its messages; REQUIREs, so call it as a statement (S4)
		JSON ParseText(std::string_view text, std::string_view sourceName)
		{
			return RequireValue(ParseJSON(text, { .SourceName = std::string(sourceName) }));
		}

		// One line per error, the message of a failed check
		std::string DescribeErrors(std::span<const Error> errors)
		{
			std::string text;
			for (const Error& error : errors)
				text += error.ToString() + "\n";
			return text;
		}

		// One line per diagnostic, the message of a failed check
		std::string DescribeDiagnostics(std::span<const AssetDiagnostic> diagnostics)
		{
			std::string text;
			for (const AssetDiagnostic& diagnostic : diagnostics)
			{
				text += fmt::format("{} {} {}: {}\n",
					GetEnumNames<DiagnosticSeverity>()[static_cast<size_t>(diagnostic.Severity)], diagnostic.Path,
					diagnostic.Pointer, diagnostic.Message);
			}
			return text;
		}

		// The project paths ("Assets/Models/Tiny.glb") of every file under the copy's Assets/, .meta files included,
		// sorted by path bytes; REQUIREs the listing, so call it as a statement (S4)
		std::vector<std::string> ListAssetDirectory(const Testing::FeatureTestProject& project)
		{
			const std::vector<DirectoryEntry> entries =
				RequireValue(FileSystem::ListDirectory(JoinPath(project.GetDirectory(), "Assets"), true));
			std::vector<std::string> paths;
			for (const DirectoryEntry& entry : entries)
			{
				if (entry.Type == FileType::File)
					paths.push_back(JoinPath("Assets", entry.Path));
			}
			return paths;
		}

		// Whether layer lists other in CollidesWith
		bool IsListed(const PhysicsLayer& layer, std::string_view other)
		{
			return std::ranges::find(layer.CollidesWith, other) != layer.CollidesWith.end();
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE(
			"FeatureTestProject: Project.oxproj reads without a diagnostic, holds the Feature Test settings and writes "
			"back byte-identically")
		{
			const Testing::FeatureTestProject project;
			const ProjectSettings& settings = project.GetSettings();
			const ReadDiagnostics& diagnostics = project.GetSettingsDiagnostics();
			CHECK_MESSAGE(diagnostics.Errors.empty(), DescribeErrors(diagnostics.Errors));
			CHECK_MESSAGE(diagnostics.Warnings.empty(), DescribeErrors(diagnostics.Warnings));

			// The Feature Test settings (Arch §16.4, D50): the game is named FeatureTest and starts with
			// FeatureTest.oxscene, a registered Scene, in a 640 × 360 viewport with the golden images' quality preset
			CHECK(settings.Name == "FeatureTest");
			CHECK(settings.StartScene == Testing::FeatureTestSceneHandle);
			const AssetMetadata* startScene = project.GetRegistry().Find(settings.StartScene);
			CHECK_MESSAGE(startScene != nullptr, "StartScene names no registered asset");
			if (startScene != nullptr)
			{
				CHECK(startScene->Type == AssetType::Scene);
				CHECK(startScene->Path == Testing::FeatureTestScenePath);
			}
			CHECK(settings.Window.Width == 640);
			CHECK(settings.Window.Height == 360);
			CHECK(settings.Rendering.Quality == QualityPreset::Test);

			// Three layers: every pair of them collides, each layer with itself included, except Player and Trigger,
			// and the matrix is symmetric (Physics.md §4)
			std::vector<std::string> layerNames;
			layerNames.reserve(settings.Physics.Layers.size());
			for (const PhysicsLayer& layer : settings.Physics.Layers)
				layerNames.push_back(layer.Name);
			CHECK(layerNames == std::vector<std::string>{ "Default", "Player", "Trigger" });
			for (const PhysicsLayer& layer : settings.Physics.Layers)
			{
				for (const PhysicsLayer& other : settings.Physics.Layers)
				{
					CAPTURE(layer.Name);
					CAPTURE(other.Name);
					const bool separated = (layer.Name == "Player" && other.Name == "Trigger")
						|| (layer.Name == "Trigger" && other.Name == "Player");
					CHECK(IsListed(layer, other.Name) == !separated);
				}
			}

			// A reverse-DNS bundle identifier of its own, outside the com.example. prefix that project.validate warns
			// about (Arch D66)
			const std::string& bundleIdentifier = settings.Publishing.BundleIdentifier;
			CHECK_FALSE(bundleIdentifier.empty());
			CHECK_FALSE(bundleIdentifier.starts_with("com.example."));

			// Every other setting keeps its default: the settings equal the defaults with the values checked above
			ProjectSettings expected;
			expected.Name = "FeatureTest";
			expected.StartScene = Testing::FeatureTestSceneHandle;
			expected.Window.Width = 640;
			expected.Window.Height = 360;
			expected.Physics.Layers = settings.Physics.Layers;
			expected.Rendering.Quality = QualityPreset::Test;
			expected.Publishing.BundleIdentifier = bundleIdentifier;
			const std::string expectedText = WriteCanonical(ProjectSettingsSerializer::Serialize(expected));
			const std::string written = WriteCanonical(ProjectSettingsSerializer::Serialize(settings));
			CHECK(written == expectedText);

			// The canonical writer gives the committed bytes back
			const std::string committed = Testing::ReadFeatureTestFile(Testing::FeatureTestSettingsPath);
			CHECK(written == committed);
		}

		TEST_CASE("FeatureTestProject: every material, Second.oxscene and every .meta file is canonical and reads "
				  "without a diagnostic")
		{
			const Testing::FeatureTestProject project;
			const AssetRegistry& registry = project.GetRegistry();
			const std::vector<std::string> paths = ListAssetDirectory(project);

			// Every .oxmat: the strict reader against the registry, the canonical writer and the texture checks of
			// Assets.md §7.1, which the scans and the renderer apply
			size_t materialCount = 0;
			for (const std::string& path : paths)
			{
				if (!IsAssetFileName(GetFileName(path)) || GetAssetTypeForPath(path) != AssetType::Material)
					continue;
				CAPTURE(path);
				materialCount++;
				const std::string committed = Testing::ReadFeatureTestFile(path);
				const MaterialAsset material =
					RequireValue(DeserializeMaterial(ParseText(committed, path), path, &registry));
				const std::string written = WriteCanonical(SerializeMaterial(material));
				CHECK(written == committed);
				const std::vector<AssetDiagnostic> warnings = ValidateMaterialTextures(material, registry, path);
				CHECK_MESSAGE(warnings.empty(), DescribeDiagnostics(warnings));
			}
			CHECK(materialCount > 0);

			// Second.oxscene, the scene-switch target (Arch §16.4): load, then save, gives the committed bytes, and
			// doing it again gives the same bytes
			const std::string committedScene = Testing::ReadFeatureTestFile(Testing::SecondScenePath);
			SceneReadContext context = project.MakeReadContext(Testing::SecondScenePath);
			const Scope<Scene> scene = RequireValue(
				SceneSerializer::Deserialize(ParseText(committedScene, Testing::SecondScenePath), context));
			CHECK_MESSAGE(context.Diagnostics.Errors.empty(), DescribeErrors(context.Diagnostics.Errors));
			CHECK_MESSAGE(context.Diagnostics.Warnings.empty(), DescribeErrors(context.Diagnostics.Warnings));
			const std::string savedScene = WriteCanonical(SceneSerializer::Serialize(*scene));
			CHECK(savedScene == committedScene);
			SceneReadContext againContext = project.MakeReadContext(Testing::SecondScenePath);
			const Scope<Scene> reloadedScene = RequireValue(
				SceneSerializer::Deserialize(ParseText(savedScene, Testing::SecondScenePath), againContext));
			CHECK_MESSAGE(againContext.Diagnostics.Errors.empty(), DescribeErrors(againContext.Diagnostics.Errors));
			CHECK_MESSAGE(againContext.Diagnostics.Warnings.empty(), DescribeErrors(againContext.Diagnostics.Warnings));
			const std::string resavedScene = WriteCanonical(SceneSerializer::Serialize(*reloadedScene));
			CHECK(resavedScene == savedScene);

			// Its content: a primary camera, an active light and an active UIText
			CHECK(scene->FindPrimaryCamera().IsValid());
			CHECK((scene->FindFirstActive<DirectionalLightComponent>().IsValid()
				|| scene->FindFirstActive<PointLightComponent>().IsValid()
				|| scene->FindFirstActive<SpotLightComponent>().IsValid()));
			CHECK(scene->FindFirstActive<UITextComponent>().IsValid());

			// Every .meta, in sorted path order: the strict reader and the canonical writer give the committed bytes
			size_t metaCount = 0;
			for (const std::string& path : paths)
			{
				if (GetExtension(path) != ".meta")
					continue;
				CAPTURE(path);
				metaCount++;
				const std::string committed = Testing::ReadFeatureTestFile(path);
				const AssetMeta meta = RequireValue(DeserializeAssetMeta(ParseText(committed, path), path));
				const std::string written = WriteCanonical(SerializeAssetMeta(meta));
				CHECK(written == committed);
			}
			CHECK(metaCount > 0);
		}

		TEST_CASE("FeatureTestProject: a read-only scan of a copy registers every asset with its committed handle and "
				  "no diagnostic")
		{
			Testing::FeatureTestProject project;
			const AssetManager& manager = project.GetAssetManager();
			const AssetRefreshReport& report = manager.GetInitialScanReport();
			CHECK(manager.IsReadOnly());
			CHECK_MESSAGE(report.Diagnostics.empty(), DescribeDiagnostics(report.Diagnostics));
			CHECK(report.SubAssetChanges.empty());

			// Every asset file under Assets/ is registered under its path with the type, handle and import settings of
			// its committed .meta, and every sub-asset of that .meta (Tiny.glb's) under its parent
			const AssetRegistry& registry = project.GetRegistry();
			size_t fileCount = 0;
			size_t subAssetCount = 0;
			for (const std::string& path : ListAssetDirectory(project))
			{
				if (!IsAssetFileName(GetFileName(path)))
					continue;
				CAPTURE(path);
				fileCount++;
				const std::string metaPath = path + ".meta";
				const AssetMeta meta =
					RequireValue(DeserializeAssetMeta(Testing::ReadFeatureTestDocument(metaPath), metaPath));
				CHECK(meta.AssetType == GetAssetTypeForPath(path));
				CHECK(registry.FindByPath(path) == meta.Handle);
				const AssetMetadata* record = registry.Find(meta.Handle);
				REQUIRE(record != nullptr);
				CHECK(record->Type == meta.AssetType);
				CHECK(record->Path == path);
				CHECK_FALSE(record->Parent.IsValid());
				const std::string recordSettings = WriteCanonical(SerializeImportSettings(record->Settings));
				const std::string metaSettings = WriteCanonical(SerializeImportSettings(meta.Importer));
				CHECK(recordSettings == metaSettings);

				CHECK(registry.GetSubAssets(meta.Handle).size() == meta.SubAssets.size());
				if (meta.AssetType == AssetType::Model)
					CHECK_FALSE(meta.SubAssets.empty());
				for (const SubAssetRecord& subAsset : meta.SubAssets)
				{
					CAPTURE(subAsset.Name);
					CAPTURE(subAsset.Index);
					CHECK(registry.FindSubAsset(meta.Handle, subAsset.Kind, subAsset.Index) == subAsset.Handle);
					const AssetMetadata* subRecord = registry.Find(subAsset.Handle);
					REQUIRE(subRecord != nullptr);
					CHECK(subRecord->Type == subAsset.Kind);
					CHECK(subRecord->Parent == meta.Handle);
					CHECK(subRecord->Path == path);
					CHECK(subRecord->Name == subAsset.Name);
				}
				subAssetCount += meta.SubAssets.size();
			}
			CHECK(fileCount > 0);

			// Nothing else is registered beside the built-ins
			size_t registeredFiles = 0;
			size_t registeredSubAssets = 0;
			for (const AssetMetadata* record : registry.GetAll())
			{
				if (record->Handle.IsBuiltin())
					continue;
				if (record->Parent.IsValid())
					registeredSubAssets++;
				else
					registeredFiles++;
			}
			CHECK(registeredFiles == fileCount);
			CHECK(registeredSubAssets == subAssetCount);
		}

		TEST_CASE("FeatureTestProject: Crate.oxprefab loads without a diagnostic, instantiates with fresh UUIDs and "
				  "restores byte-identically")
		{
			const Testing::FeatureTestProject project;
			const std::string committed = Testing::ReadFeatureTestFile(Testing::CratePrefabPath);
			const JSON document = ParseText(committed, Testing::CratePrefabPath);
			SceneReadContext context = project.MakeReadContext(Testing::CratePrefabPath);
			const Ref<const Prefab> prefab = RequireValue(Prefab::Load(document, context));
			CHECK_MESSAGE(context.Diagnostics.Errors.empty(), DescribeErrors(context.Diagnostics.Errors));
			CHECK_MESSAGE(context.Diagnostics.Warnings.empty(), DescribeErrors(context.Diagnostics.Warnings));
			CHECK(prefab->GetName() == "Crate");

			// Undo restore (Scene.md §7): the template's own UUIDs, in an empty scene, give the committed bytes again
			Scene restoredScene("Restored");
			InstantiateOptions preserve;
			preserve.PreserveUUIDs = true;
			const Entity restored = restoredScene.Instantiate(*prefab, Entity(), preserve);
			REQUIRE(restored.IsValid());
			std::string failure;
			CHECK_MESSAGE(restoredScene.CheckInvariants(failure), failure);
			const std::string restoredText = WriteCanonical(SceneSerializer::SerializeSubtree(restored));
			CHECK(restoredText == committed);
			std::set<UUID> templateUUIDs;
			for (const Entity entity : restoredScene.GetSceneOrder())
				templateUUIDs.insert(entity.GetUUID());
			CHECK(templateUUIDs.size() == prefab->GetEntityCount());

			// Two copies from one seeded generator: every UUID is new, none repeats, the scene keeps its invariants,
			// and each copy equals the template apart from its UUIDs
			Scene scene("Instances");
			UUIDGenerator generator(Random(1234).GetState());
			InstantiateOptions options;
			options.Generator = &generator;
			const Entity first = scene.Instantiate(*prefab, Entity(), options);
			const Entity second = scene.Instantiate(*prefab, Entity(), options);
			REQUIRE(first.IsValid());
			REQUIRE(second.IsValid());
			CHECK(scene.GetEntityCount() == 2 * prefab->GetEntityCount());
			CHECK_MESSAGE(scene.CheckInvariants(failure), failure);
			std::set<UUID> uuids;
			for (const Entity entity : scene.GetSceneOrder())
			{
				CHECK_FALSE(templateUUIDs.contains(entity.GetUUID()));
				uuids.insert(entity.GetUUID());
			}
			CHECK(uuids.size() == scene.GetEntityCount());
			for (const Entity root : { first, second })
			{
				const JSON copy = Testing::ReplaceEntityIDs(SceneSerializer::SerializeSubtree(root), document);
				const std::string copyText = WriteCanonical(copy);
				CHECK(copyText == committed);
			}
		}
	}

}
