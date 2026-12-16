#pragma once

#include "Onyx/Core/Buffer.h"

// stb_vorbis's declarations only: its implementation is compiled into OnyxMiniaudio
// (Vendor/Integration/MiniaudioImpl.c)
// NOLINTNEXTLINE(readability-identifier-naming): stb_vorbis's own configuration macro
#define STB_VORBIS_HEADER_ONLY
// NOLINTNEXTLINE(bugprone-suspicious-include): stb_vorbis's header is the top of its one .c file
#include <stb_vorbis.c>
#undef STB_VORBIS_HEADER_ONLY

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

// Audio files for the clip probe and audio clip importer tests (Design/Assets.md §3.3, §13; Arch D42, D59): 16-bit PCM
// WAV files built in memory, so a case chooses frames, rate and channels without a committed fixture, the vendored
// Ogg Vorbis and FLAC fixtures, and stb_vorbis's own full decode as the reference length of a Vorbis file. Pure; any
// thread.
namespace Onyx::Testing {

	// The vendored fixtures (docs/Dependencies.md): Ogg Vorbis at 48 kHz and 16-bit FLAC at 44.1 kHz, both stereo
	inline constexpr std::string_view VorbisFixture = "Vendor/MiniaudioTestData/data/48000-stereo.ogg";
	inline constexpr std::string_view FlacFixture = "Vendor/MiniaudioTestData/data/16-44100-stereo.flac";

	// A RIFF WAVE file of frames frames of channels channels at rate Hz, WAVE_FORMAT_PCM with 16 bits per sample.
	// Sample (frame, channel) is (frame × 37 + channel × 1009) mod 65536 as a signed 16-bit value: deterministic and
	// never silent.
	inline Buffer MakeWavFile(uint32_t channels, uint32_t rate, uint64_t frames)
	{
		const uint64_t dataSize = frames * channels * 2;
		std::vector<std::byte> bytes;
		bytes.reserve(static_cast<size_t>(44 + dataSize));
		const auto append = [&bytes](uint64_t value, size_t size) {
			for (size_t index = 0; index < size; ++index)
				bytes.push_back(static_cast<std::byte>((value >> (8 * index)) & 0xFFu));
		};
		const auto appendTag = [&bytes](std::string_view tag) {
			for (const char character : tag)
				bytes.push_back(static_cast<std::byte>(character));
		};
		appendTag("RIFF");
		append(36 + dataSize, 4);
		appendTag("WAVE");
		appendTag("fmt ");
		append(16, 4); // Chunk size
		append(1, 2);  // WAVE_FORMAT_PCM
		append(channels, 2);
		append(rate, 4);
		append(uint64_t{ rate } * channels * 2, 4); // Bytes per second
		append(uint64_t{ channels } * 2, 2);        // Block align
		append(16, 2);                              // Bits per sample
		appendTag("data");
		append(dataSize, 4);
		for (uint64_t frame = 0; frame < frames; ++frame)
		{
			for (uint32_t channel = 0; channel < channels; ++channel)
				append((frame * 37 + uint64_t{ channel } * 1009) & 0xFFFFu, 2);
		}
		return Buffer::Copy(bytes);
	}

	// The first half of bytes (rounded down): a file cut off in the middle
	inline Buffer TakeFirstHalf(const Buffer& bytes)
	{
		return Buffer::Copy(bytes.GetBytes().first(bytes.GetSize() / 2));
	}

	// The outcome of stb_vorbis's own full decode of an Ogg Vorbis file
	struct VorbisDecode
	{
		bool Succeeded = false;
		uint32_t Channels = 0;
		uint32_t SampleRate = 0; // Hz
		uint64_t Frames = 0;     // PCM frames at SampleRate
	};

	// Decodes every frame of the Ogg Vorbis file bytes with stb_vorbis_decode_memory, stb_vorbis's own whole-file
	// decode outside miniaudio: the reference length that Arch D59's clip length must equal
	inline VorbisDecode DecodeVorbis(const Buffer& bytes)
	{
		struct SampleDeleter
		{
			void operator()(short* samples) const { std::free(samples); }
		};

		int channels = 0;
		int sampleRate = 0;
		short* output = nullptr;
		const int frames = stb_vorbis_decode_memory(reinterpret_cast<const unsigned char*>(bytes.GetBytes().data()),
			static_cast<int>(bytes.GetSize()), &channels, &sampleRate, &output);
		const std::unique_ptr<short, SampleDeleter> samples(output);
		if (frames < 0 || channels <= 0 || sampleRate <= 0)
			return {};
		return VorbisDecode{ .Succeeded = true,
			.Channels = static_cast<uint32_t>(channels),
			.SampleRate = static_cast<uint32_t>(sampleRate),
			.Frames = static_cast<uint64_t>(frames) };
	}

}
