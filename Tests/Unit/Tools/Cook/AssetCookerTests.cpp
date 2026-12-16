#include "oxpch.h"

#include "Onyx/Asset/AssetDataSource.h"
#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/CookKey.h"
#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Asset/MaterialAsset.h"
#include "Onyx/Asset/ModelData.h"
#include "Onyx/Asset/SubAssets.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Hash.h"
#include "Onyx/Core/Image.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/VirtualFileSystem.h"
#include "OnyxTools/Cook/AssetCooker.h"
#include "OnyxTools/Import/AssetImporter.h"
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
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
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
		constexpr std::string_view RigMetaPath = "Assets/Models/Rig.gltf.meta";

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

			const std::string& GetDirectory() const { return m_Directory.GetPath(); }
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
				return CookWith(registry, path, failingReplace);
			}

			// Cooks the file at path with registry, which an earlier Scan returned, as Cook does
			CookRun CookWith(const AssetRegistry& registry, std::string_view path, size_t failingReplace = 0) const
			{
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

		// The bytes that ReadImportSource read for file, none when it is missing; never throws, so a CHECK may call it
		std::span<const std::byte> GetFileBytes(const ImportFile& file)
		{
			return file.Bytes.has_value() ? file.Bytes->GetBytes() : std::span<const std::byte>();
		}

		Digest256 HashBytes(std::span<const std::byte> bytes)
		{
			SHA256 hash;
			hash.Update(bytes);
			return hash.Finalize();
		}

		// The one .oxmodel entry in project's cache that earlier, an earlier listing of the cache, does not hold, read
		// back through its reader
		ModelData ReadNewModel(const CookProject& project, const std::vector<std::string>& earlier)
		{
			std::vector<std::string> added;
			for (const std::string& name : FindEntries(project.ListCache(), ".oxmodel"))
			{
				if (std::ranges::find(earlier, name) == earlier.end())
					added.push_back(name);
			}
			REQUIRE(added.size() == 1);
			const Buffer bytes =
				Testing::RequireValue(FileSystem::ReadFile(JoinPath(project.GetCacheDirectory(), added[0])));
			return Testing::RequireValue(ReadCookedModel(bytes));
		}

		// Checks that the rig model's two mesh nodes reference its sub-assets by handles, the RigSubAssets order: Hull
		// drawn with Paint and Mast drawn with Rope
		void CheckRigNodes(const ModelData& model, const std::array<AssetHandle, RigSubAssets.size()>& handles)
		{
			size_t meshNodes = 0;
			for (const ModelNode& node : model.Nodes)
			{
				if (!node.Mesh.IsValid())
					continue;
				CAPTURE(node.Name);
				++meshNodes;
				const bool isHull = node.Name == "Hull";
				CHECK((isHull || node.Name == "Mast"));
				CHECK(node.Mesh == handles[isHull ? 0 : 1]);
				CHECK(node.Materials == std::vector<AssetHandle>{ handles[isHull ? 2 : 3] });
			}
			CHECK(meshNodes == 2);
		}

		// A file that a Font or Script cook validates, and whether it passes
		struct ValidatedFile
		{
			std::string_view Path = {};
			bool IsValid = false;
		};

		// One of Dear ImGui's fonts, which the FontImporter's checks accept (Design/Assets.md §8)
		constexpr std::string_view RobotoFile = "Vendor/ImGui/misc/fonts/Roboto-Medium.ttf";

		// The deck: Models/Deck.gltf with its buffer Deck.bin beside it, one mesh drawn with one material whose base
		// color image Deck.png is a third file (Texture sub-asset 0: image 0 in SRGB)
		constexpr std::string_view DeckPath = "Assets/Models/Deck.gltf";

		Testing::GltfDocument MakeDeck()
		{
			constexpr std::array<float, 9> Positions = { 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, -1.0f };
			constexpr std::array<uint32_t, 3> Indices = { 0, 1, 2 };
			Testing::GltfDocument document;
			const uint32_t positions = document.AddFloatAccessor(Positions, "VEC3");
			const uint32_t indices = document.AddIndexAccessor(Indices);
			document.Add("images", JSON{ { "uri", "Deck.png" } });
			document.Add("textures", JSON{ { "source", 0 } });
			document.Add("materials",
				JSON{ { "name", "Paint" },
					{ "pbrMetallicRoughness", JSON{ { "baseColorTexture", JSON{ { "index", 0 } } } } } });
			JSON primitive = Testing::GltfDocument::MakePrimitive(JSON{ { "POSITION", positions } }, indices);
			primitive["material"] = 0;
			const uint32_t mesh = document.AddMesh(std::move(primitive), "Hull");
			document.AddNode(JSON{ { "mesh", mesh }, { "name", "Hull" } });
			return document;
		}

		// A product that a cook should publish
		struct ExpectedProduct
		{
			AssetType Type = AssetType::None;
			uint32_t Index = 0;
		};

		// Checks that output, a cook of the Model source into directory, published expected in that order: each
		// product named by the key of MakeCookKeyInputs over output's table and the digests of source's bytes and
		// dependencies (nullopt for a missing one), with the source's or its sub-asset's handle and name, and each
		// entry passing its reader's check
		void CheckModelProducts(const CookOutput& output, const ImportSource& source, std::string_view directory,
			std::span<const ExpectedProduct> expected)
		{
			const AssetMeta meta{ .AssetType = AssetType::Model,
				.Handle = source.Handle,
				.Importer = source.Settings,
				.SubAssets = output.SubAssets };
			std::vector<std::optional<Digest256>> digests = { HashBytes(source.Bytes.GetBytes()) };
			for (const ImportFile& file : source.Files)
			{
				if (file.Bytes.has_value())
					digests.emplace_back(HashBytes(file.Bytes->GetBytes()));
				else
					digests.emplace_back(std::nullopt);
			}

			REQUIRE(output.Products.size() == expected.size());
			for (size_t index = 0; index < expected.size(); ++index)
			{
				const CookedProduct& product = output.Products[index];
				CAPTURE(index);
				CHECK(product.Type == expected[index].Type);
				CHECK(product.Index == expected[index].Index);
				const CookKey key = ComputeCookKey(MakeCookKeyInputs(meta, product.Type, product.Index, digests));
				CHECK(product.Key == key);
				CHECK(product.File == JoinPath(directory, ToHex(key) + std::string(GetCookedExtension(product.Type))));
				if (product.Type == AssetType::Model)
				{
					CHECK(product.Handle == source.Handle);
					CHECK(product.Name.empty());
				}
				else
				{
					const auto record = std::ranges::find_if(output.SubAssets, [&product](const SubAssetRecord& entry) {
						return entry.Kind == product.Type && entry.Index == product.Index;
					});
					REQUIRE(record != output.SubAssets.end());
					CHECK(product.Handle == record->Handle);
					CHECK(product.Name == record->Name);
				}

				const Buffer bytes = Testing::RequireValue(FileSystem::ReadFile(product.File));
				if (product.Type == AssetType::Material)
				{
					const JSON document = Testing::RequireValue(ParseJSON(bytes.GetText()));
					CHECK(DeserializeMaterial(document, product.File, nullptr).IsOk());
				}
				else
				{
					CHECK(ReadCookedPayload(bytes.GetBytes(), product.Type).IsOk());
				}
			}
		}

		// The names in directory, sorted
		std::vector<std::string> ListNames(std::string_view directory)
		{
			const std::vector<DirectoryEntry> entries =
				Testing::RequireValue(FileSystem::ListDirectory(directory, false));
			std::vector<std::string> names;
			names.reserve(entries.size());
			for (const DirectoryEntry& entry : entries)
				names.push_back(entry.Path);
			return names;
		}

	}

	TEST_SUITE("Tools")
	{
		TEST_CASE("AssetCooker: products are published once and existing entries kept")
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

		TEST_CASE("AssetCooker: a failed import publishes nothing and leaves the .meta untouched")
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

		TEST_CASE("AssetCooker: the sub-asset table is rewritten only when it changes")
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

		TEST_CASE("AssetCooker: a corrupt entry is re-cooked")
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

		TEST_CASE("AssetCooker: a failed commit or .meta write fails the cook and keeps the entries already committed")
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

		TEST_CASE("AssetCooker: a source with 300 products cooks all-or-nothing below an open-file limit of 128")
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
			"AssetCooker: re-importing a glTF with reordered nodes and meshes keeps the recorded sub-asset handles")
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

			// The first model's nodes reference the sub-assets by these handles
			const Buffer metaBefore = project.ReadFile(RigMetaPath);
			const std::vector<std::string> entriesBefore = project.ListCache();
			CheckRigNodes(ReadNewModel(project, {}), handles);

			project.WriteFile(RigPath, MakeRig(true));
			const CookRun reordered = project.Cook(RigPath);
			REQUIRE(reordered.Outcome.Succeeded);
			CHECK_FALSE(HasError(reordered.Outcome.Diagnostics));
			// Every key covers the table, so the five products are new, and so is the .meta with the new indices
			CHECK(reordered.Replaces == 6);
			const Buffer metaAfter = project.ReadFile(RigMetaPath);
			CHECK_FALSE(HaveEqualBytes(metaAfter, metaBefore));
			// The new model's nodes still reference the recorded handles
			CheckRigNodes(ReadNewModel(project, entriesBefore), handles);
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

		TEST_CASE("AssetCooker: SourceDigest is the SHA-256 of the bytes that the cook read, zero when the read failed")
		{
			CookProject project;
			project.WriteShip();
			const Digest256 shipDigest = HashBytes(project.ReadFile(Testing::ShipGltfPath).GetBytes());

			// A cook that stops while publishing, then one that succeeds
			const CookRun stopped = project.CookShip(1);
			CHECK_FALSE(stopped.Outcome.Succeeded);
			CHECK(stopped.Outcome.SourceDigest == shipDigest);
			const CookRun cooked = project.CookShip();
			REQUIRE(cooked.Outcome.Succeeded);
			CHECK(cooked.Outcome.SourceDigest == shipDigest);

			// A failed import reports the digest of the bytes that it judged: the renamed hull changes the .gltf, and
			// the mast's NaN in the .bin fails the import
			project.WriteShip("Keel", true);
			const Digest256 brokenDigest = HashBytes(project.ReadFile(Testing::ShipGltfPath).GetBytes());
			REQUIRE(brokenDigest != shipDigest);
			const CookRun failed = project.CookShip();
			CHECK_FALSE(failed.Outcome.Succeeded);
			CHECK(failed.Outcome.SourceDigest == brokenDigest);

			// A source that is gone after the scan is one Error that names it, with no digest
			const AssetRegistry registry = project.Scan();
			REQUIRE(FileSystem::Remove(project.GetPath(Testing::ShipGltfPath)).IsOk());
			const CookRun unread = project.CookWith(registry, Testing::ShipGltfPath);
			CHECK_FALSE(unread.Outcome.Succeeded);
			REQUIRE(unread.Outcome.Diagnostics.size() == 1);
			const AssetDiagnostic& error = unread.Outcome.Diagnostics[0];
			CHECK(error.Severity == DiagnosticSeverity::Error);
			CHECK(error.Path == Testing::ShipGltfPath);
			CAPTURE(error.Message);
			CHECK(error.Message.find("Ship.gltf") != std::string::npos);
			CHECK(unread.Outcome.SourceDigest == Digest256{});
			CHECK(unread.Outcome.SubAssetChanges.empty());
			CHECK(unread.Replaces == 0);
		}

		TEST_CASE("AssetCooker: a Font or Script cook validates the file, publishes nothing and leaves the .meta alone")
		{
			CookProject project;
			project.WriteFile("Assets/Fonts/Body.ttf", Testing::ReadRepositoryFile(RobotoFile));
			project.WriteFile("Assets/Fonts/Broken.ttf", Buffer::Copy(std::string_view("Not a font\n")));
			project.WriteFile("Assets/Scripts/Main.lua", Buffer::Copy(std::string_view("print(\"Hello\")\n")));
			// A precompiled Lua chunk, which ReadScriptAsset refuses
			project.WriteFile("Assets/Scripts/Chunk.lua",
				Buffer::Copy(std::string_view("\x1b"
											  "Lua")));
			constexpr std::array<ValidatedFile, 4> Files = { {
				{ "Assets/Fonts/Body.ttf", true },
				{ "Assets/Fonts/Broken.ttf", false },
				{ "Assets/Scripts/Main.lua", true },
				{ "Assets/Scripts/Chunk.lua", false },
			} };
			for (const ValidatedFile& file : Files)
			{
				CAPTURE(file.Path);
				const AssetRegistry registry = project.Scan();
				const std::string metaPath = std::string(file.Path) + ".meta";
				const Buffer meta = project.ReadFile(metaPath);
				const Digest256 digest = HashBytes(project.ReadFile(file.Path).GetBytes());

				const CookRun run = project.CookWith(registry, file.Path);
				CHECK(run.Outcome.Succeeded == file.IsValid);
				CHECK(HasError(run.Outcome.Diagnostics) == !file.IsValid);
				CHECK(run.Outcome.SubAssetChanges.empty());
				CHECK(run.Outcome.SourceDigest == digest);
				// Nothing is published: the cache stays empty, and the .meta keeps its bytes
				CHECK(run.Replaces == 0);
				const std::vector<std::string> entries = project.ListCache();
				CHECK(entries.empty());
				const Buffer metaAfter = project.ReadFile(metaPath);
				CHECK(HaveEqualBytes(metaAfter, meta));
			}
		}

		TEST_CASE(
			"AssetCooker: CookSource keys each product by the matched table and the digests of the source and its "
			"dependencies")
		{
			const Testing::TempDirectory directory;
			const auto write = [&directory](std::string_view path, std::span<const std::byte> bytes) {
				const std::string file = JoinPath(directory.GetPath(), path);
				REQUIRE(FileSystem::CreateDirectories(GetParentPath(file)).IsOk());
				REQUIRE(FileSystem::WriteFileAtomic(file, bytes).IsOk());
			};
			const Testing::GltfDocument deck = MakeDeck();
			const Buffer gltf = deck.ToGltf("Deck.bin");
			write("Models/Deck.gltf", gltf.GetBytes());
			write("Models/Deck.bin", deck.GetBinary());
			const std::string file = JoinPath(directory.GetPath(), "Models/Deck.gltf");
			const std::string output = JoinPath(directory.GetPath(), "Cooked");
			REQUIRE(FileSystem::CreateDirectories(output).IsOk());

			// Deck.png is missing: a nullopt key input, a warning, and no product for its Texture sub-asset. The empty
			// isTaken function takes no handle.
			const ImportSource first = Testing::RequireValue(
				ReadImportSource(file, DeckPath, AssetType::Model, Testing::ImportSourceHandle, ModelImportSettings{}));
			REQUIRE(first.Files.size() == 2);
			REQUIRE_FALSE(first.Files[1].Bytes.has_value());
			const CookOutput cooked = CookSource(AssetType::Model, first, {}, output, {});
			REQUIRE(cooked.Succeeded);
			CHECK(CountWarnings(cooked.Diagnostics) > 0);
			// The table in .meta order, every entry Added with the source's path
			REQUIRE(cooked.SubAssets.size() == 3);
			CHECK(cooked.SubAssets[0].Kind == AssetType::Material);
			CHECK(cooked.SubAssets[1].Kind == AssetType::Mesh);
			CHECK(cooked.SubAssets[2].Kind == AssetType::Texture);
			REQUIRE(cooked.SubAssetChanges.size() == 3);
			for (size_t index = 0; index < cooked.SubAssetChanges.size(); ++index)
			{
				const SubAssetChange& change = cooked.SubAssetChanges[index];
				CAPTURE(index);
				CHECK(change.Status == SubAssetStatus::Added);
				CHECK(change.Path == DeckPath);
				CHECK(change.Handle == cooked.SubAssets[index].Handle);
			}
			constexpr std::array<ExpectedProduct, 3> FirstProducts = { {
				{ AssetType::Model, 0 },
				{ AssetType::Mesh, 0 },
				{ AssetType::Material, 0 },
			} };
			CheckModelProducts(cooked, first, output, FirstProducts);

			// Deck.png appears: its digest is a key input, so every key changes, and its Texture product comes first
			Image image(2, 2, ImageFormat::RGBA8);
			const std::span<std::byte> pixels = image.GetPixels();
			for (size_t index = 0; index < pixels.size(); ++index)
				pixels[index] = static_cast<std::byte>((index * 37u + 11u) & 0xFFu);
			const Buffer png = Testing::RequireValue(image.EncodePNG());
			write("Models/Deck.png", png.GetBytes());
			const ImportSource second = Testing::RequireValue(
				ReadImportSource(file, DeckPath, AssetType::Model, Testing::ImportSourceHandle, ModelImportSettings{}));
			REQUIRE(second.Files.size() == 2);
			REQUIRE(second.Files[1].Bytes.has_value());
			const CookOutput recooked =
				CookSource(AssetType::Model, second, cooked.SubAssets, output, [](AssetHandle) { return false; });
			REQUIRE(recooked.Succeeded);
			CHECK(recooked.SubAssetChanges.empty());
			REQUIRE(recooked.SubAssets.size() == cooked.SubAssets.size());
			for (size_t index = 0; index < recooked.SubAssets.size(); ++index)
				CHECK(recooked.SubAssets[index].Handle == cooked.SubAssets[index].Handle);
			constexpr std::array<ExpectedProduct, 4> SecondProducts = { {
				{ AssetType::Texture, 0 },
				{ AssetType::Model, 0 },
				{ AssetType::Mesh, 0 },
				{ AssetType::Material, 0 },
			} };
			CheckModelProducts(recooked, second, output, SecondProducts);
			for (size_t index = 0; index < cooked.Products.size(); ++index)
			{
				CAPTURE(index);
				CHECK(recooked.Products[index + 1].Key != cooked.Products[index].Key);
			}
			// The first cook's entries stay beside the new ones; nothing else is in the directory
			const std::vector<std::string> names = ListNames(output);
			CHECK(names.size() == cooked.Products.size() + recooked.Products.size());
		}

		TEST_CASE("AssetCooker: CookSource refuses a missing output directory with an Error and publishes nothing")
		{
			const Testing::TempDirectory directory;
			const Testing::ShipFiles ship = Testing::MakeShipFiles("Hull", false);
			REQUIRE(FileSystem::CreateDirectories(JoinPath(directory.GetPath(), "Models")).IsOk());
			REQUIRE(FileSystem::WriteFileAtomic(JoinPath(directory.GetPath(), "Models/Ship.gltf"), ship.Gltf.GetBytes())
					.IsOk());
			REQUIRE(FileSystem::WriteFileAtomic(JoinPath(directory.GetPath(), "Models/Ship.bin"), ship.Bin.GetBytes())
					.IsOk());
			const ImportSource source =
				Testing::RequireValue(ReadImportSource(JoinPath(directory.GetPath(), "Models/Ship.gltf"),
					Testing::ShipGltfPath, AssetType::Model, Testing::ImportSourceHandle, ModelImportSettings{}));
			const ImportSource font =
				Testing::RequireValue(ReadImportSource(JoinPath(Testing::GetRepositoryDirectory(), RobotoFile),
					"Assets/Fonts/Body.ttf", AssetType::Font, Testing::ImportSourceHandle, std::monostate{}));
			// A recorded table, which a failed cook returns as it is
			const std::vector<SubAssetRecord> recorded = {
				{ .Handle = AssetHandle(0x6a1f00d2c4b39e57), .Kind = AssetType::Mesh, .Index = 0, .Name = "Hull" },
			};

			const std::string missing = JoinPath(directory.GetPath(), "Missing/Cooked");
			for (const ImportSource* cooked : { &source, &font })
			{
				CAPTURE(cooked->Path);
				const bool isModel = cooked == &source;
				const CookOutput output = CookSource(isModel ? AssetType::Model : AssetType::Font, *cooked,
					isModel ? std::span<const SubAssetRecord>(recorded) : std::span<const SubAssetRecord>(), missing,
					{});
				CHECK_FALSE(output.Succeeded);
				REQUIRE(output.Diagnostics.size() == 1);
				CHECK(IsError(output.Diagnostics[0]));
				CHECK(output.Diagnostics[0].Path == cooked->Path);
				CAPTURE(output.Diagnostics[0].Message);
				CHECK(output.Diagnostics[0].Message.find(missing) != std::string::npos);
				CHECK(output.Products.empty());
				CHECK(output.SubAssetChanges.empty());
				REQUIRE(output.SubAssets.size() == (isModel ? recorded.size() : size_t{ 0 }));
				if (isModel)
					CHECK(output.SubAssets[0].Handle == recorded[0].Handle);
			}
			CHECK_FALSE(FileSystem::Exists(JoinPath(directory.GetPath(), "Missing")));

			// A file where the directory belongs is no output directory either
			const std::string notDirectory = JoinPath(directory.GetPath(), "Cooked.txt");
			REQUIRE(FileSystem::WriteFileAtomic(notDirectory, ship.Bin.GetBytes()).IsOk());
			const CookOutput onFile = CookSource(AssetType::Model, source, recorded, notDirectory, {});
			CHECK_FALSE(onFile.Succeeded);
			CHECK(CountErrors(onFile.Diagnostics) == 1);
			CHECK(onFile.Products.empty());

			// Into an existing directory the ship publishes its products; the font is validated and publishes none
			const std::string output = JoinPath(directory.GetPath(), "Cooked");
			REQUIRE(FileSystem::CreateDirectories(output).IsOk());
			const CookOutput validated = CookSource(AssetType::Font, font, {}, output, {});
			CHECK(validated.Succeeded);
			CHECK(validated.Products.empty());
			const std::vector<std::string> afterFont = ListNames(output);
			CHECK(afterFont.empty());
			const CookOutput published = CookSource(AssetType::Model, source, {}, output, {});
			CHECK(published.Succeeded);
			CHECK(published.Products.size() == 4);
			const std::vector<std::string> afterShip = ListNames(output);
			CHECK(afterShip.size() == 4);
		}

		TEST_CASE("AssetCooker: as a ProjectDirectorySource's cook function it publishes what the source reads")
		{
			// The data source names each entry by the key of the table that its registry holds, and serves a font only
			// with the digest of a successful validation (Q-c): after the scan that cooks the new ship and validates
			// the new font, every read is a cache hit or a validated font, with no other cook
			CookProject project;
			project.WriteShip();
			project.WriteFile("Assets/Fonts/Body.ttf", Testing::ReadRepositoryFile(RobotoFile));
			const VirtualFileSystem fileSystem;
			ProjectDirectorySource source(project.GetDirectory(), fileSystem, ProjectAccess::ReadWrite);
			const AssetCooker cooker(project.GetDirectory());
			size_t cooks = 0;
			source.SetCookFunction([&cooker, &cooks](const AssetMetadata& metadata, const AssetRegistry& registry) {
				++cooks;
				return cooker.Cook(metadata, registry);
			});

			AssetRegistry registry;
			const AssetRefreshReport report = source.Scan(registry);
			for (const AssetDiagnostic& diagnostic : report.Diagnostics)
			{
				INFO(diagnostic.Path, ": ", diagnostic.Message);
				CHECK(diagnostic.Severity != DiagnosticSeverity::Error);
			}
			CHECK(cooks == 2);
			const AssetHandle ship = registry.FindByPath(Testing::ShipGltfPath);
			const AssetMetadata* shipRecord = registry.Find(ship);
			REQUIRE(shipRecord != nullptr);
			const std::vector<const AssetMetadata*> subAssets = registry.GetSubAssets(ship);
			CHECK(subAssets.size() == 3);

			const Result<Buffer> model = source.ReadRuntimeData(*shipRecord, registry);
			REQUIRE(model.IsOk());
			CHECK(ReadCookedModel(model.GetValue()).IsOk());
			for (const AssetMetadata* subAsset : subAssets)
			{
				CAPTURE(subAsset->Name);
				const Result<Buffer> bytes = source.ReadRuntimeData(*subAsset, registry);
				CHECK(bytes.IsOk());
			}
			const AssetMetadata* font = registry.Find(registry.FindByPath("Assets/Fonts/Body.ttf"));
			REQUIRE(font != nullptr);
			const Result<Buffer> fontBytes = source.ReadRuntimeData(*font, registry);
			CHECK(fontBytes.IsOk());
			CHECK(cooks == 2);
		}

		TEST_CASE("AssetCooker: as a ProjectDirectorySource's cook function a model whose image is missing cooks once "
				  "until the image appears")
		{
			// Design/Assets.md §3.2: the deck cooks with a warning and without the Texture product of its missing
			// Deck.png, which its .meta still lists. The source remembers that product as unpublished for these key
			// inputs (A12), so later scans and reads cook nothing until Deck.png, a key input, appears.
			CookProject project;
			const Testing::GltfDocument deck = MakeDeck();
			project.WriteFile(DeckPath, deck.ToGltf("Deck.bin"));
			project.WriteFile("Assets/Models/Deck.bin", Buffer::Copy(deck.GetBinary()));
			const VirtualFileSystem fileSystem;
			ProjectDirectorySource source(project.GetDirectory(), fileSystem, ProjectAccess::ReadWrite);
			const AssetCooker cooker(project.GetDirectory());
			size_t deckCooks = 0;
			source.SetCookFunction([&cooker, &deckCooks](const AssetMetadata& metadata, const AssetRegistry& registry) {
				if (metadata.Path == DeckPath)
					++deckCooks;
				return cooker.Cook(metadata, registry);
			});

			AssetRegistry registry;
			const AssetRefreshReport first = source.Scan(registry);
			CHECK(deckCooks == 1);
			CHECK(CountWarnings(first.Diagnostics) > 0);
			const AssetHandle deckHandle = registry.FindByPath(DeckPath);
			AssetHandle textureHandle;
			for (const AssetMetadata* subAsset : registry.GetSubAssets(deckHandle))
			{
				if (subAsset->Type == AssetType::Texture)
					textureHandle = subAsset->Handle;
			}
			REQUIRE(textureHandle.IsValid());
			const auto readTexture = [&]() {
				const AssetMetadata* texture = registry.Find(textureHandle);
				REQUIRE(texture != nullptr);
				return source.ReadRuntimeData(*texture, registry);
			};

			// Nothing changed: neither a scan nor a read of the texture cooks the deck again
			const AssetRefreshReport second = source.Scan(registry);
			CHECK(second.Diagnostics.empty());
			const Result<Buffer> unpublished = readTexture();
			REQUIRE_FALSE(unpublished.IsOk());
			CHECK(unpublished.GetError().Code == ErrorCode::NotFound);
			const AssetRefreshReport third = source.Scan(registry);
			CHECK(third.Diagnostics.empty());
			CHECK(deckCooks == 1);

			// Deck.png appears: the deck cooks once more, now with its texture, which every later read serves
			Image image(2, 2, ImageFormat::RGBA8);
			const std::span<std::byte> pixels = image.GetPixels();
			for (size_t index = 0; index < pixels.size(); ++index)
				pixels[index] = static_cast<std::byte>((index * 37u + 11u) & 0xFFu);
			project.WriteFile("Assets/Models/Deck.png", Testing::RequireValue(image.EncodePNG()));
			const AssetRefreshReport added = source.Scan(registry);
			CHECK(deckCooks == 2);
			CHECK(CountWarnings(added.Diagnostics) == 0);
			const Result<Buffer> texture = readTexture();
			REQUIRE(texture.IsOk());
			CHECK(ReadCookedPayload(texture.GetValue().GetBytes(), AssetType::Texture).IsOk());
			const AssetRefreshReport fourth = source.Scan(registry);
			CHECK(fourth.Diagnostics.empty());
			CHECK(deckCooks == 2);
		}

		TEST_CASE("AssetCooker: ReadImportSource reads a model's files beside it, and a missing one as nullopt")
		{
			// The model lies in Models/ of the directory and has the project path Assets/Vessels/Ship.gltf: its
			// buffer lies beside it, one image in a folder below it, and the other image is missing
			const Testing::TempDirectory directory;
			const auto write = [&directory](std::string_view path, std::span<const std::byte> bytes) {
				const std::string file = JoinPath(directory.GetPath(), path);
				REQUIRE(FileSystem::CreateDirectories(GetParentPath(file)).IsOk());
				REQUIRE(FileSystem::WriteFileAtomic(file, bytes).IsOk());
			};
			Testing::GltfDocument document;
			constexpr std::array<float, 9> Positions = { 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, -1.0f };
			const uint32_t positions = document.AddFloatAccessor(Positions, "VEC3");
			const uint32_t mesh =
				document.AddMesh(Testing::GltfDocument::MakePrimitive(JSON{ { "POSITION", positions } }), "Hull");
			document.AddNode(JSON{ { "mesh", mesh }, { "name", "Hull" } });
			document.Add("images", JSON{ { "uri", "Textures/Deck.png" } });
			document.Add("images", JSON{ { "uri", "Textures/Gone.png" } });
			const Buffer gltf = document.ToGltf("Ship.bin");
			constexpr std::array<std::byte, 4> Deck = { std::byte{ 1 }, std::byte{ 2 }, std::byte{ 3 },
				std::byte{ 4 } };
			write("Models/Ship.gltf", gltf.GetBytes());
			write("Models/Ship.bin", document.GetBinary());
			write("Models/Textures/Deck.png", Deck);
			const std::string file = JoinPath(directory.GetPath(), "Models/Ship.gltf");
			constexpr std::string_view ShipPath = "Assets/Vessels/Ship.gltf";

			ModelImportSettings settings;
			settings.Scale = 2.0f;
			const ImportSource source = Testing::RequireValue(
				ReadImportSource(file, ShipPath, AssetType::Model, Testing::ImportSourceHandle, settings));
			CHECK(source.Path == ShipPath);
			CHECK(std::ranges::equal(source.Bytes.GetBytes(), gltf.GetBytes()));
			CHECK(source.Handle == Testing::ImportSourceHandle);
			const auto* sourceSettings = std::get_if<ModelImportSettings>(&source.Settings);
			REQUIRE(sourceSettings != nullptr);
			CHECK(sourceSettings->Scale == 2.0f);
			// FindGltfDependencies' list, buffers before images, under the project path's folder
			REQUIRE(source.Files.size() == 3);
			CHECK(source.Files[0].Path == "Assets/Vessels/Ship.bin");
			REQUIRE(source.Files[0].Bytes.has_value());
			CHECK(std::ranges::equal(GetFileBytes(source.Files[0]), document.GetBinary()));
			CHECK(source.Files[1].Path == "Assets/Vessels/Textures/Deck.png");
			REQUIRE(source.Files[1].Bytes.has_value());
			CHECK(std::ranges::equal(GetFileBytes(source.Files[1]), Deck));
			CHECK(source.Files[2].Path == "Assets/Vessels/Textures/Gone.png");
			CHECK_FALSE(source.Files[2].Bytes.has_value());

			// A model at the project's root finds its files at the same places beside it
			const ImportSource root = Testing::RequireValue(
				ReadImportSource(file, "Ship.gltf", AssetType::Model, Testing::ImportSourceHandle, settings));
			REQUIRE(root.Files.size() == 3);
			CHECK(root.Files[1].Path == "Textures/Deck.png");
			CHECK(root.Files[1].Bytes.has_value());

			// Other types have no dependency list
			const std::string deckFile = JoinPath(directory.GetPath(), "Models/Textures/Deck.png");
			const ImportSource texture = Testing::RequireValue(ReadImportSource(
				deckFile, "Assets/Deck.png", AssetType::Texture, Testing::ImportSourceHandle, TextureImportSettings{}));
			CHECK(std::ranges::equal(texture.Bytes.GetBytes(), Deck));
			CHECK(texture.Files.empty());

			// A path outside the project, a missing source and a dependency that exists but cannot be read fail
			const Result<ImportSource> outside =
				ReadImportSource(file, "../Ship.gltf", AssetType::Model, Testing::ImportSourceHandle, settings);
			REQUIRE_FALSE(outside.IsOk());
			CHECK(outside.GetError().Code == ErrorCode::PathOutsideProject);
			const Result<ImportSource> missing = ReadImportSource(JoinPath(directory.GetPath(), "Models/Missing.gltf"),
				ShipPath, AssetType::Model, Testing::ImportSourceHandle, settings);
			REQUIRE_FALSE(missing.IsOk());
			CHECK(missing.GetError().Code == ErrorCode::NotFound);
			REQUIRE(FileSystem::CreateDirectories(JoinPath(directory.GetPath(), "Models/Textures/Gone.png")).IsOk());
			const Result<ImportSource> unreadable =
				ReadImportSource(file, ShipPath, AssetType::Model, Testing::ImportSourceHandle, settings);
			REQUIRE_FALSE(unreadable.IsOk());
			CHECK(unreadable.GetError().Code == ErrorCode::IOError);
		}
	}

}
