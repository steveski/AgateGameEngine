#pragma once

#include "Onyx/Asset/AssetType.h"
#include "Onyx/Core/Base.h"

#include <cstdint>
#include <string>

// An audio clip asset (Design/Assets.md §7, Audio.md A6, Arch D59): where the encoded file is and how long it plays.
// Audio decodes the file itself through its AudioVFS. Plain values; thread-compatible.
namespace Onyx {

	// A WAV, OGG Vorbis or FLAC clip (AssetManager::Get<AudioClipAsset>)
	struct AudioClipAsset
	{
		static constexpr AssetType StaticType = AssetType::AudioClip;

		std::string DataPath = {}; // VFS path of the encoded file, "Assets/<path>" for directories and paks alike
		bool Stream = false;       // AudioClipImportSettings::Stream
		uint64_t LengthFrames = 0; // Length in 48 kHz frames, from the .oxclip product; never 0 once loaded
	};

}
