#include "oxpch.h"

#include "Onyx/Asset/AssetDataSource.h"
#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/VirtualFileSystem.h"
#include "OnyxTools/Cook/AssetCooker.h"
#include "Support/TempDirectory.h"
#include "Support/Testing.h"
#include "Unit/Tools/Cook/ShipFiles.h"
#include "Unit/Tools/Import/GltfDocument.h"
#include "Unit/Tools/Import/ImportCapture.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if !defined(_WIN32)
#include <sys/resource.h>
#endif

namespace Onyx {

	namespace {

		// The renames of atomic writes while a ScopedReplaceCounter lives, one per file that a write publishes, and the
		// rename that it fails (1-based; 0 fails none)
		size_t s_ReplaceCount = 0;
		size_t s_FailingReplace = 0;

		bool CountReplace(Detail::AtomicWriteStep step)
		{
			if (step != Detail::AtomicWriteStep::Replace)
				return false;
			++s_ReplaceCount;
			return s_ReplaceCount == s_FailingReplace;
		}

		// Counts the files that atomic writes publish while it lives (Platform's test hook). AssetCooker publishes
		// every product and the .meta that way, so the count tells written from kept files. A non-zero failingReplace
		// fails that rename (1-based, and counted), as when the OS refuses it.
		class ScopedReplaceCounter
		{
		public:
			explicit ScopedReplaceCounter(size_t failingReplace = 0)
			{
				s_ReplaceCount = 0;
				s_FailingReplace = failingReplace;
				Detail::SetAtomicWriteFaultHook(&CountReplace);
			}
			~ScopedReplaceCounter()
			{
				Detail::SetAtomicWriteFaultHook(nullptr);
				s_FailingReplace = 0;
			}

			ScopedReplaceCounter(const ScopedReplaceCounter&) = delete;
			ScopedReplaceCounter& operator=(const ScopedReplaceCounter&) = delete;

			size_t GetCount() const { return s_ReplaceCount; }
		};

#if !defined(_WIN32)
		// Lowers this process's soft limit of open files to at most limit while it lives (POSIX RLIMIT_NOFILE; the hard
		// limit stays), so a cook that holds more files open than it should fails visibly
		class ScopedOpenFileLimit
		{
		public:
			explicit ScopedOpenFileLimit(rlim_t limit)
			{
				REQUIRE(::getrlimit(RLIMIT_NOFILE, &m_Previous) == 0);
				rlimit lowered = m_Previous;
				lowered.rlim_cur = std::min(limit, m_Previous.rlim_cur);
				REQUIRE(::setrlimit(RLIMIT_NOFILE, &lowered) == 0);
			}
			~ScopedOpenFileLimit()
			{
				if (::setrlimit(RLIMIT_NOFILE, &m_Previous) != 0)
					Testing::Detail::ReportFailure("ScopedOpenFileLimit could not restore the open-file limit");
			}

			ScopedOpenFileLimit(const ScopedOpenFileLimit&) = delete;
			ScopedOpenFileLimit& operator=(const ScopedOpenFileLimit&) = delete;
		private:
			rlimit m_Previous = {};
		};
#endif

		// The fleet: Assets/Models/Fleet.gltf, one self-contained file
		constexpr std::string_view FleetPath = "Assets/Models/Fleet.gltf";
		constexpr std::string_view FleetMetaPath = "Assets/Models/Fleet.gltf.meta";

