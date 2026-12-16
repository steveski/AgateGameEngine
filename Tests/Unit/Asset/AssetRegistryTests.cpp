#include "oxpch.h"

#include "Onyx/Asset/AssetDataSource.h"
#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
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

	}

	TEST_SUITE("Asset")
	{
		TEST_CASE("AssetRegistry: a scan writes missing .meta files" * OX_TEST_PENDING("3.1"))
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

		TEST_CASE("AssetRegistry: an orphan .meta warns and survives" * OX_TEST_PENDING("3.1"))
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
				  "sub-assets"
			* OX_TEST_PENDING("3.1"))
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

		TEST_CASE("AssetRegistry: a corrupt .meta is never overwritten" * OX_TEST_PENDING("3.1"))
		{
			TestProject project;
			const std::string corrupt = "{\"AssetType\": \"Script\", \"Handle\": ";
			const std::string tooNew = "{\"AssetType\": \"Script\", \"FormatVersion\": 2, \"Handle\": "
									   "\"3f9a0c4e1b2d5e67\", \"Importer\": {}, \"SubAssets\": [], \"Type\": "
									   "\"AssetMeta\"}\n";
			project.WriteText("Assets/A.lua", "return 1\n");
			project.WriteText("Assets/A.lua.meta", corrupt);
			project.WriteText("Assets/B.lua", "return 2\n");
			project.WriteText("Assets/B.lua.meta", tooNew);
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
		}

		TEST_CASE("AssetRegistry: an extension change keeps the handle" * OX_TEST_PENDING("3.1"))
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
			"that differ only in case) are rejected"
			* OX_TEST_PENDING("3.1"))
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

		TEST_CASE("AssetRegistry: a read-only scan writes nothing" * OX_TEST_PENDING("3.1"))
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

		TEST_CASE("AssetRegistry: an .mp3 registers as Other with a warning" * OX_TEST_PENDING("3.1"))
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

		TEST_CASE(
			"AssetRegistry: a link or an invalid name under Assets/ is skipped with a warning" * OX_TEST_PENDING("3.1"))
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
	}

}
