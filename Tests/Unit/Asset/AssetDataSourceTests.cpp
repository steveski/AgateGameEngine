#include "oxpch.h"

#include "Onyx/Asset/AssetDataSource.h"
#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/BuiltinAssets.h"
#include "Onyx/Asset/CookKey.h"
#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Asset/Internal/FileDigests.h"
#include "Onyx/Asset/MaterialAsset.h"
#include "Onyx/Asset/SubAssets.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Hash.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/PakFile.h"
#include "Onyx/Platform/VirtualFileSystem.h"
#include "OnyxTools/Cook/AssetCooker.h"
#include "OnyxTools/Pak/PakWriter.h"
#include "Support/TempDirectory.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#ifdef OX_PLATFORM_WINDOWS
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

// ProjectDirectorySource and PakSource on their own (Design/Assets.md §2.2, §5, §6, §9): scans, cooks through a fake
// cook function, runtime reads, polling and diagnostics. AssetManagerTests.cpp drives the same sources through
// AssetManager.
namespace Onyx {

	namespace {

		constexpr AssetHandle PlayerHandle = AssetHandle(0x3f9a0c4e1b2d5e67);
		constexpr AssetHandle EnemyHandle = AssetHandle(0x4d2c6b8a19e7f305);
		constexpr AssetHandle WallHandle = AssetHandle(0x7eae51859a74ba89);
		constexpr AssetHandle ThemeHandle = AssetHandle(0x2b6f0c9e5d1a4e37);
		constexpr AssetHandle ShipHandle = AssetHandle(0x8f3a6c1e2b4d5f70);
		constexpr AssetHandle ShipBufferHandle = AssetHandle(0x0a4e6c8b2d1f3e59);
		constexpr AssetHandle HullHandle = AssetHandle(0xae7b8d32da1f0fff);
		constexpr AssetHandle PaintHandle = AssetHandle(0x51c4e2a0b9d37f16);
		constexpr AssetHandle FloorHandle = AssetHandle(0x6d1f8a3c5e7b9024);
		constexpr AssetHandle CrateHandle = AssetHandle(0x2468ace013579bdf);
		constexpr AssetHandle MainSceneHandle = AssetHandle(0x13579bdf2468ace0);
		constexpr AssetHandle TitleFontHandle = AssetHandle(0x5c2e9b7d41a3f086);
		constexpr AssetHandle DataHandle = AssetHandle(0x1e5a7c3b9d0f2468);

		// Modification times that no clock reading decides (rule F9), in nanoseconds since 1970: 2100-01-01 UTC, after
		// every scan, so racily clean on any clock, and 2001-09-09 UTC, long before every scan, so never racily clean
		constexpr int64_t FutureTime = 4'102'444'800'000'000'000;
		constexpr int64_t PastTime = 1'000'000'000'000'000'000;

		// A polling budget that no poll of these small trees uses up, so a poll returns at the first change or after a
		// full round; the steady clock then decides nothing
		constexpr float FullRoundBudget = 60000.0f;

		// A glTF document with one buffer beside it and one image that does not exist: FindGltfDependencies gives
		// Assets/Models/Ship.bin, then Assets/Models/Missing.png, whose cook-key digest is that of a missing source
		constexpr std::string_view ShipText =
			R"({"asset": {"version": "2.0"}, "buffers": [{"uri": "Ship.bin"}], "images": [{"uri": "Missing.png"}]})";

		std::span<const std::byte> AsBytes(std::string_view text)
		{
			return std::as_bytes(std::span<const char>(text.data(), text.size()));
		}

		Digest256 HashText(std::string_view text)
		{
			SHA256 hash;
			hash.Update(text);
			return hash.Finalize();
		}

		// A project directory for one case, with a fixed edit-time generator for the handles that scans create
		class TestProject
		{
		public:
			TestProject() { UUIDGenerator::InitializeEditTime(Random(20261216).GetState()); }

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

			// The canonical .meta text of meta beside the file at path, as the editor writes it
			void WriteMeta(std::string_view path, const AssetMeta& meta) const
			{
				const Result<std::string> text = WriteJSON(SerializeAssetMeta(meta));
				REQUIRE(text.IsOk());
				WriteText(std::string(path) + ".meta", text.GetValue());
			}

			std::string ReadText(std::string_view path) const
			{
				const Result<Buffer> bytes = FileSystem::ReadFile(GetPath(path));
				REQUIRE(bytes.IsOk());
				return std::string(bytes.GetValue().GetText());
			}

			AssetMeta ReadMeta(std::string_view path) const
			{
				const std::string metaPath = std::string(path) + ".meta";
				const Result<JSON> document = ParseJSON(ReadText(metaPath), { .SourceName = metaPath });
				REQUIRE(document.IsOk());
				Result<AssetMeta> meta = DeserializeAssetMeta(document.GetValue(), metaPath);
				REQUIRE(meta.IsOk());
				return std::move(meta).GetValue();
			}

			bool Exists(std::string_view path) const { return FileSystem::Exists(GetPath(path)); }
			void Remove(std::string_view path) const { REQUIRE(FileSystem::Remove(GetPath(path)).IsOk()); }
		private:
			Testing::TempDirectory m_Directory;
			VirtualFileSystem m_FileSystem;
		};

		AssetMeta MakeMeta(AssetType type, AssetHandle handle, std::vector<SubAssetRecord> subAssets = {})
		{
			return AssetMeta{ .AssetType = type,
				.Handle = handle,
				.Importer = GetDefaultImportSettings(type),
				.SubAssets = std::move(subAssets) };
		}

		AssetMeta MakeLinearTextureMeta(AssetHandle handle)
		{
			AssetMeta meta = MakeMeta(AssetType::Texture, handle);
			meta.Importer = TextureImportSettings{ .ColorSpace = TextureColorSpace::Linear };
			return meta;
		}

		// The .meta of a model with the sub-assets Material #0 "Paint" and Mesh #0 "Hull", in .meta order
		AssetMeta MakeShipMeta()
		{
			return MakeMeta(AssetType::Model, ShipHandle,
				{ { .Handle = PaintHandle, .Kind = AssetType::Material, .Index = 0, .Name = "Paint" },
					{ .Handle = HullHandle, .Kind = AssetType::Mesh, .Index = 0, .Name = "Hull" } });
		}

		// The canonical .oxmat text of material; empty if it cannot be written, which no material of these tests causes
		std::string MakeMaterialText(const MaterialAsset& material)
		{
			const Result<std::string> text = WriteJSON(SerializeMaterial(material));
			return text.IsOk() ? text.GetValue() : std::string();
		}

		// A cooked file of type at its current format version: the 32-byte common header, then payload (§4)
		std::string MakeCookedFile(AssetType type, std::string_view payload)
		{
			CRC32 crc;
			crc.Update(payload);
			std::string file = "OXCK";
			const auto append = [&file](uint64_t value, size_t size) {
				for (size_t index = 0; index < size; ++index)
					file.push_back(static_cast<char>((value >> (8 * index)) & 0xffu));
			};
			append(static_cast<uint32_t>(type), 4);
			append(GetCookedFormatVersion(type).value_or(0), 4);
			append(0, 4);
			append(payload.size(), 8);
			append(crc.GetValue(), 4);
			append(0, 4);
			file.append(payload);
			return file;
		}

		// The entry that the fake cook publishes for product (type, index) of the source at path whose bytes are text:
		// a glTF material's canonical .oxmat text, else a cooked file whose payload names the product and the bytes
		std::string MakeEntryBytes(std::string_view path, AssetType type, uint32_t index, std::string_view text)
		{
			if (type == AssetType::Material)
			{
				MaterialAsset material;
				material.Roughness = 0.25f;
				return MakeMaterialText(material);
			}
			return MakeCookedFile(type,
				std::string(path) + " " + std::string(GetAssetTypeName(type)) + " #" + std::to_string(index) + ": "
					+ std::string(text));
		}

		// The entry of product (type, index) of the source that meta describes, whose cook-key sources are sources:
		// <project>/.onyx/Cache/Cooked/<ToHex(key)><extension>, computed here as 3.2's AssetCooker computes it (§5)
		std::string GetEntryPath(std::string_view projectDirectory, const AssetMeta& meta, AssetType type,
			uint32_t index, const std::vector<std::optional<Digest256>>& sources)
		{
			const CookKey key = ComputeCookKey(MakeCookKeyInputs(meta, type, index, sources));
			return JoinPath(
				projectDirectory, ".onyx/Cache/Cooked/" + ToHex(key) + std::string(GetCookedExtension(type)));
		}

		void WriteEntry(const std::string& entryPath, std::string_view bytes)
		{
			REQUIRE(FileSystem::CreateDirectories(GetParentPath(entryPath)).IsOk());
			REQUIRE(FileSystem::WriteFileAtomic(entryPath, AsBytes(bytes)).IsOk());
		}

		// Stands in for AssetCooker::Cook (OnyxTools) as the cook function of a ProjectDirectorySource. A cook of a
		// Texture, Environment, Model or AudioClip source matches the sub-assets set for its path against the table
		// that the registry holds (MatchSubAssets, §2.3), publishes MakeEntryBytes for every product under the key of
		// the matched table, and rewrites the .meta when the table changed; a model's texture whose image file is
		// missing (SetTextureImage) is left out with one warning. A Font or Script validation publishes nothing. A
		// cook fails with one Error when its path is set to fail or the source's bytes start with "broken". Counts the
		// cooks of each path. Never throws, since sources call it inside scans and reads.
		class FakeCooker
		{
		public:
			explicit FakeCooker(std::string projectDirectory)
				: m_ProjectDirectory(std::move(projectDirectory))
			{}

			// The function to install; it refers to this cooker, which must outlive the source
			CookFunction GetFunction()
			{
				return [this](const AssetMetadata& source, const AssetRegistry& registry) {
					return Cook(source, registry);
				};
			}

			uint32_t GetCookCount(const std::string& path) const
			{
				const auto count = m_CookCounts.find(path);
				return count == m_CookCounts.end() ? 0 : count->second;
			}

			uint32_t GetTotalCookCount() const
			{
				uint32_t total = 0;
				for (const auto& [path, count] : m_CookCounts)
					total += count;
				return total;
			}

			void SetFailing(const std::string& path, bool isFailing) { m_IsFailing[path] = isFailing; }
			// The sub-assets that the importer finds in the source at path
			void SetSubAssets(const std::string& path, std::vector<SubAssetDescriptor> found)
			{
				m_Found[path] = std::move(found);
			}
			// The image file of the Texture sub-asset index of the model at path. While that file is missing, a cook of
			// the model succeeds with one warning and publishes every product but that texture, as AssetCooker leaves
			// out the textures of an image that is missing or undecodable (Design/Assets.md §3.2, Image row).
			void SetTextureImage(const std::string& path, uint32_t index, std::string imagePath)
			{
				m_TextureImages[{ path, index }] = std::move(imagePath);
			}
			// The Info diagnostic of every successful cook of path
			void SetMessage(const std::string& path, std::string message) { m_Messages[path] = std::move(message); }
			// Bytes that the next cook of path saves as the source right after reading it, as an editor that saves the
			// file during the check would
			void SetTextAfterRead(const std::string& path, std::string text)
			{
				m_TextsAfterRead[path] = std::move(text);
			}
		private:
			std::string GetPath(std::string_view path) const { return JoinPath(m_ProjectDirectory, path); }

			// The image path set for the Texture sub-asset index of the model source when that file is missing;
			// nullptr for every other product
			const std::string* FindMissingImage(const AssetMetadata& source, AssetType type, uint32_t index) const
			{
				if (source.Type != AssetType::Model || type != AssetType::Texture)
					return nullptr;
				const auto image = m_TextureImages.find({ source.Path, index });
				if (image == m_TextureImages.end() || FileSystem::Exists(GetPath(image->second)))
					return nullptr;
				return &image->second;
			}

			static CookResult Fail(CookResult result, const std::string& path, std::string message)
			{
				result.Diagnostics.push_back(
					{ .Severity = DiagnosticSeverity::Error, .Path = path, .Message = std::move(message) });
				return result;
			}

			CookResult Succeed(CookResult result, const std::string& path) const
			{
				result.Succeeded = true;
				if (const auto message = m_Messages.find(path); message != m_Messages.end())
				{
					result.Diagnostics.push_back(
						{ .Severity = DiagnosticSeverity::Info, .Path = path, .Message = message->second });
				}
				return result;
			}

