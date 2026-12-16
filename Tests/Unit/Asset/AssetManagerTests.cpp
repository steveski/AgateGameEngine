#include "oxpch.h"

#include "Onyx/Asset/AssetDataSource.h"
#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetManager.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/BuiltinAssets.h"
#include "Onyx/Asset/FontAsset.h"
#include "Onyx/Asset/MaterialAsset.h"
#include "Onyx/Asset/MeshData.h"
#include "Onyx/Asset/ScriptAsset.h"
#include "Onyx/Asset/TextureData.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Hash.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/PakFile.h"
#include "Onyx/Platform/VirtualFileSystem.h"
#include "OnyxTools/Pak/PakWriter.h"
#include "Support/LogCapture.h"
#include "Support/TempDirectory.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#ifdef OX_PLATFORM_WINDOWS
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#endif

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		constexpr AssetHandle PlayerHandle = AssetHandle(0x3f9a0c4e1b2d5e67);
		constexpr AssetHandle EnemyHandle = AssetHandle(0x3f9a0c4e1b2d5e68);
		constexpr AssetHandle WallHandle = AssetHandle(0x7eae51859a74ba89);
		constexpr AssetHandle TitleFontHandle = AssetHandle(0x5c2e9b7d41a3f086);

		std::span<const std::byte> AsBytes(std::string_view text)
		{
			return std::as_bytes(std::span<const char>(text.data(), text.size()));
		}

		AssetMetadata MakeScriptMetadata(AssetHandle handle, std::string path)
		{
			return AssetMetadata{ .Handle = handle, .Type = AssetType::Script, .Path = std::move(path) };
		}

		// Registry entries and bytes in memory, so the manager's own rules are tested without files. Each file set
		// since the previous Scan is reported as Added or Modified by the next one; reads are counted per handle.
		class MemorySource final : public IAssetDataSource
		{
		public:
			void SetFile(AssetMetadata metadata, std::string bytes)
			{
				const auto entry = std::ranges::find_if(
					m_Entries, [&](const Entry& candidate) { return candidate.Metadata.Handle == metadata.Handle; });
				if (entry == m_Entries.end())
				{
					m_Entries.push_back({ .Metadata = std::move(metadata), .Bytes = std::move(bytes) });
					return;
				}
				entry->Metadata = std::move(metadata);
				entry->Bytes = std::move(bytes);
				entry->IsPending = true;
			}

			uint32_t GetReadCount(AssetHandle handle) const
			{
				const auto entry = std::ranges::find_if(
					m_Entries, [&](const Entry& candidate) { return candidate.Metadata.Handle == handle; });
				return entry == m_Entries.end() ? 0 : entry->ReadCount;
			}

			AssetRefreshReport Scan(AssetRegistry& registry) override
			{
				AssetRefreshReport report;
				for (Entry& entry : m_Entries)
				{
					if (!entry.IsPending)
						continue;
					const bool isKnown = registry.Find(entry.Metadata.Handle) != nullptr;
					const Result<void> registered =
						isKnown ? registry.Replace(entry.Metadata) : registry.Add(entry.Metadata);
					REQUIRE(registered.IsOk());
					report.Changes.push_back({ .Handle = entry.Metadata.Handle,
						.Type = entry.Metadata.Type,
						.Kind = isKnown ? AssetChangeKind::Modified : AssetChangeKind::Added,
						.Path = entry.Metadata.Path });
					entry.IsPending = false;
				}
				std::ranges::sort(report.Changes, {}, &AssetChange::Path);
				return report;
			}

			Result<Buffer> ReadRuntimeData(const AssetMetadata& metadata, const AssetRegistry&) override
			{
				for (Entry& entry : m_Entries)
				{
					if (entry.Metadata.Handle != metadata.Handle)
						continue;
					++entry.ReadCount;
					return Buffer::Copy(std::string_view(entry.Bytes));
				}
				return Error{ .Code = ErrorCode::NotFound, .Message = metadata.Path + ": not in the memory source" };
			}

			bool PollForChanges(float) override { return false; }
			// Memory holds no sources to cook
			std::vector<AssetDiagnostic> GetCookDiagnostics(AssetHandle) const override { return {}; }
			bool IsReadOnly() const override { return true; }
		private:
			struct Entry
			{
				AssetMetadata Metadata = {};
				std::string Bytes = {};
				uint32_t ReadCount = 0;
				bool IsPending = true;
			};

			std::vector<Entry> m_Entries;
		};

		// An empty source that counts its scans and polls and reports a change from SetChanged until its next Scan,
		// as a project directory does once a file changed on disk
		class PollingSource final : public IAssetDataSource
		{
		public:
			void SetChanged() { m_IsChanged = true; }
			uint32_t GetPollCount() const { return m_PollCount; }
			uint32_t GetScanCount() const { return m_ScanCount; }

			AssetRefreshReport Scan(AssetRegistry&) override
			{
				++m_ScanCount;
				m_IsChanged = false;
				return {};
			}

			Result<Buffer> ReadRuntimeData(const AssetMetadata& metadata, const AssetRegistry&) override
			{
				return Error{ .Code = ErrorCode::NotFound, .Message = metadata.Path + ": not in the polling source" };
			}

			bool PollForChanges(float) override
			{
				++m_PollCount;
				return m_IsChanged;
			}

			std::vector<AssetDiagnostic> GetCookDiagnostics(AssetHandle) const override { return {}; }
			bool IsReadOnly() const override { return false; }
		private:
			uint32_t m_PollCount = 0;
			uint32_t m_ScanCount = 0;
			bool m_IsChanged = false;
		};

		// Keeps every dispatched batch of changes
		class RecordingListener final : public IAssetListener
		{
		public:
			void OnAssetsChanged(std::span<const AssetChange> changes) override
			{
				m_Batches.emplace_back(changes.begin(), changes.end());
			}

			const std::vector<std::vector<AssetChange>>& GetBatches() const { return m_Batches; }
		private:
			std::vector<std::vector<AssetChange>> m_Batches;
		};

		// A project directory with a fixed edit-time generator for the handles that scans create
		class TestProject
		{
		public:
			TestProject() { UUIDGenerator::InitializeEditTime(Random(20261215).GetState()); }

			const std::string& GetDirectory() const { return m_Directory.GetPath(); }
			std::string GetPath(std::string_view path) const { return JoinPath(m_Directory.GetPath(), path); }
			const VirtualFileSystem& GetFileSystem() const { return m_FileSystem; }

			void WriteText(std::string_view path, std::string_view text) const
			{
				const size_t slash = path.rfind('/');
				if (slash != std::string_view::npos)
					REQUIRE(FileSystem::CreateDirectories(GetPath(path.substr(0, slash))).IsOk());
				REQUIRE(FileSystem::WriteFileAtomic(GetPath(path), AsBytes(text)).IsOk());
			}

			// The canonical .meta of the file at path (type with its default settings), so a scan writes nothing
			void WriteMeta(std::string_view path, AssetType type, AssetHandle handle) const
			{
				const AssetMeta meta = {
					.AssetType = type, .Handle = handle, .Importer = GetDefaultImportSettings(type)
				};
				const Result<std::string> metaText = WriteJSON(SerializeAssetMeta(meta));
				REQUIRE(metaText.IsOk());
				WriteText(std::string(path) + ".meta", metaText.GetValue());
			}
		private:
			Testing::TempDirectory m_Directory;
			VirtualFileSystem m_FileSystem;
		};

