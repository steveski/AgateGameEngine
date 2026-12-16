#pragma once

#include "Onyx/Asset/AssetManager.h"
#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Platform/VirtualFileSystem.h"
#include "Onyx/Runtime/ProjectSettings.h"
#include "Onyx/Scene/SceneSerializer.h"
#include "OnyxTools/Cook/AssetCooker.h"
#include "Support/TempDirectory.h"

#include <string>
#include <string_view>

// The Feature Test project (Tests/FeatureTest; Arch §16.4, Design/Testing.md §5.1) for the unit cases of
// Tests/Unit/FeatureTest: the paths and fixed handles of its documents, its committed bytes, a read-only copy that is
// opened as the player opens a project directory and a copy that is cooked as the editor cooks it. The binary assets'
// handles are in FeatureTestAssets.h.
namespace Onyx::Testing {

	// The committed project, relative to the repository root
	inline constexpr std::string_view FeatureTestDirectory = "Tests/FeatureTest";

	// Project paths (relative to the project directory) of the documents
	inline constexpr std::string_view FeatureTestSettingsPath = "Project.oxproj";
	inline constexpr std::string_view CratePrefabPath = "Assets/Prefabs/Crate.oxprefab";
	inline constexpr std::string_view FeatureTestScenePath = "Assets/Scenes/FeatureTest.oxscene";
	inline constexpr std::string_view SecondScenePath = "Assets/Scenes/Second.oxscene";
	inline constexpr std::string_view ScriptTestsPath = "Assets/Tests/ScriptTests.lua";

	// The fixed handles of the documents, which their committed .meta files hold; the materials are numbered in the
	// byte order of their paths
	inline constexpr AssetHandle CrateMaterialHandle{ 0xfea7000000050001 };
	inline constexpr AssetHandle FloorMaterialHandle{ 0xfea7000000050002 };
	inline constexpr AssetHandle CratePrefabHandle{ 0xfea7000000060001 };
	inline constexpr AssetHandle FeatureTestSceneHandle{ 0xfea7000000070001 };
	inline constexpr AssetHandle SecondSceneHandle{ 0xfea7000000070002 };
	inline constexpr AssetHandle ScriptTestsHandle{ 0xfea7000000080001 };

	// The committed bytes of the project's file at projectPath ("Assets/Scenes/Second.oxscene"), read whole through
	// Platform's FileSystem below GetRepositoryDirectory(), as every test after Core's reads fixtures
	// (Design/Testing.md §3). A failed read fails the case (FAIL), so a case calls it as a statement, never inside a
	// CHECK (rule S4). Main thread (doctest's).
	std::string ReadFeatureTestFile(std::string_view projectPath);
	// ReadFeatureTestFile parsed with ParseJSON, projectPath being the SourceName of its messages; fails the case on a
	// read or parse error, so call it as a statement (rule S4). Main thread (doctest's).
	JSON ReadFeatureTestDocument(std::string_view projectPath);

	// document, a Scene or Prefab document, with each entity's ID, and each Parent that names one of them, replaced by
	// the ID of the entity at the same index of reference's Entities, so two copies of one subtree compare equal apart
	// from their UUIDs. Fails the case (REQUIRE) unless both documents have Entities arrays of one length whose
	// entities are objects with string IDs, so call it as a statement (rule S4). Main thread (doctest's).
	JSON ReplaceEntityIDs(JSON document, const JSON& reference);

	// The project as the player opens a project directory (Design/Assets.md §2.2, §6; Scene.md §9): the committed
	// project copied into a TempDirectory (rule S1, also for a read-only scan), an AssetManager over a
	// ProjectAccess::ReadOnly ProjectDirectorySource of the copy, which writes nothing and cooks nothing, and the
	// copy's Project.oxproj read strictly against the manager's registry. The file system has no mounts, so the
	// built-in environments and fonts have no runtime bytes here, and the cooked types have none either, since nothing
	// is cooked. The constructor fails the case (FAIL) when the copy, the read of Project.oxproj or its strict read
	// fails; the scan's diagnostics (GetInitialScanReport) and the settings' warnings stay for the case to check.
	// Construct it as a statement, never inside a CHECK (rule S4). Not copyable; main thread (AssetManager's rule).
	class FeatureTestProject
	{
	public:
		FeatureTestProject();

		FeatureTestProject(const FeatureTestProject&) = delete;
		FeatureTestProject& operator=(const FeatureTestProject&) = delete;

		// The copy's absolute directory, '/'-separated without a trailing '/'
		const std::string& GetDirectory() const { return m_Directory.GetPath(); }
		// The manager over the copy; it and its registry live as long as this project
		AssetManager& GetAssetManager() { return *m_AssetManager; }
		const AssetRegistry& GetRegistry() const { return m_AssetManager->GetRegistry(); }
		// Project.oxproj as read, and the diagnostics of that read: no errors (they fail the constructor), and the
		// warnings that it reported (a StartScene handle that names no registered asset, Scene.md §9)
		const ProjectSettings& GetSettings() const { return m_Settings; }
		const ReadDiagnostics& GetSettingsDiagnostics() const { return m_SettingsDiagnostics; }

		// The prototype of one strict read of a document of this project, as the player reads it (Scene.md §6.1):
		// Assets is the registry, valid while this project lives; PhysicsLayers holds the names of Physics.Layers in
		// their order; SourceName is sourceName, the document's project path ("Assets/Scenes/Second.oxscene"); Code is
		// ParseError; no script field resolver (Phase 9) and no diagnostics yet
		SceneReadContext MakeReadContext(std::string_view sourceName) const;
	private:
		TempDirectory m_Directory;
		const VirtualFileSystem m_FileSystem;
		Scope<AssetManager> m_AssetManager;
		ProjectSettings m_Settings;
		ReadDiagnostics m_SettingsDiagnostics;
	};

	// The project as the editor cooks it (Design/Assets.md §6; Testing.md §3, rule S1): the committed project copied
	// into a TempDirectory and an AssetManager over a ProjectAccess::ReadWrite ProjectDirectorySource of the copy whose
	// cook function is the editor's AssetCooker, so the scan in the manager's constructor cooks every source, writes
	// only inside the copy and keeps the cook cache (.onyx/Cache/Cooked) there. Edit-time UUIDs come from the fixed
	// seed 1234 (UUIDGenerator::InitializeEditTime). The scan's diagnostics (GetInitialScanReport) stay for the case
	// to check. The constructor fails the case (FAIL) when the copy fails, so construct it as a statement, never
	// inside a CHECK (rule S4). Not copyable; main thread (AssetManager's rule).
	class CookedFeatureTestProject
	{
	public:
		CookedFeatureTestProject();

		CookedFeatureTestProject(const CookedFeatureTestProject&) = delete;
		CookedFeatureTestProject& operator=(const CookedFeatureTestProject&) = delete;

		// The copy's absolute directory, '/'-separated without a trailing '/'
		const std::string& GetDirectory() const { return m_Directory.GetPath(); }
		// The manager over the copy; it and its registry live as long as this project
		AssetManager& GetAssetManager() { return *m_AssetManager; }
	private:
		TempDirectory m_Directory;
		const VirtualFileSystem m_FileSystem;
		const AssetCooker m_Cooker;
		Scope<AssetManager> m_AssetManager;
	};

}