			CookResult Cook(const AssetMetadata& source, const AssetRegistry& registry)
			{
				++m_CookCounts[source.Path];
				CookResult result;
				const Result<Buffer> bytes = FileSystem::ReadFile(GetPath(source.Path));
				if (const auto text = m_TextsAfterRead.find(source.Path); text != m_TextsAfterRead.end())
				{
					const Result<void> saved = FileSystem::WriteFileAtomic(GetPath(source.Path), AsBytes(text->second));
					m_TextsAfterRead.erase(text);
					if (!saved.IsOk())
						return Fail(std::move(result), source.Path, saved.GetError().Message);
				}
				if (!bytes.IsOk())
					return Fail(std::move(result), source.Path, bytes.GetError().Message);
				const std::string_view text = bytes.GetValue().GetText();
				result.SourceDigest = HashText(text);
				if (m_IsFailing[source.Path] || text.starts_with("broken"))
					return Fail(std::move(result), source.Path, "the fake importer refuses the file");
				if (source.Type == AssetType::Font || source.Type == AssetType::Script)
					return Succeed(std::move(result), source.Path);

				// The recorded table, matched with what the importer finds; isTaken holds every other registered handle
				std::vector<SubAssetRecord> recorded;
				std::set<AssetHandle> recordedHandles;
				for (const AssetMetadata* subAsset : registry.GetSubAssets(source.Handle))
				{
					recorded.push_back({ .Handle = subAsset->Handle,
						.Kind = subAsset->Type,
						.Index = subAsset->SubAssetIndex,
						.Name = subAsset->Name });
					recordedHandles.insert(subAsset->Handle);
				}
				const std::vector<SubAssetDescriptor>& found = m_Found[source.Path];
				SubAssetMatch match = MatchSubAssets(source.Handle, recorded, found, [&](AssetHandle handle) {
					return registry.Find(handle) != nullptr && !recordedHandles.contains(handle);
				});
				const AssetMeta meta = { .AssetType = source.Type,
					.Handle = source.Handle,
					.Importer = source.Settings,
					.SubAssets = match.Records };

				// The cook-key sources: the file, then a model's dependencies, nullopt for a missing one (§5)
				std::vector<std::optional<Digest256>> sources = { HashText(text) };
				if (source.Type == AssetType::Model)
				{
					const Result<std::vector<std::string>> dependencies =
						FindGltfDependencies(bytes.GetValue(), source.Path);
					if (!dependencies.IsOk())
						return Fail(std::move(result), source.Path, dependencies.GetError().Message);
					for (const std::string& dependency : dependencies.GetValue())
					{
						const Result<Buffer> dependencyBytes = FileSystem::ReadFile(GetPath(dependency));
						sources.push_back(dependencyBytes.IsOk()
								? std::optional<Digest256>(HashText(dependencyBytes.GetValue().GetText()))
								: std::nullopt);
					}
				}

				// Every product, then the .meta when the table changed, as AssetCooker::Cook publishes them
				std::vector<std::pair<AssetType, uint32_t>> products = { { source.Type, 0 } };
				for (const SubAssetRecord& record : meta.SubAssets)
					products.emplace_back(record.Kind, record.Index);
				for (const auto& [type, index] : products)
				{
					if (const std::string* image = FindMissingImage(source, type, index); image != nullptr)
					{
						result.Diagnostics.push_back({ .Severity = DiagnosticSeverity::Warning,
							.Path = source.Path,
							.Message = "the image " + *image + " is missing; its texture is left out" });
						continue;
					}
					const std::string entryPath = GetEntryPath(m_ProjectDirectory, meta, type, index, sources);
					const std::string entry = MakeEntryBytes(source.Path, type, index, text);
					if (!FileSystem::CreateDirectories(GetParentPath(entryPath)).IsOk()
						|| !FileSystem::WriteFileAtomic(entryPath, AsBytes(entry)).IsOk())
					{
						return Fail(std::move(result), source.Path, "the fake cook cannot publish " + entryPath);
					}
				}
				const bool isTableChanged = !std::ranges::equal(
					recorded, meta.SubAssets, [](const SubAssetRecord& left, const SubAssetRecord& right) {
						return left.Handle == right.Handle && left.Kind == right.Kind && left.Index == right.Index
							&& left.Name == right.Name;
					});
				if (isTableChanged)
				{
					const Result<std::string> metaText = WriteJSON(SerializeAssetMeta(meta));
					if (!metaText.IsOk()
						|| !FileSystem::WriteFileAtomic(GetPath(source.Path + ".meta"), AsBytes(metaText.GetValue()))
							.IsOk())
					{
						return Fail(std::move(result), source.Path, "the fake cook cannot write the .meta");
					}
				}
				for (SubAssetChange& change : match.Changes)
				{
					if (change.Status == SubAssetStatus::Kept)
						continue;
					change.Path = source.Path;
					result.SubAssetChanges.push_back(std::move(change));
				}
				return Succeed(std::move(result), source.Path);
			}
		private:
			std::string m_ProjectDirectory;
			std::map<std::string, uint32_t> m_CookCounts;
			std::map<std::string, bool> m_IsFailing;
			std::map<std::string, std::vector<SubAssetDescriptor>> m_Found;
			std::map<std::pair<std::string, uint32_t>, std::string> m_TextureImages;
			std::map<std::string, std::string> m_Messages;
			std::map<std::string, std::string> m_TextsAfterRead;
		};

		// The diagnostics about path in report, in report order
		std::vector<AssetDiagnostic> FindDiagnostics(const AssetRefreshReport& report, std::string_view path)
		{
			std::vector<AssetDiagnostic> diagnostics;
			for (const AssetDiagnostic& diagnostic : report.Diagnostics)
			{
				if (diagnostic.Path == path)
					diagnostics.push_back(diagnostic);
			}
			return diagnostics;
		}

		// The change of handle in report; nullptr when there is none
		const AssetChange* FindChange(const AssetRefreshReport& report, AssetHandle handle)
		{
			const auto change = std::ranges::find(report.Changes, handle, &AssetChange::Handle);
			return change == report.Changes.end() ? nullptr : &*change;
		}

		// True when report's changes are sorted by path bytes, then handle, each handle once
		bool IsSortedByPath(const AssetRefreshReport& report)
		{
			std::set<AssetHandle> handles;
			for (const AssetChange& change : report.Changes)
			{
				if (!handles.insert(change.Handle).second)
					return false;
			}
			return std::ranges::is_sorted(report.Changes, [](const AssetChange& left, const AssetChange& right) {
				return left.Path != right.Path ? left.Path < right.Path : left.Handle < right.Handle;
			});
		}

		// A copy of the record of handle, which must be registered; a copy, since a later scan may replace the record
		AssetMetadata GetRecord(const AssetRegistry& registry, AssetHandle handle)
		{
			const AssetMetadata* metadata = registry.Find(handle);
			REQUIRE(metadata != nullptr);
			return *metadata;
		}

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

		// A pak at path holding AssetRegistry.json (registryText, unless empty) and files (pak path, bytes)
		void WritePak(const std::string& path, std::string_view registryText,
			const std::vector<std::pair<std::string, std::string>>& files)
		{
			PakWriter writer;
			if (!registryText.empty())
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

		std::string WriteRegistryText(const JSON& document)
		{
			const Result<std::string> text = WriteJSON(document);
			REQUIRE(text.IsOk());
			return text.GetValue();
		}

	}

