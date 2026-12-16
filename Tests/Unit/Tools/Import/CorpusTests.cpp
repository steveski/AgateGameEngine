#include "oxpch.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Image.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Platform/FileSystem.h"
#include "OnyxTools/Cook/AssetCooker.h"
#include "OnyxTools/Import/AssetImporter.h"
#include "OnyxTools/Import/AudioClipImporter.h"
#include "OnyxTools/Import/EnvironmentImporter.h"
#include "OnyxTools/Import/FontImporter.h"
#include "OnyxTools/Import/GltfImporter.h"
#include "OnyxTools/Import/ImageImporter.h"
#include "Support/Testing.h"
#include "Unit/Audio/AudioClipProbeFiles.h"
#include "Unit/Tools/Import/GeneratedFiles.h"
#include "Unit/Tools/Import/GltfDocument.h"
#include "Unit/Tools/Import/ImportCapture.h"
#include "Unit/Tools/Import/PNGFiles.h"
#include "Unit/Tools/Import/RadianceFiles.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		// One folder of the corrupt-input corpus and the type of the sources it holds
		struct CorpusFolder
		{
			std::string_view Directory; // Repository path
			AssetType Type = AssetType::None;
		};

		constexpr std::string_view TestDataDirectory = "Tests/Data/";

		constexpr std::array<CorpusFolder, 5> CorpusFolders = { {
			{ "Tests/Data/Gltf/Corrupt", AssetType::Model },
			{ "Tests/Data/Textures/Corrupt", AssetType::Texture },
			{ "Tests/Data/HDR/Corrupt", AssetType::Environment },
			{ "Tests/Data/Audio/Corrupt", AssetType::AudioClip },
			{ "Tests/Data/Fonts/Corrupt", AssetType::Font },
		} };

		// How a file of the corpus fails (Testing.md §8.1: negative fixtures with exact expected diagnostics)
		enum class CorpusOutcome : uint8_t
		{
			ReadError,   // ReadImportSource fails with the row's Code, the one Error of a cook
			ImportError, // The source reads, and its import reports an Error
			Dependency   // No source: a file that a source of its folder reads, such as a glTF's .bin
		};

		// The expected outcome of one corpus file
		struct CorpusExpectation
		{
			std::string_view Path = {}; // Relative to Tests/Data
			CorpusOutcome Outcome = CorpusOutcome::ImportError;
			ErrorCode Code = ErrorCode::ParseError; // The read error's code; only a ReadError row reads it
			// The JSON Pointer of the Error, empty for formats without one, and a fragment of its sentence: an import
			// Error's message, or a read error's message, then ": " and its hint when it has one
			std::string_view Pointer = {};
			std::string_view Fragment = {};
		};

		// Every file of the corpus folders; a file without a row, or a row without its file, fails the Corpus case
		constexpr std::array<CorpusExpectation, 22> CorpusExpectations = { {
			{ .Path = "Gltf/Corrupt/BadGLB.glb",
				.Outcome = CorpusOutcome::ReadError,
				.Fragment = "the .glb JSON chunk declares 884 bytes, but 864 follow its header" },
			{ .Path = "Gltf/Corrupt/DotDotURI.gltf",
				.Outcome = CorpusOutcome::ReadError,
				.Code = ErrorCode::PathOutsideProject,
				.Pointer = "/buffers/0/uri",
				.Fragment = "the URI \"../Outside.bin\" has a '..' segment" },
			{ .Path = "Gltf/Corrupt/MissingBuffer.gltf",
				.Pointer = "/buffers/0/uri",
				.Fragment = "Assets/Corrupt/MissingBuffer.bin, the file of buffer 0, is missing" },
			{ .Path = "Gltf/Corrupt/NaNPosition.gltf",
				.Pointer = "/meshes/0/primitives/0/attributes/POSITION",
				.Fragment = "vertex 1 has a position that is not finite" },
			{ .Path = "Gltf/Corrupt/OutOfBoundsAccessor.gltf",
				.Pointer = "/accessors/0",
				.Fragment = "accessor 0 reads 1000 elements of 12 bytes, 12 bytes apart, from byte 0 of buffer view 0, "
							"beyond its 36 bytes" },
			{ .Path = "Gltf/Corrupt/RequiredDraco.gltf",
				.Pointer = "/extensionsRequired/0",
				.Fragment = "requires the extension KHR_draco_mesh_compression, which Onyx does not implement" },
			{ .Path = "Gltf/Corrupt/ShortBuffer.bin", .Outcome = CorpusOutcome::Dependency },
			{ .Path = "Gltf/Corrupt/ShortBuffer.gltf",
				.Pointer = "/buffers/0/byteLength",
				.Fragment =
					"Assets/Corrupt/ShortBuffer.bin, the file of buffer 0, holds 24 bytes, fewer than the 48 that "
					"the buffer declares" },
			{ .Path = "Gltf/Corrupt/ShortDataURI.gltf",
				.Pointer = "/buffers/0/byteLength",
				.Fragment = "buffer 0 declares 112 bytes (byteLength), but its data: URI decodes to 48" },
			{ .Path = "Gltf/Corrupt/TruncatedJSON.gltf",
				.Outcome = CorpusOutcome::ReadError,
				.Fragment = "TruncatedJSON.gltf:35:15: syntax error while parsing object key" },
			{ .Path = "Textures/Corrupt/HugeDimensions.png",
				.Fragment = "or a side exceeds 16384 texels (MaxTextureDimension)" },
			{ .Path = "Textures/Corrupt/NotPNG.png",
				.Fragment = "stb_image reads no PNG, JPEG, TGA or BMP header in the file" },
			{ .Path = "Textures/Corrupt/TruncatedPNG.png", .Fragment = "stb_image cannot decode the image: outofdata" },
			{ .Path = "HDR/Corrupt/HugeDimensions.hdr",
				.Fragment = "the resolution line declares a side outside 1-16384 texels (MaxTextureDimension)" },
			{ .Path = "HDR/Corrupt/NoSignature.hdr",
				.Fragment = "the file is no Radiance HDR image: it starts with neither '#?RADIANCE' nor '#?RGBE'" },
			{ .Path = "HDR/Corrupt/TruncatedPixels.hdr",
				.Fragment = "the file ends in the pixel data of row 3 of 8 (row 0 is the top)" },
			{ .Path = "Audio/Corrupt/GarbageFLAC.flac",
				.Fragment = "the FLAC metadata block at byte 4 declares 15906122 bytes, more than the file holds" },
			{ .Path = "Audio/Corrupt/GarbageOgg.ogg",
				.Fragment = "the Ogg page at byte 0 has version 132; Ogg pages have version 0" },
			{ .Path = "Audio/Corrupt/TruncatedRIFF.wav",
				.Fragment = "the WAV 'data' chunk at byte 36 declares 256 bytes, but only 106 follow its header" },
			{ .Path = "Fonts/Corrupt/NotSfnt.ttf",
				.Fragment = "the file starts with 0x54686973, which is neither an sfnt version" },
			{ .Path = "Fonts/Corrupt/TableBeyondFile.otf",
				.Fragment = "the 'CFF ' table, 1024 bytes at byte 65536, ends beyond the file, which holds 28 bytes" },
			{ .Path = "Fonts/Corrupt/TruncatedDirectory.ttf",
				.Fragment = "the table directory lists 64 tables, whose records end at byte 1036, beyond the file, "
							"which holds 44 bytes" },
		} };

		// Imports source with the importer of type in memory, as CookSource would
		Testing::ImportCapture ImportCorpusFile(AssetType type, const ImportSource& source)
		{
			switch (type)
			{
				case AssetType::Model:
					return Testing::CaptureImport(GltfImporter{}, source);
				case AssetType::Texture:
					return Testing::CaptureImport(ImageImporter{}, source);
				case AssetType::Environment:
					return Testing::CaptureImport(EnvironmentImporter{}, source);
				case AssetType::AudioClip:
					return Testing::CaptureImport(AudioClipImporter{}, source);
				case AssetType::Font:
					return Testing::CaptureImport(FontImporter{}, source);
				default:
					FAIL("The corpus has no importer for type " << static_cast<uint32_t>(type));
					return {};
			}
		}

		// The sentence of an error as a cook's Error diagnostic carries it: message, then ": " and the hint
		std::string DescribeError(const Error& error)
		{
			return error.Hint.empty() ? error.Message : error.Message + ": " + error.Hint;
		}

		// Every diagnostic, one "<severity> <pointer>: <message>" line each, for the messages of failed checks
		std::string DescribeDiagnostics(const std::vector<AssetDiagnostic>& diagnostics)
		{
			constexpr std::array<std::string_view, 3> Severities = { "Info", "Warning", "Error" };
			std::string text;
			for (const AssetDiagnostic& diagnostic : diagnostics)
			{
				text += std::string(Severities[static_cast<size_t>(diagnostic.Severity)]) + " " + diagnostic.Pointer
					+ ": " + diagnostic.Message + "\n";
			}
			return text;
		}

		Buffer MakeTextFile(std::string_view text)
		{
			return Buffer::Copy(text);
		}

		// count deterministic filler bytes after magic: the high bytes of an integer linear congruential generator
		// (Numerical Recipes' constants) seeded with seed
		Buffer MakeGarbageFile(std::string_view magic, size_t count, uint32_t seed)
		{
			std::vector<std::byte> bytes;
			bytes.reserve(magic.size() + count);
			for (const char character : magic)
				bytes.push_back(static_cast<std::byte>(character));
			uint32_t state = seed;
			for (size_t index = 0; index < count; ++index)
			{
				state = state * 1664525u + 1013904223u;
				bytes.push_back(static_cast<std::byte>(state >> 24u));
			}
			return Buffer::Copy(std::span<const std::byte>(bytes));
		}

		constexpr size_t TableRecordSize = 16; // Bytes of one sfnt table record: tag, checksum, offset and length

		void AppendBigEndian16(std::vector<std::byte>& bytes, uint32_t value)
		{
			bytes.push_back(static_cast<std::byte>((value >> 8u) & 0xFFu));
			bytes.push_back(static_cast<std::byte>(value & 0xFFu));
		}

		// The sfnt table directory header of version (0x00010000 TrueType, 0x4F54544F 'OTTO') declaring tableCount
		// tables, with the searchRange, entrySelector and rangeShift that OpenType derives from the count
		std::vector<std::byte> MakeFontDirectoryHeader(uint32_t version, uint32_t tableCount)
		{
			uint32_t entrySelector = 0;
			while ((2u << entrySelector) <= tableCount)
				++entrySelector;
			const uint32_t searchRange = 16u << entrySelector;
			std::vector<std::byte> bytes;
			Testing::AppendBigEndian32(bytes, version);
			AppendBigEndian16(bytes, tableCount);
			AppendBigEndian16(bytes, searchRange);
			AppendBigEndian16(bytes, entrySelector);
			AppendBigEndian16(bytes, tableCount * 16u - searchRange);
			return bytes;
		}

		// The positions of the corpus' triangle
		constexpr std::array<float, 9> TrianglePositions = { 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, -1.0f };

		// The corpus' base model: one triangle drawn with the material Paint under one root node; the buffer is
		// embedded unless a case names a file
		Testing::GltfDocument MakeTriangleModel(std::span<const float> positions)
		{
			constexpr std::array<uint32_t, 3> Indices = { 0, 1, 2 };
			Testing::GltfDocument document;
			document.Add("materials", JSON{ { "name", "Paint" } });
			const uint32_t positionAccessor = document.AddFloatAccessor(positions, "VEC3");
			const uint32_t indexAccessor = document.AddIndexAccessor(Indices);
			JSON primitive =
				Testing::GltfDocument::MakePrimitive(JSON{ { "POSITION", positionAccessor } }, indexAccessor);
			primitive["material"] = 0;
			const uint32_t mesh = document.AddMesh(std::move(primitive), "Triangle");
			document.AddNode(JSON{ { "mesh", mesh }, { "name", "Triangle" } });
			return document;
		}

		// Gltf/Corrupt/: one model for each rule of the importer's limits and safety (Assets.md §3.2, §10)
		std::vector<Testing::GeneratedFile> MakeCorruptModels()
		{
			std::vector<Testing::GeneratedFile> files;
			const auto add = [&files](std::string_view name, Buffer bytes) {
				files.push_back(Testing::GeneratedFile{
					.Path = "Tests/Data/Gltf/Corrupt/" + std::string(name), .Bytes = std::move(bytes) });
			};
			const Testing::GltfDocument triangle = MakeTriangleModel(TrianglePositions);

			// The document cut in the middle, so the JSON ends inside a value; a text file keeps its final newline
			std::string truncated(triangle.ToGltf().GetText());
			truncated.resize(truncated.size() / 2);
			while (
				!truncated.empty() && (truncated.back() == ' ' || truncated.back() == '\t' || truncated.back() == '\n'))
				truncated.pop_back();
			truncated += '\n';
			add("TruncatedJSON.gltf", MakeTextFile(truncated));

			// The positions accessor counts 1000 elements in a view that holds 3
			JSON outOfBounds = triangle.GetGltfJSON();
			outOfBounds["accessors"][0]["count"] = 1000;
			add("OutOfBoundsAccessor.gltf", Testing::GltfDocument::WriteText(outOfBounds));

			// The data: buffer decodes to 64 bytes fewer than its byteLength
			JSON shortData = triangle.GetGltfJSON();
			shortData["buffers"][0]["byteLength"] = triangle.GetBinary().size() + 64;
			add("ShortDataURI.gltf", Testing::GltfDocument::WriteText(shortData));

			// A buffer outside the model's folder, a missing one, and one that holds half its byteLength
			add("DotDotURI.gltf", Testing::GltfDocument::WriteText(triangle.GetGltfJSON("../Outside.bin")));
			add("MissingBuffer.gltf", Testing::GltfDocument::WriteText(triangle.GetGltfJSON("MissingBuffer.bin")));
			add("ShortBuffer.gltf", Testing::GltfDocument::WriteText(triangle.GetGltfJSON("ShortBuffer.bin")));
			add("ShortBuffer.bin", Buffer::Copy(triangle.GetBinary().first(triangle.GetBinary().size() / 2)));

			// A required extension that the importer lacks
			JSON draco = triangle.GetGltfJSON();
			draco["extensionsUsed"] = JSON::array({ "KHR_draco_mesh_compression" });
			draco["extensionsRequired"] = JSON::array({ "KHR_draco_mesh_compression" });
			add("RequiredDraco.gltf", Testing::GltfDocument::WriteText(draco));

			// A quiet NaN in the second position's y, written by its bits, which every platform shares
			std::array<float, 9> nanPositions = TrianglePositions;
			nanPositions[4] = std::bit_cast<float>(uint32_t{ 0x7FC00000 });
			add("NaNPosition.gltf", MakeTriangleModel(nanPositions).ToGltf());

			// A .glb whose JSON chunk claims as many bytes as the whole file, so it ends beyond the file
			const Buffer glb = triangle.ToGlb();
			std::vector<std::byte> badGlb(glb.GetBytes().begin(), glb.GetBytes().end());
			const auto claimed = static_cast<uint32_t>(badGlb.size());
			for (size_t index = 0; index < 4; ++index)
				badGlb[12 + index] = static_cast<std::byte>((claimed >> (8 * index)) & 0xFFu);
			add("BadGLB.glb", Buffer::Copy(std::span<const std::byte>(badGlb)));
			return files;
		}

		// Textures/Corrupt/: text under an image extension, a PNG cut in its image data, and dimensions beyond
		// MaxTextureDimension
		std::vector<Testing::GeneratedFile> MakeCorruptImages()
		{
			std::vector<Testing::GeneratedFile> files;
			const auto add = [&files](std::string_view name, Buffer bytes) {
				files.push_back(Testing::GeneratedFile{
					.Path = "Tests/Data/Textures/Corrupt/" + std::string(name), .Bytes = std::move(bytes) });
			};
			add("NotPNG.png", MakeTextFile("This file is plain text, not a PNG image.\n"));

			// stb_image_write's 8 × 8 PNG, which holds its pixels in one IDAT right after the IHDR, cut in the middle
			// of that IDAT's data
			Image image(8, 8, ImageFormat::RGBA8);
			const std::span<std::byte> pixels = image.GetPixels();
			for (size_t index = 0; index < pixels.size(); ++index)
				pixels[index] = static_cast<std::byte>((index * 29u + 7u) & 0xFFu);
			const Buffer png = Testing::RequireValue(image.EncodePNG());
			constexpr size_t IDATOffset = 8 + 25; // The signature and the IHDR chunk
			REQUIRE(png.GetSize() > IDATOffset + 8);
			const std::span<const std::byte> idat = png.GetBytes().subspan(IDATOffset);
			REQUIRE(std::to_integer<char>(idat[4]) == 'I');
			REQUIRE(std::to_integer<char>(idat[7]) == 'T');
			uint32_t idatLength = 0;
			for (size_t index = 0; index < 4; ++index)
				idatLength = (idatLength << 8u) | std::to_integer<uint32_t>(idat[index]);
			add("TruncatedPNG.png", Buffer::Copy(png.GetBytes().first(IDATOffset + 8 + idatLength / 2)));

			add("HugeDimensions.png", Testing::MakePNGFile(100000, 50000, 8, 6, std::nullopt));
			return files;
		}

		// HDR/Corrupt/: absurd dimensions, no signature line, and pixel data that ends in its fourth row
		std::vector<Testing::GeneratedFile> MakeCorruptEnvironments()
		{
			std::vector<Testing::GeneratedFile> files;
			const auto add = [&files](std::string_view name, const std::string& text) {
				files.push_back(Testing::GeneratedFile{ .Path = "Tests/Data/HDR/Corrupt/" + std::string(name),
					.Bytes = Buffer::Copy(std::string_view(text)) });
			};
			add("HugeDimensions.hdr",
				Testing::MakeRadianceHeader("-Y 100000 +X 200000") + Testing::MakeASCIIScanlines(4, 1));
			add("NoSignature.hdr",
				Testing::MakeRadianceHeader("-Y 8 +X 16", false) + Testing::MakeASCIIScanlines(16, 8));
			add("TruncatedPixels.hdr", Testing::MakeRadianceHeader("-Y 8 +X 16") + Testing::MakeASCIIScanlines(16, 3));
			return files;
		}

		// Audio/Corrupt/: a WAV cut in its data chunk, and garbage behind the Ogg and FLAC magic numbers
		std::vector<Testing::GeneratedFile> MakeCorruptClips()
		{
			std::vector<Testing::GeneratedFile> files;
			const auto add = [&files](std::string_view name, Buffer bytes) {
				files.push_back(Testing::GeneratedFile{
					.Path = "Tests/Data/Audio/Corrupt/" + std::string(name), .Bytes = std::move(bytes) });
			};
			add("TruncatedRIFF.wav", Testing::TakeFirstHalf(Testing::MakeWavFile(2, 44100, 64)));
			add("GarbageOgg.ogg", MakeGarbageFile("OggS", 60, 20261216));
			add("GarbageFLAC.flac", MakeGarbageFile("fLaC", 60, 20261217));
			return files;
		}

		// Fonts/Corrupt/: files that the bounded sfnt check refuses before stb_truetype, which is unsafe on malformed
		// fonts, reads them (Assets.md A13, §14)
		std::vector<Testing::GeneratedFile> MakeCorruptFonts()
		{
			std::vector<Testing::GeneratedFile> files;
			const auto add = [&files](std::string_view name, Buffer bytes) {
				files.push_back(Testing::GeneratedFile{
					.Path = "Tests/Data/Fonts/Corrupt/" + std::string(name), .Bytes = std::move(bytes) });
			};
			// TrueType declaring 64 tables, with the directory cut after two zeroed records: 44 bytes
			std::vector<std::byte> truncated = MakeFontDirectoryHeader(0x00010000, 64);
			truncated.resize(truncated.size() + 2 * TableRecordSize, std::byte{ 0 });
			add("TruncatedDirectory.ttf", Buffer::Copy(std::span<const std::byte>(truncated)));

			add("NotSfnt.ttf", MakeTextFile("This file is plain text, not a font.\n"));

			// CFF-flavoured OpenType whose one table, 'CFF ', lies at byte 65,536 of a 28-byte file
			std::vector<std::byte> beyond = MakeFontDirectoryHeader(0x4F54544F, 1);
			for (const uint32_t field : { 0x43464620u, 0u, 0x00010000u, 0x00000400u }) // Tag, checksum, offset, length
				Testing::AppendBigEndian32(beyond, field);
			add("TableBeyondFile.otf", Buffer::Copy(std::span<const std::byte>(beyond)));
			return files;
		}

		// Checks that the corpus source name, a file of type in directory, fails as expected states
		void CheckCorpusSource(
			const CorpusExpectation& expected, const std::string& directory, const std::string& name, AssetType type)
		{
			// The project path keeps the corpus layout, so dependencies resolve beside the source
			const std::string path = "Assets/Corrupt/" + name;
			const Result<ImportSource> source = ReadImportSource(
				JoinPath(directory, name), path, type, Testing::ImportSourceHandle, GetDefaultImportSettings(type));
			if (expected.Outcome == CorpusOutcome::ReadError)
			{
				if (source.IsOk())
				{
					FAIL_CHECK(
						"The source reads, but its row expects the read error " << GetErrorCodeName(expected.Code));
					return;
				}
				const Error& error = source.GetError();
				const std::string sentence = DescribeError(error);
				INFO(GetErrorCodeName(error.Code), " at '", error.Pointer, "': ", sentence);
				CHECK(error.Code == expected.Code);
				CHECK(error.Pointer == expected.Pointer);
				CHECK(sentence.find(expected.Fragment) != std::string::npos);
				return;
			}

			if (!source.IsOk())
			{
				FAIL_CHECK("The source cannot be read (" << source.GetError().ToString()
														 << "), but its row expects an import Error");
				return;
			}
			const Testing::ImportCapture capture = ImportCorpusFile(type, source.GetValue());
			INFO(DescribeDiagnostics(capture.Diagnostics));
			CHECK_FALSE(capture.Succeeded);
			// IAssetImporter::Import's contract: Succeeded is false exactly when an Error was reported
			CHECK(capture.Succeeded == (capture.FindDiagnostic(DiagnosticSeverity::Error) == nullptr));
			const bool isFound =
				std::ranges::any_of(capture.Diagnostics, [&expected](const AssetDiagnostic& diagnostic) {
					return diagnostic.Severity == DiagnosticSeverity::Error && diagnostic.Pointer == expected.Pointer
						&& diagnostic.Message.find(expected.Fragment) != std::string::npos;
				});
			CHECK(isFound);
		}

	}

	TEST_SUITE("Tools")
	{
		TEST_CASE("Corpus: every file in T/Data/{Gltf,Textures,HDR,Audio,Fonts}/Corrupt/ yields diagnostics, "
				  "never a crash")
		{
			// Robustness under the sanitizer presets and the exact expectations of the negative fixtures: every corrupt
			// source is read as a cook reads it (ReadImportSource, which resolves a glTF's dependencies beside it) and
			// imported, and fails as its row of CorpusExpectations states; the row of every source names its Error.
			for (const CorpusExpectation& expected : CorpusExpectations)
			{
				CAPTURE(expected.Path);
				CHECK((expected.Outcome == CorpusOutcome::Dependency || !expected.Fragment.empty()));
			}

			std::vector<bool> isSeen(CorpusExpectations.size(), false);
			for (const CorpusFolder& folder : CorpusFolders)
			{
				CAPTURE(folder.Directory);
				const std::string directory = JoinPath(Testing::GetRepositoryDirectory(), folder.Directory);
				const Result<std::vector<DirectoryEntry>> entries = FileSystem::ListDirectory(directory, false);
				REQUIRE(entries.IsOk());
				size_t sourceCount = 0;
				for (const DirectoryEntry& entry : entries.GetValue())
				{
					const std::string dataPath =
						std::string(folder.Directory.substr(TestDataDirectory.size())) + "/" + entry.Path;
					CAPTURE(dataPath);
					const auto expected =
						std::ranges::find(CorpusExpectations, std::string_view(dataPath), &CorpusExpectation::Path);
					if (expected == CorpusExpectations.end())
					{
						FAIL_CHECK("The corpus file has no row in CorpusExpectations");
						continue;
					}
					isSeen[static_cast<size_t>(std::distance(CorpusExpectations.begin(), expected))] = true;
					CHECK(entry.Type == FileType::File);
					const AssetType type = GetAssetTypeForPath(entry.Path);
					if (expected->Outcome == CorpusOutcome::Dependency)
					{
						CHECK(type == AssetType::Other);
						continue;
					}
					CHECK(type == folder.Type);
					if (entry.Type != FileType::File || type != folder.Type)
						continue;
					++sourceCount;
					CheckCorpusSource(*expected, directory, entry.Path, type);
				}
				// An empty or missing folder proves nothing
				CHECK(sourceCount > 0);
			}

			for (size_t row = 0; row < CorpusExpectations.size(); ++row)
			{
				CAPTURE(CorpusExpectations[row].Path);
				const bool isPresent = isSeen[row];
				CHECK_MESSAGE(isPresent, "The row's file is missing from its corpus folder");
			}
		}

		TEST_CASE("Corpus: T/Data/Gltf/Corrupt/ holds the generated damaged models")
		{
			const std::vector<Testing::GeneratedFile> files = MakeCorruptModels();
			Testing::CheckGeneratedFiles(files);
		}

		TEST_CASE("Corpus: T/Data/Textures/Corrupt/ holds the generated damaged images")
		{
			const std::vector<Testing::GeneratedFile> files = MakeCorruptImages();
			Testing::CheckGeneratedFiles(files);
		}

		TEST_CASE("Corpus: T/Data/HDR/Corrupt/ holds the generated damaged Radiance files")
		{
			const std::vector<Testing::GeneratedFile> files = MakeCorruptEnvironments();
			Testing::CheckGeneratedFiles(files);
		}

		TEST_CASE("Corpus: T/Data/Audio/Corrupt/ holds the generated damaged clips")
		{
			const std::vector<Testing::GeneratedFile> files = MakeCorruptClips();
			Testing::CheckGeneratedFiles(files);
		}

		TEST_CASE("Corpus: T/Data/Fonts/Corrupt/ holds the generated damaged fonts")
		{
			const std::vector<Testing::GeneratedFile> files = MakeCorruptFonts();
			Testing::CheckGeneratedFiles(files);
		}
	}

}