		// The fleet of meshCount one-triangle meshes, each under a root node of its own and drawn with the one
		// material, so its products are the .oxmodel, the .oxmat and one .oxmesh per mesh; breakLast puts a NaN into
		// the last mesh's first position, which the importer refuses
		Buffer MakeFleet(uint32_t meshCount, bool breakLast)
		{
			Testing::GltfDocument document;
			document.Add("materials", JSON{ { "name", "Paint" } });
			constexpr std::array<float, 9> Positions = { 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, -1.0f };
			constexpr std::array<uint32_t, 3> Indices = { 0, 1, 2 };
			const uint32_t positionAccessor = document.AddFloatAccessor(Positions, "VEC3");
			const uint32_t indexAccessor = document.AddIndexAccessor(Indices);
			for (uint32_t mesh = 0; mesh < meshCount; ++mesh)
			{
				uint32_t meshPositionAccessor = positionAccessor;
				if (breakLast && mesh + 1 == meshCount)
				{
					std::array<float, 9> broken = Positions;
					broken[0] = std::numeric_limits<float>::quiet_NaN();
					meshPositionAccessor = document.AddFloatAccessor(broken, "VEC3");
				}
				JSON primitive =
					Testing::GltfDocument::MakePrimitive(JSON{ { "POSITION", meshPositionAccessor } }, indexAccessor);
				primitive["material"] = 0;
				const std::string name = "Boat " + std::to_string(mesh);
				const uint32_t meshIndex = document.AddMesh(std::move(primitive), name);
				document.AddNode(JSON{ { "mesh", meshIndex }, { "name", name } });
			}
			return document.ToGltf();
		}

		// The rig: Assets/Models/Rig.gltf, one self-contained file
		constexpr std::string_view RigPath = "Assets/Models/Rig.gltf";

		// The rig's sub-assets by name, with their indices in the first file; the reordered file reverses each list
		struct RigSubAsset
		{
			AssetType Kind = AssetType::None;
			std::string_view Name = {};
			std::string_view Path = {};
			uint32_t Index = 0;
		};
		constexpr std::array<RigSubAsset, 4> RigSubAssets = { {
			{ AssetType::Mesh, "Hull", "Assets/Models/Rig.gltf/Mesh/Hull", 0 },
			{ AssetType::Mesh, "Mast", "Assets/Models/Rig.gltf/Mesh/Mast", 1 },
			{ AssetType::Material, "Paint", "Assets/Models/Rig.gltf/Material/Paint", 0 },
			{ AssetType::Material, "Rope", "Assets/Models/Rig.gltf/Material/Rope", 1 },
		} };

		// The rig: the one-triangle meshes Hull and Mast, drawn with the materials Paint and Rope, each mesh under a
		// root node of its own. reordered lists the materials, meshes and nodes in reverse, so every sub-asset keeps
		// its name, mesh and material, and changes its index.
		Buffer MakeRig(bool reordered)
		{
			constexpr std::array<std::string_view, 2> MaterialNames = { "Paint", "Rope" };
			constexpr std::array<std::string_view, 2> MeshNames = { "Hull", "Mast" };
			constexpr std::array<float, 9> Positions = { 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, -1.0f };
			constexpr std::array<uint32_t, 3> Indices = { 0, 1, 2 };
			Testing::GltfDocument document;
			const uint32_t positionAccessor = document.AddFloatAccessor(Positions, "VEC3");
			const uint32_t indexAccessor = document.AddIndexAccessor(Indices);
			for (uint32_t slot = 0; slot < 2; ++slot)
				document.Add("materials", JSON{ { "name", MaterialNames[reordered ? 1 - slot : slot] } });
			for (uint32_t slot = 0; slot < 2; ++slot)
			{
				// Materials and meshes are reversed together, so the material in the same slot draws the mesh: Hull
				// uses Paint and Mast uses Rope in both files
				const std::string_view name = MeshNames[reordered ? 1 - slot : slot];
				JSON primitive =
					Testing::GltfDocument::MakePrimitive(JSON{ { "POSITION", positionAccessor } }, indexAccessor);
				primitive["material"] = slot;
				const uint32_t mesh = document.AddMesh(std::move(primitive), name);
				document.AddNode(JSON{ { "mesh", mesh }, { "name", std::string(name) } });
			}
			return document.ToGltf();
		}

		// One AssetCooker::Cook and the files it published
		struct CookRun
		{
			CookResult Outcome = {};
			size_t Replaces = 0;
		};

		// A project directory holding the ship for one case, with a fixed edit-time generator for the handles that its
		// scans create
		class CookProject
		{
		public:
			CookProject() { UUIDGenerator::InitializeEditTime(Random(20261215).GetState()); }

