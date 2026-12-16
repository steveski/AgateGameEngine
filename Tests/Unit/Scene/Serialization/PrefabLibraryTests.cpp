#include "oxpch.h"

#include "Onyx/Asset/AssetDataSource.h"
#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetManager.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Scene/Components.h"
#include "Onyx/Scene/Entity.h"
#include "Onyx/Scene/Prefab.h"
#include "Onyx/Scene/PrefabLibrary.h"
#include "Onyx/Scene/Scene.h"
#include "Onyx/Scene/SceneSerializer.h"
#include "Support/LogCapture.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		constexpr AssetHandle BrokenHandle = AssetHandle(0xb0b0b0b0b0b0b0b0);
		constexpr AssetHandle CrateHandle = AssetHandle(0xc1c1c1c1c1c1c1c1);
		constexpr AssetHandle SceneHandle = AssetHandle(0x5c5c5c5c5c5c5c5c);
		constexpr AssetHandle UnknownHandle = AssetHandle(0x0123456789abcdef);

		// Zero roots: Prefab::Load fails at /Entities
		constexpr std::string_view BrokenPrefab =
			R"({"Entities": [], "FormatVersion": 1, "Name": "Broken", "Type": "Prefab"})";
		constexpr std::string_view CratePrefab =
			R"({"Entities": [{"ID": "1111111111111111", "Name": "Crate"}], "FormatVersion": 1, "Name": "Crate",
				"Type": "Prefab"})";
		constexpr std::string_view BigCratePrefab =
			R"({"Entities": [{"ID": "1111111111111111", "Name": "BigCrate"}], "FormatVersion": 1, "Name": "BigCrate",
				"Type": "Prefab"})";
		constexpr std::string_view MainScene =
			R"({"Entities": [], "FormatVersion": 1, "Name": "Main", "Type": "Scene"})";

		// One document of the in-memory project, which the test edits while AssetManager owns the source
		struct ProjectFile
		{
			AssetHandle Handle = {};
			AssetType Type = AssetType::None;
			std::string Path = {};
			std::string Text = {};
			bool IsChanged = true; // Reported by the next Scan
			uint32_t ReadCount = 0;
		};

		// A read-only project of documents kept in memory, sorted by path, that counts the reads of each
		class MemorySource final : public IAssetDataSource
		{
		public:
			explicit MemorySource(Ref<std::vector<ProjectFile>> files)
				: m_Files(std::move(files))
			{}

			AssetRefreshReport Scan(AssetRegistry& registry) override
			{
				AssetRefreshReport report;
				for (ProjectFile& file : *m_Files)
				{
					if (!file.IsChanged)
						continue;
					const bool isRegistered = registry.Find(file.Handle) != nullptr;
					AssetMetadata metadata;
					metadata.Handle = file.Handle;
					metadata.Type = file.Type;
					metadata.Path = file.Path;
					const Result<void> registered =
						isRegistered ? registry.Replace(std::move(metadata)) : registry.Add(std::move(metadata));
					CHECK(registered.IsOk());
					const AssetChangeKind kind = isRegistered ? AssetChangeKind::Modified : AssetChangeKind::Added;
					report.Changes.push_back(AssetChange{ file.Handle, file.Type, kind, file.Path });
					file.IsChanged = false;
				}
				return report;
			}

			Result<Buffer> ReadRuntimeData(const AssetMetadata& metadata, const AssetRegistry&) override
			{
				for (ProjectFile& file : *m_Files)
				{
					if (file.Handle == metadata.Handle)
					{
						file.ReadCount++;
						return Buffer::Copy(std::string_view(file.Text));
					}
				}
				return Error{ ErrorCode::NotFound, metadata.Path + ": not imported: run asset.refresh" };
			}

			bool PollForChanges(float) override { return false; }
			std::vector<AssetDiagnostic> GetCookDiagnostics(AssetHandle) const override { return {}; }
			bool IsReadOnly() const override { return true; }
		private:
			Ref<std::vector<ProjectFile>> m_Files;
		};

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("PrefabLibrary: caches per handle and drops an entry on a change notification")
		{
			const Ref<std::vector<ProjectFile>> files = CreateRef<std::vector<ProjectFile>>();
			files->push_back(
				{ BrokenHandle, AssetType::Prefab, "Assets/Prefabs/Broken.oxprefab", std::string(BrokenPrefab) });
			files->push_back(
				{ CrateHandle, AssetType::Prefab, "Assets/Prefabs/Crate.oxprefab", std::string(CratePrefab) });
			files->push_back({ SceneHandle, AssetType::Scene, "Assets/Scenes/Main.oxscene", std::string(MainScene) });
			ProjectFile& broken = (*files)[0];
			ProjectFile& crate = (*files)[1];
			AssetManager assets(CreateScope<MemorySource>(files));
			SceneReadContext readContext;
			readContext.Assets = &assets.GetRegistry();
			PrefabLibrary library(assets, readContext);

			// The first Get reads and validates, later ones share the cached prefab
			const Result<Ref<const Prefab>> first = library.Get(CrateHandle);
			REQUIRE(first.IsOk());
			const Ref<const Prefab>& crateV1 = first.GetValue(); // first holds it to the end of the case
			CHECK(crateV1->GetName() == "Crate");
			const Result<Ref<const Prefab>> second = library.Get(CrateHandle);
			REQUIRE(second.IsOk());
			CHECK(second.GetValue() == crateV1);
			CHECK(crate.ReadCount == 1);

			// Failures are cached too: each is read and logged once, naming the path or the handle
			{
				Testing::LogCapture capture;
				capture.Expect(LogLevel::Error, "Assets/Prefabs/Broken.oxprefab");
				capture.Expect(LogLevel::Error, "Assets/Scenes/Main.oxscene");
				capture.Expect(LogLevel::Error, UnknownHandle.ToString());
				for (uint32_t attempt = 0; attempt < 3; attempt++)
				{
					CAPTURE(attempt);
					const Result<Ref<const Prefab>> brokenPrefab = library.Get(BrokenHandle);
					REQUIRE_FALSE(brokenPrefab.IsOk());
					CHECK(brokenPrefab.GetError().Code == ErrorCode::ParseError);
					CHECK(brokenPrefab.GetError().Pointer == "/Entities");
					const Result<Ref<const Prefab>> scene = library.Get(SceneHandle);
					REQUIRE_FALSE(scene.IsOk());
					CHECK(scene.GetError().Code == ErrorCode::InvalidArgument);
					const Result<Ref<const Prefab>> unknown = library.Get(UnknownHandle);
					REQUIRE_FALSE(unknown.IsOk());
					CHECK(unknown.GetError().Code == ErrorCode::NotFound);
				}
				CHECK(broken.ReadCount == 1);
				CHECK((*files)[2].ReadCount == 0);
			}

			// A change notification drops the entries that it names, and holders keep the old prefab. Being a non-empty
			// batch, it also drops every cached failure, since a failure can depend on other files (from Phase 9, a
			// script's declared fields); cached prefabs that it does not name stay.
			crate.Text = BigCratePrefab;
			crate.IsChanged = true;
			assets.Refresh();
			CHECK(library.Get(CrateHandle).IsOk());
			CHECK(crate.ReadCount == 1);
			assets.DispatchChanges();
			const Result<Ref<const Prefab>> reloaded = library.Get(CrateHandle);
			REQUIRE(reloaded.IsOk());
			CHECK(reloaded.GetValue()->GetName() == "BigCrate");
			CHECK(crate.ReadCount == 2);
			CHECK(crateV1->GetName() == "Crate");
			{
				// The broken prefab, whose own file did not change, is read and logged once more, then cached again
				Testing::LogCapture capture;
				capture.Expect(LogLevel::Error, "Assets/Prefabs/Broken.oxprefab");
				CHECK_FALSE(library.Get(BrokenHandle).IsOk());
				CHECK_FALSE(library.Get(BrokenHandle).IsOk());
			}
			CHECK(broken.ReadCount == 2);

			// A repaired prefab loads after its notification
			broken.Text = CratePrefab;
			broken.IsChanged = true;
			assets.Refresh();
			assets.DispatchChanges();
			const Result<Ref<const Prefab>> repaired = library.Get(BrokenHandle);
			REQUIRE(repaired.IsOk());
			CHECK(repaired.GetValue()->GetEntityCount() == 1);
			CHECK(broken.ReadCount == 3);
			// The batch named only the repaired prefab: the cached crate stays
			const Result<Ref<const Prefab>> kept = library.Get(CrateHandle);
			REQUIRE(kept.IsOk());
			CHECK(kept.GetValue() == reloaded.GetValue());
			CHECK(crate.ReadCount == 2);
		}

		TEST_CASE(
			"PrefabLibrary: reads as a document whatever the template's code, so an unregistered handle loads with "
			"its warning")
		{
			// A prefab is a document (Scene.md section 4): the library replaces the template's Code by ParseError, so a
			// well-formed handle that names no registered asset is kept with a warning, where the template's
			// InvalidArgument would make it NotFound
			const std::string text = R"({"Entities": [{"Components": {"MeshRenderer": {"Mesh": ")"
				+ UnknownHandle.ToString()
				+ R"("}}, "ID": "1111111111111111", "Name": "Crate"}], "FormatVersion": 1, "Name": "Crate", )"
				+ R"("Type": "Prefab"})";
			const Ref<std::vector<ProjectFile>> files = CreateRef<std::vector<ProjectFile>>();
			files->push_back({ CrateHandle, AssetType::Prefab, "Assets/Prefabs/Crate.oxprefab", text });
			AssetManager assets(CreateScope<MemorySource>(files));
			SceneReadContext readContext;
			readContext.Assets = &assets.GetRegistry();
			readContext.Code = ErrorCode::InvalidArgument;

			// The same document read directly: NotFound under the template's code, one warning under ParseError
			const Result<JSON> document = ParseJSON(text);
			REQUIRE(document.IsOk());
			const std::string_view meshPointer = "/Entities/0/Components/MeshRenderer/Mesh";
			SceneReadContext commandRead = readContext;
			const Result<Ref<const Prefab>> rejected = Prefab::Load(document.GetValue(), commandRead);
			REQUIRE_FALSE(rejected.IsOk());
			CHECK(rejected.GetError().Code == ErrorCode::NotFound);
			CHECK(rejected.GetError().Pointer == meshPointer);
			SceneReadContext documentRead = readContext;
			documentRead.Code = ErrorCode::ParseError;
			REQUIRE(Prefab::Load(document.GetValue(), documentRead).IsOk());
			REQUIRE(documentRead.Diagnostics.Warnings.size() == 1);
			CHECK(documentRead.Diagnostics.Warnings[0].Pointer == meshPointer);
			CHECK(documentRead.Diagnostics.Errors.empty());

			// The library reads like documentRead: the prefab loads with the handle kept, and nothing is logged
			PrefabLibrary library(assets, readContext);
			Testing::LogCapture capture;
			const Result<Ref<const Prefab>> crate = library.Get(CrateHandle);
			REQUIRE(crate.IsOk());
			CHECK(capture.GetEntries(LogLevel::Warning).empty());
			Scene scene("Main");
			InstantiateOptions options;
			options.PreserveUUIDs = true;
			const Entity instance = scene.Instantiate(*crate.GetValue(), Entity(), options);
			REQUIRE(instance.IsValid());
			CHECK(instance.GetComponent<MeshRendererComponent>().Mesh == UnknownHandle);
		}
	}

}
