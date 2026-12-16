#include "oxpch.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetType.h"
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
#include "Unit/Tools/Import/ImportCapture.h"

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace Onyx {

	namespace {

		// One folder of the corrupt-input corpus and the type of the sources it holds
		struct CorpusFolder
		{
			std::string_view Directory; // Repository path
			AssetType Type = AssetType::None;
		};

		constexpr std::array<CorpusFolder, 5> CorpusFolders = { {
			{ "Tests/Data/Gltf/Corrupt", AssetType::Model },
			{ "Tests/Data/Textures/Corrupt", AssetType::Texture },
			{ "Tests/Data/HDR/Corrupt", AssetType::Environment },
			{ "Tests/Data/Audio/Corrupt", AssetType::AudioClip },
			{ "Tests/Data/Fonts/Corrupt", AssetType::Font },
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

	}

	TEST_SUITE("Tools")
	{
		TEST_CASE("Corpus: every file in T/Data/{Gltf,Textures,HDR,Audio,Fonts}/Corrupt/ yields diagnostics, "
				  "never a crash"
			* OX_TEST_PENDING("3.2"))
		{
			// Robustness under the sanitizer presets: every corrupt source is read as a cook reads it
			// (ReadImportSource, which resolves a glTF's dependencies beside it) and imported. Files of type Other in a
			// folder are such dependencies (a .gltf's .bin) and are read through their source; any other type is a
			// misplaced file.
			for (const CorpusFolder& folder : CorpusFolders)
			{
				CAPTURE(folder.Directory);
				const std::string directory = JoinPath(Testing::GetRepositoryDirectory(), folder.Directory);
				const Result<std::vector<DirectoryEntry>> entries = FileSystem::ListDirectory(directory, false);
				REQUIRE(entries.IsOk());
				size_t sourceCount = 0;
				for (const DirectoryEntry& entry : entries.GetValue())
				{
					CAPTURE(entry.Path);
					const AssetType type = GetAssetTypeForPath(entry.Path);
					if (entry.Type != FileType::File || type == AssetType::Other)
						continue;
					CHECK(type == folder.Type);
					if (type != folder.Type)
						continue;
					++sourceCount;

					// The project path keeps the corpus layout, so dependencies resolve beside the source
					const std::string path = "Assets/Corrupt/" + entry.Path;
					const Result<ImportSource> source = ReadImportSource(JoinPath(directory, entry.Path), path, type,
						Testing::ImportSourceHandle, GetDefaultImportSettings(type));
					if (!source.IsOk())
					{
						// A cook reports this read error as its one Error diagnostic
						CHECK(!source.GetError().Message.empty());
						continue;
					}
					const Testing::ImportCapture capture = ImportCorpusFile(type, source.GetValue());
					CHECK_FALSE(capture.Diagnostics.empty());
					// IAssetImporter::Import's contract: Succeeded is false exactly when an Error was reported
					CHECK(capture.Succeeded == (capture.FindDiagnostic(DiagnosticSeverity::Error) == nullptr));
				}
				// An empty or missing folder proves nothing
				CHECK(sourceCount > 0);
			}
		}
	}

}
