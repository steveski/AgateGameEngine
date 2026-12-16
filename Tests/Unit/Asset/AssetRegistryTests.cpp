#include "oxpch.h"

#include "Onyx/Asset/AssetDataSource.h"
#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetReference.h"
#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/SubAssets.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/VirtualFileSystem.h"
#include "Support/TempDirectory.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#ifdef OX_PLATFORM_WINDOWS
#include <windows.h>
#else
#include <unistd.h>
#endif

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace Onyx {

	namespace {

		constexpr AssetHandle ScriptHandle = AssetHandle(0x3f9a0c4e1b2d5e67);
		constexpr AssetHandle ShipHandle = AssetHandle(0x8f3a6c1e2b4d5f70);
		constexpr AssetHandle HullHandle = AssetHandle(0xae7b8d32da1f0fff);

		std::span<const std::byte> AsBytes(std::string_view text)
		{
			return std::as_bytes(std::span<const char>(text.data(), text.size()));
		}

		// A project directory for one case: files by project path, scans through a new ProjectDirectorySource, and
		// a fixed edit-time generator for the handles that scans create
		class TestProject
		{
		public:
			TestProject() { UUIDGenerator::InitializeEditTime(Random(20261215).GetState()); }

			std::string GetPath(std::string_view path) const { return JoinPath(m_Directory.GetPath(), path); }

			void WriteText(std::string_view path, std::string_view text) const
			{
				const size_t slash = path.rfind('/');
				if (slash != std::string_view::npos)
					REQUIRE(FileSystem::CreateDirectories(GetPath(path.substr(0, slash))).IsOk());
				REQUIRE(FileSystem::WriteFileAtomic(GetPath(path), AsBytes(text)).IsOk());
			}

			std::string ReadText(std::string_view path) const
			{
				const Result<Buffer> bytes = FileSystem::ReadFile(GetPath(path));
				REQUIRE(bytes.IsOk());
				return std::string(bytes.GetValue().GetText());
			}

			bool Exists(std::string_view path) const { return FileSystem::Exists(GetPath(path)); }

			// The project paths of the files in directory, .meta files excluded, spelled as the file system lists them
			std::vector<std::string> ListFiles(std::string_view directory) const
			{
				const Result<std::vector<DirectoryEntry>> entries =
					FileSystem::ListDirectory(GetPath(directory), false);
				REQUIRE(entries.IsOk());
				std::vector<std::string> paths;
				for (const DirectoryEntry& entry : entries.GetValue())
				{
					if (entry.Type == FileType::File && !entry.Path.ends_with(".meta"))
						paths.push_back(std::string(directory) + "/" + entry.Path);
				}
				return paths;
			}

			// Every entry below the project as "<path> <size> <modification time>" lines, in path order
			std::vector<std::string> ListEntries() const
			{
				const Result<std::vector<DirectoryEntry>> entries =
					FileSystem::ListDirectory(m_Directory.GetPath(), true);
				REQUIRE(entries.IsOk());
				std::vector<std::string> lines;
				for (const DirectoryEntry& entry : entries.GetValue())
					lines.push_back(
						entry.Path + " " + std::to_string(entry.Size) + " " + std::to_string(entry.ModificationTime));
				return lines;
			}

			AssetRefreshReport Scan(AssetRegistry& registry, ProjectAccess access) const
			{
				ProjectDirectorySource source(m_Directory.GetPath(), m_FileSystem, access);
				return source.Scan(registry);
			}
		private:
			Testing::TempDirectory m_Directory;
			VirtualFileSystem m_FileSystem;
		};

		// The canonical .meta text of type with handle, default settings and subAssets
		std::string MakeMetaText(AssetType type, AssetHandle handle, std::vector<SubAssetRecord> subAssets = {})
		{
			const AssetMeta meta = { .AssetType = type,
				.Handle = handle,
				.Importer = GetDefaultImportSettings(type),
				.SubAssets = std::move(subAssets) };
			Result<std::string> text = WriteJSON(SerializeAssetMeta(meta));
			REQUIRE(text.IsOk());
			return std::move(text).GetValue();
		}

		AssetMeta ReadMeta(const TestProject& project, std::string_view path)
		{
			Result<JSON> document = ParseJSON(project.ReadText(path), { .SourceName = std::string(path) });
			REQUIRE(document.IsOk());
			Result<AssetMeta> meta = DeserializeAssetMeta(document.GetValue(), path);
			if (!meta.IsOk())
				FAIL(meta.GetError().ToString());
			return std::move(meta).GetValue();
		}

		// The first diagnostic of severity about path; nullptr when there is none
		const AssetDiagnostic* FindDiagnostic(
			const AssetRefreshReport& report, DiagnosticSeverity severity, std::string_view path)
		{
			const auto found = std::ranges::find_if(report.Diagnostics, [&](const AssetDiagnostic& diagnostic) {
				return diagnostic.Severity == severity && diagnostic.Path == path;
			});
			return found == report.Diagnostics.end() ? nullptr : &*found;
		}

		// The number of diagnostics of severity about path; never throws, so a CHECK may call it
		size_t CountDiagnostics(const AssetRefreshReport& report, DiagnosticSeverity severity, std::string_view path)
		{
			return static_cast<size_t>(
				std::ranges::count_if(report.Diagnostics, [&](const AssetDiagnostic& diagnostic) {
					return diagnostic.Severity == severity && diagnostic.Path == path;
				}));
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

		// Creates link, a symbolic link to the absolute path target (a directory when isDirectory), which only tests
		// create; Windows needs developer mode for it, as the Platform tests do
		bool CreateLink(const std::string& target, const std::string& link, [[maybe_unused]] bool isDirectory)
		{
#ifdef OX_PLATFORM_WINDOWS
			DWORD flags = SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE;
			if (isDirectory)
				flags |= SYMBOLIC_LINK_FLAG_DIRECTORY;
			return ::CreateSymbolicLinkW(ToWidePath(link).c_str(), ToWidePath(target).c_str(), flags) != FALSE;
#else
			return ::symlink(target.c_str(), link.c_str()) == 0;
#endif
		}

		AssetMetadata MakeScriptMetadata(AssetHandle handle, std::string path)
		{
			return AssetMetadata{ .Handle = handle, .Type = AssetType::Script, .Path = std::move(path) };
		}

		AssetMetadata MakeTextureMetadata(AssetHandle handle, std::string path)
		{
			return AssetMetadata{ .Handle = handle,
				.Type = AssetType::Texture,
				.Path = std::move(path),
				.Settings = GetDefaultImportSettings(AssetType::Texture) };
		}

		AssetMetadata MakeModelMetadata(AssetHandle handle, std::string path)
		{
			return AssetMetadata{ .Handle = handle,
				.Type = AssetType::Model,
				.Path = std::move(path),
				.Settings = GetDefaultImportSettings(AssetType::Model) };
		}

		// A sub-asset of the model Assets/Models/Ship.glb, registered as ShipHandle
		AssetMetadata MakeShipSubAsset(AssetHandle handle, AssetType kind, uint32_t index, std::string name)
		{
			return AssetMetadata{ .Handle = handle,
				.Type = kind,
				.Path = "Assets/Models/Ship.glb",
				.Parent = ShipHandle,
				.SubAssetIndex = index,
				.Name = std::move(name) };
		}

		void RequireOk(const Result<void>& result)
		{
			if (!result.IsOk())
				FAIL(result.GetError().ToString());
		}

		// Each record as its Path, a sub-asset's as "<Path>/<Kind>/#<Index>"; never throws, so a CHECK may call it
		std::vector<std::string> DescribeRecords(const std::vector<const AssetMetadata*>& records)
		{
			std::vector<std::string> descriptions;
			for (const AssetMetadata* record : records)
			{
				if (record->Parent.IsValid())
				{
					descriptions.push_back(record->Path + "/" + std::string(GetAssetTypeName(record->Type)) + "/#"
						+ std::to_string(record->SubAssetIndex));
				}
				else
					descriptions.push_back(record->Path);
			}
			return descriptions;
		}

		// A registry change that must fail, and the code it fails with
		struct RefusedChange
		{
			AssetMetadata Metadata = {};
			ErrorCode Code = ErrorCode::InvalidArgument;
		};

		// The entries of an AssetRegistry.json for the round trip, deliberately not in document order
		std::vector<AssetRegistryEntry> MakeRegistryEntries()
		{
			const std::string cooked = "Cooked/" + std::string(64, 'a');
			return {
				{ .AssetType = AssetType::Script,
					.Data = "Assets/Scripts/Player.lua",
					.Handle = ScriptHandle,
					.Path = "Assets/Scripts/Player.lua" },
				{ .AssetType = AssetType::Model,
					.Data = cooked + ".oxmodel",
					.Handle = ShipHandle,
					.Path = "Assets/Models/Ship.glb",
					.Settings = ModelImportSettings{ .Scale = 2.0f } },
				{ .AssetType = AssetType::Mesh,
					.Data = cooked + ".oxmesh",
					.Handle = HullHandle,
					.Index = 0,
					.Name = "Hull",
					.Parent = ShipHandle,
					.Path = "Assets/Models/Ship.glb" },
				{ .AssetType = AssetType::Material,
					.Data = cooked + ".oxmat",
					.Handle = AssetHandle(0xbe8d73ba35f9fef5),
					.Index = 0,
					.Name = "Wood",
					.Parent = ShipHandle,
					.Path = "Assets/Models/Ship.glb" },
				{ .AssetType = AssetType::Texture,
					.Data = cooked + ".oxtex",
					.Handle = AssetHandle(0x10003),
					.Path = "Assets/Textures/Wall.png",
					.Settings = TextureImportSettings{ .ColorSpace = TextureColorSpace::Linear } },
				{ .AssetType = AssetType::AudioClip,
					.Data = cooked + ".oxclip",
					.Handle = AssetHandle(0x10004),
					.Path = "Assets/Audio/Theme.ogg",
					.Settings = AudioClipImportSettings{ .Stream = true } },
			};
		}

	}

	TEST_SUITE("Asset")
	{
		TEST_CASE("AssetRegistry: a scan writes missing .meta files")
		{
			TestProject project;
			project.WriteText("Assets/Scripts/Player.lua", "print(\"Hello\")\n");
			project.WriteText("Assets/Scripts/.Player.lua.swp", "editor state");
			AssetRegistry registry;
			const AssetRefreshReport report = project.Scan(registry, ProjectAccess::ReadWrite);

			REQUIRE(project.Exists("Assets/Scripts/Player.lua.meta"));
			const AssetMeta meta = ReadMeta(project, "Assets/Scripts/Player.lua.meta");
			CHECK(meta.AssetType == AssetType::Script);
			CHECK(meta.Handle.GetValue() >= AssetHandle::FirstGenerated);
			CHECK(std::holds_alternative<std::monostate>(meta.Importer));
			CHECK(meta.SubAssets.empty());
			CHECK(registry.FindByPath("Assets/Scripts/Player.lua") == meta.Handle);
			REQUIRE(report.Changes.size() == 1);
			CHECK(report.Changes[0].Handle == meta.Handle);
			CHECK(report.Changes[0].Kind == AssetChangeKind::Added);
			CHECK(report.Changes[0].Path == "Assets/Scripts/Player.lua");

			// Dot files need no .meta, and a second scan keeps the written one byte for byte
			CHECK_FALSE(project.Exists("Assets/Scripts/.Player.lua.swp.meta"));
			const std::string written = project.ReadText("Assets/Scripts/Player.lua.meta");
			AssetRegistry rescanned;
			const AssetRefreshReport second = project.Scan(rescanned, ProjectAccess::ReadWrite);
			CHECK(second.Diagnostics.empty());
			CHECK(rescanned.FindByPath("Assets/Scripts/Player.lua") == meta.Handle);
			const std::string rewritten = project.ReadText("Assets/Scripts/Player.lua.meta");
			CHECK(rewritten == written);
		}

		TEST_CASE("AssetRegistry: an orphan .meta warns and survives")
		{
			TestProject project;
			const std::string orphan = MakeMetaText(AssetType::Texture, ScriptHandle);
			project.WriteText("Assets/Textures/Old.png.meta", orphan);
			AssetRegistry registry;
			const AssetRefreshReport report = project.Scan(registry, ProjectAccess::ReadWrite);

			const AssetDiagnostic* warning =
				FindDiagnostic(report, DiagnosticSeverity::Warning, "Assets/Textures/Old.png.meta");
			REQUIRE(warning != nullptr);
			CHECK_FALSE(warning->Message.empty());
			CHECK(registry.Find(ScriptHandle) == nullptr);
			const std::string after = project.ReadText("Assets/Textures/Old.png.meta");
			CHECK(after == orphan);
		}

		TEST_CASE("AssetRegistry: a duplicate handle stays with the byte-smaller path and re-keys the other and its "
				  "sub-assets")
		{
			TestProject project;
			project.WriteText("Assets/B.lua", "return 2\n");
			project.WriteText("Assets/B.lua.meta", MakeMetaText(AssetType::Script, ScriptHandle));
			project.WriteText("Assets/A.lua", "return 1\n");
			project.WriteText("Assets/A.lua.meta", MakeMetaText(AssetType::Script, ScriptHandle));

			// A copied model and .meta: the copy's sub-assets must not keep the original's handles either
			const std::vector<SubAssetRecord> subAssets = {
				{ .Handle = HullHandle, .Kind = AssetType::Mesh, .Index = 0, .Name = "Hull" },
			};
			project.WriteText("Assets/Models/Ship.glb", "glTF");
			project.WriteText("Assets/Models/Ship.glb.meta", MakeMetaText(AssetType::Model, ShipHandle, subAssets));
			project.WriteText("Assets/Models/Ship Copy.glb", "glTF");
			project.WriteText(
				"Assets/Models/Ship Copy.glb.meta", MakeMetaText(AssetType::Model, ShipHandle, subAssets));

			// The player, which writes nothing, keeps the byte-smaller path and reports the other as an error
			AssetRegistry player;
			const AssetRefreshReport playerReport = project.Scan(player, ProjectAccess::ReadOnly);
			CHECK(player.FindByPath("Assets/A.lua") == ScriptHandle);
			CHECK(player.FindByPath("Assets/B.lua") == AssetHandle());
			CHECK(FindDiagnostic(playerReport, DiagnosticSeverity::Error, "Assets/B.lua.meta") != nullptr);

			AssetRegistry registry;
			const AssetRefreshReport report = project.Scan(registry, ProjectAccess::ReadWrite);
			CHECK(registry.FindByPath("Assets/A.lua") == ScriptHandle);
			const AssetHandle rekeyed = registry.FindByPath("Assets/B.lua");
			CHECK(rekeyed.GetValue() >= AssetHandle::FirstGenerated);
			CHECK(rekeyed != ScriptHandle);
			const AssetMeta rekeyedMeta = ReadMeta(project, "Assets/B.lua.meta");
			CHECK(rekeyedMeta.Handle == rekeyed);
			const AssetDiagnostic* warning = FindDiagnostic(report, DiagnosticSeverity::Warning, "Assets/B.lua.meta");
			REQUIRE(warning != nullptr);
			CHECK(warning->Message.find("Assets/A.lua") != std::string::npos);

			// "Ship Copy.glb" sorts before "Ship.glb" (' ' < '.'), so the copy keeps the handles
			CHECK(registry.FindByPath("Assets/Models/Ship Copy.glb") == ShipHandle);
			CHECK(registry.FindSubAsset(ShipHandle, AssetType::Mesh, 0) == HullHandle);
			const AssetHandle original = registry.FindByPath("Assets/Models/Ship.glb");
			CHECK(original != ShipHandle);
			const AssetHandle regenerated = ComputeSubAssetHandle(original, AssetType::Mesh, "Hull", 0);
			CHECK(registry.FindSubAsset(original, AssetType::Mesh, 0) == regenerated);
			const AssetMeta originalMeta = ReadMeta(project, "Assets/Models/Ship.glb.meta");
			CHECK(originalMeta.Handle == original);
			REQUIRE(originalMeta.SubAssets.size() == 1);
			CHECK(originalMeta.SubAssets[0].Handle == regenerated);
		}

		TEST_CASE("AssetRegistry: a corrupt .meta is never overwritten")
		{
			TestProject project;
			const std::string corrupt = "{\"AssetType\": \"Script\", \"Handle\": ";
			const std::string tooNew = "{\"AssetType\": \"Script\", \"FormatVersion\": 2, \"Handle\": "
									   "\"3f9a0c4e1b2d5e67\", \"Importer\": {}, \"SubAssets\": [], \"Type\": "
									   "\"AssetMeta\"}\n";
			// Only a Model has sub-assets (§2.1), so a Texture .meta that lists one cannot be read either
			const std::string textureWithSubAssets = MakeMetaText(AssetType::Texture, ShipHandle,
				{ SubAssetRecord{ .Handle = HullHandle, .Kind = AssetType::Mesh, .Index = 0, .Name = "Hull" } });
			project.WriteText("Assets/A.lua", "return 1\n");
			project.WriteText("Assets/A.lua.meta", corrupt);
			project.WriteText("Assets/B.lua", "return 2\n");
			project.WriteText("Assets/B.lua.meta", tooNew);
			project.WriteText("Assets/C.png", "png bytes");
			project.WriteText("Assets/C.png.meta", textureWithSubAssets);
			AssetRegistry registry;
			const AssetRefreshReport report = project.Scan(registry, ProjectAccess::ReadWrite);

			const AssetDiagnostic* corruptError =
				FindDiagnostic(report, DiagnosticSeverity::Error, "Assets/A.lua.meta");
			REQUIRE(corruptError != nullptr);
			CHECK(FindDiagnostic(report, DiagnosticSeverity::Error, "Assets/B.lua.meta") != nullptr);
			CHECK(registry.FindByPath("Assets/A.lua") == AssetHandle());
			CHECK(registry.FindByPath("Assets/B.lua") == AssetHandle());
			const std::string corruptAfter = project.ReadText("Assets/A.lua.meta");
			const std::string tooNewAfter = project.ReadText("Assets/B.lua.meta");
			CHECK(corruptAfter == corrupt);
			CHECK(tooNewAfter == tooNew);

			// The texture's .meta: one Error at its table, nothing registered, and its bytes as they were
			const AssetDiagnostic* subAssetsError =
				FindDiagnostic(report, DiagnosticSeverity::Error, "Assets/C.png.meta");
			REQUIRE(subAssetsError != nullptr);
			CHECK(subAssetsError->Pointer == "/SubAssets/0");
			CHECK(subAssetsError->Message.find("only a Model has sub-assets") != std::string::npos);
			CHECK(CountDiagnostics(report, DiagnosticSeverity::Error, "Assets/C.png.meta") == 1);
			CHECK(CountDiagnostics(report, DiagnosticSeverity::Warning, "Assets/C.png.meta") == 0);
			CHECK(registry.FindByPath("Assets/C.png") == AssetHandle());
			CHECK(registry.Find(ShipHandle) == nullptr);
			CHECK(registry.Find(HullHandle) == nullptr);
			const std::string textureAfter = project.ReadText("Assets/C.png.meta");
			CHECK(textureAfter == textureWithSubAssets);
		}

		TEST_CASE("AssetRegistry: an extension change keeps the handle")
		{
			// A texture renamed to .lua with its .meta: the editor rewrites the .meta as a Script, handle kept
			TestProject project;
			project.WriteText("Assets/Logic.lua", "return 1\n");
			project.WriteText("Assets/Logic.lua.meta", MakeMetaText(AssetType::Texture, ScriptHandle));
			AssetRegistry registry;
			const AssetRefreshReport report = project.Scan(registry, ProjectAccess::ReadWrite);

			CHECK(FindDiagnostic(report, DiagnosticSeverity::Warning, "Assets/Logic.lua.meta") != nullptr);
			const AssetMetadata* metadata = registry.Find(ScriptHandle);
			REQUIRE(metadata != nullptr);
			CHECK(metadata->Type == AssetType::Script);
			CHECK(metadata->Path == "Assets/Logic.lua");
			const AssetMeta rewritten = ReadMeta(project, "Assets/Logic.lua.meta");
			CHECK(rewritten.AssetType == AssetType::Script);
			CHECK(rewritten.Handle == ScriptHandle);
			CHECK(std::holds_alternative<std::monostate>(rewritten.Importer));
		}

		TEST_CASE(
			"AssetRegistry: collisions under ProjectPathSet folding (Assets/A.lua vs assets/a.LUA, accented names "
			"that differ only in case) are rejected")
		{
			SUBCASE("Add rejects a folded spelling of a registered path")
			{
				AssetRegistry registry;
				REQUIRE(registry.Add(MakeScriptMetadata(AssetHandle(0x10001), "Assets/A.lua")).IsOk());
				REQUIRE(registry.Add(MakeScriptMetadata(AssetHandle(0x10002), "Assets/Château.lua")).IsOk());
				REQUIRE(registry.Add(MakeTextureMetadata(AssetHandle(0x10003), "Assets/Textures/A.png")).IsOk());

				const Result<void> folded = registry.Add(MakeScriptMetadata(AssetHandle(0x10004), "Assets/a.LUA"));
				REQUIRE_FALSE(folded.IsOk());
				CHECK(folded.GetError().Code == ErrorCode::Conflict);
				CHECK(folded.GetError().Message.find("Assets/A.lua") != std::string::npos);
				CHECK(folded.GetError().Message.find("Assets/a.LUA") != std::string::npos);

				// The lower-case root folds onto Assets/ too, Latin-1 letters fold, and so do directories
				CHECK_FALSE(registry.Add(MakeScriptMetadata(AssetHandle(0x10005), "assets/a.LUA")).IsOk());
				const Result<void> latin = registry.Add(MakeScriptMetadata(AssetHandle(0x10006), "Assets/CHÂTEAU.lua"));
				REQUIRE_FALSE(latin.IsOk());
				CHECK(latin.GetError().Code == ErrorCode::Conflict);
				const Result<void> directory =
					registry.Add(MakeTextureMetadata(AssetHandle(0x10007), "Assets/textures/B.png"));
				REQUIRE_FALSE(directory.IsOk());
				CHECK(directory.GetError().Code == ErrorCode::Conflict);

				// A failed Add changes nothing; equivalent spellings are offered as hints
				CHECK(registry.GetCount() == 3);
				CHECK(registry.FindEquivalentPath("Assets/a.LUA") == "Assets/A.lua");
				CHECK(registry.FindEquivalentPath("Assets/château.lua") == "Assets/Château.lua");
			}
			SUBCASE("A scan rejects the byte-larger spelling, or registers the one file of a folding file system")
			{
				// The scan checks whatever the file system holds, so the subcase never skips: a case-sensitive file
				// system keeps both spellings of a pair, a folding one (Windows, macOS) keeps one file
				TestProject project;
				project.WriteText("Assets/A.lua", "return 1\n");
				project.WriteText("Assets/a.LUA", "return 2\n");
				project.WriteText("Assets/CHÂTEAU.lua", "return 3\n");
				project.WriteText("Assets/Château.lua", "return 4\n");
				const std::vector<std::string> files = project.ListFiles("Assets");
				AssetRegistry registry;
				const AssetRefreshReport report = project.Scan(registry, ProjectAccess::ReadWrite);

				// Each pair as (byte-smaller, byte-larger): 'A' < 'a' and "CH" < "Ch"
				const std::vector<std::pair<std::string, std::string>> pairs = {
					{ "Assets/A.lua", "Assets/a.LUA" },
					{ "Assets/CHÂTEAU.lua", "Assets/Château.lua" },
				};
				for (const auto& [smaller, larger] : pairs)
				{
					CAPTURE(larger);
					const bool hasSmaller = std::ranges::find(files, smaller) != files.end();
					const bool hasLarger = std::ranges::find(files, larger) != files.end();
					if (hasSmaller && hasLarger)
					{
						CHECK(registry.FindByPath(smaller).IsValid());
						CHECK_FALSE(registry.FindByPath(larger).IsValid());
						CHECK(FindDiagnostic(report, DiagnosticSeverity::Error, larger) != nullptr);
						CHECK(FindDiagnostic(report, DiagnosticSeverity::Error, smaller) == nullptr);
					}
					else
					{
						// One file under one of the two spellings: it registers, and nothing collides
						REQUIRE(hasSmaller != hasLarger);
						CHECK(registry.FindByPath(hasSmaller ? smaller : larger).IsValid());
						CHECK(FindDiagnostic(report, DiagnosticSeverity::Error, smaller) == nullptr);
						CHECK(FindDiagnostic(report, DiagnosticSeverity::Error, larger) == nullptr);
					}
				}
			}
		}

		TEST_CASE("AssetRegistry: a read-only scan writes nothing")
		{
			TestProject project;
			project.WriteText("Assets/Player.lua", "return 1\n");
			project.WriteText("Assets/Logic.lua", "return 2\n");
			project.WriteText("Assets/Logic.lua.meta", MakeMetaText(AssetType::Texture, ScriptHandle));
			project.WriteText("Assets/Models/Ship.glb", "glTF");
			project.WriteText("Assets/Models/Ship.glb.meta", MakeMetaText(AssetType::Model, ShipHandle));
			const std::vector<std::string> before = project.ListEntries();

			AssetRegistry registry;
			const AssetRefreshReport report = project.Scan(registry, ProjectAccess::ReadOnly);
			const std::vector<std::string> after = project.ListEntries();
			CHECK(after == before);
			CHECK_FALSE(project.Exists(".onyx"));

			// A file without .meta is skipped with a warning, a type mismatch is an error, the rest registers
			CHECK(registry.FindByPath("Assets/Player.lua") == AssetHandle());
			CHECK(FindDiagnostic(report, DiagnosticSeverity::Warning, "Assets/Player.lua") != nullptr);
			CHECK(registry.FindByPath("Assets/Logic.lua") == AssetHandle());
			CHECK(FindDiagnostic(report, DiagnosticSeverity::Error, "Assets/Logic.lua.meta") != nullptr);
			CHECK(registry.FindByPath("Assets/Models/Ship.glb") == ShipHandle);
		}

		TEST_CASE("AssetRegistry: an .mp3 registers as Other with a warning")
		{
			// v1 has no MP3 decoder (Arch D42), so a project scan registers the file without an importer and says why
			TestProject project;
			project.WriteText("Assets/Audio/Theme.mp3", "ID3: the extension decides, not the bytes");
			AssetRegistry registry;
			const AssetRefreshReport report = project.Scan(registry, ProjectAccess::ReadWrite);

			const AssetMetadata* metadata = registry.Find(registry.FindByPath("Assets/Audio/Theme.mp3"));
			REQUIRE(metadata != nullptr);
			CHECK(metadata->Type == AssetType::Other);
			const AssetDiagnostic* warning =
				FindDiagnostic(report, DiagnosticSeverity::Warning, "Assets/Audio/Theme.mp3");
			REQUIRE(warning != nullptr);
			CHECK(warning->Message.find(".ogg") != std::string::npos);
		}

		TEST_CASE("AssetRegistry: a link or an invalid name under Assets/ is skipped with a warning")
		{
			// §2.2: a link under Assets/, to a file or a directory, and a name that fails ValidateProjectPath (a name
			// ending in '.', a device name with an extension) are neither followed nor registered and get no .meta.
			// One warning names each, in the editor (ReadWrite, first, so that Player.lua gets its .meta) and in the
			// player (ReadOnly).
			TestProject project;
			project.WriteText("Assets/Scripts/Player.lua", "return 1\n");
			project.WriteText("Assets/Scripts/Notes.", "return 2\n");
			project.WriteText("Assets/Scripts/Aux.lua", "return 3\n");
			REQUIRE(
				CreateLink(project.GetPath("Assets/Scripts/Player.lua"), project.GetPath("Assets/Linked.lua"), false));
			REQUIRE(CreateLink(project.GetPath("Assets/Scripts"), project.GetPath("Assets/LinkedScripts"), true));
			constexpr std::array<std::string_view, 4> SkippedPaths = { "Assets/Linked.lua", "Assets/LinkedScripts",
				"Assets/Scripts/Aux.lua", "Assets/Scripts/Notes." };

			for (const ProjectAccess access : { ProjectAccess::ReadWrite, ProjectAccess::ReadOnly })
			{
				CAPTURE(access == ProjectAccess::ReadWrite);
				AssetRegistry registry;
				const AssetRefreshReport report = project.Scan(registry, access);
				CHECK(registry.FindByPath("Assets/Scripts/Player.lua") != AssetHandle());
				for (const std::string_view path : SkippedPaths)
				{
					CAPTURE(path);
					CHECK(registry.FindByPath(path) == AssetHandle());
					CHECK(CountDiagnostics(report, DiagnosticSeverity::Warning, path) == 1);
					CHECK_FALSE(project.Exists(std::string(path) + ".meta"));
				}

				// The directory link is not followed: nothing below it is registered or reported
				CHECK(registry.FindByPath("Assets/LinkedScripts/Player.lua") == AssetHandle());
				const bool isBelowLink = std::ranges::any_of(report.Diagnostics, [](const AssetDiagnostic& diagnostic) {
					return diagnostic.Path.starts_with("Assets/LinkedScripts/");
				});
				CHECK_FALSE(isBelowLink);
			}
		}

		TEST_CASE(
			"AssetRegistry: Add rejects a null handle, None, a path outside Assets/ and Builtin/ and a registered "
			"handle")
		{
			AssetRegistry registry;
			RequireOk(registry.Add(MakeScriptMetadata(ScriptHandle, "Assets/Scripts/Player.lua")));
			RequireOk(registry.Add(MakeModelMetadata(ShipHandle, "Assets/Models/Ship.glb")));
			RequireOk(registry.Add(MakeShipSubAsset(HullHandle, AssetType::Mesh, 0, "Hull")));
			constexpr AssetHandle NewHandle = AssetHandle(0x10001);

			AssetMetadata noType = MakeScriptMetadata(NewHandle, "Assets/Scripts/Enemy.lua");
			noType.Type = AssetType::None;
			AssetMetadata unknownParent = MakeShipSubAsset(NewHandle, AssetType::Mesh, 1, "Mast");
			unknownParent.Parent = AssetHandle(0x99999);
			AssetMetadata subAssetParent = MakeShipSubAsset(NewHandle, AssetType::Mesh, 1, "Mast");
			subAssetParent.Parent = HullHandle;
			AssetMetadata otherPath = MakeShipSubAsset(NewHandle, AssetType::Mesh, 1, "Mast");
			otherPath.Path = "Assets/Models/Boat.glb";
			const std::vector<RefusedChange> refused = {
				// The handle, the type and the path on their own
				{ .Metadata = MakeScriptMetadata(AssetHandle(), "Assets/Scripts/Enemy.lua") },
				{ .Metadata = noType },
				{ .Metadata = MakeScriptMetadata(NewHandle, "") },
				{ .Metadata = MakeScriptMetadata(NewHandle, "Scripts/Enemy.lua") },
				{ .Metadata = MakeScriptMetadata(NewHandle, "Engine/Scripts/Enemy.lua") },
				{ .Metadata = MakeScriptMetadata(NewHandle, "Assets") },
				{ .Metadata = MakeScriptMetadata(NewHandle, "Assets/../Enemy.lua") },
				{ .Metadata = MakeScriptMetadata(NewHandle, "/Assets/Enemy.lua") },
				{ .Metadata = MakeScriptMetadata(NewHandle, "Assets\\Enemy.lua") },
				{ .Metadata = MakeScriptMetadata(NewHandle, "Assets/Scripts/Enemy.lua/") },
				// A sub-asset of an unknown parent, of a sub-asset, under another path or of a kind no sub-asset has
				{ .Metadata = unknownParent },
				{ .Metadata = subAssetParent },
				{ .Metadata = otherPath },
				{ .Metadata = MakeShipSubAsset(NewHandle, AssetType::Script, 1, "Logic") },
				// Registered handles, a registered (Parent, Kind, Index) and a registered path
				{ .Metadata = MakeScriptMetadata(ScriptHandle, "Assets/Scripts/Enemy.lua"),
					.Code = ErrorCode::Conflict },
				{ .Metadata = MakeScriptMetadata(HullHandle, "Assets/Scripts/Enemy.lua"), .Code = ErrorCode::Conflict },
				{ .Metadata = MakeShipSubAsset(NewHandle, AssetType::Mesh, 0, "Keel"), .Code = ErrorCode::Conflict },
				{ .Metadata = MakeScriptMetadata(NewHandle, "Assets/Scripts/Player.lua"), .Code = ErrorCode::Conflict },
				// A file is no directory, and no file lies below another, so a sub-asset path names one file
				{ .Metadata = MakeScriptMetadata(NewHandle, "Assets/Scripts"), .Code = ErrorCode::Conflict },
				{ .Metadata = MakeScriptMetadata(NewHandle, "Assets/Models/Ship.glb/Mesh/Hull"),
					.Code = ErrorCode::Conflict },
			};
			for (const RefusedChange& change : refused)
			{
				CAPTURE(change.Metadata.Path);
				CAPTURE(change.Metadata.Handle.ToString());
				const Result<void> added = registry.Add(change.Metadata);
				REQUIRE_FALSE(added.IsOk());
				CHECK(added.GetError().Code == change.Code);
				CHECK_FALSE(added.GetError().Message.empty());
				CHECK_FALSE(added.GetError().Hint.empty());
			}

			// A failed Add changes nothing
			CHECK(registry.GetCount() == 3);
			CHECK(registry.Find(NewHandle) == nullptr);
			CHECK(registry.FindSubAsset(ShipHandle, AssetType::Mesh, 0) == HullHandle);
			CHECK(registry.FindSubAsset(ShipHandle, AssetType::Mesh, 1) == AssetHandle());
			CHECK(registry.FindByPath("Assets/Scripts/Player.lua") == ScriptHandle);

			// A registered handle's message names both paths
			const Result<void> taken = registry.Add(MakeScriptMetadata(ScriptHandle, "Assets/Scripts/Enemy.lua"));
			REQUIRE_FALSE(taken.IsOk());
			CHECK(taken.GetError().Message.find("Assets/Scripts/Player.lua") != std::string::npos);
			CHECK(taken.GetError().Message.find("Assets/Scripts/Enemy.lua") != std::string::npos);

			// Built-ins register under Builtin/, and an index is unique per kind only
			RequireOk(registry.Add(AssetMetadata{
				.Handle = AssetHandle(0x01), .Type = AssetType::Mesh, .Path = "Builtin/Meshes/Cube", .Name = "Cube" }));
			RequireOk(registry.Add(MakeShipSubAsset(NewHandle, AssetType::Material, 0, "Hull")));
			CHECK(registry.FindByPath("Builtin/Meshes/Cube") == AssetHandle(0x01));
			CHECK(registry.FindSubAsset(ShipHandle, AssetType::Material, 0) == NewHandle);
			CHECK(registry.GetCount() == 5);
		}

		TEST_CASE("AssetRegistry: Replace re-checks against the other records, and a file's sub-assets follow it")
		{
			AssetRegistry registry;
			RequireOk(registry.Add(MakeScriptMetadata(ScriptHandle, "Assets/Scripts/Player.lua")));
			RequireOk(registry.Add(MakeModelMetadata(ShipHandle, "Assets/Models/Ship.glb")));
			RequireOk(registry.Add(MakeShipSubAsset(HullHandle, AssetType::Mesh, 0, "Hull")));
			RequireOk(registry.Add(MakeShipSubAsset(AssetHandle(0x10001), AssetType::Mesh, 1, "Mast")));

			// Refused: an unknown handle, a new parent, another file's path or its folded spelling, a taken index
			AssetMetadata noParent = MakeShipSubAsset(HullHandle, AssetType::Mesh, 0, "Hull");
			noParent.Parent = AssetHandle();
			noParent.Path = "Assets/Models/Hull.glb";
			const std::vector<RefusedChange> refused = {
				{ .Metadata = MakeScriptMetadata(AssetHandle(0x20000), "Assets/Scripts/Enemy.lua"),
					.Code = ErrorCode::NotFound },
				{ .Metadata = noParent },
				{ .Metadata = MakeShipSubAsset(HullHandle, AssetType::Script, 0, "Hull") },
				{ .Metadata = MakeModelMetadata(ShipHandle, "Assets/Scripts/Player.lua"), .Code = ErrorCode::Conflict },
				{ .Metadata = MakeModelMetadata(ShipHandle, "Assets/scripts/player.lua"), .Code = ErrorCode::Conflict },
				{ .Metadata = MakeModelMetadata(ShipHandle, "Assets/Scripts/Player.lua/Ship.glb"),
					.Code = ErrorCode::Conflict },
				{ .Metadata = MakeModelMetadata(ShipHandle, "Other/Ship.glb") },
				{ .Metadata = MakeShipSubAsset(HullHandle, AssetType::Mesh, 1, "Hull"), .Code = ErrorCode::Conflict },
			};
			for (const RefusedChange& change : refused)
			{
				CAPTURE(change.Metadata.Path);
				CAPTURE(change.Metadata.Handle.ToString());
				const Result<void> replaced = registry.Replace(change.Metadata);
				REQUIRE_FALSE(replaced.IsOk());
				CHECK(replaced.GetError().Code == change.Code);
				CHECK_FALSE(replaced.GetError().Hint.empty());
			}

			// A failed Replace changes nothing
			CHECK(registry.GetCount() == 4);
			CHECK(registry.FindByPath("Assets/Models/Ship.glb") == ShipHandle);
			CHECK(registry.FindSubAsset(ShipHandle, AssetType::Mesh, 0) == HullHandle);
			CHECK(registry.FindEquivalentPath("Assets/models/ship.glb") == "Assets/Models/Ship.glb");

			// A new path moves the sub-assets along; a file may change the case of its own path
			ModelImportSettings settings;
			settings.Scale = 2.0f;
			AssetMetadata moved = MakeModelMetadata(ShipHandle, "Assets/Boats/ship.glb");
			moved.Settings = settings;
			RequireOk(registry.Replace(moved));
			RequireOk(registry.Replace(MakeModelMetadata(ShipHandle, "Assets/Boats/Ship.glb")));
			CHECK(registry.FindByPath("Assets/Models/Ship.glb") == AssetHandle());
			CHECK(registry.FindByPath("Assets/Boats/ship.glb") == AssetHandle());
			CHECK(registry.FindByPath("Assets/Boats/Ship.glb") == ShipHandle);
			CHECK(registry.FindByPath("Assets/Boats/Ship.glb/Mesh/Hull") == HullHandle);
			CHECK(registry.FindByPath("Assets/Models/Ship.glb/Mesh/Hull") == AssetHandle());
			const AssetMetadata* hull = registry.Find(HullHandle);
			REQUIRE(hull != nullptr);
			CHECK(hull->Path == "Assets/Boats/Ship.glb");
			CHECK(registry.FindEquivalentPath("Assets/models/ship.glb") == std::nullopt);
			CHECK(registry.FindEquivalentPath("Assets/boats/ship.glb") == "Assets/Boats/Ship.glb");
			// The freed path and its directory take another file again
			RequireOk(registry.Add(MakeModelMetadata(AssetHandle(0x10002), "Assets/models/ship.glb")));

			// A sub-asset moves to a free index under its parent; its old index is free again
			AssetMetadata reindexed = MakeShipSubAsset(HullHandle, AssetType::Mesh, 7, "Keel");
			reindexed.Path = "Assets/Boats/Ship.glb";
			RequireOk(registry.Replace(reindexed));
			CHECK(registry.FindSubAsset(ShipHandle, AssetType::Mesh, 7) == HullHandle);
			CHECK(registry.FindSubAsset(ShipHandle, AssetType::Mesh, 0) == AssetHandle());
			CHECK(registry.FindByPath("Assets/Boats/Ship.glb/Mesh/Keel") == HullHandle);

			// Remove takes a file's sub-assets with it; a sub-asset alone, or an unknown handle, changes nothing else
			registry.Remove(AssetHandle(0x10001));
			CHECK(registry.Find(AssetHandle(0x10001)) == nullptr);
			CHECK(registry.GetSubAssets(ShipHandle).size() == 1);
			registry.Remove(AssetHandle(0x30000));
			CHECK(registry.GetCount() == 4);
			registry.Remove(ShipHandle);
			CHECK(registry.GetCount() == 2);
			CHECK(registry.Find(HullHandle) == nullptr);
			CHECK(registry.GetSubAssets(ShipHandle).empty());
			CHECK(registry.FindByPath("Assets/Boats/Ship.glb/Mesh/Keel") == AssetHandle());
			CHECK(registry.FindEquivalentPath("Assets/boats/ship.glb") == std::nullopt);
			RequireOk(registry.Add(MakeModelMetadata(ShipHandle, "Assets/Boats/SHIP.glb")));
		}

		TEST_CASE("AssetRegistry: Add and Replace refuse a sub-asset of a file that is no Model")
		{
			// Only a Model file has sub-assets (§2.1): Add refuses one under any other file, and Replace refuses
			// another type than Model for a file that has some
			constexpr AssetHandle WallHandle = AssetHandle(0x10003);
			constexpr AssetHandle NewHandle = AssetHandle(0x10001);
			AssetRegistry registry;
			RequireOk(registry.Add(MakeScriptMetadata(ScriptHandle, "Assets/Scripts/Player.lua")));
			RequireOk(registry.Add(MakeTextureMetadata(WallHandle, "Assets/Textures/Wall.png")));
			RequireOk(registry.Add(MakeModelMetadata(ShipHandle, "Assets/Models/Ship.glb")));
			RequireOk(registry.Add(MakeShipSubAsset(HullHandle, AssetType::Mesh, 0, "Hull")));

			// Under a Script or a Texture, with the parent's path and a sub-asset kind, so only the parent is wrong
			const std::array<AssetHandle, 2> parents = { ScriptHandle, WallHandle };
			for (const AssetHandle parent : parents)
			{
				const AssetMetadata* file = registry.Find(parent);
				REQUIRE(file != nullptr);
				CAPTURE(file->Path);
				AssetMetadata subAsset = MakeShipSubAsset(NewHandle, AssetType::Mesh, 0, "Hull");
				subAsset.Parent = parent;
				subAsset.Path = file->Path;
				const Result<void> added = registry.Add(subAsset);
				REQUIRE_FALSE(added.IsOk());
				CHECK(added.GetError().Code == ErrorCode::InvalidArgument);
				CHECK(added.GetError().Message.find("only a Model has sub-assets") != std::string::npos);
				CHECK(added.GetError().Message.find(GetAssetTypeName(file->Type)) != std::string::npos);
				CHECK_FALSE(added.GetError().Hint.empty());
				CHECK(registry.GetSubAssets(parent).empty());
			}
			CHECK(registry.Find(NewHandle) == nullptr);
			CHECK(registry.GetCount() == 4);

			// A file with sub-assets stays a Model, alone or together with a new path
			const std::vector<AssetMetadata> retyped = {
				MakeScriptMetadata(ShipHandle, "Assets/Models/Ship.glb"),
				MakeTextureMetadata(ShipHandle, "Assets/Models/Ship.glb"),
				MakeScriptMetadata(ShipHandle, "Assets/Models/Ship.lua"),
			};
			for (const AssetMetadata& metadata : retyped)
			{
				CAPTURE(metadata.Path);
				CAPTURE(GetAssetTypeName(metadata.Type));
				const Result<void> replaced = registry.Replace(metadata);
				REQUIRE_FALSE(replaced.IsOk());
				CHECK(replaced.GetError().Code == ErrorCode::InvalidArgument);
				CHECK(replaced.GetError().Message.find("only a Model has sub-assets") != std::string::npos);
				CHECK_FALSE(replaced.GetError().Hint.empty());
			}

			// A failed Replace changes nothing
			const AssetMetadata* ship = registry.Find(ShipHandle);
			REQUIRE(ship != nullptr);
			CHECK(ship->Type == AssetType::Model);
			CHECK(ship->Path == "Assets/Models/Ship.glb");
			CHECK(registry.FindByPath("Assets/Models/Ship.glb") == ShipHandle);
			CHECK(registry.FindByPath("Assets/Models/Ship.lua") == AssetHandle());
			CHECK(registry.FindSubAsset(ShipHandle, AssetType::Mesh, 0) == HullHandle);
			const AssetMetadata* hull = registry.Find(HullHandle);
			REQUIRE(hull != nullptr);
			CHECK(hull->Path == "Assets/Models/Ship.glb");

			// Without its sub-assets the file may change its type, and then it takes none
			registry.Remove(HullHandle);
			RequireOk(registry.Replace(MakeScriptMetadata(ShipHandle, "Assets/Models/Ship.lua")));
			AssetMetadata underScript = MakeShipSubAsset(HullHandle, AssetType::Mesh, 0, "Hull");
			underScript.Path = "Assets/Models/Ship.lua";
			const Result<void> readded = registry.Add(underScript);
			REQUIRE_FALSE(readded.IsOk());
			CHECK(readded.GetError().Code == ErrorCode::InvalidArgument);
			CHECK(readded.GetError().Message.find("only a Model has sub-assets") != std::string::npos);
			CHECK(registry.GetSubAssets(ShipHandle).empty());
			CHECK(registry.GetCount() == 3);

			// Back to a Model, it takes sub-assets again
			RequireOk(registry.Replace(MakeModelMetadata(ShipHandle, "Assets/Models/Ship.glb")));
			RequireOk(registry.Add(MakeShipSubAsset(HullHandle, AssetType::Mesh, 0, "Hull")));
			CHECK(registry.FindSubAsset(ShipHandle, AssetType::Mesh, 0) == HullHandle);
		}

		TEST_CASE("AssetRegistry: GetAll lists files in path order, each followed by its sub-assets in .meta order")
		{
			// Added out of order; "Ship Copy.glb" sorts before "Ship.glb" (' ' < '.')
			AssetRegistry registry;
			RequireOk(registry.Add(AssetMetadata{
				.Handle = AssetHandle(0x01), .Type = AssetType::Mesh, .Path = "Builtin/Meshes/Cube", .Name = "Cube" }));
			RequireOk(registry.Add(MakeScriptMetadata(ScriptHandle, "Assets/Scripts/Player.lua")));
			RequireOk(registry.Add(MakeModelMetadata(ShipHandle, "Assets/Models/Ship.glb")));
			RequireOk(registry.Add(MakeShipSubAsset(AssetHandle(0x10013), AssetType::Texture, 3, "Wood_Normal")));
			RequireOk(registry.Add(MakeShipSubAsset(AssetHandle(0x10011), AssetType::Mesh, 1, "Mast")));
			RequireOk(registry.Add(MakeShipSubAsset(AssetHandle(0x10010), AssetType::Material, 0, "Wood")));
			RequireOk(registry.Add(MakeShipSubAsset(HullHandle, AssetType::Mesh, 0, "Hull")));
			RequireOk(registry.Add(MakeShipSubAsset(AssetHandle(0x10012), AssetType::Texture, 0, "Wood_BaseColor")));
			RequireOk(registry.Add(MakeScriptMetadata(AssetHandle(0x10020), "Assets/A.lua")));
			RequireOk(registry.Add(MakeModelMetadata(AssetHandle(0x10021), "Assets/Models/Ship Copy.glb")));

			const std::vector<std::string> expected = { "Assets/A.lua", "Assets/Models/Ship Copy.glb",
				"Assets/Models/Ship.glb", "Assets/Models/Ship.glb/Material/#0", "Assets/Models/Ship.glb/Mesh/#0",
				"Assets/Models/Ship.glb/Mesh/#1", "Assets/Models/Ship.glb/Texture/#0",
				"Assets/Models/Ship.glb/Texture/#3", "Assets/Scripts/Player.lua", "Builtin/Meshes/Cube" };
			CHECK(DescribeRecords(registry.GetAll()) == expected);
			CHECK(registry.GetCount() == expected.size());
			const std::vector<std::string> subAssets(expected.begin() + 3, expected.begin() + 8);
			CHECK(DescribeRecords(registry.GetSubAssets(ShipHandle)) == subAssets);
			CHECK(registry.GetSubAssets(ScriptHandle).empty());
			CHECK(registry.GetSubAssets(AssetHandle(0x99999)).empty());

			// FindSubAsset and FindByPath reach sub-assets by (Kind, Index) and by exact name
			CHECK(registry.FindSubAsset(ShipHandle, AssetType::Mesh, 1) == AssetHandle(0x10011));
			CHECK(registry.FindSubAsset(ShipHandle, AssetType::Mesh, 3) == AssetHandle());
			CHECK(registry.FindSubAsset(ShipHandle, AssetType::Texture, 1) == AssetHandle());
			CHECK(registry.FindSubAsset(ScriptHandle, AssetType::Mesh, 0) == AssetHandle());
			CHECK(registry.FindByPath("Assets/Models/Ship.glb/Mesh/Hull") == HullHandle);
			CHECK(registry.FindByPath("Assets/Models/Ship.glb/Texture/#3") == AssetHandle(0x10013));
			CHECK(registry.FindByPath("Assets/Models/Ship.glb/Material/Wood") == AssetHandle(0x10010));
			for (const std::string_view path : { "Assets/Models/Ship.glb/Mesh/hull",
					 "Assets/Models/Ship.glb/Meshes/Hull", "Assets/Models/Ship.glb/Mesh/#01",
					 "Assets/Models/Ship.glb/Mesh/#2", "Assets/Models/Ship.glb/Mesh/Wood", "Assets/Models/ship.glb",
					 "Assets/Models/Ship.glb/Model/#0", "Assets/Models/Ship Copy.glb/Mesh/#0", "Builtin/Meshes/cube" })
			{
				CAPTURE(path);
				CHECK(registry.FindByPath(path) == AssetHandle());
			}
		}

		TEST_CASE("AssetRegistry: GetReferencePath uses #index for empty and shared names")
		{
			AssetRegistry registry;
			RequireOk(registry.Add(MakeModelMetadata(ShipHandle, "Assets/Models/Ship.glb")));
			RequireOk(registry.Add(AssetMetadata{
				.Handle = AssetHandle(0x01), .Type = AssetType::Mesh, .Path = "Builtin/Meshes/Cube", .Name = "Cube" }));
			struct NamedSubAsset
			{
				AssetHandle Handle = {};
				AssetType Kind = AssetType::None;
				uint32_t Index = 0;
				std::string Name = {};
				std::string ReferencePath = {};
			};
			const std::vector<NamedSubAsset> subAssets = {
				{ HullHandle, AssetType::Mesh, 0, "Hull", "Assets/Models/Ship.glb/Mesh/Hull" },
				{ AssetHandle(0x10001), AssetType::Mesh, 1, "", "Assets/Models/Ship.glb/Mesh/#1" },
				{ AssetHandle(0x10002), AssetType::Mesh, 2, "Sail", "Assets/Models/Ship.glb/Mesh/#2" },
				{ AssetHandle(0x10003), AssetType::Mesh, 3, "Sail", "Assets/Models/Ship.glb/Mesh/#3" },
				// A name may repeat under another kind, and may hold '/'
				{ AssetHandle(0x10004), AssetType::Material, 0, "Hull", "Assets/Models/Ship.glb/Material/Hull" },
				{ AssetHandle(0x10005), AssetType::Mesh, 5, "Sails/Main", "Assets/Models/Ship.glb/Mesh/Sails/Main" },
				// A name that reads as another sub-asset's index, or makes no valid path, gives the index form
				{ AssetHandle(0x10006), AssetType::Mesh, 6, "#1", "Assets/Models/Ship.glb/Mesh/#6" },
				{ AssetHandle(0x10007), AssetType::Mesh, 7, "Back\\Slash", "Assets/Models/Ship.glb/Mesh/#7" },
				{ AssetHandle(0x10008), AssetType::Mesh, 8, "..", "Assets/Models/Ship.glb/Mesh/#8" },
				// A name that reads as its own index resolves either way
				{ AssetHandle(0x10009), AssetType::Mesh, 9, "#9", "Assets/Models/Ship.glb/Mesh/#9" },
			};
			for (const NamedSubAsset& subAsset : subAssets)
				RequireOk(
					registry.Add(MakeShipSubAsset(subAsset.Handle, subAsset.Kind, subAsset.Index, subAsset.Name)));

			for (const NamedSubAsset& subAsset : subAssets)
			{
				CAPTURE(subAsset.Name);
				const std::string path = registry.GetReferencePath(subAsset.Handle);
				CHECK(path == subAsset.ReferencePath);
				CHECK(registry.FindByPath(path) == subAsset.Handle);
				const Result<AssetHandle> resolved = ResolveAssetReference(registry, path, subAsset.Kind, "/Mesh");
				if (resolved.IsOk())
					CHECK(resolved.GetValue() == subAsset.Handle);
				else
					FAIL_CHECK(resolved.GetError().ToString());
			}

			// Files and built-ins give their paths, an unknown handle nothing
			CHECK(registry.GetReferencePath(ShipHandle) == "Assets/Models/Ship.glb");
			CHECK(registry.GetReferencePath(AssetHandle(0x01)) == "Builtin/Meshes/Cube");
			CHECK(registry.GetReferencePath(AssetHandle(0x99999)).empty());
			CHECK(registry.GetReferencePath(AssetHandle()).empty());

			// A name that stops being shared gets its name form back
			registry.Remove(AssetHandle(0x10003));
			CHECK(registry.GetReferencePath(AssetHandle(0x10002)) == "Assets/Models/Ship.glb/Mesh/Sail");
		}

		TEST_CASE("AssetRegistry: the AssetRegistry document round-trips byte-identically and rejects unknown keys and "
				  "FormatVersion 2")
		{
			// Non-const, so that a missing key reads as null instead of asserting in operator[]
			JSON document = SerializeAssetRegistryDocument(MakeRegistryEntries());
			const Result<std::string> written = WriteJSON(document);
			REQUIRE(written.IsOk());

			// Sorted by Path, then AssetType name ("Material" < "Mesh" < "Model"), then Index
			const JSON& assets = document["Assets"];
			REQUIRE(assets.is_array());
			REQUIRE(assets.size() == 6);
			std::vector<std::string> order;
			for (const JSON& entry : assets)
				order.push_back(entry.value("Path", "") + " " + entry.value("AssetType", ""));
			const std::vector<std::string> expectedOrder = { "Assets/Audio/Theme.ogg AudioClip",
				"Assets/Models/Ship.glb Material", "Assets/Models/Ship.glb Mesh", "Assets/Models/Ship.glb Model",
				"Assets/Scripts/Player.lua Script", "Assets/Textures/Wall.png Texture" };
			CHECK(order == expectedOrder);
			CHECK(document["FormatVersion"] == AssetRegistryFormatVersion);
			CHECK(document["Type"] == "AssetRegistry");

			// Reading the text back and writing it again gives the same bytes
			Result<JSON> parsed = ParseJSON(written.GetValue(), { .SourceName = "AssetRegistry.json" });
			REQUIRE(parsed.IsOk());
			const Result<std::vector<AssetRegistryEntry>> entries =
				DeserializeAssetRegistryDocument(parsed.GetValue(), "AssetRegistry.json");
			if (!entries.IsOk())
				FAIL(entries.GetError().ToString());
			REQUIRE(entries.GetValue().size() == 6);
			const AssetRegistryEntry& ship = entries.GetValue()[3];
			CHECK(ship.Handle == ShipHandle);
			REQUIRE(std::holds_alternative<ModelImportSettings>(ship.Settings));
			CHECK(std::get<ModelImportSettings>(ship.Settings).Scale == 2.0f);
			const AssetRegistryEntry& hull = entries.GetValue()[2];
			CHECK(hull.Parent == ShipHandle);
			CHECK(hull.Name == "Hull");
			CHECK(std::holds_alternative<std::monostate>(hull.Settings));
			const Result<std::string> rewritten = WriteJSON(SerializeAssetRegistryDocument(entries.GetValue()));
			REQUIRE(rewritten.IsOk());
			CHECK(rewritten.GetValue() == written.GetValue());

			// Each refused change of the document, with the pointer it fails at
			struct RefusedDocument
			{
				std::string Description = {};
				JSON Document = {};
				std::string Pointer = {};
				ErrorCode Code = ErrorCode::ParseError;
			};
			std::vector<RefusedDocument> refused;
			const auto refuse = [&](std::string description, std::string pointer, auto&& change,
									ErrorCode code = ErrorCode::ParseError) {
				JSON changed = document;
				change(changed);
				refused.push_back({ .Description = std::move(description),
					.Document = std::move(changed),
					.Pointer = std::move(pointer),
					.Code = code });
			};
			refuse("an unknown root key", "/Extra", [](JSON& changed) { changed["Extra"] = true; });
			refuse("an unknown entry key", "/Assets/1/Extra", [](JSON& changed) { changed["Assets"][1]["Extra"] = 1; });
			refuse("a missing entry key", "/Assets/4/Data", [](JSON& changed) { changed["Assets"][4].erase("Data"); });
			refuse(
				"FormatVersion 2", "/FormatVersion", [](JSON& changed) { changed["FormatVersion"] = 2; },
				ErrorCode::VersionTooNew);
			refuse("another document type", "/Type", [](JSON& changed) { changed["Type"] = "AssetMeta"; });
			refuse("a None type", "/Assets/4/AssetType",
				[](JSON& changed) { changed["Assets"][4]["AssetType"] = "None"; });
			refuse("an Other type", "/Assets/4/AssetType",
				[](JSON& changed) { changed["Assets"][4]["AssetType"] = "Other"; });
			refuse(
				"a null handle", "/Assets/4/Handle", [](JSON& changed) { changed["Assets"][4]["Handle"] = nullptr; });
			refuse("a built-in handle", "/Assets/4/Handle",
				[](JSON& changed) { changed["Assets"][4]["Handle"] = "0000000000000001"; });
			refuse("a reserved handle", "/Assets/4/Handle",
				[](JSON& changed) { changed["Assets"][4]["Handle"] = "000000000000ffff"; });
			refuse("a repeated handle", "/Assets/5/Handle",
				[](JSON& changed) { changed["Assets"][5]["Handle"] = changed["Assets"][4]["Handle"]; });
			refuse("entries out of order", "/Assets/5",
				[](JSON& changed) { std::swap(changed["Assets"][4], changed["Assets"][5]); });
			refuse("a repeated entry", "/Assets/2", [](JSON& changed) {
				changed["Assets"][2]["AssetType"] = "Material";
				changed["Assets"][2]["Handle"] = "000000000001abcd";
			});
			refuse("settings of another type", "/Assets/4/Settings/Stream",
				[](JSON& changed) { changed["Assets"][4]["Settings"] = JSON{ { "Stream", true } }; });
			refuse("a misspelled setting", "/Assets/5/Settings/ColourSpace",
				[](JSON& changed) { changed["Assets"][5]["Settings"] = JSON{ { "ColourSpace", "Linear" } }; });
			refuse("a sub-asset with settings", "/Assets/2/Settings/Scale",
				[](JSON& changed) { changed["Assets"][2]["Settings"] = JSON{ { "Scale", 1 } }; });
			refuse("a sub-asset of no entry", "/Assets/2/Parent",
				[](JSON& changed) { changed["Assets"][2]["Parent"] = "0000000000099999"; });
			refuse("a sub-asset of a sub-asset", "/Assets/2/Parent",
				[](JSON& changed) { changed["Assets"][2]["Parent"] = changed["Assets"][1]["Handle"]; });
			refuse("a sub-asset under another path than its parent's", "/Assets/2/Path",
				[](JSON& changed) { changed["Assets"][2]["Parent"] = changed["Assets"][4]["Handle"]; });
			refuse("a file with an index", "/Assets/4/Index", [](JSON& changed) { changed["Assets"][4]["Index"] = 1; });
			refuse("a built-in path", "/Assets/5/Path",
				[](JSON& changed) { changed["Assets"][5]["Path"] = "Builtin/Textures/Wall"; });
			refuse("a malformed data path", "/Assets/4/Data",
				[](JSON& changed) { changed["Assets"][4]["Data"] = "Assets/../Player.lua"; });
			refuse("an upper-case handle", "/Assets/4/Handle",
				[](JSON& changed) { changed["Assets"][4]["Handle"] = "3F9A0C4E1B2D5E67"; });
			for (const RefusedDocument& change : refused)
			{
				CAPTURE(change.Description);
				const Result<std::vector<AssetRegistryEntry>> read =
					DeserializeAssetRegistryDocument(change.Document, "AssetRegistry.json");
				REQUIRE_FALSE(read.IsOk());
				CHECK(read.GetError().Code == change.Code);
				CHECK(read.GetError().Pointer == change.Pointer);
				CHECK(read.GetError().Message.find("AssetRegistry.json") != std::string::npos);
			}
		}

		TEST_CASE("AssetRegistry: the AssetRegistry document refuses a sub-asset whose parent entry is no Model")
		{
			// Only a Model has sub-assets (§2.1). Ship.glb's entry becomes a Prefab without settings, which keeps the
			// document's order ("Prefab" sorts after "Mesh" too), so its first sub-asset fails at its Parent.
			JSON document = SerializeAssetRegistryDocument(MakeRegistryEntries());
			JSON& ship = document["Assets"][3];
			REQUIRE(ship.value("AssetType", "") == "Model");
			ship["AssetType"] = "Prefab";
			ship["Settings"] = JSON::object();
			const Result<std::vector<AssetRegistryEntry>> read =
				DeserializeAssetRegistryDocument(document, "AssetRegistry.json");
			REQUIRE_FALSE(read.IsOk());
			const Error& error = read.GetError();
			CHECK(error.Code == ErrorCode::ParseError);
			CHECK(error.Pointer == "/Assets/1/Parent");
			CHECK(error.Message.find("AssetRegistry.json") != std::string::npos);
			CHECK(error.Message.find("Prefab") != std::string::npos);
			CHECK(error.Message.find("only a Model has sub-assets") != std::string::npos);
			CHECK_FALSE(error.Hint.empty());

			// Without its sub-asset entries the Prefab reads
			JSON& assets = document["Assets"];
			assets.erase(assets.begin() + 1, assets.begin() + 3);
			const Result<std::vector<AssetRegistryEntry>> alone =
				DeserializeAssetRegistryDocument(document, "AssetRegistry.json");
			if (!alone.IsOk())
				FAIL(alone.GetError().ToString());
			REQUIRE(alone.GetValue().size() == 4);
			CHECK(alone.GetValue()[1].AssetType == AssetType::Prefab);
			CHECK(alone.GetValue()[1].Handle == ShipHandle);
		}
	}

}
