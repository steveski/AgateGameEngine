#include "oxpch.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Core/Buffer.h"
#include "OnyxTools/Import/AudioClipImporter.h"
#include "Support/Testing.h"
#include "Unit/Audio/AudioClipProbeFiles.h"
#include "Unit/Tools/Import/ImportCapture.h"

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		constexpr std::string_view ClipPath = "Assets/Audio/Theme.wav";

		Testing::ImportCapture ImportClip(std::string_view path, Buffer bytes, bool stream = false)
		{
			const AudioClipImporter importer{};
			return Testing::CaptureImport(importer,
				Testing::MakeImportSource(path, std::move(bytes), AudioClipImportSettings{ .Stream = stream }));
		}

		// The STREAMINFO total samples of a FLAC file: the low nibble of byte 21 and bytes 22-25 (the first metadata
		// block follows "fLaC" and its 4-byte header); 0 for a shorter file. Never throws.
		uint64_t ReadFlacTotalSamples(std::span<const std::byte> bytes)
		{
			if (bytes.size() < 26)
				return 0;
			uint64_t total = std::to_integer<uint64_t>(bytes[21]) & 0xFu;
			for (size_t index = 22; index < 26; ++index)
				total = (total << 8u) | std::to_integer<uint64_t>(bytes[index]);
			return total;
		}

		// The FLAC frame header's CRC-8: polynomial x^8 + x^2 + x + 1, initial value 0, no reflection
		uint32_t ComputeFlacCRC8(std::span<const std::byte> bytes)
		{
			uint32_t crc = 0;
			for (const std::byte byte : bytes)
			{
				crc ^= std::to_integer<uint32_t>(byte);
				for (uint32_t bit = 0; bit < 8; ++bit)
					crc = ((crc & 0x80u) != 0 ? (crc << 1u) ^ 0x07u : crc << 1u) & 0xFFu;
			}
			return crc;
		}

		// The offset of the second frame of a fixed-blocksize FLAC stream; nullopt when there is none. The first frame
		// follows the last metadata block; the second is the next frame sync with the first header's blocksize, rate,
		// channel and sample-size codes, frame number 1 and a valid header CRC-8, so a sync pattern inside the first
		// frame's data cannot pass for it. Never throws.
		std::optional<size_t> FindSecondFlacFrame(std::span<const std::byte> bytes)
		{
			const auto at = [&bytes](size_t index) { return std::to_integer<uint32_t>(bytes[index]); };
			size_t offset = 4; // After "fLaC"
			bool isLast = false;
			while (!isLast)
			{
				if (offset + 4 > bytes.size())
					return std::nullopt;
				isLast = (at(offset) & 0x80u) != 0;
				offset += 4 + ((at(offset + 1) << 16u) | (at(offset + 2) << 8u) | at(offset + 3));
			}
			if (offset + 4 > bytes.size() || at(offset) != 0xFFu || at(offset + 1) != 0xF8u)
				return std::nullopt;

			// Sync and codes (4 bytes), a 1-byte frame number below 128, the blocksize and rate extensions that the
			// codes select, and the CRC-8
			const uint32_t blocksizeCode = at(offset + 2) >> 4u;
			const uint32_t rateCode = at(offset + 2) & 0xFu;
			size_t headerSize = 6;
			if (blocksizeCode == 6)
				headerSize += 1;
			else if (blocksizeCode == 7)
				headerSize += 2;
			if (rateCode == 12)
				headerSize += 1;
			else if (rateCode == 13 || rateCode == 14)
				headerSize += 2;
			for (size_t frame = offset + headerSize; frame + headerSize <= bytes.size(); ++frame)
			{
				if (at(frame) != 0xFFu || at(frame + 1) != 0xF8u || at(frame + 2) != at(offset + 2)
					|| at(frame + 3) != at(offset + 3) || at(frame + 4) != 0x01u)
					continue;
				if (ComputeFlacCRC8(bytes.subspan(frame, headerSize - 1)) == at(frame + headerSize - 1))
					return frame;
			}
			return std::nullopt;
		}

	}

	TEST_SUITE("Tools")
	{
		TEST_CASE("AudioClipImporter: truncated WAV, Ogg Vorbis and FLAC files are errors" * OX_TEST_PENDING("3.2"))
		{
			std::string_view path;
			Buffer bytes;
			SUBCASE("WAV")
			{
				path = "Assets/Audio/Theme.wav";
				bytes = Testing::TakeFirstHalf(Testing::MakeWavFile(2, 44100, 4410));
			}
			SUBCASE("Ogg Vorbis")
			{
				path = "Assets/Audio/Theme.ogg";
				bytes = Testing::TakeFirstHalf(Testing::ReadRepositoryFile(Testing::VorbisFixture));
			}
			SUBCASE("FLAC")
			{
				path = "Assets/Audio/Theme.flac";
				bytes = Testing::TakeFirstHalf(Testing::ReadRepositoryFile(Testing::FlacFixture));
			}

			const Testing::ImportCapture capture = ImportClip(path, std::move(bytes));
			CHECK_FALSE(capture.Succeeded);
			CHECK(capture.FindDiagnostic(DiagnosticSeverity::Error) != nullptr);
			CHECK(capture.Products.empty());
		}

		TEST_CASE(
			"AudioClipImporter: a total-0 FLAC with a frame that fails its CRC is an error" * OX_TEST_PENDING("3.2"))
		{
			// miniaudio's FLAC decoder skips a frame whose CRC-16 fails and decodes on (Audio.md section 6.4), so a
			// stream whose STREAMINFO total is 0 ends short without an error. ProbeAudioClip's last-frame check catches
			// it: the decoded frames have to reach the last frame's last sample, and that frame's CRC-16 has to match
			// at the file's end. Each damage flips one bit of a CRC-16 footer and leaves every header intact.
			const Buffer fixture = Testing::ReadRepositoryFile(Testing::FlacFixture);
			const uint64_t totalSamples = ReadFlacTotalSamples(fixture.GetBytes());
			REQUIRE(totalSamples > 0);
			std::vector<std::byte> bytes(fixture.GetBytes().begin(), fixture.GetBytes().end());
			bytes[21] &= std::byte{ 0xF0 };
			for (size_t index = 22; index < 26; ++index)
				bytes[index] = std::byte{ 0 };
			REQUIRE(ReadFlacTotalSamples(bytes) == 0);
			const std::optional<size_t> secondFrame = FindSecondFlacFrame(bytes);
			REQUIRE(secondFrame.has_value());

			// The undamaged file imports with every frame
			const Testing::ImportCapture undamaged =
				ImportClip("Assets/Audio/Theme.flac", Buffer::Copy(std::span<const std::byte>(bytes)));
			REQUIRE(undamaged.Succeeded);
			const CookedClipInfo undamagedInfo = Testing::ReadClipInfoProduct(undamaged);
			CHECK(undamagedInfo.SourceFrames == totalSamples);

			SUBCASE("The first frame, so the stream decodes one block short")
			{
				bytes[secondFrame.value_or(0) - 1] ^= std::byte{ 0x01 };
			}
			SUBCASE("The last frame, whose footer ends the file")
			{
				bytes.back() ^= std::byte{ 0x01 };
			}

			const Testing::ImportCapture capture =
				ImportClip("Assets/Audio/Theme.flac", Buffer::Copy(std::span<const std::byte>(bytes)));
			CHECK_FALSE(capture.Succeeded);
			CHECK(capture.FindDiagnostic(DiagnosticSeverity::Error) != nullptr);
			CHECK(capture.Products.empty());
		}

		TEST_CASE("AudioClipImporter: the length of 48000-stereo.ogg equals a full decode in 48 kHz frames"
			* OX_TEST_PENDING("3.2"))
		{
			// Arch D59: the clip info's LengthFrames ends and wraps every voice, so it must count every decoded frame
			Buffer bytes = Testing::ReadRepositoryFile(Testing::VorbisFixture);
			const Testing::VorbisDecode expected = Testing::DecodeVorbis(bytes);
			REQUIRE(expected.Succeeded);
			REQUIRE(expected.SampleRate == 48000);
			REQUIRE(expected.Frames > 0);

			const Testing::ImportCapture capture = ImportClip("Assets/Audio/Theme.ogg", std::move(bytes));
			REQUIRE(capture.Succeeded);
			CHECK(capture.Products.size() == 1);
			CHECK(capture.SubAssets.empty());
			const CookedClipInfo info = Testing::ReadClipInfoProduct(capture);
			CHECK(info.LengthFrames == expected.Frames);
			CHECK(info.SourceFrames == expected.Frames);
			CHECK(info.SourceRate == 48000);
			CHECK(info.Channels == expected.Channels);
		}

		TEST_CASE("AudioClipImporter: a clip without frames is an error" * OX_TEST_PENDING("3.2"))
		{
			const Testing::ImportCapture capture = ImportClip(ClipPath, Testing::MakeWavFile(2, 48000, 0));
			CHECK_FALSE(capture.Succeeded);
			CHECK(capture.FindDiagnostic(DiagnosticSeverity::Error) != nullptr);
			CHECK(capture.Products.empty());
		}

		TEST_CASE("AudioClipImporter: the product is the probe's clip info and an info diagnostic reports it"
			* OX_TEST_PENDING("3.2"))
		{
			const Testing::ImportCapture capture = ImportClip(ClipPath, Testing::MakeWavFile(2, 22050, 1000));
			REQUIRE(capture.Succeeded);
			CHECK(capture.Products.size() == 1);
			CHECK(capture.SubAssets.empty());
			const CookedClipInfo info = Testing::ReadClipInfoProduct(capture);
			CHECK(info.LengthFrames == 2177); // ceil(1000 × 48000 / 22050)
			CHECK(info.SourceFrames == 1000);
			CHECK(info.SourceRate == 22050);
			CHECK(info.Channels == 2);
			CHECK(capture.FindDiagnosticNaming(DiagnosticSeverity::Info, "22050") != nullptr);
			CHECK(capture.FindDiagnostic(DiagnosticSeverity::Warning) == nullptr);
		}

		TEST_CASE("AudioClipImporter: a clip longer than 300 s warns unless it streams" * OX_TEST_PENDING("3.2"))
		{
			// Audio refuses to load a clip above 300 × 48000 frames whole (Audio.md §6.4). At 1000 Hz, 300,000 frames
			// play exactly 300 s and one frame more plays 48 output frames longer.
			const Testing::ImportCapture exact = ImportClip(ClipPath, Testing::MakeWavFile(1, 1000, 300000));
			REQUIRE(exact.Succeeded);
			const CookedClipInfo exactInfo = Testing::ReadClipInfoProduct(exact);
			CHECK(exactInfo.LengthFrames == 14400000);
			CHECK(exact.FindDiagnostic(DiagnosticSeverity::Warning) == nullptr);

			const Testing::ImportCapture longer = ImportClip(ClipPath, Testing::MakeWavFile(1, 1000, 300001));
			REQUIRE(longer.Succeeded);
			const CookedClipInfo longerInfo = Testing::ReadClipInfoProduct(longer);
			CHECK(longerInfo.LengthFrames == 14400048);
			CHECK(longer.CountDiagnostics(DiagnosticSeverity::Warning) == 1);

			const Testing::ImportCapture streamed = ImportClip(ClipPath, Testing::MakeWavFile(1, 1000, 300001), true);
			REQUIRE(streamed.Succeeded);
			CHECK(streamed.Products.size() == 1);
			CHECK(streamed.FindDiagnostic(DiagnosticSeverity::Warning) == nullptr);
		}
	}

}
