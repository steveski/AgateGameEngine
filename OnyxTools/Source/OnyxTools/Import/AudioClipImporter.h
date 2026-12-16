#pragma once

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/SubAssets.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"
#include "OnyxTools/Import/AssetImporter.h"

#include <span>
#include <vector>

namespace Onyx {

	// Audio clips from .wav, .ogg (Vorbis) and .flac files (Design/Assets.md §3.3, A14, A16; Arch D42, D59). Settings
	// are AudioClipImportSettings. The file itself stays as it is: Audio decodes it at run time through its VFS bridge.
	//
	// Validation is Audio's ProbeAudioClip (Onyx/Audio/AudioClipProbe.h), a full decode from memory, so corrupt or
	// truncated data is an error naming the decoder's reason, and so is a clip without frames. Channels, rate and
	// length are reported as an info diagnostic; a clip without Stream that plays longer than 300 s (LengthFrames
	// above 300 × 48000) is a warning, because Audio refuses to load it whole (Audio.md §6.4). The one product
	// (AudioClip, 0) is the .oxclip clip info of the probe's result, whose 48 kHz LengthFrames ends and wraps every
	// voice of the clip (Arch D59). No sub-assets.
	class AudioClipImporter final : public IAssetImporter
	{
	public:
		AssetType GetSourceType() const override { return AssetType::AudioClip; }
		Result<std::vector<SubAssetDescriptor>> ListSubAssets(const ImportSource& source) const override;
		ImportResult Import(
			const ImportSource& source, std::span<const SubAssetRecord> subAssets, IProductSink& sink) const override;
	};

}