			std::string GetPath(std::string_view path) const { return JoinPath(m_Directory.GetPath(), path); }
			std::string GetCacheDirectory() const { return AssetCooker(m_Directory.GetPath()).GetCacheDirectory(); }

			void WriteFile(std::string_view path, const Buffer& bytes) const
			{
				REQUIRE(FileSystem::CreateDirectories(GetParentPath(GetPath(path))).IsOk());
				REQUIRE(FileSystem::WriteFileAtomic(GetPath(path), bytes.GetBytes()).IsOk());
			}

			void WriteShip(std::string_view hullName = "Hull", bool breakMast = false) const
			{
				const Testing::ShipFiles ship = Testing::MakeShipFiles(hullName, breakMast);
				WriteFile(Testing::ShipGltfPath, ship.Gltf);
				WriteFile(Testing::ShipBinPath, ship.Bin);
			}

			Buffer ReadFile(std::string_view path) const
			{
				return Testing::RequireValue(FileSystem::ReadFile(GetPath(path)));
			}

			// The registry of a new ReadWrite scan without a cook function: every file with the sub-asset table of its
			// .meta, which writes the .meta files that are missing
			AssetRegistry Scan() const
			{
				ProjectDirectorySource source(m_Directory.GetPath(), m_FileSystem, ProjectAccess::ReadWrite);
				AssetRegistry registry;
				const AssetRefreshReport report = source.Scan(registry);
				for (const AssetDiagnostic& diagnostic : report.Diagnostics)
				{
					INFO(diagnostic.Path, ": ", diagnostic.Message);
					CHECK(diagnostic.Severity != DiagnosticSeverity::Error);
				}
				return registry;
			}

			// Scans, then cooks the file at path as the editor does and counts the files that the cook published; a
			// non-zero failingReplace fails that rename (ScopedReplaceCounter)
			CookRun Cook(std::string_view path, size_t failingReplace = 0) const
			{
				const AssetRegistry registry = Scan();
				const AssetMetadata* source = registry.Find(registry.FindByPath(path));
				REQUIRE(source != nullptr);
				const AssetCooker cooker(m_Directory.GetPath());
				const ScopedReplaceCounter counter(failingReplace);
				CookResult outcome = cooker.Cook(*source, registry);
				return CookRun{ .Outcome = std::move(outcome), .Replaces = counter.GetCount() };
			}

			CookRun CookShip(size_t failingReplace = 0) const { return Cook(Testing::ShipGltfPath, failingReplace); }

			// The names in the cook cache, sorted
			std::vector<std::string> ListCache() const
			{
				const Result<std::vector<DirectoryEntry>> entries =
					FileSystem::ListDirectory(GetCacheDirectory(), false);
				REQUIRE(entries.IsOk());
				std::vector<std::string> names;
				names.reserve(entries.GetValue().size());
				for (const DirectoryEntry& entry : entries.GetValue())
					names.push_back(entry.Path);
				return names;
			}
		private:
			Testing::TempDirectory m_Directory;
			VirtualFileSystem m_FileSystem;
		};

		bool IsError(const AssetDiagnostic& diagnostic)
		{
			return diagnostic.Severity == DiagnosticSeverity::Error;
		}

		bool HasError(const std::vector<AssetDiagnostic>& diagnostics)
		{
			return std::ranges::any_of(diagnostics, IsError);
		}

		size_t CountErrors(const std::vector<AssetDiagnostic>& diagnostics)
		{
			return static_cast<size_t>(std::ranges::count_if(diagnostics, IsError));
		}

		size_t CountWarnings(const std::vector<AssetDiagnostic>& diagnostics)
		{
			return static_cast<size_t>(std::ranges::count_if(diagnostics,
				[](const AssetDiagnostic& diagnostic) { return diagnostic.Severity == DiagnosticSeverity::Warning; }));
		}