	TEST_SUITE("Asset")
	{
		TEST_CASE("ProjectDirectorySource: an .mp3 registers as Other with a warning to convert to .ogg")
		{
			// A16: v1 decodes no MP3, so the file registers like any Other file, with the .meta that the editor writes,
			// and every scan in either mode says why while the file exists. The extension compares ASCII
			// case-insensitively.
			TestProject project;
			project.WriteText("Assets/Audio/Theme.mp3", "ID3: the extension decides, not the bytes");
			project.WriteText("Assets/Audio/Loud.MP3", "ID3: an upper-case extension");
			constexpr std::array<std::string_view, 2> Mp3Paths = { "Assets/Audio/Loud.MP3", "Assets/Audio/Theme.mp3" };
			const auto checkReport = [&](const AssetRefreshReport& report, const AssetRegistry& registry) {
				CHECK(report.Diagnostics.size() == Mp3Paths.size());
				for (const std::string_view path : Mp3Paths)
				{
					CAPTURE(path);
					const AssetMetadata* metadata = registry.Find(registry.FindByPath(path));
					REQUIRE(metadata != nullptr);
					CHECK(metadata->Type == AssetType::Other);
					const std::vector<AssetDiagnostic> diagnostics = FindDiagnostics(report, path);
					REQUIRE(diagnostics.size() == 1);
					CHECK(diagnostics[0].Severity == DiagnosticSeverity::Warning);
					CHECK(diagnostics[0].Message == "MP3 is not supported in v1; convert to .ogg");
				}
			};

			ProjectDirectorySource editor(project.GetDirectory(), project.GetFileSystem(), ProjectAccess::ReadWrite);
			AssetRegistry registry;
			const AssetRefreshReport first = editor.Scan(registry);
			CHECK(first.Changes.size() == 2);
			checkReport(first, registry);
			CHECK(project.Exists("Assets/Audio/Theme.mp3.meta"));
			CHECK(project.Exists("Assets/Audio/Loud.MP3.meta"));
			const AssetRefreshReport second = editor.Scan(registry);
			CHECK(second.Changes.empty());
			checkReport(second, registry);

			// The player reads the .meta files that the editor wrote, warns alike and writes nothing
			const std::string metaText = project.ReadText("Assets/Audio/Theme.mp3.meta");
			ProjectDirectorySource player(project.GetDirectory(), project.GetFileSystem(), ProjectAccess::ReadOnly);
			AssetRegistry playerRegistry;
			const AssetRefreshReport played = player.Scan(playerRegistry);
			CHECK(played.Changes.size() == 2);
			checkReport(played, playerRegistry);
			const std::string playedMetaText = project.ReadText("Assets/Audio/Theme.mp3.meta");
			CHECK(playedMetaText == metaText);
		}

		TEST_CASE("ProjectDirectorySource: a reserved handle or a wrong AssetType is repaired with a warning in the "
				  "editor and refused in the player")
		{
			// §2.2: a .meta whose handle is null, built-in or reserved, whose sub-asset has such a handle, or whose
			// AssetType is not its file's is an Error in the player, which registers nothing of it and writes nothing.
			// The editor re-keys the file with a generated handle and the sub-asset with its first-import handle, or
			// rewrites the type with default settings and keeps the handle, and warns at the .meta's pointer.
			struct BrokenMeta
			{
				std::string Path = {};
				AssetMeta Meta = {};
				std::string Pointer = {};
			};
			const std::vector<BrokenMeta> brokenMetas = {
				{ .Path = "Assets/Models/Ship.glb",
					.Meta = MakeMeta(AssetType::Model, ShipHandle,
						{ { .Handle = AssetHandle(), .Kind = AssetType::Material, .Index = 0, .Name = "Paint" },
							{ .Handle = HullHandle, .Kind = AssetType::Mesh, .Index = 0, .Name = "Hull" } }),
					.Pointer = "/SubAssets/0/Handle" },
				{ .Path = "Assets/Scripts/Builtin.lua",
					.Meta = MakeMeta(AssetType::Script, BuiltinAssets::WhiteTexture),
					.Pointer = "/Handle" },
				{ .Path = "Assets/Scripts/Null.lua",
					.Meta = MakeMeta(AssetType::Script, AssetHandle()),
					.Pointer = "/Handle" },
				{ .Path = "Assets/Scripts/Reserved.lua",
					.Meta = MakeMeta(AssetType::Script, AssetHandle(AssetHandle::FirstGenerated - 1)),
					.Pointer = "/Handle" },
				{ .Path = "Assets/Scripts/Wrong.lua",
					.Meta = MakeMeta(AssetType::Texture, EnemyHandle),
					.Pointer = "/AssetType" },
			};
			TestProject project;
			std::map<std::string, std::string> metaTexts;
			for (const BrokenMeta& broken : brokenMetas)
			{
				project.WriteText(broken.Path, "bytes");
				project.WriteMeta(broken.Path, broken.Meta);
				metaTexts.emplace(broken.Path, project.ReadText(broken.Path + ".meta"));
			}

			ProjectDirectorySource player(project.GetDirectory(), project.GetFileSystem(), ProjectAccess::ReadOnly);
			AssetRegistry playerRegistry;
			const AssetRefreshReport played = player.Scan(playerRegistry);
			CHECK(played.Changes.empty());
			CHECK(playerRegistry.GetCount() == 0);
			CHECK(played.Diagnostics.size() == brokenMetas.size());
			for (const BrokenMeta& broken : brokenMetas)
			{
				CAPTURE(broken.Path);
				const std::vector<AssetDiagnostic> errors = FindDiagnostics(played, broken.Path + ".meta");
				REQUIRE(errors.size() == 1);
				CHECK(errors[0].Severity == DiagnosticSeverity::Error);
				CHECK(errors[0].Pointer == broken.Pointer);
				const std::string metaText = project.ReadText(broken.Path + ".meta");
				const auto original = metaTexts.find(broken.Path);
				REQUIRE(original != metaTexts.end());
				CHECK(metaText == original->second);
			}

			ProjectDirectorySource editor(project.GetDirectory(), project.GetFileSystem(), ProjectAccess::ReadWrite);
			AssetRegistry registry;
			const AssetRefreshReport repaired = editor.Scan(registry);
			CHECK(repaired.Diagnostics.size() == brokenMetas.size());
			CHECK(repaired.Changes.size() == brokenMetas.size() + 2);
			for (const BrokenMeta& broken : brokenMetas)
			{
				CAPTURE(broken.Path);
				const std::vector<AssetDiagnostic> warnings = FindDiagnostics(repaired, broken.Path + ".meta");
				REQUIRE(warnings.size() == 1);
				CHECK(warnings[0].Severity == DiagnosticSeverity::Warning);
				CHECK(warnings[0].Pointer == broken.Pointer);
				const AssetMeta written = project.ReadMeta(broken.Path);
				CHECK(written.Handle.GetValue() >= AssetHandle::FirstGenerated);
				CHECK(registry.FindByPath(broken.Path) == written.Handle);
				CHECK(written.AssetType == GetAssetTypeForPath(broken.Path));
			}
			CHECK(registry.FindByPath("Assets/Models/Ship.glb") == ShipHandle);
			CHECK(registry.FindByPath("Assets/Models/Ship.glb/Mesh/Hull") == HullHandle);
			CHECK(registry.FindByPath("Assets/Models/Ship.glb/Material/Paint")
				== ComputeSubAssetHandle(ShipHandle, AssetType::Material, "Paint", 0));
			CHECK(registry.FindByPath("Assets/Scripts/Wrong.lua") == EnemyHandle);

			// The rewritten .meta files are sound: the next scan finds nothing to repair, and polling sees no change
			const AssetRefreshReport sound = editor.Scan(registry);
			CHECK(sound.Diagnostics.empty());
			CHECK(sound.Changes.empty());
			CHECK_FALSE(editor.PollForChanges(FullRoundBudget));
		}

#ifndef OX_PLATFORM_WINDOWS
		TEST_CASE("ProjectDirectorySource: a symbolic link under Assets/ is not followed and warns")
		{
			// Q-b: a link to a file, to a directory, to a file outside Assets/ or to nothing is neither followed nor
			// registered and gets no .meta. One warning names each link, in the editor and in the player, which agree
			// because the player's VFS refuses links (Q3). POSIX only: a Windows link needs developer mode.
			TestProject project;
			project.WriteText("Assets/Scripts/Player.lua", "return 1\n");
			project.WriteText("Outside/Secret.lua", "return 2\n");
			REQUIRE(::symlink("Scripts/Player.lua", project.GetPath("Assets/Linked.lua").c_str()) == 0);
			REQUIRE(
				::symlink(project.GetPath("Assets/Scripts").c_str(), project.GetPath("Assets/Folder").c_str()) == 0);
			REQUIRE(::symlink("../Outside/Secret.lua", project.GetPath("Assets/Secret.lua").c_str()) == 0);
			REQUIRE(::symlink("Missing.lua", project.GetPath("Assets/Dangling.lua").c_str()) == 0);
			constexpr std::array<std::string_view, 4> LinkPaths = { "Assets/Dangling.lua", "Assets/Folder",
				"Assets/Linked.lua", "Assets/Secret.lua" };

			for (const ProjectAccess access : { ProjectAccess::ReadWrite, ProjectAccess::ReadOnly })
			{
				CAPTURE(access == ProjectAccess::ReadWrite);
				ProjectDirectorySource source(project.GetDirectory(), project.GetFileSystem(), access);
				AssetRegistry registry;
				const AssetRefreshReport report = source.Scan(registry);
				REQUIRE(report.Changes.size() == 1);
				CHECK(report.Changes[0].Path == "Assets/Scripts/Player.lua");
				CHECK(report.Diagnostics.size() == LinkPaths.size());
				for (const std::string_view path : LinkPaths)
				{
					CAPTURE(path);
					CHECK_FALSE(registry.FindByPath(path).IsValid());
					CHECK_FALSE(project.Exists(std::string(path) + ".meta"));
					const std::vector<AssetDiagnostic> diagnostics = FindDiagnostics(report, path);
					REQUIRE(diagnostics.size() == 1);
					CHECK(diagnostics[0].Severity == DiagnosticSeverity::Warning);
					CHECK(diagnostics[0].Message.find("symbolic link") != std::string::npos);
				}

				// Nothing below the directory link is registered, and the links are part of the polling baseline
				CHECK_FALSE(registry.FindByPath("Assets/Folder/Player.lua").IsValid());
				CHECK(registry.GetCount() == 1);
				CHECK_FALSE(source.PollForChanges(FullRoundBudget));
			}
		}

		TEST_CASE("ProjectDirectorySource: a name that fails ValidateProjectPath is skipped with a warning")
		{
			// §2.2: a name that Windows cannot hold (':' and '|', so POSIX only) is neither registered nor given a
			// .meta, with one warning naming it in either mode; a directory with such a name is skipped with all it
			// holds
			TestProject project;
			project.WriteText("Assets/Scripts/Player.lua", "return 1\n");
			project.WriteText("Assets/Scripts/a:b.lua", "return 2\n");
			project.WriteText("Assets/Odd|Folder/Inner.lua", "return 3\n");
			constexpr std::array<std::string_view, 2> SkippedPaths = { "Assets/Odd|Folder", "Assets/Scripts/a:b.lua" };

			for (const ProjectAccess access : { ProjectAccess::ReadWrite, ProjectAccess::ReadOnly })
			{
				CAPTURE(access == ProjectAccess::ReadWrite);
				ProjectDirectorySource source(project.GetDirectory(), project.GetFileSystem(), access);
				AssetRegistry registry;
				const AssetRefreshReport report = source.Scan(registry);
				REQUIRE(report.Changes.size() == 1);
				CHECK(report.Changes[0].Path == "Assets/Scripts/Player.lua");
				CHECK(report.Diagnostics.size() == SkippedPaths.size());
				for (const std::string_view path : SkippedPaths)
				{
					CAPTURE(path);
					CHECK_FALSE(project.Exists(std::string(path) + ".meta"));
					const std::vector<AssetDiagnostic> diagnostics = FindDiagnostics(report, path);
					REQUIRE(diagnostics.size() == 1);
					CHECK(diagnostics[0].Severity == DiagnosticSeverity::Warning);
					CHECK(diagnostics[0].Message.find(path) != std::string::npos);
				}
				CHECK(registry.GetCount() == 1);
				CHECK_FALSE(project.Exists("Assets/Odd|Folder/Inner.lua.meta"));
				CHECK_FALSE(source.PollForChanges(FullRoundBudget));
			}
		}
#endif

		TEST_CASE("ProjectDirectorySource: ReadRuntimeData reads <project>/.onyx/Cache/Cooked/<key><ext>")
		{
			// Each product's entry is <project>/.onyx/Cache/Cooked/<ToHex(key)><extension>, with the key computed here
			// from MakeCookKeyInputs over the .meta and the source digests, a missing dependency included (§5): the
			// names that 3.2's AssetCooker publishes, in the directory that it reports. A sub-asset's key comes from
			// its parent's .meta and sources. The player has no cook function, so it only reads.
			TestProject project;
			CHECK(AssetCooker(project.GetDirectory()).GetCacheDirectory() == project.GetPath(".onyx/Cache/Cooked"));
			const AssetMeta wallMeta = MakeMeta(AssetType::Texture, WallHandle);
			project.WriteText("Assets/Textures/Wall.png", "png bytes");
			project.WriteMeta("Assets/Textures/Wall.png", wallMeta);
			const AssetMeta themeMeta = MakeMeta(AssetType::AudioClip, ThemeHandle);
			project.WriteText("Assets/Audio/Theme.ogg", "ogg bytes");
			project.WriteMeta("Assets/Audio/Theme.ogg", themeMeta);
			const AssetMeta shipMeta = MakeShipMeta();
			project.WriteText("Assets/Models/Ship.gltf", ShipText);
			project.WriteMeta("Assets/Models/Ship.gltf", shipMeta);
			project.WriteText("Assets/Models/Ship.bin", "bin bytes");
			project.WriteMeta("Assets/Models/Ship.bin", MakeMeta(AssetType::Other, ShipBufferHandle));

			ProjectDirectorySource player(project.GetDirectory(), project.GetFileSystem(), ProjectAccess::ReadOnly);
			AssetRegistry registry;
			const AssetRefreshReport report = player.Scan(registry);
			CHECK(report.Diagnostics.empty());
			REQUIRE(registry.GetCount() == 6);

			struct Product
			{
				AssetHandle Handle = {};
				AssetMeta Meta = {};
				AssetType Type = AssetType::None;
				uint32_t Index = 0;
				std::vector<std::optional<Digest256>> Sources = {};
			};
			const std::vector<std::optional<Digest256>> wallSources = { HashText("png bytes") };
			const std::vector<std::optional<Digest256>> shipSources = { HashText(ShipText), HashText("bin bytes"),
				std::nullopt };
			const std::vector<Product> products = {
				{ .Handle = WallHandle, .Meta = wallMeta, .Type = AssetType::Texture, .Sources = wallSources },
				{ .Handle = ThemeHandle,
					.Meta = themeMeta,
					.Type = AssetType::AudioClip,
					.Sources = { HashText("ogg bytes") } },
				{ .Handle = ShipHandle, .Meta = shipMeta, .Type = AssetType::Model, .Sources = shipSources },
				{ .Handle = HullHandle, .Meta = shipMeta, .Type = AssetType::Mesh, .Sources = shipSources },
				{ .Handle = PaintHandle, .Meta = shipMeta, .Type = AssetType::Material, .Sources = shipSources },
			};
			for (const Product& product : products)
			{
				const AssetMetadata metadata = GetRecord(registry, product.Handle);
				const std::string entryPath =
					GetEntryPath(project.GetDirectory(), product.Meta, product.Type, product.Index, product.Sources);
				CAPTURE(entryPath);

				// Before the entry exists, the player asks for the editor's refresh
				const Result<Buffer> missing = player.ReadRuntimeData(metadata, registry);
				REQUIRE_FALSE(missing.IsOk());
				CHECK(missing.GetError().Code == ErrorCode::NotFound);
				CHECK(missing.GetError().Message == metadata.Path + ": not imported: run asset.refresh");

				const std::string bytes = MakeEntryBytes(metadata.Path, product.Type, product.Index, "cooked");
				WriteEntry(entryPath, bytes);
				const Result<Buffer> read = player.ReadRuntimeData(metadata, registry);
				REQUIRE(read.IsOk());
				CHECK(read.GetValue().GetText() == bytes);
			}

			// A corrupt entry is the player's ParseError naming it: a changed payload byte fails the CRC-32, and a
			// glTF material's entry must pass the strict .oxmat reader
			const std::string wallEntry =
				GetEntryPath(project.GetDirectory(), wallMeta, AssetType::Texture, 0, wallSources);
			std::string flipped = MakeEntryBytes("Assets/Textures/Wall.png", AssetType::Texture, 0, "cooked");
			REQUIRE(flipped.back() == 'd');
			flipped.back() = 'D';
			WriteEntry(wallEntry, flipped);
			const std::string paintEntry =
				GetEntryPath(project.GetDirectory(), shipMeta, AssetType::Material, 0, shipSources);
			WriteEntry(paintEntry, R"({"Type": "Material"})");
			for (const auto& [handle, entryPath] :
				{ std::pair(WallHandle, wallEntry), std::pair(PaintHandle, paintEntry) })
			{
				CAPTURE(entryPath);
				const Result<Buffer> corrupt = player.ReadRuntimeData(GetRecord(registry, handle), registry);
				REQUIRE_FALSE(corrupt.IsOk());
				CHECK(corrupt.GetError().Code == ErrorCode::ParseError);
				CHECK(corrupt.GetError().Message.find(entryPath) != std::string::npos);
			}

			// Settings are a key input: the editor without a cook function finds no entry for new ones, while the
			// model's products keep theirs
			project.WriteMeta("Assets/Textures/Wall.png", MakeLinearTextureMeta(WallHandle));
			ProjectDirectorySource editor(project.GetDirectory(), project.GetFileSystem(), ProjectAccess::ReadWrite);
			AssetRegistry editorRegistry;
			const AssetRefreshReport editorReport = editor.Scan(editorRegistry);
			CHECK(editorReport.Diagnostics.empty());
			const Result<Buffer> linear = editor.ReadRuntimeData(GetRecord(editorRegistry, WallHandle), editorRegistry);
			REQUIRE_FALSE(linear.IsOk());
			CHECK(linear.GetError().Code == ErrorCode::NotFound);
			CHECK(linear.GetError().Message == "Assets/Textures/Wall.png: not imported: run asset.refresh");
			const Result<Buffer> hull = editor.ReadRuntimeData(GetRecord(editorRegistry, HullHandle), editorRegistry);
			REQUIRE(hull.IsOk());
			CHECK(hull.GetValue().GetText() == MakeEntryBytes("Assets/Models/Ship.gltf", AssetType::Mesh, 0, "cooked"));
		}

		TEST_CASE("ProjectDirectorySource: ReadRuntimeData serves authored files as they are and refuses the rest")
		{
			// Q5: an authored material, prefab, scene, script and font are the file itself; the player serves a font
			// as read, unvalidated (the accepted risk of §14). Other files and built-ins made by code have no runtime
			// bytes (InvalidArgument), and a file deleted since the scan is NotFound.
			struct AuthoredFile
			{
				AssetMeta Meta = {};
				std::string Path = {};
				std::string Text = {};
			};
			const std::vector<AuthoredFile> files = {
				{ .Meta = MakeMeta(AssetType::Material, FloorHandle),
					.Path = "Assets/Materials/Floor.oxmat",
					.Text = MakeMaterialText(MaterialAsset()) },
				{ .Meta = MakeMeta(AssetType::Prefab, CrateHandle),
					.Path = "Assets/Prefabs/Crate.oxprefab",
					.Text = "{\"Prefab\": 1}\n" },
				{ .Meta = MakeMeta(AssetType::Scene, MainSceneHandle),
					.Path = "Assets/Scenes/Main.oxscene",
					.Text = "{\"Scene\": 1}\n" },
				{ .Meta = MakeMeta(AssetType::Script, PlayerHandle),
					.Path = "Assets/Scripts/Player.lua",
					.Text = "return 1\n" },
				{ .Meta = MakeMeta(AssetType::Font, TitleFontHandle),
					.Path = "Assets/Fonts/Title.ttf",
					.Text = "broken: no font at all" },
			};
			TestProject project;
			for (const AuthoredFile& file : files)
			{
				project.WriteText(file.Path, file.Text);
				project.WriteMeta(file.Path, file.Meta);
			}
			project.WriteText("Assets/Notes.txt", "notes");
			project.WriteMeta("Assets/Notes.txt", MakeMeta(AssetType::Other, DataHandle));

			ProjectDirectorySource player(project.GetDirectory(), project.GetFileSystem(), ProjectAccess::ReadOnly);
			AssetRegistry registry;
			BuiltinAssets::Register(registry);
			const size_t builtinCount = registry.GetCount();
			const AssetRefreshReport report = player.Scan(registry);
			CHECK(report.Diagnostics.empty());
			CHECK(registry.GetCount() == builtinCount + files.size() + 1);
			for (const AuthoredFile& file : files)
			{
				CAPTURE(file.Path);
				const Result<Buffer> bytes = player.ReadRuntimeData(GetRecord(registry, file.Meta.Handle), registry);
				REQUIRE(bytes.IsOk());
				CHECK(bytes.GetValue().GetText() == file.Text);
			}

			for (const AssetHandle handle :
				{ DataHandle, BuiltinAssets::CubeMesh, BuiltinAssets::DefaultMaterial, BuiltinAssets::CheckerTexture })
			{
				CAPTURE(handle.ToString());
				const Result<Buffer> bytes = player.ReadRuntimeData(GetRecord(registry, handle), registry);
				REQUIRE_FALSE(bytes.IsOk());
				CHECK(bytes.GetError().Code == ErrorCode::InvalidArgument);
			}

			project.Remove("Assets/Scripts/Player.lua");
			const Result<Buffer> deleted = player.ReadRuntimeData(GetRecord(registry, PlayerHandle), registry);
			REQUIRE_FALSE(deleted.IsOk());
			CHECK(deleted.GetError().Code == ErrorCode::NotFound);

			// The next scan removes the deleted file's record and leaves the built-ins alone
			const AssetRefreshReport removed = player.Scan(registry);
			REQUIRE(removed.Changes.size() == 1);
			CHECK(removed.Changes[0].Kind == AssetChangeKind::Removed);
			CHECK(registry.GetCount() == builtinCount + files.size());
			CHECK(registry.Find(BuiltinAssets::CubeMesh) != nullptr);
		}

		TEST_CASE("ProjectDirectorySource: a missing product is cooked once, and a failed cook is remembered until an "
				  "input changes")
		{
			// A12: a scan cooks a source whose product is missing; a failed cook is remembered with its key inputs, so
			// neither scans nor reads retry it until the bytes or the settings change, and its diagnostics come with
			// the scan that ran it while GetCookDiagnostics keeps them. A successful cook's diagnostics stay while its
			// products are found, and a cache hit has none.
			const std::string wallPath = "Assets/Textures/Wall.png";
			TestProject project;
			project.WriteText(wallPath, "png version 1");
			project.WriteMeta(wallPath, MakeMeta(AssetType::Texture, WallHandle));
			FakeCooker cooker(project.GetDirectory());
			cooker.SetFailing(wallPath, true);
			ProjectDirectorySource source(project.GetDirectory(), project.GetFileSystem(), ProjectAccess::ReadWrite);
			source.SetCookFunction(cooker.GetFunction());
			AssetRegistry registry;
			const auto checkCookDiagnostics = [&](DiagnosticSeverity severity, std::string_view message) {
				const std::vector<AssetDiagnostic> diagnostics = source.GetCookDiagnostics(WallHandle);
				REQUIRE(diagnostics.size() == 1);
				CHECK(diagnostics[0].Severity == severity);
				CHECK(diagnostics[0].Path == wallPath);
				CHECK(diagnostics[0].Message == message);
			};

			const AssetRefreshReport first = source.Scan(registry);
			CHECK(cooker.GetCookCount(wallPath) == 1);
			REQUIRE(first.Diagnostics.size() == 1);
			CHECK(first.Diagnostics[0].Severity == DiagnosticSeverity::Error);
			CHECK(first.Diagnostics[0].Path == wallPath);
			checkCookDiagnostics(DiagnosticSeverity::Error, "the fake importer refuses the file");

			// Unchanged inputs: no scan and no read cooks again, and the error is not reported twice
			const AssetRefreshReport second = source.Scan(registry);
			CHECK(cooker.GetCookCount(wallPath) == 1);
			CHECK(second.Diagnostics.empty());
			const Result<Buffer> unread = source.ReadRuntimeData(GetRecord(registry, WallHandle), registry);
			REQUIRE_FALSE(unread.IsOk());
			CHECK(unread.GetError().Code == ErrorCode::NotFound);
			CHECK(unread.GetError().Message == wallPath + ": not imported: run asset.refresh");
			CHECK(cooker.GetCookCount(wallPath) == 1);
			const AssetRefreshReport third = source.Scan(registry);
			CHECK(third.Diagnostics.empty());
			checkCookDiagnostics(DiagnosticSeverity::Error, "the fake importer refuses the file");

			// New settings are a new input: one more cook, which fails again
			const AssetMeta linearMeta = MakeLinearTextureMeta(WallHandle);
			project.WriteMeta(wallPath, linearMeta);
			const AssetRefreshReport settings = source.Scan(registry);
			CHECK(cooker.GetCookCount(wallPath) == 2);
			CHECK(FindDiagnostics(settings, wallPath).size() == 1);
			const AssetRefreshReport settingsAgain = source.Scan(registry);
			CHECK(settingsAgain.Diagnostics.empty());
			CHECK(cooker.GetCookCount(wallPath) == 2);

			// New bytes cook again, now successfully: the cook's diagnostics replace the failed one's and stay while
			// its product is found
			cooker.SetFailing(wallPath, false);
			cooker.SetMessage(wallPath, "1 product");
			project.WriteText(wallPath, "png version 2");
			const AssetRefreshReport cooked = source.Scan(registry);
			CHECK(cooker.GetCookCount(wallPath) == 3);
			REQUIRE(cooked.Diagnostics.size() == 1);
			CHECK(cooked.Diagnostics[0].Severity == DiagnosticSeverity::Info);
			checkCookDiagnostics(DiagnosticSeverity::Info, "1 product");
			const AssetRefreshReport found = source.Scan(registry);
			CHECK(found.Diagnostics.empty());
			CHECK(cooker.GetCookCount(wallPath) == 3);
			checkCookDiagnostics(DiagnosticSeverity::Info, "1 product");
			const Result<Buffer> served = source.ReadRuntimeData(GetRecord(registry, WallHandle), registry);
			REQUIRE(served.IsOk());
			CHECK(served.GetValue().GetText() == MakeEntryBytes(wallPath, AssetType::Texture, 0, "png version 2"));

			// A product that went missing is cooked once more
			const std::string entryPath =
				GetEntryPath(project.GetDirectory(), linearMeta, AssetType::Texture, 0, { HashText("png version 2") });
			REQUIRE(FileSystem::Remove(entryPath).IsOk());
			const AssetRefreshReport recooked = source.Scan(registry);
			CHECK(recooked.Diagnostics.size() == 1);
			CHECK(cooker.GetCookCount(wallPath) == 4);
			CHECK(FileSystem::Exists(entryPath));
			const AssetRefreshReport recookedAgain = source.Scan(registry);
			CHECK(recookedAgain.Diagnostics.empty());
			CHECK(cooker.GetCookCount(wallPath) == 4);

			// Bytes cooked before are a cache hit, and the last cook's diagnostics no longer describe the source
			project.WriteText(wallPath, "png version 3");
			const AssetRefreshReport version3 = source.Scan(registry);
			CHECK(version3.Diagnostics.size() == 1);
			CHECK(cooker.GetCookCount(wallPath) == 5);
			checkCookDiagnostics(DiagnosticSeverity::Info, "1 product");
			project.WriteText(wallPath, "png version 2");
			const AssetRefreshReport hit = source.Scan(registry);
			CHECK(cooker.GetCookCount(wallPath) == 5);
			CHECK(hit.Diagnostics.empty());
			CHECK(source.GetCookDiagnostics(WallHandle).empty());

			// Unknown handles and built-ins have none
			CHECK(source.GetCookDiagnostics(EnemyHandle).empty());
			CHECK(source.GetCookDiagnostics(BuiltinAssets::CubeMesh).empty());
		}

		TEST_CASE(
			"ProjectDirectorySource: a read cooks a missing or corrupt entry once, and the next scan reports that "
			"cook")
		{
			// L-f: a read that misses or meets a corrupt entry runs one cook and reads again; the read reports nothing,
			// and the next scan's report carries that cook's diagnostics once. A failed read cook is remembered (A12):
			// the read is NotFound "not imported", and no read or scan retries it.
			const std::string wallPath = "Assets/Textures/Wall.png";
			TestProject project;
			const AssetMeta wallMeta = MakeMeta(AssetType::Texture, WallHandle);
			project.WriteText(wallPath, "png bytes");
			project.WriteMeta(wallPath, wallMeta);
			FakeCooker cooker(project.GetDirectory());
			cooker.SetMessage(wallPath, "cooked");
			ProjectDirectorySource source(project.GetDirectory(), project.GetFileSystem(), ProjectAccess::ReadWrite);
			source.SetCookFunction(cooker.GetFunction());
			AssetRegistry registry;
			const AssetRefreshReport first = source.Scan(registry);
			CHECK(first.Diagnostics.size() == 1);
			CHECK(cooker.GetCookCount(wallPath) == 1);
			const std::string entryPath =
				GetEntryPath(project.GetDirectory(), wallMeta, AssetType::Texture, 0, { HashText("png bytes") });
			const std::string entry = MakeEntryBytes(wallPath, AssetType::Texture, 0, "png bytes");
			const AssetMetadata wall = GetRecord(registry, WallHandle);

			// A missing entry, then a corrupt one: each read cooks once and serves the new entry
			REQUIRE(FileSystem::Remove(entryPath).IsOk());
			const Result<Buffer> missing = source.ReadRuntimeData(wall, registry);
			REQUIRE(missing.IsOk());
			CHECK(missing.GetValue().GetText() == entry);
			CHECK(cooker.GetCookCount(wallPath) == 2);
			WriteEntry(entryPath, MakeCookedFile(AssetType::Texture, "a payload longer than the file").substr(0, 40));
			const Result<Buffer> corrupt = source.ReadRuntimeData(wall, registry);
			REQUIRE(corrupt.IsOk());
			CHECK(corrupt.GetValue().GetText() == entry);
			CHECK(cooker.GetCookCount(wallPath) == 3);

			// The next scan reports both cooks once and cooks nothing, since the entry is there
			const AssetRefreshReport reported = source.Scan(registry);
			CHECK(cooker.GetCookCount(wallPath) == 3);
			REQUIRE(reported.Diagnostics.size() == 2);
			CHECK(reported.Diagnostics[0].Message == "cooked");
			CHECK(reported.Diagnostics[1].Message == "cooked");
			const AssetRefreshReport quiet = source.Scan(registry);
			CHECK(quiet.Diagnostics.empty());

			// A failed read cook: NotFound, remembered by reads and scans, and reported by the next scan once
			cooker.SetFailing(wallPath, true);
			REQUIRE(FileSystem::Remove(entryPath).IsOk());
			for (int read = 0; read < 2; ++read)
			{
				CAPTURE(read);
				const Result<Buffer> failed = source.ReadRuntimeData(wall, registry);
				REQUIRE_FALSE(failed.IsOk());
				CHECK(failed.GetError().Code == ErrorCode::NotFound);
				CHECK(failed.GetError().Message == wallPath + ": not imported: run asset.refresh");
				CHECK(cooker.GetCookCount(wallPath) == 4);
			}
			const AssetRefreshReport failures = source.Scan(registry);
			CHECK(cooker.GetCookCount(wallPath) == 4);
			REQUIRE(failures.Diagnostics.size() == 1);
			CHECK(failures.Diagnostics[0].Severity == DiagnosticSeverity::Error);
			const AssetRefreshReport after = source.Scan(registry);
			CHECK(after.Diagnostics.empty());
			const std::vector<AssetDiagnostic> kept = source.GetCookDiagnostics(WallHandle);
			REQUIRE(kept.size() == 1);
			CHECK(kept[0].Severity == DiagnosticSeverity::Error);
		}

		TEST_CASE(
			"ProjectDirectorySource: a cook that rewrites the sub-asset table updates the registry and reports the "
			"changes")
		{
			// §2.2, §2.3: a new model's .meta is written by the scan and cooked at once, and the table that the cook
			// writes is registered and reported as sub-asset changes and Added records. A later cook that renames,
			// adds and loses sub-assets reports each, keeps the renamed handle and removes the lost one; a changed
			// glTF buffer modifies the model and its sub-assets, whose products it changes.
			const std::string shipPath = "Assets/Models/Ship.gltf";
			TestProject project;
			project.WriteText(shipPath, ShipText);
			project.WriteText("Assets/Models/Ship.bin", "bin version 1");
			FakeCooker cooker(project.GetDirectory());
			cooker.SetSubAssets(shipPath,
				{ { .Kind = AssetType::Mesh, .Index = 0, .Name = "Hull" },
					{ .Kind = AssetType::Mesh, .Index = 1, .Name = "Mast" },
					{ .Kind = AssetType::Material, .Index = 0, .Name = "Paint" } });
			ProjectDirectorySource source(project.GetDirectory(), project.GetFileSystem(), ProjectAccess::ReadWrite);
			source.SetCookFunction(cooker.GetFunction());
			AssetRegistry registry;

			const AssetRefreshReport first = source.Scan(registry);
			CHECK(cooker.GetCookCount(shipPath) == 1);
			CHECK(first.Diagnostics.empty());
			const AssetHandle ship = registry.FindByPath(shipPath);
			const AssetHandle hull = registry.FindByPath("Assets/Models/Ship.gltf/Mesh/Hull");
			const AssetHandle mast = registry.FindByPath("Assets/Models/Ship.gltf/Mesh/Mast");
			const AssetHandle paint = registry.FindByPath("Assets/Models/Ship.gltf/Material/Paint");
			REQUIRE(ship.IsValid());
			REQUIRE(hull.IsValid());
			REQUIRE(mast.IsValid());
			REQUIRE(paint.IsValid());
			CHECK(registry.GetSubAssets(ship).size() == 3);
			const AssetMeta written = project.ReadMeta(shipPath);
			CHECK(written.SubAssets.size() == 3);
			REQUIRE(first.SubAssetChanges.size() == 3);
			for (const SubAssetChange& change : first.SubAssetChanges)
			{
				CHECK(change.Status == SubAssetStatus::Added);
				CHECK(change.Path == shipPath);
			}
			REQUIRE(first.Changes.size() == 5);
			CHECK(IsSortedByPath(first));
			for (const AssetHandle handle : { ship, hull, mast, paint })
			{
				CAPTURE(handle.ToString());
				const AssetChange* change = FindChange(first, handle);
				REQUIRE(change != nullptr);
				CHECK(change->Kind == AssetChangeKind::Added);
				CHECK(change->Path == shipPath);
			}

			// The scan's and the cook's .meta writes are in the polling baseline, and a sub-asset reads the entry
			// published under its parent's .meta and sources, with no cook of its own
			CHECK_FALSE(source.PollForChanges(FullRoundBudget));
			const Result<Buffer> hullBytes = source.ReadRuntimeData(GetRecord(registry, hull), registry);
			REQUIRE(hullBytes.IsOk());
			CHECK(hullBytes.GetValue().GetText() == MakeEntryBytes(shipPath, AssetType::Mesh, 0, ShipText));
			CHECK(cooker.GetCookCount(shipPath) == 1);
			CHECK(source.GetCookDiagnostics(hull).empty());

			// An unchanged model cooks and reports nothing
			const AssetRefreshReport unchanged = source.Scan(registry);
			CHECK(cooker.GetCookCount(shipPath) == 1);
			CHECK(unchanged.Changes.empty());
			CHECK(unchanged.SubAssetChanges.empty());

			// A new buffer, and the importer finds Mast renamed, Paint gone and a texture more
			project.WriteText("Assets/Models/Ship.bin", "bin version 2");
			cooker.SetSubAssets(shipPath,
				{ { .Kind = AssetType::Mesh, .Index = 0, .Name = "Hull" },
					{ .Kind = AssetType::Mesh, .Index = 1, .Name = "Boom" },
					{ .Kind = AssetType::Texture, .Index = 0, .Name = "Albedo" } });
			const AssetRefreshReport rewritten = source.Scan(registry);
			CHECK(cooker.GetCookCount(shipPath) == 2);
			REQUIRE(rewritten.SubAssetChanges.size() == 3);
			CHECK(rewritten.SubAssetChanges[0].Status == SubAssetStatus::Renamed);
			CHECK(rewritten.SubAssetChanges[0].Handle == mast);
			CHECK(rewritten.SubAssetChanges[1].Status == SubAssetStatus::Added);
			CHECK(rewritten.SubAssetChanges[1].Name == "Albedo");
			CHECK(rewritten.SubAssetChanges[2].Status == SubAssetStatus::Vanished);
			CHECK(rewritten.SubAssetChanges[2].Handle == paint);
			CHECK(registry.FindByPath("Assets/Models/Ship.gltf/Mesh/Boom") == mast);
			CHECK(registry.Find(paint) == nullptr);
			const AssetHandle albedo = registry.FindByPath("Assets/Models/Ship.gltf/Texture/Albedo");
			REQUIRE(albedo.IsValid());
			CHECK(IsSortedByPath(rewritten));
			CHECK(rewritten.Changes.size() == 6);
			const std::vector<std::pair<AssetHandle, AssetChangeKind>> expected = { { ship, AssetChangeKind::Modified },
				{ hull, AssetChangeKind::Modified }, { mast, AssetChangeKind::Modified },
				{ albedo, AssetChangeKind::Added }, { paint, AssetChangeKind::Removed } };
			for (const auto& [handle, kind] : expected)
			{
				CAPTURE(handle.ToString());
				const AssetChange* change = FindChange(rewritten, handle);
				REQUIRE(change != nullptr);
				CHECK(change->Kind == kind);
				CHECK(change->Path == shipPath);
			}
			const AssetChange* buffer = FindChange(rewritten, registry.FindByPath("Assets/Models/Ship.bin"));
			REQUIRE(buffer != nullptr);
			CHECK(buffer->Kind == AssetChangeKind::Modified);
			CHECK_FALSE(source.PollForChanges(FullRoundBudget));

			// A changed buffer alone changes the model's products, so the model and its sub-assets are modified
			project.WriteText("Assets/Models/Ship.bin", "bin version 3");
			const AssetRefreshReport rebuilt = source.Scan(registry);
			CHECK(cooker.GetCookCount(shipPath) == 3);
			CHECK(rebuilt.SubAssetChanges.empty());
			CHECK(rebuilt.Changes.size() == 5);
			for (const AssetHandle handle : { ship, hull, mast, albedo })
			{
				CAPTURE(handle.ToString());
				const AssetChange* change = FindChange(rebuilt, handle);
				REQUIRE(change != nullptr);
				CHECK(change->Kind == AssetChangeKind::Modified);
			}
		}

		TEST_CASE(
			"ProjectDirectorySource: a glTF dependency error fails the model's cook at its pointer until the file "
			"changes")
		{
			// §6: a FindGltfDependencies error is an Error at the model's path with its JSON Pointer and counts as a
			// failed cook (A12) without running the cook function; the player, which cooks nothing, reads the error
			// itself
			const std::string modelPath = "Assets/Models/Bad.gltf";
			constexpr std::string_view FixedText = R"({"asset": {"version": "2.0"}})";
			TestProject project;
			project.WriteText(modelPath, R"({"asset": {"version": "2.0"}, "buffers": [{"uri": "../Outside.bin"}]})");
			FakeCooker cooker(project.GetDirectory());
			ProjectDirectorySource source(project.GetDirectory(), project.GetFileSystem(), ProjectAccess::ReadWrite);
			source.SetCookFunction(cooker.GetFunction());
			AssetRegistry registry;

			const AssetRefreshReport first = source.Scan(registry);
			const AssetHandle model = registry.FindByPath(modelPath);
			REQUIRE(model.IsValid());
			REQUIRE(first.Diagnostics.size() == 1);
			CHECK(first.Diagnostics[0].Severity == DiagnosticSeverity::Error);
			CHECK(first.Diagnostics[0].Path == modelPath);
			CHECK(first.Diagnostics[0].Pointer == "/buffers/0/uri");
			CHECK(cooker.GetTotalCookCount() == 0);
			CHECK(source.GetCookDiagnostics(model).size() == 1);

			const AssetRefreshReport second = source.Scan(registry);
			CHECK(second.Diagnostics.empty());
			const Result<Buffer> read = source.ReadRuntimeData(GetRecord(registry, model), registry);
			REQUIRE_FALSE(read.IsOk());
			CHECK(read.GetError().Code == ErrorCode::NotFound);
			const AssetRefreshReport third = source.Scan(registry);
			CHECK(third.Diagnostics.empty());
			CHECK(cooker.GetTotalCookCount() == 0);

			ProjectDirectorySource player(project.GetDirectory(), project.GetFileSystem(), ProjectAccess::ReadOnly);
			AssetRegistry playerRegistry;
			const AssetRefreshReport played = player.Scan(playerRegistry);
			CHECK(played.Diagnostics.empty());
			const Result<Buffer> playerRead = player.ReadRuntimeData(GetRecord(playerRegistry, model), playerRegistry);
			REQUIRE_FALSE(playerRead.IsOk());
			CHECK(playerRead.GetError().Code == ErrorCode::PathOutsideProject);
			CHECK(playerRead.GetError().Pointer == "/buffers/0/uri");

			// New bytes are a new input: the cook runs and succeeds, and the error is gone
			project.WriteText(modelPath, FixedText);
			const AssetRefreshReport fixed = source.Scan(registry);
			CHECK(fixed.Diagnostics.empty());
			CHECK(cooker.GetCookCount(modelPath) == 1);
			CHECK(source.GetCookDiagnostics(model).empty());
			const Result<Buffer> cooked = source.ReadRuntimeData(GetRecord(registry, model), registry);
			REQUIRE(cooked.IsOk());
			CHECK(cooked.GetValue().GetText() == MakeEntryBytes(modelPath, AssetType::Model, 0, FixedText));
		}

		TEST_CASE("ProjectDirectorySource: a model whose image is missing cooks once until an input changes")
		{
			// Assets.md §3.2 (Image row): a glTF whose image is missing cooks successfully, with a warning, but without
			// that image's texture, which its .meta still lists. The products that a successful cook did not publish
			// are left out of the missing-product test of scans and reads until a key input changes (A12): a changed
			// model cooks again, and so does a model whose image appears, which then publishes the texture.
			const std::string lampPath = "Assets/Models/Lamp.gltf";
			const std::string glowPath = "Assets/Models/Glow.png";
			constexpr std::string_view LampText = R"({"asset": {"version": "2.0"}, "images": [{"uri": "Glow.png"}]})";
			constexpr std::string_view ChangedText =
				R"({"asset": {"version": "2.0"}, "images": [{"name": "Glow", "uri": "Glow.png"}]})";
			TestProject project;
			project.WriteText(lampPath, LampText);
			FakeCooker cooker(project.GetDirectory());
			cooker.SetSubAssets(lampPath,
				{ { .Kind = AssetType::Mesh, .Index = 0, .Name = "Shade" },
					{ .Kind = AssetType::Texture, .Index = 0, .Name = "Glow" } });
			cooker.SetTextureImage(lampPath, 0, glowPath);
			ProjectDirectorySource source(project.GetDirectory(), project.GetFileSystem(), ProjectAccess::ReadWrite);
			source.SetCookFunction(cooker.GetFunction());
			AssetRegistry registry;
			const auto checkWarning = [&](const AssetRefreshReport& report) {
				const std::vector<AssetDiagnostic> warnings = FindDiagnostics(report, lampPath);
				REQUIRE(warnings.size() == 1);
				CHECK(warnings[0].Severity == DiagnosticSeverity::Warning);
				CHECK(warnings[0].Message == "the image " + glowPath + " is missing; its texture is left out");
			};
			const auto checkQuiet = [&](uint32_t cookCount) {
				const AssetRefreshReport quiet = source.Scan(registry);
				CHECK(quiet.Changes.empty());
				CHECK(quiet.Diagnostics.empty());
				CHECK(cooker.GetCookCount(lampPath) == cookCount);
			};

			// The first scan writes the .meta with the texture and cooks the model, which warns and leaves it out
			const AssetRefreshReport first = source.Scan(registry);
			CHECK(cooker.GetCookCount(lampPath) == 1);
			checkWarning(first);
			const AssetHandle lamp = registry.FindByPath(lampPath);
			const AssetHandle shade = registry.FindByPath(lampPath + "/Mesh/Shade");
			const AssetHandle glow = registry.FindByPath(lampPath + "/Texture/Glow");
			REQUIRE(lamp.IsValid());
			REQUIRE(shade.IsValid());
			REQUIRE(glow.IsValid());
			const AssetMeta lampMeta = project.ReadMeta(lampPath);
			CHECK(lampMeta.SubAssets.size() == 2);
			const std::vector<std::optional<Digest256>> lampSources = { HashText(LampText), std::nullopt };
			CHECK_FALSE(
				FileSystem::Exists(GetEntryPath(project.GetDirectory(), lampMeta, AssetType::Texture, 0, lampSources)));

			// Nothing changed: no scan cooks again and GetCookDiagnostics keeps the cook's warning; a read of the
			// texture is NotFound without a cook, while the mesh is served
			checkQuiet(1);
			checkQuiet(1);
			REQUIRE(source.GetCookDiagnostics(lamp).size() == 1);
			CHECK(source.GetCookDiagnostics(lamp)[0].Severity == DiagnosticSeverity::Warning);
			const Result<Buffer> unpublished = source.ReadRuntimeData(GetRecord(registry, glow), registry);
			REQUIRE_FALSE(unpublished.IsOk());
			CHECK(unpublished.GetError().Code == ErrorCode::NotFound);
			CHECK(unpublished.GetError().Message == lampPath + ": not imported: run asset.refresh");
			const Result<Buffer> mesh = source.ReadRuntimeData(GetRecord(registry, shade), registry);
			REQUIRE(mesh.IsOk());
			CHECK(mesh.GetValue().GetText() == MakeEntryBytes(lampPath, AssetType::Mesh, 0, LampText));
			CHECK(cooker.GetCookCount(lampPath) == 1);
			checkQuiet(1);

			// A product that the cook did publish and that went missing is cooked again by a read, which leaves the
			// texture out once more; the next scan reports that cook and cooks nothing
			const std::string shadeEntry =
				GetEntryPath(project.GetDirectory(), lampMeta, AssetType::Mesh, 0, lampSources);
			REQUIRE(FileSystem::Remove(shadeEntry).IsOk());
			const Result<Buffer> recooked = source.ReadRuntimeData(GetRecord(registry, shade), registry);
			REQUIRE(recooked.IsOk());
			CHECK(cooker.GetCookCount(lampPath) == 2);
			const AssetRefreshReport reported = source.Scan(registry);
			CHECK(cooker.GetCookCount(lampPath) == 2);
			checkWarning(reported);
			checkQuiet(2);

			// A changed model is a new input: one more cook, which still lacks the image, and then none
			project.WriteText(lampPath, ChangedText);
			const AssetRefreshReport changed = source.Scan(registry);
			CHECK(cooker.GetCookCount(lampPath) == 3);
			checkWarning(changed);
			checkQuiet(3);

			// The image appears: the model's inputs change, so it cooks again and publishes the texture
			project.WriteText(glowPath, "png bytes");
			const AssetRefreshReport added = source.Scan(registry);
			CHECK(cooker.GetCookCount(lampPath) == 4);
			CHECK(FindDiagnostics(added, lampPath).empty());
			CHECK(FileSystem::Exists(GetEntryPath(project.GetDirectory(), lampMeta, AssetType::Texture, 0,
				{ HashText(ChangedText), HashText("png bytes") })));
			const Result<Buffer> texture = source.ReadRuntimeData(GetRecord(registry, glow), registry);
			REQUIRE(texture.IsOk());
			CHECK(texture.GetValue().GetText() == MakeEntryBytes(lampPath, AssetType::Texture, 0, ChangedText));
			CHECK(cooker.GetCookCount(lampPath) == 4);
			checkQuiet(4);
		}

		TEST_CASE("ProjectDirectorySource: a rescan reports changed content, removed files and sub-assets, and nothing "
				  "for a touch")
		{
			// Changes are measured against the source's previous scan (§6): a touch keeps the digest, a racily clean
			// edit with the same size and modification time is found by its digest, new settings and a smaller
			// sub-asset table modify, a deleted model removes its sub-assets with it, and a file moved with its .meta
			// is one Modified under its handle
			TestProject project;
			project.WriteText("Assets/Scripts/Player.lua", "return 1\n");
			project.WriteMeta("Assets/Scripts/Player.lua", MakeMeta(AssetType::Script, PlayerHandle));
			project.WriteText("Assets/Textures/Wall.png", "png version 1");
			project.WriteMeta("Assets/Textures/Wall.png", MakeMeta(AssetType::Texture, WallHandle));
			project.WriteText("Assets/Models/Ship.glb", "glb bytes");
			project.WriteMeta("Assets/Models/Ship.glb", MakeShipMeta());
			ProjectDirectorySource source(project.GetDirectory(), project.GetFileSystem(), ProjectAccess::ReadWrite);
			AssetRegistry registry;
			const AssetRefreshReport first = source.Scan(registry);
			REQUIRE(first.Changes.size() == 5);
			CHECK(IsSortedByPath(first));
			CHECK(first.Diagnostics.empty());

			// A touch, to a time long past and to one in the future (racily clean), keeps the content
			REQUIRE(SetModificationTime(project.GetPath("Assets/Scripts/Player.lua"), PastTime));
			REQUIRE(SetModificationTime(project.GetPath("Assets/Textures/Wall.png"), FutureTime));
			const AssetRefreshReport touched = source.Scan(registry);
			CHECK(touched.Changes.empty());
			CHECK(touched.Diagnostics.empty());

			// New bytes of the same size under the same modification time: the racily clean file is hashed again
			project.WriteText("Assets/Textures/Wall.png", "png version 2");
			REQUIRE(SetModificationTime(project.GetPath("Assets/Textures/Wall.png"), FutureTime));
			const AssetRefreshReport edited = source.Scan(registry);
			REQUIRE(edited.Changes.size() == 1);
			CHECK(edited.Changes[0].Handle == WallHandle);
			CHECK(edited.Changes[0].Kind == AssetChangeKind::Modified);

			// New import settings
			project.WriteMeta("Assets/Textures/Wall.png", MakeLinearTextureMeta(WallHandle));
			const AssetRefreshReport settings = source.Scan(registry);
			REQUIRE(settings.Changes.size() == 1);
			CHECK(settings.Changes[0].Handle == WallHandle);
			CHECK(settings.Changes[0].Kind == AssetChangeKind::Modified);

			// A sub-asset dropped from the table: the model and its remaining sub-asset change, the dropped one goes
			AssetMeta smallerMeta = MakeShipMeta();
			smallerMeta.SubAssets.erase(smallerMeta.SubAssets.begin());
			project.WriteMeta("Assets/Models/Ship.glb", smallerMeta);
			const AssetRefreshReport shrunk = source.Scan(registry);
			REQUIRE(shrunk.Changes.size() == 3);
			CHECK(IsSortedByPath(shrunk));
			const std::vector<std::pair<AssetHandle, AssetChangeKind>> expected = {
				{ ShipHandle, AssetChangeKind::Modified },
				{ HullHandle, AssetChangeKind::Modified },
				{ PaintHandle, AssetChangeKind::Removed },
			};
			for (const auto& [handle, kind] : expected)
			{
				CAPTURE(handle.ToString());
				const AssetChange* change = FindChange(shrunk, handle);
				REQUIRE(change != nullptr);
				CHECK(change->Kind == kind);
				CHECK(change->Path == "Assets/Models/Ship.glb");
			}
			CHECK(registry.Find(PaintHandle) == nullptr);

			// The model deleted with its .meta takes its sub-asset with it
			project.Remove("Assets/Models/Ship.glb");
			project.Remove("Assets/Models/Ship.glb.meta");
			const AssetRefreshReport removed = source.Scan(registry);
			REQUIRE(removed.Changes.size() == 2);
			for (const AssetChange& change : removed.Changes)
			{
				CHECK(change.Kind == AssetChangeKind::Removed);
				CHECK(change.Path == "Assets/Models/Ship.glb");
			}
			CHECK(registry.Find(ShipHandle) == nullptr);
			CHECK(registry.Find(HullHandle) == nullptr);

			// A file moved with its .meta keeps its handle: one Modified with the new path
			REQUIRE(FileSystem::Move(project.GetPath("Assets/Scripts/Player.lua"), project.GetPath("Assets/Main.lua"))
					.IsOk());
			REQUIRE(FileSystem::Move(
				project.GetPath("Assets/Scripts/Player.lua.meta"), project.GetPath("Assets/Main.lua.meta"))
					.IsOk());
			const AssetRefreshReport moved = source.Scan(registry);
			REQUIRE(moved.Changes.size() == 1);
			CHECK(moved.Changes[0].Handle == PlayerHandle);
			CHECK(moved.Changes[0].Kind == AssetChangeKind::Modified);
			CHECK(moved.Changes[0].Path == "Assets/Main.lua");
			CHECK(registry.FindByPath("Assets/Main.lua") == PlayerHandle);

			// A deleted file whose .meta stays is removed, and its .meta warns as an orphan
			project.Remove("Assets/Main.lua");
			const AssetRefreshReport deleted = source.Scan(registry);
			REQUIRE(deleted.Changes.size() == 1);
			CHECK(deleted.Changes[0].Kind == AssetChangeKind::Removed);
			CHECK(deleted.Changes[0].Path == "Assets/Main.lua");
			const std::vector<AssetDiagnostic> orphans = FindDiagnostics(deleted, "Assets/Main.lua.meta");
			REQUIRE(orphans.size() == 1);
			CHECK(orphans[0].Severity == DiagnosticSeverity::Warning);
		}

		TEST_CASE("ProjectDirectorySource: a model renamed to another type keeps its handle, its rewritten .meta drops "
				  "the sub-assets, and they are reported removed")
		{
			// Only a Model has sub-assets (§2.1): the extension decides the type, so the editor rewrites the .meta of
			// a model renamed to .lua as a Script without its table, and the rescan reports the table's sub-assets
			// removed at the model's old path
			TestProject project;
			project.WriteText("Assets/Models/Ship.glb", "glb bytes");
			project.WriteMeta("Assets/Models/Ship.glb", MakeShipMeta());
			ProjectDirectorySource source(project.GetDirectory(), project.GetFileSystem(), ProjectAccess::ReadWrite);
			AssetRegistry registry;
			const AssetRefreshReport first = source.Scan(registry);
			REQUIRE(first.Changes.size() == 3);
			CHECK(first.Diagnostics.empty());
			CHECK(registry.GetSubAssets(ShipHandle).size() == 2);

			REQUIRE(
				FileSystem::Move(project.GetPath("Assets/Models/Ship.glb"), project.GetPath("Assets/Models/Ship.lua"))
					.IsOk());
			REQUIRE(FileSystem::Move(
				project.GetPath("Assets/Models/Ship.glb.meta"), project.GetPath("Assets/Models/Ship.lua.meta"))
					.IsOk());
			const AssetRefreshReport renamed = source.Scan(registry);

			// One warning, at the .meta's AssetType
			REQUIRE(renamed.Diagnostics.size() == 1);
			CHECK(renamed.Diagnostics[0].Severity == DiagnosticSeverity::Warning);
			CHECK(renamed.Diagnostics[0].Path == "Assets/Models/Ship.lua.meta");
			CHECK(renamed.Diagnostics[0].Pointer == "/AssetType");

			// One change per handle: the file is Modified under its new path and type, its sub-assets are Removed
			REQUIRE(renamed.Changes.size() == 3);
			CHECK(IsSortedByPath(renamed));
			const AssetChange* ship = FindChange(renamed, ShipHandle);
			REQUIRE(ship != nullptr);
			CHECK(ship->Kind == AssetChangeKind::Modified);
			CHECK(ship->Type == AssetType::Script);
			CHECK(ship->Path == "Assets/Models/Ship.lua");
			const std::array<std::pair<AssetHandle, AssetType>, 2> dropped = {
				std::pair(PaintHandle, AssetType::Material),
				std::pair(HullHandle, AssetType::Mesh),
			};
			for (const auto& [handle, type] : dropped)
			{
				CAPTURE(handle.ToString());
				const AssetChange* change = FindChange(renamed, handle);
				REQUIRE(change != nullptr);
				CHECK(change->Kind == AssetChangeKind::Removed);
				CHECK(change->Type == type);
				CHECK(change->Path == "Assets/Models/Ship.glb");
				CHECK(registry.Find(handle) == nullptr);
			}

			// The registry and the rewritten .meta hold a Script with the model's handle and without sub-assets
			const AssetMetadata record = GetRecord(registry, ShipHandle);
			CHECK(record.Type == AssetType::Script);
			CHECK(record.Path == "Assets/Models/Ship.lua");
			CHECK(registry.GetSubAssets(ShipHandle).empty());
			CHECK(registry.FindByPath("Assets/Models/Ship.glb") == AssetHandle());
			const AssetMeta rewritten = project.ReadMeta("Assets/Models/Ship.lua");
			CHECK(rewritten.AssetType == AssetType::Script);
			CHECK(rewritten.Handle == ShipHandle);
			CHECK(std::holds_alternative<std::monostate>(rewritten.Importer));
			CHECK(rewritten.SubAssets.empty());

			// The rewritten .meta is read as it is: the next scan finds nothing to change or report
			const AssetRefreshReport settled = source.Scan(registry);
			CHECK(settled.Changes.empty());
			CHECK(settled.Diagnostics.empty());
		}

		TEST_CASE("ProjectDirectorySource: built-in environments and fonts are read from the Engine/ mount")
		{
			// A built-in environment or font is its engine file at BuiltinAssets::GetEngineResourcePath in the VFS,
			// never gated (only project fonts are); an unmounted file is NotFound, and built-ins made by code have no
			// runtime bytes
			TestProject project;
			VirtualFileSystem fileSystem;
			std::map<std::string, Buffer> engineFiles;
			engineFiles.emplace("Environments/Studio.oxenv", Buffer::Copy(std::string_view("the studio environment")));
			engineFiles.emplace("Fonts/Roboto-Medium.ttf", Buffer::Copy(std::string_view("broken: the default font")));
			REQUIRE(fileSystem.MountMemory("Engine", std::move(engineFiles)).IsOk());
			FakeCooker cooker(project.GetDirectory());
			ProjectDirectorySource source(project.GetDirectory(), fileSystem, ProjectAccess::ReadWrite);
			source.SetCookFunction(cooker.GetFunction());
			AssetRegistry registry;
			BuiltinAssets::Register(registry);
			const AssetRefreshReport report = source.Scan(registry);
			CHECK(report.Changes.empty());

			const Result<Buffer> studio =
				source.ReadRuntimeData(GetRecord(registry, BuiltinAssets::StudioEnvironment), registry);
			REQUIRE(studio.IsOk());
			CHECK(studio.GetValue().GetText() == "the studio environment");
			const Result<Buffer> font =
				source.ReadRuntimeData(GetRecord(registry, BuiltinAssets::DefaultFont), registry);
			REQUIRE(font.IsOk());
			CHECK(font.GetValue().GetText() == "broken: the default font");
			CHECK(cooker.GetTotalCookCount() == 0);

			for (const AssetHandle handle : { BuiltinAssets::OutdoorEnvironment, BuiltinAssets::MonoFont })
			{
				CAPTURE(handle.ToString());
				const Result<Buffer> unmounted = source.ReadRuntimeData(GetRecord(registry, handle), registry);
				REQUIRE_FALSE(unmounted.IsOk());
				CHECK(unmounted.GetError().Code == ErrorCode::NotFound);
			}
			for (const AssetHandle handle :
				{ BuiltinAssets::CubeMesh, BuiltinAssets::DefaultMaterial, BuiltinAssets::CheckerTexture })
			{
				CAPTURE(handle.ToString());
				const Result<Buffer> made = source.ReadRuntimeData(GetRecord(registry, handle), registry);
				REQUIRE_FALSE(made.IsOk());
				CHECK(made.GetError().Code == ErrorCode::InvalidArgument);
			}

			// Without the Engine/ mount every engine file is NotFound
			ProjectDirectorySource bare(project.GetDirectory(), project.GetFileSystem(), ProjectAccess::ReadOnly);
			const Result<Buffer> missing =
				bare.ReadRuntimeData(GetRecord(registry, BuiltinAssets::DefaultFont), registry);
			REQUIRE_FALSE(missing.IsOk());
			CHECK(missing.GetError().Code == ErrorCode::NotFound);
		}

		TEST_CASE("ProjectDirectorySource: a changed material reports its texture warning at its path")
		{
			// §7.1: every new or changed .oxmat is read against the complete registry, and its ValidateMaterialTextures
			// warnings, here an sRGB texture in the Linear normal slot, are reported at its path; an unchanged one is
			// not checked again, since .oxmat diagnostics come only with the scan that produced them (Q4)
			const std::string floorPath = "Assets/Materials/Floor.oxmat";
			TestProject project;
			project.WriteText("Assets/Textures/Wall.png", "png bytes");
			project.WriteMeta("Assets/Textures/Wall.png", MakeMeta(AssetType::Texture, WallHandle));
			MaterialAsset floor;
			floor.NormalTexture.Texture = WallHandle;
			project.WriteText(floorPath, MakeMaterialText(floor));
			project.WriteMeta(floorPath, MakeMeta(AssetType::Material, FloorHandle));
			ProjectDirectorySource source(project.GetDirectory(), project.GetFileSystem(), ProjectAccess::ReadWrite);
			AssetRegistry registry;

			const AssetRefreshReport first = source.Scan(registry);
			CHECK(first.Diagnostics.size() == 1);
			const std::vector<AssetDiagnostic> warnings = FindDiagnostics(first, floorPath);
			REQUIRE(warnings.size() == 1);
			CHECK(warnings[0].Severity == DiagnosticSeverity::Warning);
			CHECK(warnings[0].Pointer == "/NormalTexture/Texture");
			const AssetRefreshReport unchanged = source.Scan(registry);
			CHECK(unchanged.Diagnostics.empty());

			// A changed material is checked again: the normal slot still warns, and so does a texture that is not
			// registered
			floor.Roughness = 0.75f;
			floor.BaseColorTexture.Texture = EnemyHandle;
			project.WriteText(floorPath, MakeMaterialText(floor));
			const AssetRefreshReport changed = source.Scan(registry);
			const std::vector<AssetDiagnostic> changedWarnings = FindDiagnostics(changed, floorPath);
			REQUIRE(changedWarnings.size() == 2);
			std::set<std::string> pointers;
			for (const AssetDiagnostic& warning : changedWarnings)
			{
				CHECK(warning.Severity == DiagnosticSeverity::Warning);
				pointers.insert(warning.Pointer);
			}
			CHECK(pointers == std::set<std::string>{ "/BaseColorTexture/Texture", "/NormalTexture/Texture" });

			// A material that cannot be read is one error at its path, once
			project.WriteText(floorPath, "not JSON");
			const AssetRefreshReport broken = source.Scan(registry);
			const std::vector<AssetDiagnostic> errors = FindDiagnostics(broken, floorPath);
			REQUIRE(errors.size() == 1);
			CHECK(errors[0].Severity == DiagnosticSeverity::Error);
			const AssetRefreshReport brokenAgain = source.Scan(registry);
			CHECK(brokenAgain.Diagnostics.empty());
		}

		TEST_CASE("ProjectDirectorySource: a font is served only while its bytes equal a validated digest")
		{
			// Q-c: in the editor a project font is served only when its bytes have the SourceDigest of a successful
			// validation in this process. A read of other bytes validates once and reads again; a failed validation is
			// remembered (A12); bytes saved during the validation are refused, and the next scan validates them. The
			// player serves fonts as read.
			const std::string fontPath = "Assets/Fonts/Title.ttf";
			TestProject project;
			project.WriteText(fontPath, "ttf version 1");
			project.WriteMeta(fontPath, MakeMeta(AssetType::Font, TitleFontHandle));
			FakeCooker cooker(project.GetDirectory());
			ProjectDirectorySource source(project.GetDirectory(), project.GetFileSystem(), ProjectAccess::ReadWrite);
			source.SetCookFunction(cooker.GetFunction());
			AssetRegistry registry;
			const AssetRefreshReport first = source.Scan(registry);
			CHECK(first.Diagnostics.empty());
			CHECK(cooker.GetCookCount(fontPath) == 1);
			const AssetMetadata font = GetRecord(registry, TitleFontHandle);
			const auto checkServed = [&](std::string_view text, uint32_t validationCount) {
				const Result<Buffer> bytes = source.ReadRuntimeData(font, registry);
				REQUIRE(bytes.IsOk());
				CHECK(bytes.GetValue().GetText() == text);
				CHECK(cooker.GetCookCount(fontPath) == validationCount);
			};
			const auto checkRefused = [&](uint32_t validationCount) {
				const Result<Buffer> bytes = source.ReadRuntimeData(font, registry);
				REQUIRE_FALSE(bytes.IsOk());
				CHECK(bytes.GetError().Code == ErrorCode::NotFound);
				CHECK(bytes.GetError().Message == fontPath + ": not imported: run asset.refresh");
				CHECK(cooker.GetCookCount(fontPath) == validationCount);
			};

			checkServed("ttf version 1", 1);
			project.WriteText(fontPath, "ttf version 2");
			checkServed("ttf version 2", 2);
			checkServed("ttf version 2", 2);
			project.WriteText(fontPath, "broken font");
			checkRefused(3);
			checkRefused(3);

			// The scan reports what the reads' validations found, once, and validates nothing they validated
			const AssetRefreshReport report = source.Scan(registry);
			CHECK(cooker.GetCookCount(fontPath) == 3);
			REQUIRE(report.Diagnostics.size() == 1);
			CHECK(report.Diagnostics[0].Severity == DiagnosticSeverity::Error);
			CHECK(source.GetCookDiagnostics(TitleFontHandle).size() == 1);

			// Bytes saved during the validation of others are refused; the next scan validates them
			project.WriteText(fontPath, "ttf version 3");
			cooker.SetTextAfterRead(fontPath, "ttf saved during the check");
			checkRefused(4);
			const AssetRefreshReport saved = source.Scan(registry);
			CHECK(saved.Diagnostics.empty());
			CHECK(cooker.GetCookCount(fontPath) == 5);
			checkServed("ttf saved during the check", 5);
			project.WriteText(fontPath, "ttf version 2");
			checkServed("ttf version 2", 5);

			// The player has no cook function and serves the bytes it reads
			project.WriteText(fontPath, "broken font");
			ProjectDirectorySource player(project.GetDirectory(), project.GetFileSystem(), ProjectAccess::ReadOnly);
			AssetRegistry playerRegistry;
			const AssetRefreshReport played = player.Scan(playerRegistry);
			CHECK(played.Diagnostics.empty());
			const Result<Buffer> playedBytes =
				player.ReadRuntimeData(GetRecord(playerRegistry, TitleFontHandle), playerRegistry);
			REQUIRE(playedBytes.IsOk());
			CHECK(playedBytes.GetValue().GetText() == "broken font");
		}

		TEST_CASE(
			"ProjectDirectorySource: a scan validates each new or changed script once, and reads serve it as it is")
		{
			// Q-c: with a cook function, every new or changed Script file is validated (publishing nothing); a failed
			// validation is reported by its scan, kept by GetCookDiagnostics and not repeated until the bytes or the
			// settings change. Lua loads text only, so scripts pass no gate.
			const std::string scriptPath = "Assets/Scripts/Player.lua";
			TestProject project;
			project.WriteText(scriptPath, "broken script");
			FakeCooker cooker(project.GetDirectory());
			ProjectDirectorySource source(project.GetDirectory(), project.GetFileSystem(), ProjectAccess::ReadWrite);
			source.SetCookFunction(cooker.GetFunction());
			AssetRegistry registry;
			const AssetRefreshReport first = source.Scan(registry);
			CHECK(cooker.GetCookCount(scriptPath) == 1);
			const std::vector<AssetDiagnostic> errors = FindDiagnostics(first, scriptPath);
			REQUIRE(errors.size() == 1);
			CHECK(errors[0].Severity == DiagnosticSeverity::Error);
			const AssetHandle player = registry.FindByPath(scriptPath);
			REQUIRE(player.IsValid());
			CHECK(source.GetCookDiagnostics(player).size() == 1);
			const Result<Buffer> served = source.ReadRuntimeData(GetRecord(registry, player), registry);
			REQUIRE(served.IsOk());
			CHECK(served.GetValue().GetText() == "broken script");
			CHECK(cooker.GetCookCount(scriptPath) == 1);

			// Neither an unchanged file nor a touched one is validated again
			const AssetRefreshReport unchanged = source.Scan(registry);
			CHECK(unchanged.Diagnostics.empty());
			REQUIRE(SetModificationTime(project.GetPath(scriptPath), PastTime));
			const AssetRefreshReport touched = source.Scan(registry);
			CHECK(touched.Diagnostics.empty());
			CHECK(cooker.GetCookCount(scriptPath) == 1);

			project.WriteText(scriptPath, "return 1\n");
			const AssetRefreshReport fixed = source.Scan(registry);
			CHECK(fixed.Diagnostics.empty());
			CHECK(cooker.GetCookCount(scriptPath) == 2);
			CHECK(source.GetCookDiagnostics(player).empty());
		}

		TEST_CASE("ProjectDirectorySource: polling sees an edited .meta, orphans included")
		{
			// §6: polling watches every .meta file, orphans included. The scan reads no orphan, so polling watches one
			// by its size and modification time; a past time makes its rewrite of equal size a stat change on any
			// clock and timestamp granularity.
			TestProject project;
			project.WriteText("Assets/Data.bin", "data");
			project.WriteMeta("Assets/Data.bin", MakeMeta(AssetType::Other, DataHandle));
			project.WriteMeta("Assets/Old.lua", MakeMeta(AssetType::Script, PlayerHandle));
			REQUIRE(SetModificationTime(project.GetPath("Assets/Old.lua.meta"), PastTime));
			ProjectDirectorySource source(project.GetDirectory(), project.GetFileSystem(), ProjectAccess::ReadWrite);
			AssetRegistry registry;
			const AssetRefreshReport report = source.Scan(registry);
			CHECK(FindDiagnostics(report, "Assets/Old.lua.meta").size() == 1);
			CHECK_FALSE(source.PollForChanges(FullRoundBudget));

			SUBCASE("An edited .meta")
			{
				project.WriteMeta("Assets/Data.bin", MakeMeta(AssetType::Other, ShipBufferHandle));
				CHECK(source.PollForChanges(FullRoundBudget));
			}
			SUBCASE("An edited orphan .meta")
			{
				project.WriteMeta("Assets/Old.lua", MakeMeta(AssetType::Script, EnemyHandle));
				CHECK(source.PollForChanges(FullRoundBudget));
			}
		}

		TEST_CASE("ProjectDirectorySource: polling resumes a racily clean hash across calls")
		{
			// §6: polling continues a racily clean file's hash where the last call's budget ended. A budget of 0
			// checks one item per call, or hashes one chunk of a file, so a file of two chunks needs two calls; a hash
			// that started over at every call would never finish.
			constexpr size_t FileSize = Utils::DigestChunkSize + 1;
			TestProject project;
			project.WriteText("Assets/Big.bin", std::string(FileSize, 'a'));
			project.WriteMeta("Assets/Big.bin", MakeMeta(AssetType::Other, DataHandle));
			REQUIRE(SetModificationTime(project.GetPath("Assets/Big.bin"), FutureTime));
			ProjectDirectorySource source(project.GetDirectory(), project.GetFileSystem(), ProjectAccess::ReadWrite);
			AssetRegistry registry;
			const AssetRefreshReport report = source.Scan(registry);
			REQUIRE(report.Changes.size() == 1);
			// A full round without a change, which leaves the cursor at the first item again
			CHECK_FALSE(source.PollForChanges(FullRoundBudget));

			// An edit of equal size and modification time: the items in order are the directory Assets/, then
			// Big.bin and Big.bin.meta
			project.WriteText("Assets/Big.bin", std::string(FileSize, 'b'));
			REQUIRE(SetModificationTime(project.GetPath("Assets/Big.bin"), FutureTime));
			CHECK_FALSE(source.PollForChanges(0.0f)); // Assets/
			CHECK_FALSE(source.PollForChanges(0.0f)); // Big.bin: the first chunk
			CHECK(source.PollForChanges(0.0f));       // The second chunk: another digest
			// The cursor stays on the change until a scan takes it in
			CHECK(source.PollForChanges(FullRoundBudget));
			const AssetRefreshReport rescanned = source.Scan(registry);
			REQUIRE(rescanned.Changes.size() == 1);
			CHECK(rescanned.Changes[0].Kind == AssetChangeKind::Modified);
			CHECK_FALSE(source.PollForChanges(FullRoundBudget));
		}

		TEST_CASE("ProjectDirectorySource: a missing Assets/ scans as empty, and one that is no directory is an error")
		{
			// §2.2: a project without Assets/ has no assets and the scan writes nothing; once Assets/ appears, polling
			// sees it. A file in its place is one error on "Assets", and the records of the last scan go.
			TestProject project;
			ProjectDirectorySource source(project.GetDirectory(), project.GetFileSystem(), ProjectAccess::ReadWrite);
			AssetRegistry registry;
			const AssetRefreshReport empty = source.Scan(registry);
			CHECK(empty.Changes.empty());
			CHECK(empty.Diagnostics.empty());
			CHECK(registry.GetCount() == 0);
			CHECK_FALSE(project.Exists("Assets"));
			CHECK_FALSE(project.Exists(".onyx"));
			CHECK_FALSE(source.PollForChanges(FullRoundBudget));

			project.WriteText("Assets/Player.lua", "return 1\n");
			CHECK(source.PollForChanges(FullRoundBudget));
			const AssetRefreshReport added = source.Scan(registry);
			REQUIRE(added.Changes.size() == 1);
			CHECK(added.Changes[0].Kind == AssetChangeKind::Added);

			REQUIRE(FileSystem::RemoveAll(project.GetPath("Assets")).IsOk());
			project.WriteText("Assets", "not a directory");
			const AssetRefreshReport refused = source.Scan(registry);
			REQUIRE(refused.Diagnostics.size() == 1);
			CHECK(refused.Diagnostics[0].Severity == DiagnosticSeverity::Error);
			CHECK(refused.Diagnostics[0].Path == "Assets");
			REQUIRE(refused.Changes.size() == 1);
			CHECK(refused.Changes[0].Kind == AssetChangeKind::Removed);
			CHECK(registry.GetCount() == 0);
		}

		TEST_CASE("PakSource: built-ins come from the pak's Engine/ entries, and polling never reports a change")
		{
			// §9: the first scan registers every AssetRegistry.json entry as Added and later scans find nothing;
			// runtime bytes are each entry's Data, and a built-in environment or font is the pak's Engine/ entry
			Testing::TempDirectory directory;
			const std::string wallData = "Cooked/" + std::string(64, 'a') + ".oxtex";
			const std::string wallBytes = MakeCookedFile(AssetType::Texture, "packed texture");
			const std::array<AssetRegistryEntry, 2> entries = {
				AssetRegistryEntry{ .AssetType = AssetType::Script,
					.Data = "Assets/Scripts/Player.lua",
					.Handle = PlayerHandle,
					.Path = "Assets/Scripts/Player.lua" },
				AssetRegistryEntry{ .AssetType = AssetType::Texture,
					.Data = wallData,
					.Handle = WallHandle,
					.Path = "Assets/Textures/Wall.png",
					.Settings = GetDefaultImportSettings(AssetType::Texture) },
			};
			const std::string gamePath = JoinPath(directory.GetPath(), "Game.pak");
			WritePak(gamePath, WriteRegistryText(SerializeAssetRegistryDocument(entries)),
				{ { "Assets/Scripts/Player.lua", "return 1\n" }, { wallData, wallBytes },
					{ "Engine/Environments/Studio.oxenv", "the packed studio" },
					{ "Engine/Fonts/Roboto-Medium.ttf", "the packed font" } });
			Result<Scope<PakSource>> opened = OpenPakSource(gamePath);
			REQUIRE(opened.IsOk());
			PakSource& source = *opened.GetValue();
			CHECK(source.IsReadOnly());

			AssetRegistry registry;
			BuiltinAssets::Register(registry);
			const AssetRefreshReport first = source.Scan(registry);
			REQUIRE(first.Changes.size() == 2);
			CHECK(first.Changes[0].Handle == PlayerHandle);
			CHECK(first.Changes[0].Kind == AssetChangeKind::Added);
			CHECK(first.Changes[1].Handle == WallHandle);
			CHECK(first.Changes[1].Kind == AssetChangeKind::Added);
			CHECK(first.Diagnostics.empty());
			const AssetRefreshReport second = source.Scan(registry);
			CHECK(second.Changes.empty());
			CHECK(second.Diagnostics.empty());

			const std::vector<std::pair<AssetHandle, std::string>> served = { { PlayerHandle, "return 1\n" },
				{ WallHandle, wallBytes }, { BuiltinAssets::StudioEnvironment, "the packed studio" },
				{ BuiltinAssets::DefaultFont, "the packed font" } };
			for (const auto& [handle, bytes] : served)
			{
				CAPTURE(handle.ToString());
				const Result<Buffer> read = source.ReadRuntimeData(GetRecord(registry, handle), registry);
				REQUIRE(read.IsOk());
				CHECK(read.GetValue().GetText() == bytes);
			}
			const Result<Buffer> outdoor =
				source.ReadRuntimeData(GetRecord(registry, BuiltinAssets::OutdoorEnvironment), registry);
			REQUIRE_FALSE(outdoor.IsOk());
			CHECK(outdoor.GetError().Code == ErrorCode::NotFound);
			const Result<Buffer> cube = source.ReadRuntimeData(GetRecord(registry, BuiltinAssets::CubeMesh), registry);
			REQUIRE_FALSE(cube.IsOk());
			CHECK(cube.GetError().Code == ErrorCode::InvalidArgument);

			for (int poll = 0; poll < 3; ++poll)
				CHECK_FALSE(source.PollForChanges(FullRoundBudget));
			CHECK(source.GetCookDiagnostics(PlayerHandle).empty());
			CHECK(source.GetCookDiagnostics(WallHandle).empty());
		}

		TEST_CASE("PakSource: Create refuses a missing, malformed or too new registry and data that the pak lacks")
		{
			// §9: AssetRegistry.json is read strictly; a newer FormatVersion is VersionTooNew (a player startup
			// error), everything else ParseError, with its JSON Pointer where one applies
			Testing::TempDirectory directory;
			const AssetRegistryEntry script = { .AssetType = AssetType::Script,
				.Data = "Assets/Scripts/Player.lua",
				.Handle = PlayerHandle,
				.Path = "Assets/Scripts/Player.lua" };
			const JSON document = SerializeAssetRegistryDocument(std::span(&script, 1));
			const std::vector<std::pair<std::string, std::string>> playerFile = { { "Assets/Scripts/Player.lua",
				"return 1\n" } };

			const std::string missingPath = JoinPath(directory.GetPath(), "Missing.pak");
			WritePak(missingPath, {}, playerFile);
			const Result<Scope<PakSource>> missing = OpenPakSource(missingPath);
			REQUIRE_FALSE(missing.IsOk());
			CHECK(missing.GetError().Code == ErrorCode::ParseError);
			CHECK(missing.GetError().Message.find("AssetRegistry.json") != std::string::npos);

			const std::string malformedPath = JoinPath(directory.GetPath(), "Malformed.pak");
			WritePak(malformedPath, "{\"Assets\": [", playerFile);
			const Result<Scope<PakSource>> malformed = OpenPakSource(malformedPath);
			REQUIRE_FALSE(malformed.IsOk());
			CHECK(malformed.GetError().Code == ErrorCode::ParseError);

			JSON tooNewDocument = document;
			tooNewDocument["FormatVersion"] = 2;
			const std::string tooNewPath = JoinPath(directory.GetPath(), "TooNew.pak");
			WritePak(tooNewPath, WriteRegistryText(tooNewDocument), playerFile);
			const Result<Scope<PakSource>> tooNew = OpenPakSource(tooNewPath);
			REQUIRE_FALSE(tooNew.IsOk());
			CHECK(tooNew.GetError().Code == ErrorCode::VersionTooNew);

			const std::string noDataPath = JoinPath(directory.GetPath(), "NoData.pak");
			WritePak(noDataPath, WriteRegistryText(document), {});
			const Result<Scope<PakSource>> noData = OpenPakSource(noDataPath);
			REQUIRE_FALSE(noData.IsOk());
			CHECK(noData.GetError().Code == ErrorCode::ParseError);
			CHECK(noData.GetError().Pointer == "/Assets/0/Data");

			const std::string validPath = JoinPath(directory.GetPath(), "Valid.pak");
			WritePak(validPath, WriteRegistryText(document), playerFile);
			const Result<Scope<PakSource>> valid = OpenPakSource(validPath);
			CHECK(valid.IsOk());
		}
	}

}
