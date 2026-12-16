#include "oxpch.h"

#include "OnyxTools/Import/AudioClipImporter.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Asset/SubAssets.h"
#include "Onyx/Audio/AudioClipProbe.h"
#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Result.h"
#include "OnyxTools/Cook/CookedWriters.h"
#include "OnyxTools/Import/Internal/ImportDiagnostics.h"

#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

// The audio clip importer (Design/Assets.md §3.3, A14): Audio's ProbeAudioClip decodes the whole file, and its clip
// info, written as the .oxclip product, is the length that Audio's clock uses (Arch D59).
namespace Onyx {

	namespace {

		// Audio refuses to load a clip that plays longer than 300 s whole (Audio.md §6.4)
		constexpr uint64_t OutputFrameRate = 48000;                          // Hz
		constexpr uint64_t MaxWholeClipLengthFrames = 300 * OutputFrameRate; // 48 kHz frames

		// A length in 48 kHz frames as seconds with three decimals, rounded up: "0.046 s"
		std::string DescribeDuration(uint64_t lengthFrames)
		{
			constexpr uint64_t FramesPerMillisecond = OutputFrameRate / 1000;
			const uint64_t milliseconds =
				lengthFrames / FramesPerMillisecond + (lengthFrames % FramesPerMillisecond != 0 ? 1 : 0);
			return fmt::format("{}.{:03} s", milliseconds / 1000, milliseconds % 1000);
		}

		// The Info diagnostic's sentence: "2 channels at 22050 Hz, 1000 frames (0.046 s, 2177 frames at 48 kHz)"
		std::string DescribeClip(const CookedClipInfo& info)
		{
			return fmt::format("{} channel{} at {} Hz, {} frames ({}, {} frames at 48 kHz)", info.Channels,
				info.Channels == 1 ? "" : "s", info.SourceRate, info.SourceFrames, DescribeDuration(info.LengthFrames),
				info.LengthFrames);
		}

	}

	Result<std::vector<SubAssetDescriptor>> AudioClipImporter::ListSubAssets(const ImportSource&) const
	{
		return std::vector<SubAssetDescriptor>();
	}

	ImportResult AudioClipImporter::Import(
		const ImportSource& source, std::span<const SubAssetRecord>, IProductSink& sink) const
	{
		const auto* settings = std::get_if<AudioClipImportSettings>(&source.Settings);
		OX_CORE_ASSERT(settings != nullptr,
			"An AudioClip source takes AudioClipImportSettings, not settings alternative {}", source.Settings.index());

		const Result<CookedClipInfo> probed = ProbeAudioClip(source.Bytes.GetBytes());
		if (!probed.IsOk())
			return Utils::MakeImportResult({ Utils::MakeErrorDiagnostic(source.Path, probed.GetError()) });
		const CookedClipInfo& info = probed.GetValue();

		std::vector<AssetDiagnostic> diagnostics;
		diagnostics.push_back(AssetDiagnostic{
			.Severity = DiagnosticSeverity::Info, .Path = source.Path, .Message = DescribeClip(info) });
		if (info.LengthFrames > MaxWholeClipLengthFrames && !settings->Stream)
		{
			diagnostics.push_back(AssetDiagnostic{ .Severity = DiagnosticSeverity::Warning,
				.Path = source.Path,
				.Message = fmt::format("the clip plays {}, longer than the 300 s that Audio loads whole; set the "
									   "Stream import setting to stream it from its file",
					DescribeDuration(info.LengthFrames)) });
		}

		Result<Buffer> product = WriteCookedClipInfo(info);
		if (!product.IsOk())
		{
			diagnostics.push_back(Utils::MakeErrorDiagnostic(source.Path, product.GetError()));
			return Utils::MakeImportResult(std::move(diagnostics));
		}
		const Result<void> written = sink.Write(AssetType::AudioClip, 0, std::move(product).GetValue());
		if (!written.IsOk())
			diagnostics.push_back(Utils::MakeErrorDiagnostic(source.Path, written.GetError()));
		return Utils::MakeImportResult(std::move(diagnostics));
	}

}
