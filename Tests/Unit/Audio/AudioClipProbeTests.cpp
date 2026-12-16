#include "oxpch.h"

#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Audio/AudioClipProbe.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Platform/FileSystem.h"
#include "Support/Testing.h"
#include "Unit/Audio/AudioClipProbeFiles.h"

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		// The committed file repositoryPath (relative to the repository root); a read error fails the running case
		Buffer ReadFixture(std::string_view repositoryPath)
		{
			Result<Buffer> bytes = FileSystem::ReadFile(JoinPath(Testing::GetRepositoryDirectory(), repositoryPath));
			if (!bytes.IsOk())
				FAIL(bytes.GetError().ToString());
			return std::move(bytes).GetValue();
		}

		// The FLAC format's STREAMINFO block, the reference of a FLAC file's rate, channels and length
		struct FlacStreamInfo
		{
			uint32_t SampleRate = 0; // Hz
			uint32_t Channels = 0;
			uint64_t TotalSamples = 0; // Interchannel samples: PCM frames
		};

		// The STREAMINFO block that follows "fLaC" as the first metadata block (type 0); nullopt for any other file.
		// Bytes 18-25 hold the sample rate (20 bits), channels - 1 (3 bits), bits per sample - 1 (5 bits) and the total
		// samples (36 bits), big-endian.
		std::optional<FlacStreamInfo> ReadFlacStreamInfo(const Buffer& bytes)
		{
			const std::span<const std::byte> data = bytes.GetBytes();
			if (data.size() < 26 || bytes.GetText().substr(0, 4) != "fLaC"
				|| (std::to_integer<uint32_t>(data[4]) & 0x7Fu) != 0)
				return std::nullopt;
			uint64_t packed = 0;
			for (size_t index = 18; index < 26; ++index)
				packed = (packed << 8u) | std::to_integer<uint64_t>(data[index]);
			return FlacStreamInfo{ .SampleRate = static_cast<uint32_t>(packed >> 44u),
				.Channels = static_cast<uint32_t>((packed >> 41u) & 0x7u) + 1u,
				.TotalSamples = packed & ((uint64_t{ 1 } << 36u) - 1u) };
		}

		// ceil(frames × 48000 / rate) in exact integer arithmetic
		uint64_t GetLengthFrames(uint64_t frames, uint32_t rate)
		{
			return (frames * 48000 + rate - 1) / rate;
		}

		// The FLAC file bytes with STREAMINFO's total samples set to 0, which the format allows for "unknown", so a
		// probe has to count the frames itself: the low nibble of byte 21 and bytes 22-25 (ReadFlacStreamInfo's layout)
		Buffer ClearFlacTotalSamples(const Buffer& bytes)
		{
			std::vector<std::byte> data(bytes.GetBytes().begin(), bytes.GetBytes().end());
			REQUIRE(data.size() >= 26);
			data[21] &= std::byte{ 0xF0 };
			for (size_t index = 22; index < 26; ++index)
				data[index] = std::byte{ 0 };
			return Buffer::Copy(std::span<const std::byte>(data));
		}

		// The Ogg file bytes cut where its last page that starts before the middle starts: every page left is whole,
		// so only the missing end of the stream (no page with the end-of-stream flag) reveals the cut
		Buffer CutAtOggPageBeforeMiddle(const Buffer& bytes)
		{
			const size_t page = bytes.GetText().rfind("OggS", bytes.GetSize() / 2);
			REQUIRE(page != std::string_view::npos);
			REQUIRE(page > 0);
			return Buffer::Copy(bytes.GetBytes().first(page));
		}

	}

	TEST_SUITE("Audio")
	{
		TEST_CASE(
			"AudioClipProbe: WAV, FLAC and Ogg Vorbis report channels, rate and every frame" * OX_TEST_PENDING("3.2"))
		{
			SUBCASE("WAV")
			{
				const Buffer wav = Testing::MakeWavFile(2, 22050, 1000);
				const Result<CookedClipInfo> probed = ProbeAudioClip(wav.GetBytes());
				REQUIRE(probed.IsOk());
				const CookedClipInfo& info = probed.GetValue();
				CHECK(info.Channels == 2);
				CHECK(info.SourceRate == 22050);
				CHECK(info.SourceFrames == 1000);
				CHECK(info.LengthFrames == 2177); // ceil(1000 × 48000 / 22050) = ceil(2176.87)
			}
			SUBCASE("FLAC")
			{
				const Buffer flac = ReadFixture(Testing::FlacFixture);
				const std::optional<FlacStreamInfo> streamInfo = ReadFlacStreamInfo(flac);
				REQUIRE(streamInfo.has_value());
				const FlacStreamInfo expected = streamInfo.value_or(FlacStreamInfo{});
				CHECK(expected.SampleRate == 44100);
				CHECK(expected.Channels == 2);
				REQUIRE(expected.TotalSamples > 0);

				const Result<CookedClipInfo> probed = ProbeAudioClip(flac.GetBytes());
				REQUIRE(probed.IsOk());
				const CookedClipInfo& info = probed.GetValue();
				CHECK(info.Channels == expected.Channels);
				CHECK(info.SourceRate == expected.SampleRate);
				CHECK(info.SourceFrames == expected.TotalSamples);
				CHECK(info.LengthFrames == GetLengthFrames(expected.TotalSamples, expected.SampleRate));

				// Without a total in STREAMINFO the probe counts the frames, and finds the same number
				const Buffer unknownTotal = ClearFlacTotalSamples(flac);
				const std::optional<FlacStreamInfo> clearedInfo = ReadFlacStreamInfo(unknownTotal);
				REQUIRE(clearedInfo.has_value());
				CHECK(clearedInfo.value_or(FlacStreamInfo{}).TotalSamples == 0);
				const Result<CookedClipInfo> counted = ProbeAudioClip(unknownTotal.GetBytes());
				REQUIRE(counted.IsOk());
				CHECK(counted.GetValue().SourceFrames == expected.TotalSamples);
				CHECK(counted.GetValue().LengthFrames == info.LengthFrames);
			}
			SUBCASE("Ogg Vorbis")
			{
				// Counted by decoding to the end, which push-mode Vorbis streams cannot report (Arch D59)
				const Buffer vorbis = ReadFixture(Testing::VorbisFixture);
				const Testing::VorbisDecode expected = Testing::DecodeVorbis(vorbis);
				REQUIRE(expected.Succeeded);
				CHECK(expected.SampleRate == 48000);
				CHECK(expected.Channels == 2);
				REQUIRE(expected.Frames > 0);

				const Result<CookedClipInfo> probed = ProbeAudioClip(vorbis.GetBytes());
				REQUIRE(probed.IsOk());
				const CookedClipInfo& info = probed.GetValue();
				CHECK(info.Channels == expected.Channels);
				CHECK(info.SourceRate == expected.SampleRate);
				CHECK(info.SourceFrames == expected.Frames);
				CHECK(info.LengthFrames == expected.Frames);
			}
		}

		TEST_CASE("AudioClipProbe: truncated and unrecognized data are ParseError" * OX_TEST_PENDING("3.2"))
		{
			Buffer bytes;
			SUBCASE("A truncated WAV")
			{
				bytes = Testing::TakeFirstHalf(Testing::MakeWavFile(2, 44100, 4410));
			}
			SUBCASE("A truncated FLAC")
			{
				bytes = Testing::TakeFirstHalf(ReadFixture(Testing::FlacFixture));
			}
			SUBCASE("A truncated FLAC without a total in STREAMINFO")
			{
				bytes = Testing::TakeFirstHalf(ClearFlacTotalSamples(ReadFixture(Testing::FlacFixture)));
			}
			SUBCASE("A truncated Ogg Vorbis")
			{
				bytes = Testing::TakeFirstHalf(ReadFixture(Testing::VorbisFixture));
			}
			SUBCASE("An Ogg Vorbis cut between two pages")
			{
				bytes = CutAtOggPageBeforeMiddle(ReadFixture(Testing::VorbisFixture));
			}
			SUBCASE("No bytes")
			{
				bytes = Buffer();
			}
			SUBCASE("Text that no decoder accepts")
			{
				bytes = Buffer::Copy(std::string_view("Plain text: no WAV, FLAC or Ogg header starts it.\n"));
			}

			const Result<CookedClipInfo> probed = ProbeAudioClip(bytes.GetBytes());
			REQUIRE_FALSE(probed.IsOk());
			CHECK(probed.GetError().Code == ErrorCode::ParseError);
		}

		TEST_CASE(
			"AudioClipProbe: LengthFrames is ceil(SourceFrames times 48000 / SourceRate)" * OX_TEST_PENDING("3.2"))
		{
			struct LengthCase
			{
				uint32_t Rate = 0;
				uint64_t Frames = 0;
				uint64_t LengthFrames = 0;
			};
			constexpr std::array<LengthCase, 8> Cases = { {
				{ 8000, 1, 6 },        // Exactly 6
				{ 11025, 3, 14 },      // 13.06
				{ 22050, 1000, 2177 }, // 2176.87
				{ 44100, 1, 2 },       // 1.09
				{ 44100, 441, 480 },   // Exactly 480
				{ 48000, 5, 5 },       // The output rate itself
				{ 96000, 1, 1 },       // 0.5
				{ 96000, 3, 2 },       // 1.5
			} };
			for (const LengthCase& lengthCase : Cases)
			{
				CAPTURE(lengthCase.Rate);
				CAPTURE(lengthCase.Frames);
				const Buffer wav = Testing::MakeWavFile(1, lengthCase.Rate, lengthCase.Frames);
				const Result<CookedClipInfo> probed = ProbeAudioClip(wav.GetBytes());
				REQUIRE(probed.IsOk());
				const CookedClipInfo& info = probed.GetValue();
				CHECK(info.Channels == 1);
				CHECK(info.SourceRate == lengthCase.Rate);
				CHECK(info.SourceFrames == lengthCase.Frames);
				CHECK(info.LengthFrames == lengthCase.LengthFrames);
			}
		}

		TEST_CASE("AudioClipProbe: a clip without frames is ParseError" * OX_TEST_PENDING("3.2"))
		{
			const Buffer wav = Testing::MakeWavFile(2, 48000, 0);
			const Result<CookedClipInfo> probed = ProbeAudioClip(wav.GetBytes());
			REQUIRE_FALSE(probed.IsOk());
			CHECK(probed.GetError().Code == ErrorCode::ParseError);
		}
	}

}
