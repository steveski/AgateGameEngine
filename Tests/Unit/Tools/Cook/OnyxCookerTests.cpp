#include "oxpch.h"

#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/CookKey.h"
#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Asset/MeshData.h"
#include "Onyx/Asset/SubAssets.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Hash.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Platform/FileSystem.h"
#include "Onyx/Platform/Process.h"
#include "OnyxTools/Cook/AssetCooker.h"
#include "Support/TempDirectory.h"
#include "Support/Testing.h"
#include "Unit/Support/ChildProcess.h"
#include "Unit/Tools/Cook/ShipFiles.h"
#include "Unit/Tools/Import/ImportCapture.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		// The OnyxCooker built beside the tests (Design/Assets.md §8)
		std::string GetCookerPath()
		{
#if defined(_WIN32)
			return JoinPath(Testing::GetBinaryDirectory(), "OnyxCooker.exe");
#else
			return JoinPath(Testing::GetBinaryDirectory(), "OnyxCooker");
#endif
		}

		// The handle of the ship's .meta in the --meta cases, the parent of Design/Assets.md §2.2's example
		constexpr AssetHandle MetaHandle = AssetHandle(0x8f3a6c1e2b4d5f70);

		// A case's directory: the ship in Models/, the cooker's output directory Out/Cooked/, which the cooker creates,
		// and its report Report.json
		class CookerDirectory
		{
		public:
			explicit CookerDirectory(std::string_view hullName = "Hull", bool breakMast = false)
			{
				const Testing::ShipFiles ship = Testing::MakeShipFiles(hullName, breakMast);
				REQUIRE(FileSystem::CreateDirectories(GetPath("Models")).IsOk());
				REQUIRE(FileSystem::WriteFileAtomic(GetGltfFile(), ship.Gltf.GetBytes()).IsOk());
				REQUIRE(FileSystem::WriteFileAtomic(GetPath("Models/Ship.bin"), ship.Bin.GetBytes()).IsOk());
			}

			// The directory itself, which every child of the case runs in, so that a relative path stays inside it
			const std::string& GetRoot() const { return m_Directory.GetPath(); }
			std::string GetPath(std::string_view path) const { return JoinPath(m_Directory.GetPath(), path); }
			std::string GetGltfFile() const { return GetPath("Models/Ship.gltf"); }
			std::string GetMetaFile() const { return GetPath("Models/Ship.gltf.meta"); }
			std::string GetOutputDirectory() const { return GetPath("Out/Cooked"); }
			std::string GetReportFile() const { return GetPath("Report.json"); }

			// The names in Out/Cooked/, sorted; empty while the directory is missing
			std::vector<std::string> ListOutput() const
			{
				if (!FileSystem::Exists(GetOutputDirectory()))
					return {};
				const Result<std::vector<DirectoryEntry>> entries =
					FileSystem::ListDirectory(GetOutputDirectory(), false);
				REQUIRE(entries.IsOk());
				std::vector<std::string> names;
				names.reserve(entries.GetValue().size());
				for (const DirectoryEntry& entry : entries.GetValue())
					names.push_back(entry.Path);
				return names;
			}

			// Writes the ship's .meta: default settings and handle, which may be null or reserved on purpose
			void WriteMeta(AssetHandle handle) const
			{
				WriteMeta(AssetMeta{ .AssetType = AssetType::Model,
					.Handle = handle,
					.Importer = GetDefaultImportSettings(AssetType::Model) });
			}

			// Writes meta as the ship's .meta
			void WriteMeta(const AssetMeta& meta) const { WriteMetaDocument(SerializeAssetMeta(meta)); }

			// Writes document, which may break the .meta rules on purpose, as the ship's .meta
			void WriteMetaDocument(const JSON& document) const
			{
				const std::string text = Testing::RequireValue(WriteJSON(document));
				REQUIRE(FileSystem::WriteFileAtomic(GetMetaFile(), Buffer::Copy(text).GetBytes()).IsOk());
			}

			// Runs OnyxCooker on input into Out/Cooked/ with the report Report.json, with the ship's .meta when
			// withMeta
			ProcessResult CookFile(const std::string& input, bool withMeta) const
			{
				std::vector<std::string> arguments = { "--input", input, "--output", GetOutputDirectory(), "--report",
					GetReportFile() };
				if (withMeta)
				{
					arguments.emplace_back("--meta");
					arguments.push_back(GetMetaFile());
				}
				return Run(std::move(arguments));
			}

			// Runs OnyxCooker on the ship, with the ship's .meta when withMeta
			ProcessResult Cook(bool withMeta = false) const { return CookFile(GetGltfFile(), withMeta); }

			// Runs OnyxCooker with arguments in GetRoot()
			ProcessResult Run(std::vector<std::string> arguments) const
			{
				return Testing::RunChildProcess(GetCookerPath(), std::move(arguments), {}, GetRoot());
			}

			// Report.json, parsed; a missing or malformed report fails the running case
			JSON ReadReport() const
			{
				const Buffer text = Testing::RequireValue(FileSystem::ReadFile(GetReportFile()));
				return Testing::RequireValue(ParseJSON(text.GetText(), { .SourceName = "Report.json" }));
			}
		private:
			Testing::TempDirectory m_Directory;
		};

		// A copy of the member key of object when it is an array; fails the running case otherwise
		JSON RequireArray(const JSON& object, const std::string& key)
		{
			REQUIRE(object.is_object());
			const auto found = object.find(key);
			REQUIRE(found != object.end());
			REQUIRE(found->is_array());
			return *found;
		}

		// The string member key of object; "<missing>" when there is none. Never throws, so a CHECK may call it.
		std::string GetString(const JSON& object, const std::string& key)
		{
			if (!object.is_object())
				return "<missing>";
			const auto found = object.find(key);
			return found != object.end() && found->is_string() ? found->get<std::string>() : std::string("<missing>");
		}

		// The unsigned integer member key of object; nullopt when there is none. Never throws.
		std::optional<uint64_t> GetUnsigned(const JSON& object, const std::string& key)
		{
			if (!object.is_object())
				return std::nullopt;
			const auto found = object.find(key);
			if (found == object.end() || !found->is_number_unsigned())
				return std::nullopt;
			return found->get<uint64_t>();
		}

		// The parent handle of a source that OnyxCooker cooks without --meta (§8): the first 8 bytes of the source's
		// SHA-256 digest as a big-endian integer, with the top bit set
		AssetHandle GetDefaultParentHandle(const Buffer& source)
		{
			SHA256 hash;
			hash.Update(source.GetBytes());
			const std::array<std::byte, SHA256::DigestSize> digest = hash.Finalize();
			uint64_t value = 0;
			for (size_t index = 0; index < 8; ++index)
				value = (value << 8u) | std::to_integer<uint64_t>(digest[index]);
			return AssetHandle(value | (uint64_t{ 1 } << 63u));
		}

		bool HaveEqualBytes(const Buffer& first, const Buffer& second)
		{
			return std::ranges::equal(first.GetBytes(), second.GetBytes());
		}

		// The report's product (Type, Index), or null; never throws, so a CHECK may call it
		const JSON* FindReportProduct(const JSON& products, AssetType type, uint32_t index)
		{
			if (!products.is_array())
				return nullptr;
			for (const JSON& product : products)
			{
				if (ParseAssetType(GetString(product, "Type")) == type && GetUnsigned(product, "Index") == index)
					return &product;
			}
			return nullptr;
		}

		// Checks run, a failed cook in directory: exit 1, a report in Report.json and on stdout with an Error (at the
		// JSON Pointer pointer, unless it is empty), no product listed and nothing in the output directory
		void CheckFailedCook(const CookerDirectory& directory, const ProcessResult& run, std::string_view pointer = {})
		{
			CAPTURE(run.Stderr);
			CHECK(run.Exit.Kind == ProcessExitKind::Exited);
			CHECK(run.Exit.Code == 1);
			const JSON report = directory.ReadReport();
			const JSON printed = Testing::RequireValue(ParseJSON(run.Stdout, { .SourceName = "stdout" }));
			CHECK(printed == report);
			const JSON diagnostics = RequireArray(report, "Diagnostics");
			const std::string diagnosticsText = diagnostics.dump(-1, ' ', false, JSON::error_handler_t::replace);
			CAPTURE(diagnosticsText);
			bool hasError = false;
			for (const JSON& diagnostic : diagnostics)
			{
				hasError = hasError
					|| (GetString(diagnostic, "Severity") == "Error"
						&& (pointer.empty() || GetString(diagnostic, "Pointer") == pointer));
			}
			CHECK(hasError);
			const JSON products = RequireArray(report, "Products");
			CHECK(products.empty());
			const std::vector<std::string> output = directory.ListOutput();
			CHECK(output.empty());
			// The Error is logged on stderr too, after the project path of its file and its pointer
			CHECK(run.Stderr.find("[error] Assets/") != std::string::npos);
			if (!pointer.empty())
				CHECK(run.Stderr.find(" at " + std::string(pointer) + ": ") != std::string::npos);
		}

		// Checks a successful cook's report and its output directory output, which the cooker created: the report is a
		// document of Type CookReport (Arch section 8.2), and output holds the ship's four products and nothing else
		void CheckCreatedOutput(const JSON& report, const std::string& output)
		{
			CHECK(GetUnsigned(report, "FormatVersion") == 1);
			CHECK(GetString(report, "Type") == "CookReport");
			const JSON diagnostics = RequireArray(report, "Diagnostics");
			for (const JSON& diagnostic : diagnostics)
				CHECK(GetString(diagnostic, "Severity") != "Error");

			const JSON products = RequireArray(report, "Products");
			REQUIRE(products.size() == 4);
			std::vector<std::string> files;
			files.reserve(products.size());
			for (const JSON& product : products)
				files.push_back(GetString(product, "File"));
			std::ranges::sort(files);
			const Result<std::vector<DirectoryEntry>> entries = FileSystem::ListDirectory(output, false);
			REQUIRE(entries.IsOk());
			std::vector<std::string> names;
			names.reserve(entries.GetValue().size());
			for (const DirectoryEntry& entry : entries.GetValue())
				names.push_back(entry.Path);
			std::ranges::sort(names);
			CHECK(names == files);
		}

		// Runs OnyxCooker's engine form on source into output, in directory, and checks that it fails: exit 1, a first
		// Error log line that names the file at fault, faultyFile, nothing on stdout and no output file
		void CheckFailedEnvironmentCook(const CookerDirectory& directory, const std::string& source,
			const std::string& output, const std::string& faultyFile)
		{
			const ProcessResult run = directory.Run({ "--engine-environment", "--input", source, "--output", output });
			CAPTURE(run.Stderr);
			CHECK(run.Exit.Kind == ProcessExitKind::Exited);
			CHECK(run.Exit.Code == 1);
			CHECK(run.Stdout.empty());
			const size_t error = run.Stderr.find("[error] ");
			REQUIRE(error != std::string::npos);
			const size_t lineEnd = run.Stderr.find('\n', error);
			const std::string errorLine =
				run.Stderr.substr(error, lineEnd == std::string::npos ? std::string::npos : lineEnd - error);
			CHECK(errorLine.find(faultyFile) != std::string::npos);
			CHECK_FALSE(FileSystem::Exists(output));
		}

	}

	TEST_SUITE("Tools")
	{
		TEST_CASE("OnyxCooker: cooks a glTF and lists its sub-assets and handles")
		{
			const CookerDirectory directory;
			const ProcessResult run = directory.Cook();
			CAPTURE(run.Stderr);
			REQUIRE(run.Exit.Kind == ProcessExitKind::Exited);
			REQUIRE(run.Exit.Code == 0);
			const JSON report = directory.ReadReport();

			// The report goes to stdout too, and --report writes it as canonical text
			const JSON printed = Testing::RequireValue(ParseJSON(run.Stdout, { .SourceName = "stdout" }));
			CHECK(printed == report);
			const Buffer reportText = Testing::RequireValue(FileSystem::ReadFile(directory.GetReportFile()));
			const std::string canonical = Testing::RequireValue(WriteJSON(report));
			CHECK(reportText.GetText() == canonical);

			// The reference: the same source cooked in process with the parent handle that OnyxCooker derives
			const Buffer gltf = Testing::RequireValue(FileSystem::ReadFile(directory.GetGltfFile()));
			const AssetHandle parent = GetDefaultParentHandle(gltf);
			const ImportSource source = Testing::RequireValue(ReadImportSource(directory.GetGltfFile(),
				Testing::ShipGltfPath, AssetType::Model, parent, GetDefaultImportSettings(AssetType::Model)));
			const std::string referenceDirectory = directory.GetPath("Reference");
			REQUIRE(FileSystem::CreateDirectories(referenceDirectory).IsOk());
			const CookOutput reference = CookSource(AssetType::Model, source, {}, referenceDirectory, {});
			REQUIRE(reference.Succeeded);
			REQUIRE(reference.Products.size() == 4);

			// Products: (Model, 0), (Mesh, 0), (Mesh, 1), (Material, 0) with equal keys and bytes
			const JSON products = RequireArray(report, "Products");
			REQUIRE(products.size() == reference.Products.size());
			for (size_t index = 0; index < products.size(); ++index)
			{
				CAPTURE(index);
				const JSON& product = products[index];
				const CookedProduct& expected = reference.Products[index];
				CHECK(ParseAssetType(GetString(product, "Type")) == expected.Type);
				CHECK(GetUnsigned(product, "Index") == expected.Index);
				CHECK(GetString(product, "Name") == expected.Name);
				CHECK(GetString(product, "Handle") == expected.Handle.ToString());
				CHECK(GetString(product, "Key") == ToHex(expected.Key));
				// File is relative to --output: the entry's name in the flat output directory
				const std::string file = GetString(product, "File");
				CHECK(file == GetFileName(expected.File));
				const Buffer cooked =
					Testing::RequireValue(FileSystem::ReadFile(JoinPath(directory.GetOutputDirectory(), file)));
				const Buffer expectedBytes = Testing::RequireValue(FileSystem::ReadFile(expected.File));
				CHECK(HaveEqualBytes(cooked, expectedBytes));
			}
			CHECK(GetString(products[0], "Handle") == parent.ToString());
			// The missing output directories were created, and hold the products only
			const std::vector<std::string> output = directory.ListOutput();
			CHECK(output.size() == reference.Products.size());
			// The cooker never writes a .meta
			CHECK_FALSE(FileSystem::Exists(directory.GetMetaFile()));

			// SubAssets: the first-import table under that parent, in .meta order
			const JSON subAssets = RequireArray(report, "SubAssets");
			REQUIRE(subAssets.size() == reference.SubAssets.size());
			REQUIRE(subAssets.size() == 3);
			for (size_t index = 0; index < subAssets.size(); ++index)
			{
				CAPTURE(index);
				const SubAssetRecord& expected = reference.SubAssets[index];
				CHECK(GetString(subAssets[index], "Handle") == expected.Handle.ToString());
				CHECK(ParseAssetType(GetString(subAssets[index], "Kind")) == expected.Kind);
				CHECK(GetUnsigned(subAssets[index], "Index") == expected.Index);
				CHECK(GetString(subAssets[index], "Name") == expected.Name);
			}

			const JSON diagnostics = RequireArray(report, "Diagnostics");
			for (const JSON& diagnostic : diagnostics)
				CHECK(GetString(diagnostic, "Severity") != "Error");
		}

		TEST_CASE("OnyxCooker: a cook with a warning exits 0 and reports it")
		{
			// An extension that extensionsUsed names and the importer does not implement is a Warning (Design/Assets.md
			// section 3.2): the cook succeeds and publishes its products
			const CookerDirectory directory;
			const Buffer gltfText = Testing::RequireValue(FileSystem::ReadFile(directory.GetGltfFile()));
			JSON gltf = Testing::RequireValue(ParseJSON(gltfText.GetText(), { .SourceName = "Ship.gltf" }));
			gltf["extensionsUsed"] = JSON::array({ "EXT_onyx_unknown" });
			const std::string text = Testing::RequireValue(WriteJSON(gltf));
			REQUIRE(FileSystem::WriteFileAtomic(directory.GetGltfFile(), Buffer::Copy(text).GetBytes()).IsOk());

			const ProcessResult run = directory.Cook();
			CAPTURE(run.Stderr);
			REQUIRE(run.Exit.Kind == ProcessExitKind::Exited);
			CHECK(run.Exit.Code == 0);
			const JSON report = directory.ReadReport();
			const JSON diagnostics = RequireArray(report, "Diagnostics");
			REQUIRE(diagnostics.size() == 1);
			CHECK(GetString(diagnostics[0], "Severity") == "Warning");
			CHECK(GetString(diagnostics[0], "Path") == "Assets/Ship.gltf");
			CHECK(GetString(diagnostics[0], "Pointer") == "/extensionsUsed/0");
			const JSON products = RequireArray(report, "Products");
			CHECK(products.size() == 4);
			const std::vector<std::string> output = directory.ListOutput();
			CHECK(output.size() == 4);
			// The warning is logged on stderr at its severity
			CHECK(run.Stderr.find("[warning] Assets/Ship.gltf at /extensionsUsed/0: ") != std::string::npos);
		}

		TEST_CASE("OnyxCooker: an unknown flag exits 2")
		{
			const CookerDirectory directory;
			const std::string environment = JoinPath(directory.GetOutputDirectory(), "Sky.oxenv");
			std::vector<std::string> arguments;
			SUBCASE("An unknown flag")
			{
				arguments = { "--input", directory.GetGltfFile(), "--output", directory.GetOutputDirectory(),
					"--colour", "red" };
			}
			SUBCASE("No output")
			{
				arguments = { "--input", directory.GetGltfFile() };
			}
			SUBCASE("No arguments")
			{
				arguments = {};
			}
			SUBCASE("A flag without its value")
			{
				arguments = { "--input", directory.GetGltfFile(), "--output" };
			}
			SUBCASE("A flag as the value of another")
			{
				// The output directory was forgotten: the cooker never cooks into a directory named "--report"
				arguments = { "--input", directory.GetGltfFile(), "--output", "--report", directory.GetReportFile() };
			}
			SUBCASE("An empty value")
			{
				arguments = { "--input", "", "--output", directory.GetOutputDirectory() };
			}
			SUBCASE("A flag given twice")
			{
				arguments = { "--input", directory.GetGltfFile(), "--output", directory.GetOutputDirectory(), "--input",
					directory.GetGltfFile() };
			}
			SUBCASE("A positional argument")
			{
				arguments = { directory.GetGltfFile(), "--output", directory.GetOutputDirectory() };
			}
			SUBCASE("--meta in the engine form")
			{
				arguments = { "--engine-environment", "--input", directory.GetGltfFile(), "--output", environment,
					"--meta", directory.GetMetaFile() };
			}
			SUBCASE("--report in the engine form")
			{
				arguments = { "--engine-environment", "--input", directory.GetGltfFile(), "--output", environment,
					"--report", directory.GetReportFile() };
			}
			SUBCASE("The engine form without --input")
			{
				arguments = { "--engine-environment", "--output", environment };
			}

			const ProcessResult run = directory.Run(arguments);
			CAPTURE(run.Stderr);
			CHECK(run.Exit.Kind == ProcessExitKind::Exited);
			CHECK(run.Exit.Code == 2);
			// A usage error prints the usage on stderr, and it writes nothing: no report, no product, no environment
			CHECK(run.Stdout.empty());
			CHECK(run.Stderr.find("Usage:") != std::string::npos);
			CHECK_FALSE(FileSystem::Exists(directory.GetReportFile()));
			CHECK_FALSE(FileSystem::Exists(directory.GetPath("Out")));
			const std::vector<std::string> output = directory.ListOutput();
			CHECK(output.empty());
		}

		TEST_CASE("OnyxCooker: an import error exits 1")
		{
			// Each error diagnostic fails the cook: the report names it, at its JSON Pointer where it has one, and
			// nothing is published
			SUBCASE("The mast's NaN position fails the import")
			{
				const CookerDirectory directory("Hull", true);
				CheckFailedCook(directory, directory.Cook());
			}
			SUBCASE("A --meta with a reserved handle")
			{
				// A null or reserved handle in --meta is an Error (section 2.2, section 8)
				const CookerDirectory directory;
				directory.WriteMeta(AssetHandle(0x1234));
				CheckFailedCook(directory, directory.Cook(true), "/Handle");
			}
			SUBCASE("A --meta with a null handle")
			{
				const CookerDirectory directory;
				directory.WriteMeta(AssetHandle());
				CheckFailedCook(directory, directory.Cook(true), "/Handle");
			}
			SUBCASE("A --meta whose sub-asset has a reserved handle, in a row out of .meta order")
			{
				// The reader sorts the rows; the pointer names the row as the file holds it, Material 0 written last
				const CookerDirectory directory;
				JSON document = SerializeAssetMeta(AssetMeta{ .AssetType = AssetType::Model,
					.Handle = MetaHandle,
					.Importer = GetDefaultImportSettings(AssetType::Model),
					.SubAssets = {
						{ .Handle = AssetHandle(0x1234), .Kind = AssetType::Material, .Index = 0, .Name = "Paint" },
						{ .Handle = AssetHandle(0x9a3c00000000a002),
							.Kind = AssetType::Mesh,
							.Index = 0,
							.Name = "Hull" },
						{ .Handle = AssetHandle(0x9a3c00000000a003),
							.Kind = AssetType::Mesh,
							.Index = 1,
							.Name = "Mast" },
					} });
				JSON& rows = document["SubAssets"];
				std::reverse(rows.begin(), rows.end());
				directory.WriteMetaDocument(document);
				CheckFailedCook(directory, directory.Cook(true), "/SubAssets/2/Handle");
			}
			SUBCASE("A --meta whose sub-asset has the source's handle")
			{
				// One handle would name two assets
				const CookerDirectory directory;
				directory.WriteMeta(AssetMeta{ .AssetType = AssetType::Model,
					.Handle = MetaHandle,
					.Importer = GetDefaultImportSettings(AssetType::Model),
					.SubAssets = {
						{ .Handle = AssetHandle(0x9a3c00000000a001),
							.Kind = AssetType::Material,
							.Index = 0,
							.Name = "Paint" },
						{ .Handle = MetaHandle, .Kind = AssetType::Mesh, .Index = 0, .Name = "Hull" },
						{ .Handle = AssetHandle(0x9a3c00000000a003),
							.Kind = AssetType::Mesh,
							.Index = 1,
							.Name = "Mast" },
					} });
				CheckFailedCook(directory, directory.Cook(true), "/SubAssets/1/Handle");
			}
			SUBCASE("A --meta of another asset type")
			{
				const CookerDirectory directory;
				directory.WriteMeta(AssetMeta{ .AssetType = AssetType::Texture,
					.Handle = MetaHandle,
					.Importer = GetDefaultImportSettings(AssetType::Texture) });
				CheckFailedCook(directory, directory.Cook(true), "/AssetType");
			}
			SUBCASE("A malformed --meta")
			{
				const CookerDirectory directory;
				JSON document = SerializeAssetMeta(AssetMeta{ .AssetType = AssetType::Model,
					.Handle = MetaHandle,
					.Importer = GetDefaultImportSettings(AssetType::Model) });
				document["Importer"]["Scal"] = 2;
				directory.WriteMetaDocument(document);
				CheckFailedCook(directory, directory.Cook(true), "/Importer/Scal");
			}
			SUBCASE("A source type without an importer")
			{
				const CookerDirectory directory;
				const std::string notes = directory.GetPath("Notes.txt");
				REQUIRE(
					FileSystem::WriteFileAtomic(notes, Buffer::Copy(std::string_view("Notes\n")).GetBytes()).IsOk());
				CheckFailedCook(directory, directory.CookFile(notes, false));
			}
			SUBCASE("A missing source")
			{
				const CookerDirectory directory;
				CheckFailedCook(directory, directory.CookFile(directory.GetPath("Models/Missing.gltf"), false));
			}
			SUBCASE("An engine environment that is no Radiance HDR file")
			{
				// The engine form has no report: the error goes to the log, and the output is not written
				const CookerDirectory directory;
				REQUIRE(FileSystem::CreateDirectories(directory.GetOutputDirectory()).IsOk());
				const std::string source =
					JoinPath(Testing::GetRepositoryDirectory(), "Tests/Data/HDR/Corrupt/NoSignature.hdr");
				CheckFailedEnvironmentCook(
					directory, source, JoinPath(directory.GetOutputDirectory(), "Sky.oxenv"), source);
				const std::vector<std::string> output = directory.ListOutput();
				CHECK(output.empty());
			}
			SUBCASE("An engine environment whose directory is missing")
			{
				// The build creates the directory; the cooker writes into an existing one only
				const CookerDirectory directory;
				const std::string output = JoinPath(directory.GetOutputDirectory(), "Sky.oxenv");
				CheckFailedEnvironmentCook(directory,
					JoinPath(Testing::GetRepositoryDirectory(), "Tests/Data/HDR/Gradient.hdr"), output, output);
				CHECK_FALSE(FileSystem::Exists(directory.GetPath("Out")));
			}
		}

		TEST_CASE("OnyxCooker: --meta applies its settings and recorded sub-asset handles")
		{
			// A .meta with a handle, Scale 2 and a recorded table whose handles differ from any that the source digest
			// would give: the products are those of an in-process cook with the same handle, settings and table
			const CookerDirectory directory;
			const ModelImportSettings settings = { .Scale = 2.0f };
			// In .meta order: by Kind name, then Index
			const std::vector<SubAssetRecord> recorded = {
				{ .Handle = AssetHandle(0x9a3c00000000a001), .Kind = AssetType::Material, .Index = 0, .Name = "Paint" },
				{ .Handle = AssetHandle(0x9a3c00000000a002), .Kind = AssetType::Mesh, .Index = 0, .Name = "Hull" },
				{ .Handle = AssetHandle(0x9a3c00000000a003), .Kind = AssetType::Mesh, .Index = 1, .Name = "Mast" },
			};
			directory.WriteMeta(AssetMeta{
				.AssetType = AssetType::Model, .Handle = MetaHandle, .Importer = settings, .SubAssets = recorded });
			const Buffer metaBefore = Testing::RequireValue(FileSystem::ReadFile(directory.GetMetaFile()));

			const ProcessResult run = directory.Cook(true);
			CAPTURE(run.Stderr);
			REQUIRE(run.Exit.Kind == ProcessExitKind::Exited);
			REQUIRE(run.Exit.Code == 0);
			const JSON report = directory.ReadReport();

			// The reference: the same source cooked in process with the .meta's handle, settings and table
			const ImportSource source = Testing::RequireValue(ReadImportSource(
				directory.GetGltfFile(), Testing::ShipGltfPath, AssetType::Model, MetaHandle, settings));
			const std::string referenceDirectory = directory.GetPath("Reference");
			REQUIRE(FileSystem::CreateDirectories(referenceDirectory).IsOk());
			const CookOutput reference = CookSource(AssetType::Model, source, recorded, referenceDirectory, {});
			REQUIRE(reference.Succeeded);
			CHECK(reference.SubAssetChanges.empty());
			REQUIRE(reference.Products.size() == 4);

			const JSON products = RequireArray(report, "Products");
			REQUIRE(products.size() == reference.Products.size());
			for (size_t index = 0; index < products.size(); ++index)
			{
				CAPTURE(index);
				const JSON& product = products[index];
				const CookedProduct& expected = reference.Products[index];
				CHECK(ParseAssetType(GetString(product, "Type")) == expected.Type);
				CHECK(GetUnsigned(product, "Index") == expected.Index);
				CHECK(GetString(product, "Handle") == expected.Handle.ToString());
				CHECK(GetString(product, "Key") == ToHex(expected.Key));
				const Buffer cooked = Testing::RequireValue(
					FileSystem::ReadFile(JoinPath(directory.GetOutputDirectory(), GetString(product, "File"))));
				const Buffer expectedBytes = Testing::RequireValue(FileSystem::ReadFile(expected.File));
				CHECK(HaveEqualBytes(cooked, expectedBytes));
			}

			// The source's product has the .meta's handle, and each sub-asset product its recorded one
			const JSON* model = FindReportProduct(products, AssetType::Model, 0);
			REQUIRE(model != nullptr);
			CHECK(GetString(*model, "Handle") == MetaHandle.ToString());
			for (const SubAssetRecord& record : recorded)
			{
				CAPTURE(record.Name);
				const JSON* product = FindReportProduct(products, record.Kind, record.Index);
				REQUIRE(product != nullptr);
				CHECK(GetString(*product, "Handle") == record.Handle.ToString());
			}
			const JSON subAssets = RequireArray(report, "SubAssets");
			REQUIRE(subAssets.size() == recorded.size());
			for (size_t index = 0; index < subAssets.size(); ++index)
			{
				CAPTURE(index);
				CHECK(GetString(subAssets[index], "Handle") == recorded[index].Handle.ToString());
				CHECK(GetString(subAssets[index], "Name") == recorded[index].Name);
			}

			// Scale 2 reached the meshes: the hull spans 2 m along x in the file
			const JSON* hull = FindReportProduct(products, AssetType::Mesh, 0);
			REQUIRE(hull != nullptr);
			const Buffer hullBytes = Testing::RequireValue(
				FileSystem::ReadFile(JoinPath(directory.GetOutputDirectory(), GetString(*hull, "File"))));
			const MeshData hullMesh = Testing::RequireValue(ReadCookedMesh(hullBytes));
			CHECK(hullMesh.BoundsMax.x - hullMesh.BoundsMin.x == doctest::Approx(4.0));

			// The cooker reads the .meta and never writes it
			const Buffer metaAfter = Testing::RequireValue(FileSystem::ReadFile(directory.GetMetaFile()));
			CHECK(HaveEqualBytes(metaAfter, metaBefore));
		}

		TEST_CASE("OnyxCooker: a missing output directory is created and the report is printed on stdout")
		{
			// The cooker creates the output directory with its three missing parents, and stdout carries the report
			const CookerDirectory directory;
			const std::string output = directory.GetPath("Out/Deeper/Still/Cooked");
			REQUIRE_FALSE(FileSystem::Exists(directory.GetPath("Out")));

			SUBCASE("Without --report the report goes to stdout only")
			{
				const ProcessResult run = directory.Run({ "--input", directory.GetGltfFile(), "--output", output });
				CAPTURE(run.Stderr);
				REQUIRE(run.Exit.Kind == ProcessExitKind::Exited);
				REQUIRE(run.Exit.Code == 0);
				CHECK_FALSE(run.OutputTruncated);
				CHECK_FALSE(FileSystem::Exists(directory.GetReportFile()));
				const JSON report = Testing::RequireValue(ParseJSON(run.Stdout, { .SourceName = "stdout" }));
				CheckCreatedOutput(report, output);
			}
			SUBCASE("With --report and relative paths stdout holds the --report document")
			{
				// The paths resolve against the working directory. Parsed, stdout equals the file, whose text is
				// canonical: the CR LF line ends of a Windows text-mode stdout are JSON whitespace.
				const ProcessResult run = directory.Run({ "--input", "Models/Ship.gltf", "--output",
					"Out/Deeper/Still/Cooked", "--report", "Report.json" });
				CAPTURE(run.Stderr);
				REQUIRE(run.Exit.Kind == ProcessExitKind::Exited);
				REQUIRE(run.Exit.Code == 0);
				CHECK_FALSE(run.OutputTruncated);
				const JSON report = directory.ReadReport();
				const JSON printed = Testing::RequireValue(ParseJSON(run.Stdout, { .SourceName = "stdout" }));
				CHECK(printed == report);
				const Buffer reportText = Testing::RequireValue(FileSystem::ReadFile(directory.GetReportFile()));
				const std::string canonical = Testing::RequireValue(WriteJSON(report));
				CHECK(reportText.GetText() == canonical);
				CheckCreatedOutput(report, output);
			}
			SUBCASE("A --report that cannot be written still goes to stdout and exits 1")
			{
				// The report's directory is missing; the cook itself succeeded and published its products
				const std::string reportFile = directory.GetPath("Missing/Report.json");
				const ProcessResult run =
					directory.Run({ "--input", directory.GetGltfFile(), "--output", output, "--report", reportFile });
				CAPTURE(run.Stderr);
				REQUIRE(run.Exit.Kind == ProcessExitKind::Exited);
				CHECK(run.Exit.Code == 1);
				CHECK(run.Stderr.find(reportFile) != std::string::npos);
				CHECK_FALSE(FileSystem::Exists(directory.GetPath("Missing")));
				const JSON report = Testing::RequireValue(ParseJSON(run.Stdout, { .SourceName = "stdout" }));
				CheckCreatedOutput(report, output);
			}

			// The cooker never writes a .meta
			CHECK_FALSE(FileSystem::Exists(directory.GetMetaFile()));
		}
	}

}