#ifdef OX_PLATFORM_WINDOWS
		// path for a wide-character Win32 call, with '\\' separators (the temporary directories are short ASCII paths)
		std::wstring ToWidePath(const std::string& path)
		{
			const int pathLength = static_cast<int>(path.size());
			const int length =
				::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.data(), pathLength, nullptr, 0);
			std::wstring widePath(static_cast<size_t>(std::max(length, 0)), L'\0');
			::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.data(), pathLength, widePath.data(), length);
			std::replace(widePath.begin(), widePath.end(), L'/', L'\\');
			return widePath;
		}
#endif

		// Sets the modification time of the file at path, in nanoseconds since 1970 (FileInfo::ModificationTime)
		bool SetModificationTime(const std::string& path, int64_t modificationTime)
		{
#ifdef OX_PLATFORM_WINDOWS
			const HANDLE file = ::CreateFileW(ToWidePath(path).c_str(), FILE_WRITE_ATTRIBUTES,
				FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
				FILE_FLAG_BACKUP_SEMANTICS, nullptr);
			if (file == INVALID_HANDLE_VALUE)
				return false;
			// A FILETIME counts 100 ns intervals since 1601-01-01
			const uint64_t ticks = static_cast<uint64_t>(modificationTime / 100) + 116'444'736'000'000'000ull;
			const FILETIME fileTime = { .dwLowDateTime = static_cast<DWORD>(ticks & 0xFFFFFFFFu),
				.dwHighDateTime = static_cast<DWORD>(ticks >> 32u) };
			const BOOL isSet = ::SetFileTime(file, nullptr, nullptr, &fileTime);
			::CloseHandle(file);
			return isSet != FALSE;
#else
			std::array<timespec, 2> times = {};
			times[0].tv_nsec = UTIME_OMIT;
			times[1].tv_sec = static_cast<time_t>(modificationTime / 1'000'000'000);
			times[1].tv_nsec = static_cast<long>(modificationTime % 1'000'000'000);
			return ::utimensat(AT_FDCWD, path.c_str(), times.data(), 0) == 0;
#endif
		}

		// A pak at path holding AssetRegistry.json (registryText) and files
		void WritePak(const std::string& path, std::string_view registryText,
			const std::vector<std::pair<std::string, std::string>>& files)
		{
			PakWriter writer;
			REQUIRE(writer.AddFile("AssetRegistry.json", Buffer::Copy(registryText)).IsOk());
			for (const auto& [filePath, bytes] : files)
				REQUIRE(writer.AddFile(filePath, Buffer::Copy(std::string_view(bytes))).IsOk());
			REQUIRE(writer.Write(path).IsOk());
		}

		Result<Scope<PakSource>> OpenPakSource(const std::string& path)
		{
			Result<Ref<PakFile>> pak = PakFile::Open(path);
			REQUIRE(pak.IsOk());
			return PakSource::Create(std::move(pak).GetValue());
		}

	}

	TEST_SUITE("Asset")
	{
		TEST_CASE("AssetManager: Get caches and type-checks" * OX_TEST_PENDING("3.1"))
		{
			Scope<MemorySource> source = CreateScope<MemorySource>();
			MemorySource& files = *source;
			files.SetFile(MakeScriptMetadata(PlayerHandle, "Assets/Scripts/Player.lua"), "print(\"Hello\")\n");
			AssetManager manager(std::move(source));
			CHECK(manager.GetRegistry().FindByPath("Assets/Scripts/Player.lua") == PlayerHandle);
			CHECK(manager.GetInitialScanReport().Changes.size() == 1);

			const Result<Ref<const ScriptAsset>> first = manager.Get<ScriptAsset>(PlayerHandle);
			REQUIRE(first.IsOk());
			CHECK(first.GetValue()->Source == "print(\"Hello\")\n");
			CHECK(first.GetValue()->ChunkName == "@Assets/Scripts/Player.lua");
			const Result<Ref<const ScriptAsset>> second = manager.Get<ScriptAsset>(PlayerHandle);
			REQUIRE(second.IsOk());
			CHECK(second.GetValue() == first.GetValue());
			CHECK(files.GetReadCount(PlayerHandle) == 1);

			const Result<Ref<const TextureData>> wrongType = manager.Get<TextureData>(PlayerHandle);
			REQUIRE_FALSE(wrongType.IsOk());
			CHECK(wrongType.GetError().Code == ErrorCode::InvalidArgument);
			CHECK(wrongType.GetError().Message.find("Assets/Scripts/Player.lua") != std::string::npos);
			CHECK(wrongType.GetError().Message.find("Texture") != std::string::npos);
			CHECK(files.GetReadCount(PlayerHandle) == 1);

			const Result<Ref<const ScriptAsset>> unknown = manager.Get<ScriptAsset>(AssetHandle(0x0123456789abcdef));
			REQUIRE_FALSE(unknown.IsOk());
			CHECK(unknown.GetError().Code == ErrorCode::NotFound);

			// Built-ins made by code load without the source
			const Result<Ref<const MeshData>> cube = manager.Get<MeshData>(BuiltinAssets::CubeMesh);
			REQUIRE(cube.IsOk());
			CHECK(cube.GetValue()->Positions.size() == 24);
			const Result<Buffer> cubeBytes = manager.ReadRuntimeData(BuiltinAssets::CubeMesh);
			REQUIRE_FALSE(cubeBytes.IsOk());
			CHECK(cubeBytes.GetError().Code == ErrorCode::InvalidArgument);
		}

		TEST_CASE("AssetManager: GetOrFallback returns Checker, Default and the empty mesh and logs once"
			* OX_TEST_PENDING("3.1"))
		{
			// A material whose file is not JSON: its load fails with ParseError, an error rather than a missing asset
			constexpr AssetHandle BrokenMaterialHandle = AssetHandle(0x0123456789abcde4);
			Scope<MemorySource> source = CreateScope<MemorySource>();
			source->SetFile(AssetMetadata{ .Handle = BrokenMaterialHandle,
								.Type = AssetType::Material,
								.Path = "Assets/Materials/Broken.oxmat" },
				"not JSON");
			AssetManager manager(std::move(source));
			const Result<Ref<const MaterialAsset>> broken = manager.Get<MaterialAsset>(BrokenMaterialHandle);
			REQUIRE_FALSE(broken.IsOk());
			REQUIRE(broken.GetError().Code == ErrorCode::ParseError);

			const AssetHandle missingTexture(0x0123456789abcde1);
			const AssetHandle missingMaterial(0x0123456789abcde2);
			const AssetHandle missingMesh(0x0123456789abcde3);
			Testing::LogCapture capture;
			capture.Expect(LogLevel::Warning, missingTexture.ToString());
			capture.Expect(LogLevel::Warning, missingMaterial.ToString());
			capture.Expect(LogLevel::Warning, missingMesh.ToString());
			capture.Expect(LogLevel::Error, "Assets/Materials/Broken.oxmat");

			const TextureData checker = BuiltinAssets::CreateTexture(BuiltinAssets::CheckerTexture);
			const MaterialAsset defaultMaterial = BuiltinAssets::CreateMaterial(BuiltinAssets::DefaultMaterial);
			for (int attempt = 0; attempt < 2; ++attempt)
			{
				const Ref<const TextureData> texture = manager.GetOrFallback<TextureData>(missingTexture);
				REQUIRE(texture != nullptr);
				CHECK(texture->Width == checker.Width);
				CHECK(texture->Height == checker.Height);
				CHECK(texture->Format == TextureFormat::RGBA8SRGB);

				const Ref<const MaterialAsset> material = manager.GetOrFallback<MaterialAsset>(missingMaterial);
				REQUIRE(material != nullptr);
				CHECK(material->BaseColor == defaultMaterial.BaseColor);

				const Ref<const MeshData> mesh = manager.GetOrFallback<MeshData>(missingMesh);
				REQUIRE(mesh != nullptr);
				CHECK(mesh->Positions.empty());
				CHECK(mesh->Indices.empty());
				CHECK(mesh->Submeshes.empty());

				// The ParseError product logs one error, not a warning, and falls back as well
				const Ref<const MaterialAsset> brokenMaterial =
					manager.GetOrFallback<MaterialAsset>(BrokenMaterialHandle);
				REQUIRE(brokenMaterial != nullptr);
				CHECK(brokenMaterial->BaseColor == defaultMaterial.BaseColor);
			}

			// A null handle is no error: the fallback comes without a warning
			CHECK(manager.GetOrFallback<TextureData>(AssetHandle()) != nullptr);
			CHECK(manager.GetOrFallback<MeshData>(AssetHandle()) != nullptr);
		}

		TEST_CASE("AssetManager: a failed load is attempted once until its file changes" * OX_TEST_PENDING("3.1"))
		{
			Scope<MemorySource> source = CreateScope<MemorySource>();
			MemorySource& files = *source;
			// A precompiled Lua chunk, which scripts must never be
			files.SetFile(MakeScriptMetadata(PlayerHandle, "Assets/Scripts/Player.lua"), "\x1bLua");
			AssetManager manager(std::move(source));

			for (int attempt = 0; attempt < 3; ++attempt)
			{
				const Result<Ref<const ScriptAsset>> script = manager.Get<ScriptAsset>(PlayerHandle);
				REQUIRE_FALSE(script.IsOk());
				CHECK(script.GetError().Code == ErrorCode::ParseError);
			}
			CHECK(files.GetReadCount(PlayerHandle) == 1);
			// A remembered failure is no loaded asset
			CHECK(manager.GetLoadedCount() == 0);

			files.SetFile(MakeScriptMetadata(PlayerHandle, "Assets/Scripts/Player.lua"), "return 1\n");
			const AssetRefreshReport report = manager.Refresh();
			REQUIRE(report.Changes.size() == 1);
			CHECK(report.Changes[0].Kind == AssetChangeKind::Modified);
			const Result<Ref<const ScriptAsset>> fixed = manager.Get<ScriptAsset>(PlayerHandle);
			REQUIRE(fixed.IsOk());
			CHECK(fixed.GetValue()->Source == "return 1\n");
			CHECK(files.GetReadCount(PlayerHandle) == 2);
		}

		TEST_CASE("AssetManager: listeners run only in DispatchChanges" * OX_TEST_PENDING("3.1"))
		{
			Scope<MemorySource> source = CreateScope<MemorySource>();
			MemorySource& files = *source;
			files.SetFile(MakeScriptMetadata(PlayerHandle, "Assets/Scripts/Player.lua"), "return 1\n");
			AssetManager manager(std::move(source));
			RecordingListener listener;
			manager.AddListener(&listener);

			// The constructor's scan queues nothing
			manager.DispatchChanges();
			CHECK(listener.GetBatches().empty());

			files.SetFile(MakeScriptMetadata(PlayerHandle, "Assets/Scripts/Player.lua"), "return 2\n");
			files.SetFile(MakeScriptMetadata(EnemyHandle, "Assets/Scripts/Enemy.lua"), "return 3\n");
			const AssetRefreshReport report = manager.Refresh();
			CHECK(report.Changes.size() == 2);
			const Result<Ref<const ScriptAsset>> player = manager.Get<ScriptAsset>(PlayerHandle);
			REQUIRE(player.IsOk());
			CHECK(listener.GetBatches().empty());

			manager.DispatchChanges();
			REQUIRE(listener.GetBatches().size() == 1);
			const std::vector<AssetChange>& changes = listener.GetBatches()[0];
			REQUIRE(changes.size() == 2);
			CHECK(changes[0].Handle == EnemyHandle);
			CHECK(changes[0].Kind == AssetChangeKind::Added);
			CHECK(changes[0].Path == "Assets/Scripts/Enemy.lua");
			CHECK(changes[1].Handle == PlayerHandle);
			CHECK(changes[1].Kind == AssetChangeKind::Modified);

			// The queue is empty after a dispatch, and a removed listener hears nothing
			manager.DispatchChanges();
			CHECK(listener.GetBatches().size() == 1);
			manager.RemoveListener(&listener);
			files.SetFile(MakeScriptMetadata(PlayerHandle, "Assets/Scripts/Player.lua"), "return 4\n");
			const AssetRefreshReport later = manager.Refresh();
			CHECK(later.Changes.size() == 1);
			manager.DispatchChanges();
			CHECK(listener.GetBatches().size() == 1);
		}

		TEST_CASE("AssetManager: ReleaseUnused drops only unheld entries" * OX_TEST_PENDING("3.1"))
		{
			Scope<MemorySource> source = CreateScope<MemorySource>();
			MemorySource& files = *source;
			files.SetFile(MakeScriptMetadata(PlayerHandle, "Assets/Scripts/Player.lua"), "return 1\n");
			files.SetFile(MakeScriptMetadata(EnemyHandle, "Assets/Scripts/Enemy.lua"), "return 2\n");
			AssetManager manager(std::move(source));

			// player holds Player.lua across ReleaseUnused; nothing holds Enemy.lua once its Result is gone
			CHECK(manager.GetLoadedCount() == 0);
			const Result<Ref<const ScriptAsset>> player = manager.Get<ScriptAsset>(PlayerHandle);
			REQUIRE(player.IsOk());
			REQUIRE(manager.Get<ScriptAsset>(EnemyHandle).IsOk());
			CHECK(manager.GetLoadedCount() == 2);
			manager.ReleaseUnused();
			CHECK(manager.GetLoadedCount() == 1);

			const Result<Ref<const ScriptAsset>> playerAgain = manager.Get<ScriptAsset>(PlayerHandle);
			REQUIRE(playerAgain.IsOk());
			CHECK(playerAgain.GetValue() == player.GetValue());
			CHECK(files.GetReadCount(PlayerHandle) == 1);
			REQUIRE(manager.Get<ScriptAsset>(EnemyHandle).IsOk());
			CHECK(files.GetReadCount(EnemyHandle) == 2);
		}

		TEST_CASE("AssetManager: a source without a cook function reports 'not imported: run asset.refresh'"
			* OX_TEST_PENDING("3.1"))
		{
			TestProject project;
			project.WriteText("Assets/Textures/Wall.png", "not decoded: no cook runs");
			const AssetMeta meta = { .AssetType = AssetType::Texture,
				.Handle = WallHandle,
				.Importer = GetDefaultImportSettings(AssetType::Texture) };
			const Result<std::string> metaText = WriteJSON(SerializeAssetMeta(meta));
			REQUIRE(metaText.IsOk());
			project.WriteText("Assets/Textures/Wall.png.meta", metaText.GetValue());

			for (const ProjectAccess access : { ProjectAccess::ReadWrite, ProjectAccess::ReadOnly })
			{
				CAPTURE(static_cast<int>(access));
				AssetManager manager(
					CreateScope<ProjectDirectorySource>(project.GetDirectory(), project.GetFileSystem(), access));
				CHECK(manager.IsReadOnly() == (access == ProjectAccess::ReadOnly));
				const Result<Ref<const TextureData>> texture = manager.Get<TextureData>(WallHandle);
				REQUIRE_FALSE(texture.IsOk());
				CHECK(texture.GetError().Code == ErrorCode::NotFound);
				CHECK(texture.GetError().Message.find("Assets/Textures/Wall.png: not imported: run asset.refresh")
					!= std::string::npos);
			}
		}

		TEST_CASE("AssetManager: PakSource loads from AssetRegistry.json, and a corrupt pak gives errors"
			* OX_TEST_PENDING("3.1"))
		{
			Testing::TempDirectory directory;
			const AssetRegistryEntry script = { .AssetType = AssetType::Script,
				.Data = "Assets/Scripts/Player.lua",
				.Handle = PlayerHandle,
				.Path = "Assets/Scripts/Player.lua" };
			const Result<std::string> registryText = WriteJSON(SerializeAssetRegistryDocument(std::span(&script, 1)));
			REQUIRE(registryText.IsOk());

			const std::string gamePath = JoinPath(directory.GetPath(), "Game.pak");
			WritePak(gamePath, registryText.GetValue(), { { "Assets/Scripts/Player.lua", "return 1\n" } });
			Result<Scope<PakSource>> source = OpenPakSource(gamePath);
			REQUIRE(source.IsOk());
			AssetManager manager(std::move(source).GetValue());
			CHECK(manager.IsReadOnly());
			CHECK(manager.GetRegistry().FindByPath("Assets/Scripts/Player.lua") == PlayerHandle);
			const Result<Ref<const ScriptAsset>> player = manager.Get<ScriptAsset>(PlayerHandle);
			REQUIRE(player.IsOk());
			CHECK(player.GetValue()->Source == "return 1\n");

			// A pak whose registry is malformed, too new, or names data that the pak lacks is refused
			const std::string malformedPath = JoinPath(directory.GetPath(), "Malformed.pak");
			WritePak(malformedPath, "{\"Assets\": [", {});
			const Result<Scope<PakSource>> malformed = OpenPakSource(malformedPath);
			REQUIRE_FALSE(malformed.IsOk());
			CHECK(malformed.GetError().Code == ErrorCode::ParseError);

			std::string tooNewText = registryText.GetValue();
			const size_t version = tooNewText.find("\"FormatVersion\": 1");
			REQUIRE(version != std::string::npos);
			tooNewText.replace(version, 18, "\"FormatVersion\": 2");
			const std::string tooNewPath = JoinPath(directory.GetPath(), "TooNew.pak");
			WritePak(tooNewPath, tooNewText, { { "Assets/Scripts/Player.lua", "return 1\n" } });
			const Result<Scope<PakSource>> tooNew = OpenPakSource(tooNewPath);
			REQUIRE_FALSE(tooNew.IsOk());
			CHECK(tooNew.GetError().Code == ErrorCode::VersionTooNew);

			const std::string missingDataPath = JoinPath(directory.GetPath(), "MissingData.pak");
			WritePak(missingDataPath, registryText.GetValue(), {});
			const Result<Scope<PakSource>> missingData = OpenPakSource(missingDataPath);
			REQUIRE_FALSE(missingData.IsOk());
			CHECK(missingData.GetError().Code == ErrorCode::ParseError);

			// Built-ins are never packed: a handle below AssetHandle::FirstGenerated (null, built-in or reserved) is
			// refused at its pointer
			for (const AssetHandle handle :
				{ AssetHandle(), AssetHandle(0x20), AssetHandle(0x100), AssetHandle(0xffff) })
			{
				CAPTURE(handle.GetValue());
				AssetRegistryEntry entry = script;
				entry.Handle = handle;
				const Result<std::string> lowText = WriteJSON(SerializeAssetRegistryDocument(std::span(&entry, 1)));
				REQUIRE(lowText.IsOk());
				const std::string lowPath = JoinPath(directory.GetPath(), "Handle" + handle.ToString() + ".pak");
				WritePak(lowPath, lowText.GetValue(), { { "Assets/Scripts/Player.lua", "return 1\n" } });
				const Result<Scope<PakSource>> low = OpenPakSource(lowPath);
				REQUIRE_FALSE(low.IsOk());
				CHECK(low.GetError().Code == ErrorCode::ParseError);
				CHECK(low.GetError().Pointer == "/Assets/0/Handle");
			}
		}

		TEST_CASE("AssetManager: polling sees a modified, a new and a deleted file and a racy-clean edit"
			* OX_TEST_PENDING("3.1"))
		{
			// A modification time after any scan makes Player.lua and Assets/ racily clean on every clock
			// (Design/Assets.md §6). The .meta files exist before the scan, so the scan writes nothing and Assets/
			// keeps that time.
			constexpr int64_t FutureTime = 4'102'444'800'000'000'000; // 2100-01-01 UTC, in nanoseconds
			TestProject project;
			project.WriteText("Assets/Player.lua", "return 1\n");
			project.WriteText("Assets/Enemy.lua", "return 2\n");
			project.WriteMeta("Assets/Player.lua", AssetType::Script, PlayerHandle);
			project.WriteMeta("Assets/Enemy.lua", AssetType::Script, EnemyHandle);
			const std::string playerPath = project.GetPath("Assets/Player.lua");
			const std::string assetsPath = project.GetPath("Assets");
			REQUIRE(SetModificationTime(playerPath, FutureTime));
			REQUIRE(SetModificationTime(assetsPath, FutureTime));
			ProjectDirectorySource source(project.GetDirectory(), project.GetFileSystem(), ProjectAccess::ReadWrite);
			AssetRegistry registry;
			const AssetRefreshReport report = source.Scan(registry);
			REQUIRE(report.Changes.size() == 2);
			const Result<FileInfo> scanned = FileSystem::GetInfo(assetsPath);
			REQUIRE(scanned.IsOk());
			REQUIRE(scanned.GetValue().ModificationTime == FutureTime);
			CHECK_FALSE(source.PollForChanges(1000.0f));

			SUBCASE("Modified")
			{
				project.WriteText("Assets/Player.lua", "return 10\n");
			}
			SUBCASE("New")
			{
				project.WriteText("Assets/Boss.lua", "return 3\n");
			}
			SUBCASE("Deleted")
			{
				REQUIRE(FileSystem::Remove(playerPath).IsOk());
			}
			SUBCASE("Racy-clean edit: same size and modification time as at the scan")
			{
				// The atomic write replaced Player.lua inside Assets/, so Assets/ gets its scan time back as well: only
				// the racily clean file itself can reveal the edit
				project.WriteText("Assets/Player.lua", "return 7\n");
				REQUIRE(SetModificationTime(playerPath, FutureTime));
				REQUIRE(SetModificationTime(assetsPath, FutureTime));
				const Result<FileInfo> edited = FileSystem::GetInfo(playerPath);
				REQUIRE(edited.IsOk());
				REQUIRE(edited.GetValue().Size == 9);
				REQUIRE(edited.GetValue().ModificationTime == FutureTime);
				const Result<FileInfo> listed = FileSystem::GetInfo(assetsPath);
				REQUIRE(listed.IsOk());
				REQUIRE(listed.GetValue().ModificationTime == FutureTime);
			}
			SUBCASE("A new file in a racily clean directory")
			{
				// Only re-listing Assets/ finds Boss.lua: the directory's modification time is the one of the scan
				project.WriteText("Assets/Boss.lua", "return 3\n");
				REQUIRE(SetModificationTime(assetsPath, FutureTime));
				const Result<FileInfo> listed = FileSystem::GetInfo(assetsPath);
				REQUIRE(listed.IsOk());
				REQUIRE(listed.GetValue().ModificationTime == FutureTime);
			}
			CHECK(source.PollForChanges(1000.0f));
		}

		TEST_CASE("AssetManager: a detected change latches HasDetectedChanges and pauses polling until Refresh"
			* OX_TEST_PENDING("3.1"))
		{
			Scope<PollingSource> source = CreateScope<PollingSource>();
			PollingSource& polling = *source;
			AssetManager manager(std::move(source));
			CHECK(polling.GetScanCount() == 1);
			CHECK_FALSE(manager.HasDetectedChanges());

			// Without a change every call polls the source
			manager.PollForChanges(1.0f);
			manager.PollForChanges(1.0f);
			CHECK(polling.GetPollCount() == 2);
			CHECK_FALSE(manager.HasDetectedChanges());

			// The first detected change sets the latch, and the manager stops polling while it holds; dispatching
			// changes leaves it set
			polling.SetChanged();
			manager.PollForChanges(1.0f);
			CHECK(polling.GetPollCount() == 3);
			CHECK(manager.HasDetectedChanges());
			for (int frame = 0; frame < 5; ++frame)
				manager.PollForChanges(1.0f);
			manager.DispatchChanges();
			CHECK(polling.GetPollCount() == 3);
			CHECK(manager.HasDetectedChanges());

			// Refresh rescans and clears the latch, and polling resumes
			manager.Refresh();
			CHECK(polling.GetScanCount() == 2);
			CHECK_FALSE(manager.HasDetectedChanges());
			manager.PollForChanges(1.0f);
			CHECK(polling.GetPollCount() == 4);
			CHECK_FALSE(manager.HasDetectedChanges());
		}

		TEST_CASE("AssetManager: a file moved with its .meta keeps its handle and is one Modified with its new path"
			* OX_TEST_PENDING("3.1"))
		{
			TestProject project;
			project.WriteText("Assets/Z.lua", "return 1\n");
			project.WriteMeta("Assets/Z.lua", AssetType::Script, PlayerHandle);
			AssetManager manager(CreateScope<ProjectDirectorySource>(
				project.GetDirectory(), project.GetFileSystem(), ProjectAccess::ReadWrite));
			REQUIRE(manager.GetRegistry().FindByPath("Assets/Z.lua") == PlayerHandle);
			RecordingListener listener;
			manager.AddListener(&listener);

			// Z.lua sorts after A.lua, so the move is never reported as an Added before a Removed
			REQUIRE(FileSystem::Move(project.GetPath("Assets/Z.lua"), project.GetPath("Assets/A.lua")).IsOk());
			REQUIRE(
				FileSystem::Move(project.GetPath("Assets/Z.lua.meta"), project.GetPath("Assets/A.lua.meta")).IsOk());
			const AssetRefreshReport report = manager.Refresh();
			REQUIRE(report.Changes.size() == 1);
			CHECK(report.Changes[0].Handle == PlayerHandle);
			CHECK(report.Changes[0].Type == AssetType::Script);
			CHECK(report.Changes[0].Kind == AssetChangeKind::Modified);
			CHECK(report.Changes[0].Path == "Assets/A.lua");
			CHECK(manager.GetRegistry().FindByPath("Assets/A.lua") == PlayerHandle);
			CHECK_FALSE(manager.GetRegistry().FindByPath("Assets/Z.lua").IsValid());

			// Listeners get the same single change
			manager.DispatchChanges();
			REQUIRE(listener.GetBatches().size() == 1);
			const std::vector<AssetChange>& changes = listener.GetBatches()[0];
			REQUIRE(changes.size() == 1);
			CHECK(changes[0].Handle == PlayerHandle);
			CHECK(changes[0].Kind == AssetChangeKind::Modified);
			CHECK(changes[0].Path == "Assets/A.lua");
			const Result<Ref<const ScriptAsset>> script = manager.Get<ScriptAsset>(PlayerHandle);
			REQUIRE(script.IsOk());
			CHECK(script.GetValue()->ChunkName == "@Assets/A.lua");
			manager.RemoveListener(&listener);
		}

		TEST_CASE("AssetManager: GetCookDiagnostics keeps a failed cook's diagnostics until its source changes"
			* OX_TEST_PENDING("3.1"))
		{
			TestProject project;
			project.WriteText("Assets/Textures/Wall.png", "not a PNG");
			project.WriteMeta("Assets/Textures/Wall.png", AssetType::Texture, WallHandle);
			Scope<ProjectDirectorySource> source = CreateScope<ProjectDirectorySource>(
				project.GetDirectory(), project.GetFileSystem(), ProjectAccess::ReadWrite);

			// The first cook fails and the second, after the source changed, succeeds with one info diagnostic. The
			// cook function stands in for AssetCooker::Cook, so it publishes nothing.
			uint32_t cookCount = 0;
			source->SetCookFunction([&cookCount](const AssetMetadata& metadata, const AssetRegistry&) {
				++cookCount;
				if (cookCount == 1)
				{
					return CookResult{ .Diagnostics = { AssetDiagnostic{ .Severity = DiagnosticSeverity::Error,
										   .Path = metadata.Path,
										   .Message = "the PNG signature is missing" } } };
				}
				return CookResult{ .Succeeded = true,
					.Diagnostics = { AssetDiagnostic{
						.Severity = DiagnosticSeverity::Info, .Path = metadata.Path, .Message = "1 product" } } };
			});

			// The scan of the constructor cooks the missing product; the manager logs its error once
			Testing::LogCapture capture;
			capture.Expect(LogLevel::Error, "the PNG signature is missing");
			AssetManager manager(std::move(source));
			CHECK(cookCount == 1);
			const std::vector<AssetDiagnostic> failed = manager.GetCookDiagnostics(WallHandle);
			REQUIRE(failed.size() == 1);
			CHECK(failed[0].Severity == DiagnosticSeverity::Error);
			CHECK(failed[0].Path == "Assets/Textures/Wall.png");
			CHECK(failed[0].Message == "the PNG signature is missing");

			// Unchanged key inputs never cook again (A12), and the diagnostics stay
			manager.Refresh();
			CHECK(cookCount == 1);
			const std::vector<AssetDiagnostic> kept = manager.GetCookDiagnostics(WallHandle);
			REQUIRE(kept.size() == 1);
			CHECK(kept[0].Severity == DiagnosticSeverity::Error);
			CHECK(kept[0].Message == "the PNG signature is missing");

			// A changed source cooks again, and the successful cook's diagnostics replace the failed one's
			project.WriteText("Assets/Textures/Wall.png", "still not a PNG, but a changed source");
			manager.Refresh();
			CHECK(cookCount == 2);
			const std::vector<AssetDiagnostic> cooked = manager.GetCookDiagnostics(WallHandle);
			REQUIRE(cooked.size() == 1);
			CHECK(cooked[0].Severity == DiagnosticSeverity::Info);
			CHECK(cooked[0].Message == "1 product");

			// Unknown handles and built-ins have no cooks
			CHECK(manager.GetCookDiagnostics(AssetHandle(0x0123456789abcdef)).empty());
			CHECK(manager.GetCookDiagnostics(BuiltinAssets::CubeMesh).empty());
		}

		TEST_CASE(
			"AssetManager: a font is served only while its bytes equal a validated digest" * OX_TEST_PENDING("3.1"))
		{
			// The editor's font gate (§6, A13). The cook function stands in for AssetCooker::Cook validating a Font
			// source, which publishes nothing: it accepts bytes that start with "ttf" and reports the SHA-256 of the
			// bytes it read. When textAfterCheck is set it then saves that text as the font, once, as an editor that
			// saves the file between the check and the read would.
			constexpr std::string_view FontPath = "Assets/Fonts/Title.ttf";
			TestProject project;
			project.WriteText(FontPath, "ttf: the first version");
			project.WriteMeta(FontPath, AssetType::Font, TitleFontHandle);
			Scope<ProjectDirectorySource> source = CreateScope<ProjectDirectorySource>(
				project.GetDirectory(), project.GetFileSystem(), ProjectAccess::ReadWrite);
			uint32_t validationCount = 0;
			std::string textAfterCheck;
			bool isSavedAfterCheck = false;
			source->SetCookFunction([&project, &validationCount, &textAfterCheck, &isSavedAfterCheck](
										const AssetMetadata& metadata, const AssetRegistry&) {
				++validationCount;
				CookResult result;
				const Result<Buffer> bytes = FileSystem::ReadFile(project.GetPath(metadata.Path));
				if (bytes.IsOk())
				{
					SHA256 hash;
					hash.Update(bytes.GetValue().GetBytes());
					result.SourceDigest = hash.Finalize();
					result.Succeeded = bytes.GetValue().GetText().starts_with("ttf");
				}
				if (!result.Succeeded)
				{
					result.Diagnostics.push_back(AssetDiagnostic{ .Severity = DiagnosticSeverity::Error,
						.Path = metadata.Path,
						.Message = "the file is no TrueType or OpenType font" });
				}
				if (!textAfterCheck.empty())
				{
					const std::string text = std::exchange(textAfterCheck, {});
					isSavedAfterCheck =
						FileSystem::WriteFileAtomic(project.GetPath(metadata.Path), AsBytes(text)).IsOk();
				}
				return result;
			});

			// The constructor's scan validates the new font, and reads serve the validated bytes without a second check
			AssetManager manager(std::move(source));
			CHECK(validationCount == 1);
			const Result<Buffer> first = manager.ReadRuntimeData(TitleFontHandle);
			REQUIRE(first.IsOk());
			CHECK(first.GetValue().GetText() == "ttf: the first version");
			const Result<Ref<const FontAsset>> font = manager.Get<FontAsset>(TitleFontHandle);
			REQUIRE(font.IsOk());
			CHECK(font.GetValue()->Data.GetText() == "ttf: the first version");
			CHECK(validationCount == 1);

			// Bytes saved after the scan: the read validates them once, reads the file again and serves them
			project.WriteText(FontPath, "ttf: the second version");
			const Result<Buffer> second = manager.ReadRuntimeData(TitleFontHandle);
			REQUIRE(second.IsOk());
			CHECK(second.GetValue().GetText() == "ttf: the second version");
			CHECK(validationCount == 2);

			// Bytes that fail the validation are never served, and its failure is remembered for them (A12)
			project.WriteText(FontPath, "not a font");
			const Result<Buffer> broken = manager.ReadRuntimeData(TitleFontHandle);
			REQUIRE_FALSE(broken.IsOk());
			CHECK(broken.GetError().Code == ErrorCode::NotFound);
			CHECK(broken.GetError().Message.find("not imported") != std::string::npos);
			CHECK(validationCount == 3);
			const Result<Buffer> brokenAgain = manager.ReadRuntimeData(TitleFontHandle);
			REQUIRE_FALSE(brokenAgain.IsOk());
			CHECK(brokenAgain.GetError().Code == ErrorCode::NotFound);
			CHECK(validationCount == 3);

			// The file changes between the validation and the second read: the bytes read match no validated digest,
			// so they are not served, although they would pass
			project.WriteText(FontPath, "ttf: the third version");
			textAfterCheck = "ttf: saved during the check";
			const Result<Buffer> raced = manager.ReadRuntimeData(TitleFontHandle);
			CHECK(isSavedAfterCheck);
			REQUIRE_FALSE(raced.IsOk());
			CHECK(raced.GetError().Code == ErrorCode::NotFound);
			CHECK(validationCount == 4);

			// Bytes that a validation accepted are served again once the file holds them
			project.WriteText(FontPath, "ttf: the second version");
			const Result<Buffer> restored = manager.ReadRuntimeData(TitleFontHandle);
			REQUIRE(restored.IsOk());
			CHECK(restored.GetValue().GetText() == "ttf: the second version");
		}

		TEST_CASE("AssetManager: a missing Default font gives an empty font and one error" * OX_TEST_PENDING("3.1"))
		{
			// The memory source holds no engine file, like an empty file system or a broken install, so the Default
			// font cannot load. Every font then falls back to one shared empty FontAsset, which draws nothing, after
			// one error naming the engine file, also for its NotFound: the install is broken, not the project (§6).
			AssetManager manager(CreateScope<MemorySource>());
			const std::string_view enginePath = BuiltinAssets::GetEngineResourcePath(BuiltinAssets::DefaultFont);
			REQUIRE(enginePath == "Engine/Fonts/Roboto-Medium.ttf");
			const AssetHandle missingFont(0x0123456789abcde5);
			Testing::LogCapture capture;
			capture.Expect(LogLevel::Warning, missingFont.ToString());
			capture.Expect(LogLevel::Error, enginePath);

			const Ref<const FontAsset> fallback = manager.GetOrFallback<FontAsset>(missingFont);
			REQUIRE(fallback != nullptr);
			CHECK(fallback->Data.GetSize() == 0);

			// The same font for every later call, for the Default font itself and for a null handle, with no line more
			CHECK(manager.GetOrFallback<FontAsset>(missingFont) == fallback);
			CHECK(manager.GetOrFallback<FontAsset>(BuiltinAssets::DefaultFont) == fallback);
			CHECK(manager.GetOrFallback<FontAsset>(AssetHandle()) == fallback);
		}
	}

}