		// True when name is a cache entry "<64 lowercase hex digits><extension>"; temporaries start with '.'
		bool IsEntryName(std::string_view name, std::string_view extension)
		{
			constexpr size_t KeyDigits = 64;
			if (name.size() != KeyDigits + extension.size() || !name.ends_with(extension))
				return false;
			return std::ranges::all_of(name.substr(0, KeyDigits),
				[](char digit) { return (digit >= '0' && digit <= '9') || (digit >= 'a' && digit <= 'f'); });
		}

		size_t CountEntries(const std::vector<std::string>& names, std::string_view extension)
		{
			return static_cast<size_t>(std::ranges::count_if(
				names, [extension](const std::string& name) { return IsEntryName(name, extension); }));
		}

		// The entry names with extension, in the order of names
		std::vector<std::string> FindEntries(const std::vector<std::string>& names, std::string_view extension)
		{
			std::vector<std::string> entries;
			std::ranges::copy_if(names, std::back_inserter(entries),
				[extension](const std::string& name) { return IsEntryName(name, extension); });
			return entries;
		}

		bool HaveEqualBytes(const Buffer& first, const Buffer& second)
		{
			return std::ranges::equal(first.GetBytes(), second.GetBytes());
		}

	}

	TEST_SUITE("Tools")
	{
		TEST_CASE("AssetCooker: products are published once and existing entries kept" * OX_TEST_PENDING("3.2"))
		{
			CookProject project;
			project.WriteShip();
			const CookRun first = project.CookShip();
			REQUIRE(first.Outcome.Succeeded);
			// The first import adds Material 0, Mesh 0 and Mesh 1
			CHECK(first.Outcome.SubAssetChanges.size() == 3);
			const std::vector<std::string> entries = project.ListCache();
			CHECK(entries.size() == 4);
			CHECK(CountEntries(entries, ".oxmodel") == 1);
			CHECK(CountEntries(entries, ".oxmesh") == 2);
			CHECK(CountEntries(entries, ".oxmat") == 1);
			// Each product and the .meta with the new table were published once; no temporary is left
			CHECK(first.Replaces == entries.size() + 1);
			const Buffer meta = project.ReadFile(Testing::ShipMetaPath);

			const CookRun second = project.CookShip();
			REQUIRE(second.Outcome.Succeeded);
			CHECK(second.Outcome.SubAssetChanges.empty());
			// Equal keys found equal entries, which stay as they are, and the table did not change
			CHECK(second.Replaces == 0);
			const std::vector<std::string> entriesAfter = project.ListCache();
			CHECK(entriesAfter == entries);
			const Buffer metaAfter = project.ReadFile(Testing::ShipMetaPath);
			CHECK(HaveEqualBytes(metaAfter, meta));
		}

		TEST_CASE(
			"AssetCooker: a failed import publishes nothing and leaves the .meta untouched" * OX_TEST_PENDING("3.2"))
		{
			CookProject project;
			project.WriteShip();
			const CookRun first = project.CookShip();
			REQUIRE(first.Outcome.Succeeded);
			const Buffer meta = project.ReadFile(Testing::ShipMetaPath);
			const std::vector<std::string> entries = project.ListCache();

			// The renamed hull would change the table, but the mast's NaN fails the import first
			project.WriteShip("Keel", true);
			const CookRun failed = project.CookShip();
			CHECK_FALSE(failed.Outcome.Succeeded);
			CHECK(HasError(failed.Outcome.Diagnostics));
			CHECK(failed.Outcome.SubAssetChanges.empty());
			CHECK(failed.Replaces == 0);
			const Buffer metaAfter = project.ReadFile(Testing::ShipMetaPath);
			CHECK(HaveEqualBytes(metaAfter, meta));
			// Neither an entry nor a staged temporary is left behind
			const std::vector<std::string> entriesAfter = project.ListCache();
			CHECK(entriesAfter == entries);
		}

		TEST_CASE("AssetCooker: the sub-asset table is rewritten only when it changes" * OX_TEST_PENDING("3.2"))
		{
			CookProject project;
			project.WriteShip();
			const CookRun first = project.CookShip();
			REQUIRE(first.Outcome.Succeeded);
			const Buffer meta = project.ReadFile(Testing::ShipMetaPath);
			const AssetRegistry before = project.Scan();
			const AssetHandle hull = before.FindByPath("Assets/Models/Ship.gltf/Mesh/Hull");
			REQUIRE(hull.IsValid());

			const CookRun unchanged = project.CookShip();
			REQUIRE(unchanged.Outcome.Succeeded);
			CHECK(unchanged.Replaces == 0);
			const Buffer unchangedMeta = project.ReadFile(Testing::ShipMetaPath);
			CHECK(HaveEqualBytes(unchangedMeta, meta));

			// The same table in another layout, as a CRLF checkout gives it, is left as it is: the cook compares
			// tables, never bytes
			std::string crlfText;
			for (const char character : meta.GetText())
			{
				if (character == '\n')
					crlfText += '\r';
				crlfText += character;
			}
			project.WriteFile(Testing::ShipMetaPath, Buffer::Copy(std::string_view(crlfText)));
			const CookRun crlf = project.CookShip();
			REQUIRE(crlf.Outcome.Succeeded);
			CHECK(crlf.Outcome.SubAssetChanges.empty());
			CHECK(crlf.Replaces == 0);
			const Buffer crlfMeta = project.ReadFile(Testing::ShipMetaPath);
			CHECK(crlfMeta.GetText() == crlfText);

			// Renaming the hull keeps its handle (matched by Kind and Index) and rewrites the table
			project.WriteShip("Keel");
			const CookRun renamed = project.CookShip();
			REQUIRE(renamed.Outcome.Succeeded);
			REQUIRE(renamed.Outcome.SubAssetChanges.size() == 1);
			const SubAssetChange& change = renamed.Outcome.SubAssetChanges[0];
			CHECK(change.Status == SubAssetStatus::Renamed);
			CHECK(change.Path == Testing::ShipGltfPath);
			CHECK(change.Handle == hull);
			CHECK(change.Kind == AssetType::Mesh);
			CHECK(change.Index == 0);
			CHECK(change.Name == "Keel");
			CHECK(change.PreviousName == "Hull");
			// The .meta and the four products, whose keys cover the source and the table, are new
			CHECK(renamed.Replaces == 5);
			const Buffer renamedMeta = project.ReadFile(Testing::ShipMetaPath);
			CHECK_FALSE(HaveEqualBytes(renamedMeta, meta));
			const AssetRegistry after = project.Scan();
			CHECK(after.FindByPath("Assets/Models/Ship.gltf/Mesh/Keel") == hull);
			CHECK_FALSE(after.FindByPath("Assets/Models/Ship.gltf/Mesh/Hull").IsValid());
		}

		TEST_CASE("AssetCooker: a corrupt entry is re-cooked" * OX_TEST_PENDING("3.2"))
		{
			// An entry is corrupt when it fails its reader's check (§5): ReadCookedPayload's magic, type, version, size
			// and CRC-32, or the strict DeserializeMaterial for .oxmat. Entries are never compared byte by byte.
			CookProject project;
			project.WriteShip();
			const CookRun first = project.CookShip();
			REQUIRE(first.Outcome.Succeeded);
			const std::vector<std::string> entries = project.ListCache();
			const std::vector<std::string> meshes = FindEntries(entries, ".oxmesh");
			REQUIRE(meshes.size() == 2);
			const std::string entryPath = JoinPath(project.GetCacheDirectory(), meshes[0]);
			const Buffer original = Testing::RequireValue(FileSystem::ReadFile(entryPath));

			SUBCASE("An entry that passes its check is kept without a byte comparison")
			{
				// The other mesh's product under this key passes every check of an .oxmesh, so the cook keeps it
				const Buffer other =
					Testing::RequireValue(FileSystem::ReadFile(JoinPath(project.GetCacheDirectory(), meshes[1])));
				REQUIRE_FALSE(HaveEqualBytes(other, original));
				REQUIRE(FileSystem::WriteFileAtomic(entryPath, other.GetBytes()).IsOk());

				const CookRun kept = project.CookShip();
				REQUIRE(kept.Outcome.Succeeded);
				CHECK(CountWarnings(kept.Outcome.Diagnostics) == CountWarnings(first.Outcome.Diagnostics));
				CHECK(kept.Replaces == 0);
				const Buffer after = Testing::RequireValue(FileSystem::ReadFile(entryPath));
				CHECK(HaveEqualBytes(after, other));
			}
			SUBCASE("A mesh entry whose payload CRC fails is replaced with one Warning")
			{
				// One flipped payload bit: the name still matches the key, but the payload's CRC-32 no longer does
				std::vector<std::byte> corrupt(original.GetBytes().begin(), original.GetBytes().end());
				REQUIRE(!corrupt.empty());
				corrupt.back() ^= std::byte{ 0x01 };
				REQUIRE(FileSystem::WriteFileAtomic(entryPath, corrupt).IsOk());

				const CookRun repaired = project.CookShip();
				REQUIRE(repaired.Outcome.Succeeded);
				CHECK(CountWarnings(repaired.Outcome.Diagnostics) == CountWarnings(first.Outcome.Diagnostics) + 1);
				// Only the corrupt entry is published again
				CHECK(repaired.Replaces == 1);
				const Buffer restored = Testing::RequireValue(FileSystem::ReadFile(entryPath));
				CHECK(HaveEqualBytes(restored, original));
				const std::vector<std::string> entriesAfter = project.ListCache();
				CHECK(entriesAfter == entries);
			}
			SUBCASE("A material entry that DeserializeMaterial rejects is replaced with one Warning")
			{
				const std::vector<std::string> materials = FindEntries(entries, ".oxmat");
				REQUIRE(materials.size() == 1);
				const std::string materialPath = JoinPath(project.GetCacheDirectory(), materials[0]);
				const Buffer material = Testing::RequireValue(FileSystem::ReadFile(materialPath));
				// Valid JSON that the strict reader rejects at /Roughness
				const Buffer broken =
					Buffer::Copy(std::string_view(R"({"FormatVersion": 1, "Roughness": 1.5, "Type": "Material"})"));
				REQUIRE(FileSystem::WriteFileAtomic(materialPath, broken.GetBytes()).IsOk());

				const CookRun repaired = project.CookShip();
				REQUIRE(repaired.Outcome.Succeeded);
				CHECK(CountWarnings(repaired.Outcome.Diagnostics) == CountWarnings(first.Outcome.Diagnostics) + 1);
				CHECK(repaired.Replaces == 1);
				const Buffer restored = Testing::RequireValue(FileSystem::ReadFile(materialPath));
				CHECK(HaveEqualBytes(restored, material));
			}
			SUBCASE("An entry that cannot be read is an Error and stays")
			{
				// A directory where the entry belongs: the cook can neither read nor replace it, and leaves it alone
				REQUIRE(FileSystem::Remove(entryPath).IsOk());
				REQUIRE(FileSystem::CreateDirectories(entryPath).IsOk());

				const CookRun failed = project.CookShip();
				CHECK_FALSE(failed.Outcome.Succeeded);
				CHECK(HasError(failed.Outcome.Diagnostics));
				CHECK(failed.Outcome.SubAssetChanges.empty());
				// The valid entries are kept, and the .meta of a failed cook is not written
				CHECK(failed.Replaces == 0);
				const Result<FileInfo> info = FileSystem::GetInfo(entryPath);
				REQUIRE(info.IsOk());
				CHECK(info.GetValue().Type == FileType::Directory);
			}
		}

		TEST_CASE("AssetCooker: a failed commit or .meta write fails the cook and keeps the entries already committed"
			* OX_TEST_PENDING("3.2"))
		{
			// The ship's first cook publishes in (Type, Index) order, AssetType by value: the .oxmodel (Model 0), the
			// .oxmesh entries (Mesh 0, Mesh 1) and the .oxmat (Material 0), then the .meta with the new table, each
			// with one rename. A refused rename stops the cook there; what it committed before stays.
			CookProject project;
			project.WriteShip();
			const AssetRegistry scanned = project.Scan();
			REQUIRE(scanned.GetSubAssets(scanned.FindByPath(Testing::ShipGltfPath)).empty());
			const Buffer meta = project.ReadFile(Testing::ShipMetaPath);

			SUBCASE("The second product's commit fails")
			{
				const CookRun failed = project.CookShip(2);
				CHECK_FALSE(failed.Outcome.Succeeded);
				CHECK(CountErrors(failed.Outcome.Diagnostics) == 1);
				CHECK(failed.Outcome.SubAssetChanges.empty());
				CHECK(failed.Replaces == 2);
				// The committed model entry stays; the products not yet published and every temporary are gone
				const std::vector<std::string> entries = project.ListCache();
				CHECK(entries.size() == 1);
				CHECK(CountEntries(entries, ".oxmodel") == 1);
				const Buffer metaAfter = project.ReadFile(Testing::ShipMetaPath);
				CHECK(HaveEqualBytes(metaAfter, meta));

				// The next cook keeps the model entry and publishes the three other products and the .meta
				const CookRun retried = project.CookShip();
				REQUIRE(retried.Outcome.Succeeded);
				CHECK(retried.Outcome.SubAssetChanges.size() == 3);
				CHECK(retried.Replaces == 4);
			}
			SUBCASE("The .meta write fails")
			{
				const CookRun failed = project.CookShip(5);
				CHECK_FALSE(failed.Outcome.Succeeded);
				REQUIRE(CountErrors(failed.Outcome.Diagnostics) == 1);
				const auto error = std::ranges::find_if(failed.Outcome.Diagnostics, IsError);
				REQUIRE(error != failed.Outcome.Diagnostics.end());
				CHECK(error->Path == Testing::ShipMetaPath);
				// Every product stays committed, but the table is not recorded, so no change is reported
				CHECK(failed.Outcome.SubAssetChanges.empty());
				CHECK(failed.Replaces == 5);
				const std::vector<std::string> entries = project.ListCache();
				CHECK(entries.size() == 4);
				const Buffer metaAfter = project.ReadFile(Testing::ShipMetaPath);
				CHECK(HaveEqualBytes(metaAfter, meta));

				// The next cook keeps every entry and writes only the .meta
				const CookRun retried = project.CookShip();
				REQUIRE(retried.Outcome.Succeeded);
				CHECK(retried.Outcome.SubAssetChanges.size() == 3);
				CHECK(retried.Replaces == 1);
			}
		}

		TEST_CASE("AssetCooker: a source with 300 products cooks all-or-nothing below an open-file limit of 128"
			* OX_TEST_PENDING("3.2"))
		{
			// A cook stages every product before it publishes any (§3.1), so staging must not hold each temporary file
			// open until the import ends: 300 open files exhaust a limit of 128 (docs/Decisions.md R-a). Windows limits
			// no process to that few Win32 handles, so only POSIX lowers the limit.
			constexpr uint32_t MeshCount = 298;
			constexpr size_t ProductCount = size_t{ MeshCount } + 2; // The .oxmodel, the .oxmat and the .oxmesh entries
			constexpr size_t OpenFileLimit = 128;
			static_assert(ProductCount == 300 && ProductCount > OpenFileLimit);
			CookProject project;
#if !defined(_WIN32)
			const ScopedOpenFileLimit limit(static_cast<rlim_t>(OpenFileLimit));
#endif
			project.WriteFile(FleetPath, MakeFleet(MeshCount, false));
			const CookRun first = project.Cook(FleetPath);
			REQUIRE(first.Outcome.Succeeded);
			// Every mesh and the material are added, and each product and the .meta are published once
			CHECK(first.Outcome.SubAssetChanges.size() == size_t{ MeshCount } + 1);
			const std::vector<std::string> entries = project.ListCache();
			CHECK(entries.size() == ProductCount);
			CHECK(CountEntries(entries, ".oxmodel") == 1);
			CHECK(CountEntries(entries, ".oxmat") == 1);
			CHECK(CountEntries(entries, ".oxmesh") == MeshCount);
			CHECK(first.Replaces == ProductCount + 1);
			const Buffer meta = project.ReadFile(FleetMetaPath);

			// The second cook stages every product again and keeps the entries, which equal keys find valid
			const CookRun second = project.Cook(FleetPath);
			REQUIRE(second.Outcome.Succeeded);
			CHECK(second.Replaces == 0);
			const std::vector<std::string> entriesAfterSecond = project.ListCache();
			CHECK(entriesAfterSecond == entries);

			// A broken last mesh fails the import, so nothing is published, not even a product staged before the error,
			// and no temporary file is left
			project.WriteFile(FleetPath, MakeFleet(MeshCount, true));
			const CookRun failed = project.Cook(FleetPath);
			CHECK_FALSE(failed.Outcome.Succeeded);
			CHECK(HasError(failed.Outcome.Diagnostics));
			CHECK(failed.Outcome.SubAssetChanges.empty());
			CHECK(failed.Replaces == 0);
			const std::vector<std::string> entriesAfterFailure = project.ListCache();
			CHECK(entriesAfterFailure == entries);
			const Buffer metaAfter = project.ReadFile(FleetMetaPath);
			CHECK(HaveEqualBytes(metaAfter, meta));
		}

		TEST_CASE(
			"AssetCooker: re-importing a glTF with reordered nodes and meshes keeps the recorded sub-asset handles"
			* OX_TEST_PENDING("3.2"))
		{
			// Sub-asset handle stability (Assets.md section 2.3, MatchSubAssets): a recorded entry matches by (Kind,
			// Name) first, so a file that lists its meshes, materials and nodes in another order keeps every handle,
			// and only the indices change
			CookProject project;
			project.WriteFile(RigPath, MakeRig(false));
			const CookRun first = project.Cook(RigPath);
			REQUIRE(first.Outcome.Succeeded);
			const AssetRegistry before = project.Scan();
			std::array<AssetHandle, RigSubAssets.size()> handles = {};
			for (size_t item = 0; item < RigSubAssets.size(); ++item)
			{
				CAPTURE(RigSubAssets[item].Path);
				handles[item] = before.FindByPath(RigSubAssets[item].Path);
				REQUIRE(handles[item].IsValid());
				const AssetMetadata* metadata = before.Find(handles[item]);
				REQUIRE(metadata != nullptr);
				CHECK(metadata->SubAssetIndex == RigSubAssets[item].Index);
			}

			project.WriteFile(RigPath, MakeRig(true));
			const CookRun reordered = project.Cook(RigPath);
			REQUIRE(reordered.Outcome.Succeeded);
			CHECK_FALSE(HasError(reordered.Outcome.Diagnostics));
			// Every entry is Reindexed: its handle and name kept, its index the other one
			REQUIRE(reordered.Outcome.SubAssetChanges.size() == RigSubAssets.size());
			for (const SubAssetChange& change : reordered.Outcome.SubAssetChanges)
			{
				CAPTURE(change.Name);
				CHECK(change.Status == SubAssetStatus::Reindexed);
				CHECK(change.Path == RigPath);
				CHECK(change.PreviousName == change.Name);
				size_t matches = 0;
				for (size_t item = 0; item < RigSubAssets.size(); ++item)
				{
					const RigSubAsset& subAsset = RigSubAssets[item];
					if (subAsset.Kind != change.Kind || subAsset.Name != change.Name)
						continue;
					++matches;
					CHECK(change.Handle == handles[item]);
					CHECK(change.PreviousIndex == subAsset.Index);
					CHECK(change.Index == 1 - subAsset.Index);
				}
				CHECK(matches == 1);
			}

			// The rewritten .meta keeps the handles under the same paths, now at the new indices
			const AssetRegistry after = project.Scan();
			for (size_t item = 0; item < RigSubAssets.size(); ++item)
			{
				CAPTURE(RigSubAssets[item].Path);
				CHECK(after.FindByPath(RigSubAssets[item].Path) == handles[item]);
				const AssetMetadata* metadata = after.Find(handles[item]);
				REQUIRE(metadata != nullptr);
				CHECK(metadata->SubAssetIndex == 1 - RigSubAssets[item].Index);
			}
		}
	}

}
