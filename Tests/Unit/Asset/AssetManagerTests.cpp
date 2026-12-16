#include "oxpch.h"

#include "Onyx/Asset/AssetDataSource.h"
#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetManager.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/AudioClipAsset.h"
#include "Onyx/Asset/BuiltinAssets.h"
#include "Onyx/Asset/CookedFormats.h"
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
#include <bit>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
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

		// Registry entries and bytes in memory, so the manager's own rules are tested without files. Each file set or
		// removed since the previous Scan is reported as Added, Modified or Removed by the next one, and polling
		// detects it; every scan reports the diagnostics of SetScanDiagnostics. Scans, polls and reads per handle are
		// counted.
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
				entry->IsRemoved = false;
			}

			// The next Scan unregisters the file of handle, which SetFile added, and reports it Removed
			void RemoveFile(AssetHandle handle)
			{
				const auto entry = std::ranges::find_if(
					m_Entries, [&](const Entry& candidate) { return candidate.Metadata.Handle == handle; });
				REQUIRE(entry != m_Entries.end());
				entry->IsPending = true;
				entry->IsRemoved = true;
			}

			// Every later scan reports diagnostics, as a project directory repeats a finding while it persists
			void SetScanDiagnostics(std::vector<AssetDiagnostic> diagnostics)
			{
				m_Diagnostics = std::move(diagnostics);
			}

			// While isUnreadable holds, a read of handle fails with IOError, as when another program holds the file
			void SetUnreadable(AssetHandle handle, bool isUnreadable)
			{
				const auto entry = std::ranges::find_if(
					m_Entries, [&](const Entry& candidate) { return candidate.Metadata.Handle == handle; });
				REQUIRE(entry != m_Entries.end());
				entry->IsUnreadable = isUnreadable;
			}

			uint32_t GetReadCount(AssetHandle handle) const
			{
				const auto entry = std::ranges::find_if(
					m_Entries, [&](const Entry& candidate) { return candidate.Metadata.Handle == handle; });
				return entry == m_Entries.end() ? 0 : entry->ReadCount;
			}

			uint32_t GetScanCount() const { return m_ScanCount; }
			uint32_t GetPollCount() const { return m_PollCount; }

			AssetRefreshReport Scan(AssetRegistry& registry) override
			{
				++m_ScanCount;
				AssetRefreshReport report;
				report.Diagnostics = m_Diagnostics;
				for (Entry& entry : m_Entries)
				{
					if (!entry.IsPending)
						continue;
					entry.IsPending = false;
					if (entry.IsRemoved)
					{
						registry.Remove(entry.Metadata.Handle);
						report.Changes.push_back({ .Handle = entry.Metadata.Handle,
							.Type = entry.Metadata.Type,
							.Kind = AssetChangeKind::Removed,
							.Path = entry.Metadata.Path });
						continue;
					}
					const bool isKnown = registry.Find(entry.Metadata.Handle) != nullptr;
					const Result<void> registered =
						isKnown ? registry.Replace(entry.Metadata) : registry.Add(entry.Metadata);
					REQUIRE(registered.IsOk());
					report.Changes.push_back({ .Handle = entry.Metadata.Handle,
						.Type = entry.Metadata.Type,
						.Kind = isKnown ? AssetChangeKind::Modified : AssetChangeKind::Added,
						.Path = entry.Metadata.Path });
				}
				std::erase_if(m_Entries, [](const Entry& entry) { return entry.IsRemoved; });
				// By path bytes, then by handle, as sources sort them (sub-assets share their file's path)
				std::ranges::sort(report.Changes, [](const AssetChange& left, const AssetChange& right) {
					return std::tie(left.Path, left.Handle) < std::tie(right.Path, right.Handle);
				});
				return report;
			}

			Result<Buffer> ReadRuntimeData(const AssetMetadata& metadata, const AssetRegistry&) override
			{
				for (Entry& entry : m_Entries)
				{
					if (entry.Metadata.Handle != metadata.Handle)
						continue;
					++entry.ReadCount;
					if (entry.IsUnreadable)
					{
						return Error{ .Code = ErrorCode::IOError,
							.Message = metadata.Path + ": another program holds the file" };
					}
					return Buffer::Copy(std::string_view(entry.Bytes));
				}
				return Error{ .Code = ErrorCode::NotFound, .Message = metadata.Path + ": not in the memory source" };
			}

			bool PollForChanges(float) override
			{
				++m_PollCount;
				return std::ranges::any_of(m_Entries, [](const Entry& entry) { return entry.IsPending; });
			}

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
				bool IsRemoved = false;
				bool IsUnreadable = false;
			};

			std::vector<Entry> m_Entries;
			std::vector<AssetDiagnostic> m_Diagnostics;
			uint32_t m_ScanCount = 0;
			uint32_t m_PollCount = 0;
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

		// Calls its function with every dispatched batch
		class FunctionListener final : public IAssetListener
		{
		public:
			explicit FunctionListener(std::function<void(std::span<const AssetChange> changes)> function)
				: m_Function(std::move(function))
			{}

			void OnAssetsChanged(std::span<const AssetChange> changes) override { m_Function(changes); }
		private:
			std::function<void(std::span<const AssetChange> changes)> m_Function;
		};

		// "<name>: <path> <path>" for a dispatched batch, so a test compares whole dispatch sequences
		std::string DescribeBatch(std::string_view name, std::span<const AssetChange> changes)
		{
			std::string text = std::string(name) + ":";
			for (const AssetChange& change : changes)
				text += " " + change.Path;
			return text;
		}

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

		// Little-endian field writer for hand-built cooked products (Design/Assets.md §4), into the byte string that
		// MemorySource serves
		class ByteWriter
		{
		public:
			void WriteByte(std::byte value) { m_Bytes.push_back(static_cast<char>(value)); }
			void WriteUInt32(uint32_t value) { Write(value, 4); }
			void WriteUInt64(uint64_t value) { Write(value, 8); }
			void WriteFloat(float value) { WriteUInt32(std::bit_cast<uint32_t>(value)); }

			const std::string& GetBytes() const { return m_Bytes; }
		private:
			void Write(uint64_t value, uint32_t size)
			{
				for (uint32_t index = 0; index < size; ++index)
					m_Bytes.push_back(static_cast<char>((value >> (8 * index)) & 0xffu));
			}
		private:
			std::string m_Bytes;
		};

		// A cooked product: the 32-byte common header with the payload's size and CRC, then the payload
		std::string MakeCookedFile(AssetType type, uint32_t version, std::string_view payload)
		{
			CRC32 crc;
			crc.Update(AsBytes(payload));
			ByteWriter file;
			for (const std::byte value : CookedMagic)
				file.WriteByte(value);
			file.WriteUInt32(static_cast<uint32_t>(type));
			file.WriteUInt32(version);
			file.WriteUInt32(0);
			file.WriteUInt64(payload.size());
			file.WriteUInt32(crc.GetValue());
			file.WriteUInt32(0);
			return file.GetBytes() + std::string(payload);
		}

		// A cooked mesh of one triangle drawn once per entry of materialIndices: submesh i covers indices 3i to 3i + 2
		// and uses material index materialIndices[i]
		std::string MakeMeshFile(std::span<const uint32_t> materialIndices)
		{
			const auto submeshCount = static_cast<uint32_t>(materialIndices.size());
			ByteWriter payload;
			payload.WriteUInt32(3);                // VertexCount
			payload.WriteUInt32(3 * submeshCount); // IndexCount
			payload.WriteUInt32(submeshCount);
			payload.WriteUInt32(0);
			for (const float value : { 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.5f, 0.5f, 0.0f, 0.70710677f })
				payload.WriteFloat(value); // BoundsMin, BoundsMax, SphereCenter, SphereRadius
			for (uint32_t submesh = 0; submesh < submeshCount; ++submesh)
			{
				payload.WriteUInt32(3 * submesh); // IndexOffset
				payload.WriteUInt32(3);           // IndexCount
				payload.WriteUInt32(materialIndices[submesh]);
				payload.WriteUInt32(0);
			}
			constexpr std::array<std::array<float, 2>, 3> Corners = { { { 0.0f, 0.0f }, { 1.0f, 0.0f },
				{ 0.0f, 1.0f } } };
			for (const auto& [x, y] : Corners)
			{
				payload.WriteFloat(x);
				payload.WriteFloat(y);
				payload.WriteFloat(0.0f);
			}
			for (const auto& [x, y] : Corners)
			{
				// Normal +Z, tangent +X with w = +1, both UV sets equal to xy, white
				for (const float value : { 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f, x, y, x, y })
					payload.WriteFloat(value);
				payload.WriteUInt32(0xFFFFFFFFu);
				payload.WriteUInt32(0xFFFFFFFFu);
			}
			for (uint32_t submesh = 0; submesh < submeshCount; ++submesh)
			{
				for (const uint32_t index : { 0u, 1u, 2u })
					payload.WriteUInt32(index);
			}
			return MakeCookedFile(AssetType::Mesh, CookedFormatVersion::Mesh, payload.GetBytes());
		}

		// The cooked clip info of one second: 44,100 stereo frames at 44.1 kHz, 48,000 frames at 48 kHz
		std::string MakeClipFile()
		{
			ByteWriter payload;
			payload.WriteUInt64(48000); // LengthFrames
			payload.WriteUInt64(44100); // SourceFrames
			payload.WriteUInt32(44100); // SourceRate
			payload.WriteUInt32(2);     // Channels
			return MakeCookedFile(AssetType::AudioClip, CookedFormatVersion::AudioClip, payload.GetBytes());
		}

		// The canonical .oxmat text of material
		std::string MakeMaterialText(const MaterialAsset& material)
		{
			const Result<std::string> text = WriteJSON(SerializeMaterial(material));
			REQUIRE(text.IsOk());
			return text.GetValue();
		}

		AssetMetadata MakeMaterialMetadata(AssetHandle handle, std::string path)
		{
			return AssetMetadata{ .Handle = handle, .Type = AssetType::Material, .Path = std::move(path) };
		}

	}

	TEST_SUITE("Asset")
	{
		TEST_CASE("AssetManager: Get caches and type-checks")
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

		TEST_CASE("AssetManager: GetOrFallback returns Checker, Default and the empty mesh and logs once")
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

		TEST_CASE("AssetManager: a failed load is attempted once until its file changes")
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

		TEST_CASE("AssetManager: listeners run only in DispatchChanges")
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

		TEST_CASE("AssetManager: ReleaseUnused drops only unheld entries")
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

		TEST_CASE("AssetManager: a source without a cook function reports 'not imported: run asset.refresh'")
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

		TEST_CASE("AssetManager: PakSource loads from AssetRegistry.json, and a corrupt pak gives errors")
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

		TEST_CASE("AssetManager: polling sees a modified, a new and a deleted file and a racy-clean edit")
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

		TEST_CASE("AssetManager: a detected change latches HasDetectedChanges and pauses polling until Refresh")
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

		TEST_CASE("AssetManager: a file moved with its .meta keeps its handle and is one Modified with its new path")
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

		TEST_CASE("AssetManager: GetCookDiagnostics keeps a failed cook's diagnostics until its source changes")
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

		TEST_CASE("AssetManager: a font is served only while its bytes equal a validated digest")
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

		TEST_CASE("AssetManager: a missing Default font gives an empty font and one error")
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

		TEST_CASE("AssetManager: each scan diagnostic is logged once at its severity, naming its path")
		{
			// The manager logs the diagnostics of every scan report, the constructor's and each Refresh's, at their
			// severities. It skips one equal in Severity, Path, Pointer and Message to one of the same report or of the
			// previous one, so a finding that persists across scans logs once (L-f).
			const AssetDiagnostic infoDiagnostic = { .Severity = DiagnosticSeverity::Info,
				.Path = "Assets/Models/Ship.gltf",
				.Message = "1 mesh and 2 materials" };
			const AssetDiagnostic warningDiagnostic = { .Severity = DiagnosticSeverity::Warning,
				.Path = "Assets/Materials/Hull.oxmat",
				.Pointer = "/NormalTexture/Texture",
				.Message = "the texture is sRGB" };
			const AssetDiagnostic errorDiagnostic = { .Severity = DiagnosticSeverity::Error,
				.Path = "Assets/Textures/Wall.png",
				.Message = "the PNG signature is missing" };
			Scope<MemorySource> source = CreateScope<MemorySource>();
			MemorySource& files = *source;
			files.SetScanDiagnostics({ infoDiagnostic, warningDiagnostic, errorDiagnostic, warningDiagnostic });
			Scope<AssetManager> manager;
			{
				// The warning that the report holds twice logs once as well
				Testing::LogCapture capture;
				capture.Expect(LogLevel::Info, "Assets/Models/Ship.gltf: 1 mesh and 2 materials");
				capture.Expect(
					LogLevel::Warning, "Assets/Materials/Hull.oxmat at /NormalTexture/Texture: the texture is sRGB");
				capture.Expect(LogLevel::Error, "Assets/Textures/Wall.png: the PNG signature is missing");
				manager = CreateScope<AssetManager>(std::move(source));
				CHECK(capture.GetEntries(LogLevel::Info).size() == 3);
			}
			CHECK(manager->GetInitialScanReport().Diagnostics.size() == 4);

			// The next scan repeats every finding, and nothing is logged again
			{
				Testing::LogCapture capture;
				const AssetRefreshReport report = manager->Refresh();
				CHECK(report.Diagnostics.size() == 4);
				CHECK(capture.GetEntries(LogLevel::Info).empty());
			}

			// A changed message is a new finding; a finding that persists stays silent, and one that is gone is not
			// logged
			const AssetDiagnostic emptyFileDiagnostic = { .Severity = DiagnosticSeverity::Error,
				.Path = "Assets/Textures/Wall.png",
				.Message = "the file is empty" };
			files.SetScanDiagnostics({ warningDiagnostic, emptyFileDiagnostic });
			{
				Testing::LogCapture capture;
				capture.Expect(LogLevel::Error, "Assets/Textures/Wall.png: the file is empty");
				manager->Refresh();
				CHECK(capture.GetEntries(LogLevel::Info).size() == 1);
			}

			// A finding that returns after a scan without it logs again
			files.SetScanDiagnostics({ infoDiagnostic, warningDiagnostic });
			{
				Testing::LogCapture capture;
				capture.Expect(LogLevel::Info, "Assets/Models/Ship.gltf: 1 mesh and 2 materials");
				manager->Refresh();
				CHECK(capture.GetEntries(LogLevel::Info).size() == 1);
			}

			// Equal means all four fields: the same message at another severity, pointer or path is a new finding
			AssetDiagnostic asError = warningDiagnostic;
			asError.Severity = DiagnosticSeverity::Error;
			AssetDiagnostic atEmissive = warningDiagnostic;
			atEmissive.Pointer = "/EmissiveTexture/Texture";
			AssetDiagnostic inDeck = warningDiagnostic;
			inDeck.Path = "Assets/Materials/Deck.oxmat";
			files.SetScanDiagnostics({ infoDiagnostic, asError, atEmissive, inDeck });
			{
				Testing::LogCapture capture;
				capture.Expect(
					LogLevel::Error, "Assets/Materials/Hull.oxmat at /NormalTexture/Texture: the texture is sRGB");
				capture.Expect(
					LogLevel::Warning, "Assets/Materials/Hull.oxmat at /EmissiveTexture/Texture: the texture is sRGB");
				capture.Expect(
					LogLevel::Warning, "Assets/Materials/Deck.oxmat at /NormalTexture/Texture: the texture is sRGB");
				manager->Refresh();
				CHECK(capture.GetEntries(LogLevel::Info).size() == 3);
			}
		}

		TEST_CASE("AssetManager: GetOrFallback warns again after the asset changes")
		{
			// GetOrFallback logs one line per handle until the handle appears in a scan's changes; a load that fails
			// after that logs again (L-f). A handle that appears in no change stays silent.
			constexpr AssetHandle HullHandle = AssetHandle(0x4a8e2c6f0b1d3e57);
			constexpr AssetHandle MissingHandle = AssetHandle(0x4a8e2c6f0b1d3e58);
			constexpr std::string_view HullPath = "Assets/Materials/Hull.oxmat";
			Scope<MemorySource> source = CreateScope<MemorySource>();
			MemorySource& files = *source;
			files.SetFile(MakeMaterialMetadata(HullHandle, std::string(HullPath)), "not JSON");
			AssetManager manager(std::move(source));
			const Ref<const MaterialAsset> fallback = manager.GetOrFallback<MaterialAsset>(AssetHandle());
			REQUIRE(fallback != nullptr);

			// An error for the unreadable file and a warning for the unregistered handle, each once
			{
				Testing::LogCapture capture;
				capture.Expect(LogLevel::Error, HullPath);
				capture.Expect(LogLevel::Warning, MissingHandle.ToString());
				for (int attempt = 0; attempt < 2; ++attempt)
				{
					CHECK(manager.GetOrFallback<MaterialAsset>(HullHandle) == fallback);
					CHECK(manager.GetOrFallback<MaterialAsset>(MissingHandle) == fallback);
				}
			}

			// Hull.oxmat changes and stays broken: its error logs once more, and the missing handle stays silent
			files.SetFile(MakeMaterialMetadata(HullHandle, std::string(HullPath)), "still not JSON");
			REQUIRE(manager.Refresh().Changes.size() == 1);
			{
				Testing::LogCapture capture;
				capture.Expect(LogLevel::Error, HullPath);
				for (int attempt = 0; attempt < 2; ++attempt)
				{
					CHECK(manager.GetOrFallback<MaterialAsset>(HullHandle) == fallback);
					CHECK(manager.GetOrFallback<MaterialAsset>(MissingHandle) == fallback);
				}
			}

			// Repaired, it loads without a line
			MaterialAsset red;
			red.BaseColor = { 1.0f, 0.0f, 0.0f, 1.0f };
			files.SetFile(MakeMaterialMetadata(HullHandle, std::string(HullPath)), MakeMaterialText(red));
			manager.Refresh();
			{
				Testing::LogCapture capture;
				const Ref<const MaterialAsset> hull = manager.GetOrFallback<MaterialAsset>(HullHandle);
				REQUIRE(hull != nullptr);
				CHECK(hull != fallback);
				CHECK(hull->BaseColor == red.BaseColor);
				CHECK(capture.GetEntries(LogLevel::Warning).empty());
			}

			// Broken again while it is loaded: Refresh's reload fails, and the next fallback logs once more
			files.SetFile(MakeMaterialMetadata(HullHandle, std::string(HullPath)), "broken again");
			manager.Refresh();
			{
				Testing::LogCapture capture;
				capture.Expect(LogLevel::Error, HullPath);
				CHECK(manager.GetOrFallback<MaterialAsset>(HullHandle) == fallback);
				CHECK(manager.GetOrFallback<MaterialAsset>(HullHandle) == fallback);
			}

			// The missing handle registers with a broken file: it logs again, now an error
			files.SetFile(MakeMaterialMetadata(MissingHandle, "Assets/Materials/Deck.oxmat"), "not JSON either");
			REQUIRE(manager.Refresh().Changes.size() == 1);
			{
				Testing::LogCapture capture;
				capture.Expect(LogLevel::Error, "Assets/Materials/Deck.oxmat");
				CHECK(manager.GetOrFallback<MaterialAsset>(MissingHandle) == fallback);
				CHECK(manager.GetOrFallback<MaterialAsset>(MissingHandle) == fallback);
			}
		}

		TEST_CASE("AssetManager: a mesh's DefaultMaterials come from its parent's Material sub-assets")
		{
			// Ship.gltf holds the mesh Hull and the materials of index 0 (Paint) and DefaultMaterialIndex (the glTF
			// default material). Hull draws with materials 0, 1 (which the file lacks) and DefaultMaterialIndex. A mesh
			// without a parent maps DefaultMaterialIndex to Builtin/Materials/Default and any other index to nothing.
			constexpr AssetHandle ShipHandle = AssetHandle(0x6d1f3a5c7e9b2d40);
			constexpr AssetHandle HullHandle = AssetHandle(0x6d1f3a5c7e9b2d41);
			constexpr AssetHandle PaintHandle = AssetHandle(0x6d1f3a5c7e9b2d42);
			constexpr AssetHandle GltfDefaultHandle = AssetHandle(0x6d1f3a5c7e9b2d43);
			constexpr AssetHandle TrimHandle = AssetHandle(0x6d1f3a5c7e9b2d44);
			constexpr AssetHandle RockHandle = AssetHandle(0x6d1f3a5c7e9b2d45);
			const std::string shipPath = "Assets/Models/Ship.gltf";
			const std::array<uint32_t, 3> hullMaterials = { 0, 1, DefaultMaterialIndex };
			const std::array<uint32_t, 2> rockMaterials = { DefaultMaterialIndex, 0 };
			const AssetMetadata hull = {
				.Handle = HullHandle, .Type = AssetType::Mesh, .Path = shipPath, .Parent = ShipHandle, .Name = "Hull"
			};
			Scope<MemorySource> source = CreateScope<MemorySource>();
			MemorySource& files = *source;
			files.SetFile(AssetMetadata{ .Handle = ShipHandle, .Type = AssetType::Model, .Path = shipPath }, "unread");
			files.SetFile(hull, MakeMeshFile(hullMaterials));
			files.SetFile(AssetMetadata{ .Handle = PaintHandle,
							  .Type = AssetType::Material,
							  .Path = shipPath,
							  .Parent = ShipHandle,
							  .SubAssetIndex = 0,
							  .Name = "Paint" },
				"unread");
			files.SetFile(AssetMetadata{ .Handle = GltfDefaultHandle,
							  .Type = AssetType::Material,
							  .Path = shipPath,
							  .Parent = ShipHandle,
							  .SubAssetIndex = DefaultMaterialIndex },
				"unread");
			files.SetFile(
				AssetMetadata{ .Handle = RockHandle, .Type = AssetType::Mesh, .Path = "Assets/Meshes/Rock.oxmesh" },
				MakeMeshFile(rockMaterials));
			AssetManager manager(std::move(source));

			const Result<Ref<const MeshData>> hullMesh = manager.Get<MeshData>(HullHandle);
			REQUIRE(hullMesh.IsOk());
			CHECK(hullMesh.GetValue()->Positions.size() == 3);
			CHECK(hullMesh.GetValue()->Submeshes.size() == 3);
			const std::vector<AssetHandle> hullDefaults = { PaintHandle, AssetHandle(), GltfDefaultHandle };
			CHECK(hullMesh.GetValue()->DefaultMaterials == hullDefaults);
			// Get loads no material
			CHECK(files.GetReadCount(PaintHandle) == 0);
			CHECK(files.GetReadCount(GltfDefaultHandle) == 0);
			CHECK(manager.GetLoadedCount() == 1);

			const Result<Ref<const MeshData>> rock = manager.Get<MeshData>(RockHandle);
			REQUIRE(rock.IsOk());
			const std::vector<AssetHandle> rockDefaults = { BuiltinAssets::DefaultMaterial, AssetHandle() };
			CHECK(rock.GetValue()->DefaultMaterials == rockDefaults);

			// A built-in mesh, made by code, has no parent: each of its submeshes uses the Default material
			const Result<Ref<const MeshData>> cube = manager.Get<MeshData>(BuiltinAssets::CubeMesh);
			REQUIRE(cube.IsOk());
			REQUIRE_FALSE(cube.GetValue()->Submeshes.empty());
			const std::vector<AssetHandle> cubeDefaults(
				cube.GetValue()->Submeshes.size(), BuiltinAssets::DefaultMaterial);
			CHECK(cube.GetValue()->DefaultMaterials == cubeDefaults);

			// A re-import that adds material 1 modifies every sub-asset of the file, so Refresh reloads the cached mesh
			// at once, and its DefaultMaterials name the new material
			files.SetFile(AssetMetadata{ .Handle = TrimHandle,
							  .Type = AssetType::Material,
							  .Path = shipPath,
							  .Parent = ShipHandle,
							  .SubAssetIndex = 1,
							  .Name = "Trim" },
				"unread");
			files.SetFile(hull, MakeMeshFile(hullMaterials));
			manager.Refresh();
			CHECK(files.GetReadCount(HullHandle) == 2);
			const Result<Ref<const MeshData>> reimported = manager.Get<MeshData>(HullHandle);
			REQUIRE(reimported.IsOk());
			const std::vector<AssetHandle> reimportedDefaults = { PaintHandle, TrimHandle, GltfDefaultHandle };
			CHECK(reimported.GetValue()->DefaultMaterials == reimportedDefaults);
			CHECK(hullMesh.GetValue()->DefaultMaterials == hullDefaults);
		}

		TEST_CASE("AssetManager: an AudioClip combines its clip info with the Stream setting")
		{
			// A clip's runtime bytes are its cooked clip info; Audio opens the encoded file at the asset's path itself
			// and streams it when the clip's import settings say so (§7)
			constexpr AssetHandle MusicHandle = AssetHandle(0x2b7c4e1f9a0d3c58);
			constexpr AssetHandle JumpHandle = AssetHandle(0x2b7c4e1f9a0d3c59);
			constexpr AssetHandle BrokenHandle = AssetHandle(0x2b7c4e1f9a0d3c5a);
			const AssetMetadata music = { .Handle = MusicHandle,
				.Type = AssetType::AudioClip,
				.Path = "Assets/Audio/Music.ogg",
				.Settings = AudioClipImportSettings{ .Stream = true } };
			AssetMetadata jump = { .Handle = JumpHandle,
				.Type = AssetType::AudioClip,
				.Path = "Assets/Audio/Jump.wav",
				.Settings = AudioClipImportSettings{ .Stream = false } };
			const AssetMetadata broken = { .Handle = BrokenHandle,
				.Type = AssetType::AudioClip,
				.Path = "Assets/Audio/Broken.wav",
				.Settings = AudioClipImportSettings{} };
			Scope<MemorySource> source = CreateScope<MemorySource>();
			MemorySource& files = *source;
			files.SetFile(music, MakeClipFile());
			files.SetFile(jump, MakeClipFile());
			files.SetFile(broken, "not a clip");
			AssetManager manager(std::move(source));

			const Result<Ref<const AudioClipAsset>> musicClip = manager.Get<AudioClipAsset>(MusicHandle);
			REQUIRE(musicClip.IsOk());
			CHECK(musicClip.GetValue()->DataPath == "Assets/Audio/Music.ogg");
			CHECK(musicClip.GetValue()->Stream);
			CHECK(musicClip.GetValue()->LengthFrames == 48000);
			const Result<Ref<const AudioClipAsset>> jumpClip = manager.Get<AudioClipAsset>(JumpHandle);
			REQUIRE(jumpClip.IsOk());
			CHECK(jumpClip.GetValue()->DataPath == "Assets/Audio/Jump.wav");
			CHECK_FALSE(jumpClip.GetValue()->Stream);
			CHECK(jumpClip.GetValue()->LengthFrames == 48000);

			// Bytes that are no clip info fail with a ParseError that names the clip
			const Result<Ref<const AudioClipAsset>> brokenClip = manager.Get<AudioClipAsset>(BrokenHandle);
			REQUIRE_FALSE(brokenClip.IsOk());
			CHECK(brokenClip.GetError().Code == ErrorCode::ParseError);
			CHECK(brokenClip.GetError().Message.find("Assets/Audio/Broken.wav") != std::string::npos);

			// A changed Stream setting is a change of the clip: Refresh reloads it with the new setting, and the
			// holder of the old clip keeps it
			jump.Settings = AudioClipImportSettings{ .Stream = true };
			files.SetFile(jump, MakeClipFile());
			REQUIRE(manager.Refresh().Changes.size() == 1);
			const Result<Ref<const AudioClipAsset>> streamed = manager.Get<AudioClipAsset>(JumpHandle);
			REQUIRE(streamed.IsOk());
			CHECK(streamed.GetValue()->Stream);
			CHECK(streamed.GetValue()->LengthFrames == 48000);
			CHECK_FALSE(jumpClip.GetValue()->Stream);
		}

		TEST_CASE("AssetManager: Resolve reports InvalidArgument with the caller's pointer")
		{
			// Resolve serves command params and Lua arguments (Arch D33): malformed text and another type are
			// InvalidArgument and an unknown path is NotFound, each at the caller's JSON Pointer
			Scope<MemorySource> source = CreateScope<MemorySource>();
			source->SetFile(MakeScriptMetadata(PlayerHandle, "Assets/Scripts/Player.lua"), "return 1\n");
			AssetManager manager(std::move(source));

			const Result<AssetHandle> byPath = manager.Resolve("Assets/Scripts/Player.lua", AssetType::Script);
			REQUIRE(byPath.IsOk());
			CHECK(byPath.GetValue() == PlayerHandle);
			const Result<AssetHandle> byHandle = manager.Resolve(PlayerHandle.ToString());
			REQUIRE(byHandle.IsOk());
			CHECK(byHandle.GetValue() == PlayerHandle);
			const Result<AssetHandle> builtin = manager.Resolve("Builtin/Meshes/Cube", AssetType::Mesh);
			REQUIRE(builtin.IsOk());
			CHECK(builtin.GetValue() == BuiltinAssets::CubeMesh);

			const Result<AssetHandle> wrongType =
				manager.Resolve("Assets/Scripts/Player.lua", AssetType::Texture, "/BaseColorTexture/Texture");
			REQUIRE_FALSE(wrongType.IsOk());
			CHECK(wrongType.GetError().Code == ErrorCode::InvalidArgument);
			CHECK(wrongType.GetError().Pointer == "/BaseColorTexture/Texture");
			CHECK(wrongType.GetError().Message.find("Assets/Scripts/Player.lua") != std::string::npos);

			for (const std::string_view malformedText : { "Assets/../Player.lua", "3F9A0C4E1B2D5E67", "" })
			{
				CAPTURE(malformedText);
				const Result<AssetHandle> malformed = manager.Resolve(malformedText, AssetType::None, "/Script");
				REQUIRE_FALSE(malformed.IsOk());
				CHECK(malformed.GetError().Code == ErrorCode::InvalidArgument);
				CHECK(malformed.GetError().Pointer == "/Script");
			}

			const Result<AssetHandle> missing =
				manager.Resolve("Assets/Scripts/Enemy.lua", AssetType::Script, "/Script");
			REQUIRE_FALSE(missing.IsOk());
			CHECK(missing.GetError().Code == ErrorCode::NotFound);
			CHECK(missing.GetError().Pointer == "/Script");
		}

		TEST_CASE("AssetManager: PollForChanges only detects, and Refresh clears HasDetectedChanges")
		{
			// Polling asks the source whether anything changed and sets the latch. It never scans, so the registry, the
			// cached asset and the change queue stay as they are until Refresh (§6, L-d).
			Scope<MemorySource> source = CreateScope<MemorySource>();
			MemorySource& files = *source;
			files.SetFile(MakeScriptMetadata(PlayerHandle, "Assets/Scripts/Player.lua"), "return 1\n");
			AssetManager manager(std::move(source));
			RecordingListener listener;
			manager.AddListener(&listener);
			const Result<Ref<const ScriptAsset>> before = manager.Get<ScriptAsset>(PlayerHandle);
			REQUIRE(before.IsOk());
			manager.PollForChanges(1.0f);
			CHECK(files.GetPollCount() == 1);
			CHECK_FALSE(manager.HasDetectedChanges());

			// The script moves and changes: polling detects it, and nothing else happens
			files.SetFile(MakeScriptMetadata(PlayerHandle, "Assets/Scripts/Hero.lua"), "return 2\n");
			manager.PollForChanges(1.0f);
			CHECK(files.GetPollCount() == 2);
			CHECK(manager.HasDetectedChanges());
			CHECK(files.GetScanCount() == 1);
			CHECK(manager.GetRegistry().FindByPath("Assets/Scripts/Player.lua") == PlayerHandle);
			CHECK_FALSE(manager.GetRegistry().FindByPath("Assets/Scripts/Hero.lua").IsValid());
			const Result<Ref<const ScriptAsset>> polled = manager.Get<ScriptAsset>(PlayerHandle);
			REQUIRE(polled.IsOk());
			CHECK(polled.GetValue() == before.GetValue());
			CHECK(files.GetReadCount(PlayerHandle) == 1);
			manager.DispatchChanges();
			CHECK(listener.GetBatches().empty());

			// Refresh scans, reloads the cached script, queues the change and clears the latch
			const AssetRefreshReport report = manager.Refresh();
			CHECK(files.GetScanCount() == 2);
			CHECK_FALSE(manager.HasDetectedChanges());
			REQUIRE(report.Changes.size() == 1);
			CHECK(report.Changes[0].Path == "Assets/Scripts/Hero.lua");
			CHECK(manager.GetRegistry().FindByPath("Assets/Scripts/Hero.lua") == PlayerHandle);
			CHECK(files.GetReadCount(PlayerHandle) == 2);
			const Result<Ref<const ScriptAsset>> after = manager.Get<ScriptAsset>(PlayerHandle);
			REQUIRE(after.IsOk());
			CHECK(after.GetValue()->Source == "return 2\n");
			CHECK(after.GetValue()->ChunkName == "@Assets/Scripts/Hero.lua");
			manager.DispatchChanges();
			REQUIRE(listener.GetBatches().size() == 1);
			REQUIRE(listener.GetBatches()[0].size() == 1);
			CHECK(listener.GetBatches()[0][0].Path == "Assets/Scripts/Hero.lua");

			// With nothing pending polling detects nothing
			manager.PollForChanges(1.0f);
			CHECK(files.GetPollCount() == 3);
			CHECK_FALSE(manager.HasDetectedChanges());
			manager.RemoveListener(&listener);
		}

		TEST_CASE("AssetManager: Refresh reloads a modified cached entry at once, and holders keep the old object")
		{
			// AssetManager::Reload(handle) does not exist (L-d): sources scan whole, so Refresh is the one way to
			// reload. It reads a modified loaded asset at once, drops the copy of a removed one or of one whose type
			// changed, and leaves unloaded assets to their first Get.
			constexpr AssetHandle BossHandle = AssetHandle(0x3f9a0c4e1b2d5e69);
			constexpr AssetHandle GuardHandle = AssetHandle(0x3f9a0c4e1b2d5e6a);
			Scope<MemorySource> source = CreateScope<MemorySource>();
			MemorySource& files = *source;
			files.SetFile(MakeScriptMetadata(PlayerHandle, "Assets/Scripts/Player.lua"), "return 1\n");
			files.SetFile(MakeScriptMetadata(EnemyHandle, "Assets/Scripts/Enemy.lua"), "return 2\n");
			files.SetFile(MakeScriptMetadata(BossHandle, "Assets/Scripts/Boss.lua"), "return 3\n");
			files.SetFile(MakeScriptMetadata(GuardHandle, "Assets/Scripts/Guard.lua"), "return 4\n");
			AssetManager manager(std::move(source));
			const Result<Ref<const ScriptAsset>> player = manager.Get<ScriptAsset>(PlayerHandle);
			REQUIRE(player.IsOk());
			const Result<Ref<const ScriptAsset>> boss = manager.Get<ScriptAsset>(BossHandle);
			REQUIRE(boss.IsOk());
			const Result<Ref<const ScriptAsset>> guard = manager.Get<ScriptAsset>(GuardHandle);
			REQUIRE(guard.IsOk());
			CHECK(manager.GetLoadedCount() == 3);

			// The loaded Player.lua is read during Refresh; Enemy.lua, never loaded, waits for its first Get
			files.SetFile(MakeScriptMetadata(PlayerHandle, "Assets/Scripts/Player.lua"), "return 10\n");
			files.SetFile(MakeScriptMetadata(EnemyHandle, "Assets/Scripts/Enemy.lua"), "return 20\n");
			REQUIRE(manager.Refresh().Changes.size() == 2);
			CHECK(files.GetReadCount(PlayerHandle) == 2);
			CHECK(files.GetReadCount(EnemyHandle) == 0);
			CHECK(manager.GetLoadedCount() == 3);
			const Result<Ref<const ScriptAsset>> reloaded = manager.Get<ScriptAsset>(PlayerHandle);
			REQUIRE(reloaded.IsOk());
			CHECK(reloaded.GetValue() != player.GetValue());
			CHECK(reloaded.GetValue()->Source == "return 10\n");
			CHECK(player.GetValue()->Source == "return 1\n");
			CHECK(files.GetReadCount(PlayerHandle) == 2);
			// An unchanged entry is neither read nor replaced
			const Result<Ref<const ScriptAsset>> bossAgain = manager.Get<ScriptAsset>(BossHandle);
			REQUIRE(bossAgain.IsOk());
			CHECK(bossAgain.GetValue() == boss.GetValue());
			CHECK(files.GetReadCount(BossHandle) == 1);

			// A failed reload is remembered: Get returns its error without reading, and holders keep the old object
			files.SetFile(MakeScriptMetadata(PlayerHandle, "Assets/Scripts/Player.lua"), "\x1bLua");
			REQUIRE(manager.Refresh().Changes.size() == 1);
			CHECK(files.GetReadCount(PlayerHandle) == 3);
			CHECK(manager.GetLoadedCount() == 2);
			for (int attempt = 0; attempt < 2; ++attempt)
			{
				const Result<Ref<const ScriptAsset>> failed = manager.Get<ScriptAsset>(PlayerHandle);
				REQUIRE_FALSE(failed.IsOk());
				CHECK(failed.GetError().Code == ErrorCode::ParseError);
			}
			CHECK(files.GetReadCount(PlayerHandle) == 3);
			CHECK(reloaded.GetValue()->Source == "return 10\n");

			// A type change under the handle drops the cached copy without a read, and so does a removal
			files.SetFile(MakeMaterialMetadata(BossHandle, "Assets/Materials/Boss.oxmat"), MakeMaterialText({}));
			files.RemoveFile(GuardHandle);
			const AssetRefreshReport report = manager.Refresh();
			REQUIRE(report.Changes.size() == 2);
			CHECK(report.Changes[0].Handle == BossHandle);
			CHECK(report.Changes[0].Kind == AssetChangeKind::Modified);
			CHECK(report.Changes[0].Type == AssetType::Material);
			CHECK(report.Changes[1].Handle == GuardHandle);
			CHECK(report.Changes[1].Kind == AssetChangeKind::Removed);
			CHECK(report.Changes[1].Path == "Assets/Scripts/Guard.lua");
			CHECK(manager.GetLoadedCount() == 0);
			CHECK(files.GetReadCount(BossHandle) == 1);
			const Result<Ref<const ScriptAsset>> bossScript = manager.Get<ScriptAsset>(BossHandle);
			REQUIRE_FALSE(bossScript.IsOk());
			CHECK(bossScript.GetError().Code == ErrorCode::InvalidArgument);
			CHECK(bossScript.GetError().Message.find("Assets/Materials/Boss.oxmat is a Material; Script expected")
				!= std::string::npos);
			CHECK(manager.Get<MaterialAsset>(BossHandle).IsOk());
			const Result<Ref<const ScriptAsset>> removed = manager.Get<ScriptAsset>(GuardHandle);
			REQUIRE_FALSE(removed.IsOk());
			CHECK(removed.GetError().Code == ErrorCode::NotFound);
			CHECK(boss.GetValue()->Source == "return 3\n");
			CHECK(guard.GetValue()->Source == "return 4\n");
		}

		TEST_CASE("AssetManager: changes queued while listeners run wait for the next dispatch")
		{
			// The first listener refreshes inside the dispatch, as one whose reaction writes under Assets/ would. The
			// change that this Refresh finds reaches no listener in the running dispatch, only in the next one.
			Scope<MemorySource> source = CreateScope<MemorySource>();
			MemorySource& files = *source;
			files.SetFile(MakeScriptMetadata(PlayerHandle, "Assets/Scripts/Player.lua"), "return 1\n");
			AssetManager manager(std::move(source));
			std::vector<std::string> calls;
			FunctionListener first([&calls, &files, &manager](std::span<const AssetChange> changes) {
				calls.push_back(DescribeBatch("first", changes));
				if (calls.size() == 1)
				{
					files.SetFile(MakeScriptMetadata(EnemyHandle, "Assets/Scripts/Enemy.lua"), "return 2\n");
					REQUIRE(manager.Refresh().Changes.size() == 1);
				}
			});
			FunctionListener second(
				[&calls](std::span<const AssetChange> changes) { calls.push_back(DescribeBatch("second", changes)); });
			manager.AddListener(&first);
			manager.AddListener(&second);

			files.SetFile(MakeScriptMetadata(PlayerHandle, "Assets/Scripts/Player.lua"), "return 10\n");
			REQUIRE(manager.Refresh().Changes.size() == 1);
			manager.DispatchChanges();
			const std::vector<std::string> firstDispatch = { "first: Assets/Scripts/Player.lua",
				"second: Assets/Scripts/Player.lua" };
			CHECK(calls == firstDispatch);
			CHECK(manager.GetRegistry().FindByPath("Assets/Scripts/Enemy.lua") == EnemyHandle);

			manager.DispatchChanges();
			const std::vector<std::string> bothDispatches = { "first: Assets/Scripts/Player.lua",
				"second: Assets/Scripts/Player.lua", "first: Assets/Scripts/Enemy.lua",
				"second: Assets/Scripts/Enemy.lua" };
			CHECK(calls == bothDispatches);

			// An empty queue calls nobody
			manager.DispatchChanges();
			CHECK(calls.size() == 4);
			manager.RemoveListener(&second);
			manager.RemoveListener(&first);
		}

		TEST_CASE("AssetManager: ReadRuntimeData reads uncached, and built-ins made by code have no bytes")
		{
			Scope<MemorySource> source = CreateScope<MemorySource>();
			MemorySource& files = *source;
			files.SetFile(MakeScriptMetadata(PlayerHandle, "Assets/Scripts/Player.lua"), "return 1\n");
			AssetManager manager(std::move(source));
			for (uint32_t attempt = 1; attempt <= 2; ++attempt)
			{
				const Result<Buffer> bytes = manager.ReadRuntimeData(PlayerHandle);
				REQUIRE(bytes.IsOk());
				CHECK(bytes.GetValue().GetText() == "return 1\n");
				CHECK(files.GetReadCount(PlayerHandle) == attempt);
			}
			// Reads cache nothing
			CHECK(manager.GetLoadedCount() == 0);

			const Result<Buffer> unknown = manager.ReadRuntimeData(EnemyHandle);
			REQUIRE_FALSE(unknown.IsOk());
			CHECK(unknown.GetError().Code == ErrorCode::NotFound);
			CHECK(unknown.GetError().Message.find(EnemyHandle.ToString()) != std::string::npos);
			for (const AssetHandle handle :
				{ BuiltinAssets::CubeMesh, BuiltinAssets::DefaultMaterial, BuiltinAssets::CheckerTexture })
			{
				CAPTURE(handle.ToString());
				const Result<Buffer> made = manager.ReadRuntimeData(handle);
				REQUIRE_FALSE(made.IsOk());
				CHECK(made.GetError().Code == ErrorCode::InvalidArgument);
				CHECK(
					made.GetError().Message.find(manager.GetRegistry().GetReferencePath(handle)) != std::string::npos);
			}

			// The other built-ins are engine files, which the source serves: this one has none
			const Result<Buffer> studio = manager.ReadRuntimeData(BuiltinAssets::StudioEnvironment);
			REQUIRE_FALSE(studio.IsOk());
			CHECK(studio.GetError().Code == ErrorCode::NotFound);
			CHECK(studio.GetError().Message.find("not in the memory source") != std::string::npos);
		}

		TEST_CASE("AssetManager: a font is its bytes, and an empty file or one above MaxFontFileSize is an error")
		{
			// The source gates fonts (§6); the manager also refuses an empty font, which only GetOrFallback's
			// placeholder may be (Q-d), and one above MaxFontFileSize (§14)
			constexpr AssetHandle EmptyHandle = AssetHandle(0x5c2e9b7d41a3f087);
			constexpr AssetHandle HugeHandle = AssetHandle(0x5c2e9b7d41a3f088);
			Scope<MemorySource> source = CreateScope<MemorySource>();
			MemorySource& files = *source;
			files.SetFile(
				AssetMetadata{ .Handle = TitleFontHandle, .Type = AssetType::Font, .Path = "Assets/Fonts/Title.ttf" },
				"ttf: the title font");
			files.SetFile(
				AssetMetadata{ .Handle = EmptyHandle, .Type = AssetType::Font, .Path = "Assets/Fonts/Empty.ttf" }, "");
			files.SetFile(
				AssetMetadata{ .Handle = HugeHandle, .Type = AssetType::Font, .Path = "Assets/Fonts/Huge.ttf" },
				std::string(static_cast<size_t>(MaxFontFileSize) + 1, 'f'));
			AssetManager manager(std::move(source));

			const Result<Ref<const FontAsset>> title = manager.Get<FontAsset>(TitleFontHandle);
			REQUIRE(title.IsOk());
			CHECK(title.GetValue()->Data.GetText() == "ttf: the title font");
			for (const auto& [handle, path] : { std::pair{ EmptyHandle, "Assets/Fonts/Empty.ttf" },
					 std::pair{ HugeHandle, "Assets/Fonts/Huge.ttf" } })
			{
				CAPTURE(path);
				const Result<Ref<const FontAsset>> font = manager.Get<FontAsset>(handle);
				REQUIRE_FALSE(font.IsOk());
				CHECK(font.GetError().Code == ErrorCode::ParseError);
				CHECK(font.GetError().Message.find(path) != std::string::npos);
			}
			CHECK(manager.GetLoadedCount() == 1);
		}

		TEST_CASE("AssetManager: an IOError is retried at the next Refresh, a ParseError only after a change")
		{
			// A read can fail while another program holds the file (§10): IOError is retried at the next refresh even
			// when the scan reports no change. A ParseError stays remembered until its file changes (A12).
			Scope<MemorySource> source = CreateScope<MemorySource>();
			MemorySource& files = *source;
			files.SetFile(MakeScriptMetadata(PlayerHandle, "Assets/Scripts/Player.lua"), "return 1\n");
			files.SetFile(MakeScriptMetadata(EnemyHandle, "Assets/Scripts/Enemy.lua"), "\x1bLua");
			AssetManager manager(std::move(source));
			files.SetUnreadable(PlayerHandle, true);
			for (int attempt = 0; attempt < 2; ++attempt)
			{
				const Result<Ref<const ScriptAsset>> locked = manager.Get<ScriptAsset>(PlayerHandle);
				REQUIRE_FALSE(locked.IsOk());
				CHECK(locked.GetError().Code == ErrorCode::IOError);
				const Result<Ref<const ScriptAsset>> binary = manager.Get<ScriptAsset>(EnemyHandle);
				REQUIRE_FALSE(binary.IsOk());
				CHECK(binary.GetError().Code == ErrorCode::ParseError);
			}
			CHECK(files.GetReadCount(PlayerHandle) == 1);
			CHECK(files.GetReadCount(EnemyHandle) == 1);

			// The other program lets go, but the failure stays remembered until a Refresh, which reports no change
			files.SetUnreadable(PlayerHandle, false);
			const Result<Ref<const ScriptAsset>> stillLocked = manager.Get<ScriptAsset>(PlayerHandle);
			REQUIRE_FALSE(stillLocked.IsOk());
			CHECK(stillLocked.GetError().Code == ErrorCode::IOError);
			CHECK(files.GetReadCount(PlayerHandle) == 1);
			const AssetRefreshReport unchanged = manager.Refresh();
			CHECK(unchanged.Changes.empty());
			const Result<Ref<const ScriptAsset>> player = manager.Get<ScriptAsset>(PlayerHandle);
			REQUIRE(player.IsOk());
			CHECK(player.GetValue()->Source == "return 1\n");
			CHECK(files.GetReadCount(PlayerHandle) == 2);
			const Result<Ref<const ScriptAsset>> enemy = manager.Get<ScriptAsset>(EnemyHandle);
			REQUIRE_FALSE(enemy.IsOk());
			CHECK(enemy.GetError().Code == ErrorCode::ParseError);
			CHECK(files.GetReadCount(EnemyHandle) == 1);
		}

		TEST_CASE("AssetManager: a material whose texture path failed loads again after any change")
		{
			// A material's load can fail on another file: a texture path that names no registered asset is NotFound
			// until that texture registers. So a Refresh that reports any change drops the remembered failures of
			// materials, as PrefabLibrary drops its cached failures (L-u), while GetOrFallback's line stays once per
			// handle.
			constexpr AssetHandle HullHandle = AssetHandle(0x4a8e2c6f0b1d3e57);
			const std::string hullText = R"({"BaseColorTexture": {"Texture": "Assets/Textures/Wall.png"}, )"
										 R"("FormatVersion": 1, "Type": "Material"})";
			Scope<MemorySource> source = CreateScope<MemorySource>();
			MemorySource& files = *source;
			files.SetFile(MakeMaterialMetadata(HullHandle, "Assets/Materials/Hull.oxmat"), hullText);
			files.SetFile(MakeScriptMetadata(PlayerHandle, "Assets/Scripts/Player.lua"), "\x1bLua");
			AssetManager manager(std::move(source));
			{
				Testing::LogCapture capture;
				capture.Expect(LogLevel::Warning, "Assets/Materials/Hull.oxmat");
				const Result<Ref<const MaterialAsset>> missing = manager.Get<MaterialAsset>(HullHandle);
				REQUIRE_FALSE(missing.IsOk());
				CHECK(missing.GetError().Code == ErrorCode::NotFound);
				CHECK(missing.GetError().Pointer == "/BaseColorTexture/Texture");
				const Ref<const MaterialAsset> fallback = manager.GetOrFallback<MaterialAsset>(AssetHandle());
				CHECK(manager.GetOrFallback<MaterialAsset>(HullHandle) == fallback);
			}
			const Result<Ref<const ScriptAsset>> binary = manager.Get<ScriptAsset>(PlayerHandle);
			REQUIRE_FALSE(binary.IsOk());
			CHECK(binary.GetError().Code == ErrorCode::ParseError);

			// A scan without changes keeps every failure
			const AssetRefreshReport unchanged = manager.Refresh();
			CHECK(unchanged.Changes.empty());
			CHECK_FALSE(manager.Get<MaterialAsset>(HullHandle).IsOk());
			CHECK(files.GetReadCount(HullHandle) == 1);

			// The texture registers: the next Get reads the material again and resolves its path, without a log line.
			// The failure of the script, which no other file affects, stays remembered.
			files.SetFile(
				AssetMetadata{ .Handle = WallHandle, .Type = AssetType::Texture, .Path = "Assets/Textures/Wall.png" },
				"unread");
			REQUIRE(manager.Refresh().Changes.size() == 1);
			Testing::LogCapture capture;
			const Result<Ref<const MaterialAsset>> hull = manager.Get<MaterialAsset>(HullHandle);
			REQUIRE(hull.IsOk());
			CHECK(hull.GetValue()->BaseColorTexture.Texture == WallHandle);
			CHECK(files.GetReadCount(HullHandle) == 2);
			CHECK(manager.GetOrFallback<MaterialAsset>(HullHandle) == hull.GetValue());
			CHECK(capture.GetEntries(LogLevel::Info).empty());
			CHECK_FALSE(manager.Get<ScriptAsset>(PlayerHandle).IsOk());
			CHECK(files.GetReadCount(PlayerHandle) == 1);
		}
	}

}
