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

		std::vector<std::byte> CopyBytes(const Buffer& bytes)
		{
			return std::vector<std::byte>(bytes.GetBytes().begin(), bytes.GetBytes().end());
		}

		void WriteLittleEndian(std::vector<std::byte>& bytes, size_t offset, uint64_t value, size_t size)
		{
			for (size_t index = 0; index < size; ++index)
				bytes[offset + index] = static_cast<std::byte>((value >> (8 * index)) & 0xFFu);
		}

		// The FLAC file bytes with STREAMINFO's total samples set to total (36 bits; ReadFlacStreamInfo's layout)
		Buffer SetFlacTotalSamples(const Buffer& bytes, uint64_t total)
		{
			std::vector<std::byte> data = CopyBytes(bytes);
			REQUIRE(data.size() >= 26);
			REQUIRE(total < (uint64_t{ 1 } << 36u));
			data[21] = (data[21] & std::byte{ 0xF0 }) | static_cast<std::byte>(total >> 32u);
			for (size_t index = 22; index < 26; ++index)
				data[index] = static_cast<std::byte>((total >> (8 * (25 - index))) & 0xFFu);
			return Buffer::Copy(std::span<const std::byte>(data));
		}

		// The size of the Ogg page at offset: its 27-byte header, the lacing values and the body they add up to
		size_t GetOggPageSize(std::span<const std::byte> bytes, size_t offset)
		{
			REQUIRE(offset + 27 <= bytes.size());
			const size_t segmentCount = std::to_integer<size_t>(bytes[offset + 26]);
			REQUIRE(offset + 27 + segmentCount <= bytes.size());
			size_t size = 27 + segmentCount;
			for (size_t segment = 0; segment < segmentCount; ++segment)
				size += std::to_integer<size_t>(bytes[offset + 27 + segment]);
			return size;
		}

		// The offsets of every Ogg page of bytes, which must be whole pages
		std::vector<size_t> FindOggPages(std::span<const std::byte> bytes)
		{
			std::vector<size_t> pages;
			size_t offset = 0;
			while (offset < bytes.size())
			{
				pages.push_back(offset);
				offset += GetOggPageSize(bytes, offset);
			}
			REQUIRE(offset == bytes.size());
			return pages;
		}

		// Rewrites the CRC of the Ogg page at offset after a change to it, so that only the change is wrong: RFC 3533's
		// CRC-32 (polynomial 0x04C11DB7, initial value 0, no reflection), with the CRC field as zeros
		void UpdateOggPageCRC(std::vector<std::byte>& bytes, size_t offset)
		{
			const size_t size = GetOggPageSize(bytes, offset);
			WriteLittleEndian(bytes, offset + 22, 0, 4);
			uint32_t crc = 0;
			for (size_t index = 0; index < size; ++index)
			{
				crc ^= std::to_integer<uint32_t>(bytes[offset + index]) << 24u;
				for (uint32_t bit = 0; bit < 8; ++bit)
					crc = (crc & 0x80000000u) != 0 ? (crc << 1u) ^ 0x04C11DB7u : crc << 1u;
			}
			WriteLittleEndian(bytes, offset + 22, crc, 4);
		}

		// An ID3v1 tag, which some tools append to audio files: "TAG", then title, artist, album, year, comment and
		// genre in 125 bytes
		std::vector<std::byte> MakeID3v1Tag()
		{
			std::vector<std::byte> tag(128, std::byte{ 0x20 });
			tag[0] = std::byte{ 'T' };
			tag[1] = std::byte{ 'A' };
			tag[2] = std::byte{ 'G' };
			tag[127] = std::byte{ 0xFF };
			return tag;
		}

		// An ID3v2.4 tag of paddingSize zero bytes (its size synchsafe, 7 bits per byte), with or without the 10-byte
		// footer that flag 0x10 announces
		std::vector<std::byte> MakeID3v2Tag(uint32_t paddingSize, bool hasFooter)
		{
			REQUIRE(paddingSize < 128);
			// The version, the flags and the size, which the footer repeats after "3DI"
			const std::array<std::byte, 7> fields = { std::byte{ 0x04 }, std::byte{ 0x00 },
				std::byte{ hasFooter ? uint8_t{ 0x10 } : uint8_t{ 0x00 } }, std::byte{ 0x00 }, std::byte{ 0x00 },
				std::byte{ 0x00 }, static_cast<std::byte>(paddingSize) };
			std::vector<std::byte> tag = { std::byte{ 'I' }, std::byte{ 'D' }, std::byte{ '3' } };
			tag.insert(tag.end(), fields.begin(), fields.end());
			tag.resize(tag.size() + paddingSize, std::byte{ 0x00 });
			if (hasFooter)
			{
				const std::array<std::byte, 3> footerTag = { std::byte{ '3' }, std::byte{ 'D' }, std::byte{ 'I' } };
				tag.insert(tag.end(), footerTag.begin(), footerTag.end());
				tag.insert(tag.end(), fields.begin(), fields.end());
			}
			return tag;
		}

		// A mono MS ADPCM WAV (format tag 2) at 8000 Hz of blockCount 256-byte blocks of 500 frames each (2 in the
		// block header, 2 per byte of the other 249), with a fact chunk that declares factFrames frames, which dr_wav
		// takes for the clip's length
		Buffer MakeADPCMWavFile(uint32_t blockCount, uint32_t factFrames)
		{
			constexpr uint32_t BlockAlign = 256;
			constexpr uint32_t FramesPerBlock = 500;
			constexpr std::array<int16_t, 14> Coefficients = { 256, 0, 512, -256, 0, 0, 192, 64, 240, 0, 460, -208, 392,
				-232 };
			std::vector<std::byte> bytes;
			const auto append = [&bytes](uint64_t value, size_t size) {
				for (size_t index = 0; index < size; ++index)
					bytes.push_back(static_cast<std::byte>((value >> (8 * index)) & 0xFFu));
			};
			const auto appendTag = [&bytes](std::string_view tag) {
				for (const char character : tag)
					bytes.push_back(static_cast<std::byte>(character));
			};
			const uint32_t dataSize = blockCount * BlockAlign;
			appendTag("RIFF");
			append(4 + (8 + 50) + (8 + 4) + (8 + uint64_t{ dataSize }), 4);
			appendTag("WAVE");
			appendTag("fmt ");
			append(50, 4);
			append(2, 2);                                  // WAVE_FORMAT_ADPCM
			append(1, 2);                                  // Channels
			append(8000, 4);                               // Rate
			append(8000 * BlockAlign / FramesPerBlock, 4); // Bytes per second
			append(BlockAlign, 2);
			append(4, 2);  // Bits per sample
			append(32, 2); // Extra format bytes
			append(FramesPerBlock, 2);
			append(Coefficients.size() / 2, 2);
			for (const int16_t coefficient : Coefficients)
				append(static_cast<uint16_t>(coefficient), 2);
			appendTag("fact");
			append(4, 4);
			append(factFrames, 4);
			appendTag("data");
			append(dataSize, 4);
			for (uint32_t block = 0; block < blockCount; ++block)
			{
				// The predictor index, the initial delta and the first two samples, then 4-bit codes of 0
				append(0, 1);
				append(16, 2);
				append(0, 2);
				append(0, 2);
				bytes.resize(bytes.size() + (BlockAlign - 7), std::byte{ 0x00 });
			}
			return Buffer::Copy(std::span<const std::byte>(bytes));
		}

		// Checks that probing bytes is a ParseError whose message contains expected
		void CheckParseError(const Buffer& bytes, std::string_view expected)
		{
			const Result<CookedClipInfo> probed = ProbeAudioClip(bytes.GetBytes());
			REQUIRE_FALSE(probed.IsOk());
			CHECK(probed.GetError().Code == ErrorCode::ParseError);
			CAPTURE(probed.GetError().Message);
			CHECK(probed.GetError().Message.find(expected) != std::string::npos);
		}

	}

	TEST_SUITE("Audio")
	{
		TEST_CASE("AudioClipProbe: WAV, FLAC and Ogg Vorbis report channels, rate and every frame")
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

		TEST_CASE("AudioClipProbe: truncated and unrecognized data are ParseError")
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

		TEST_CASE("AudioClipProbe: LengthFrames is ceil(SourceFrames times 48000 / SourceRate)")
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

		TEST_CASE("AudioClipProbe: a clip without frames is ParseError")
		{
			const Buffer wav = Testing::MakeWavFile(2, 48000, 0);
			const Result<CookedClipInfo> probed = ProbeAudioClip(wav.GetBytes());
			REQUIRE_FALSE(probed.IsOk());
			CHECK(probed.GetError().Code == ErrorCode::ParseError);
		}

		TEST_CASE("AudioClipProbe: MP3 and other containers are ParseError")
		{
			std::vector<std::byte> bytes;
			SUBCASE("MP3 behind an ID3v2 tag")
			{
				bytes = MakeID3v2Tag(0, false);
				const std::array<std::byte, 4> frameHeader = { std::byte{ 0xFF }, std::byte{ 0xFB }, std::byte{ 0x90 },
					std::byte{ 0x00 } };
				bytes.insert(bytes.end(), frameHeader.begin(), frameHeader.end());
			}
			SUBCASE("A big-endian RIFX WAV")
			{
				bytes = CopyBytes(Testing::MakeWavFile(1, 8000, 10));
				bytes[3] = std::byte{ 'X' };
			}

			CheckParseError(Buffer::Copy(std::span<const std::byte>(bytes)), "no decoder accepts the data");
		}

		TEST_CASE("AudioClipProbe: a WAV whose chunks or format no decoder can read is ParseError")
		{
			std::vector<std::byte> bytes = CopyBytes(Testing::MakeWavFile(2, 8000, 100));
			std::string_view expected;
			SUBCASE("No data chunk")
			{
				bytes[36] = std::byte{ 'j' };
				expected = "the WAV file has no data chunk";
			}
			SUBCASE("A chunk before the data that runs past the end")
			{
				WriteLittleEndian(bytes, 16, 0x10000, 4);
				expected = "the WAV 'fmt ' chunk at byte 12 declares 65536 bytes, but only";
			}
			SUBCASE("A data chunk that declares more bytes than the file holds")
			{
				WriteLittleEndian(bytes, 40, 404, 4);
				expected = "the WAV 'data' chunk at byte 36 declares 404 bytes, but only 400 follow its header";
			}
			SUBCASE("No channels")
			{
				WriteLittleEndian(bytes, 22, 0, 2);
				expected = "the WAV decoder does not accept the data";
			}
			SUBCASE("A rate of 0 Hz")
			{
				WriteLittleEndian(bytes, 24, 0, 4);
				expected = "the WAV decoder does not accept the data";
			}

			CheckParseError(Buffer::Copy(std::span<const std::byte>(bytes)), expected);
		}

		TEST_CASE("AudioClipProbe: a WAV that decodes to fewer frames than its fact chunk declares is ParseError")
		{
			// dr_wav takes an MS ADPCM clip's length from its fact chunk, which may name fewer frames than the blocks
			// hold (the last block's padding) but never more
			const Result<CookedClipInfo> shorter = ProbeAudioClip(MakeADPCMWavFile(2, 900).GetBytes());
			REQUIRE(shorter.IsOk());
			CHECK(shorter.GetValue().SourceFrames == 900);
			CHECK(shorter.GetValue().SourceRate == 8000);
			CHECK(shorter.GetValue().Channels == 1);

			CheckParseError(
				MakeADPCMWavFile(2, 1500), "the WAV data decodes to 1000 frames, fewer than the 1500 it declares");
		}

		TEST_CASE("AudioClipProbe: an Ogg stream that is damaged, incomplete or mixed is ParseError")
		{
			std::vector<std::byte> bytes = CopyBytes(ReadFixture(Testing::VorbisFixture));
			const std::vector<size_t> pages = FindOggPages(bytes);
			REQUIRE(pages.size() > 12);
			std::string_view expected;
			SUBCASE("A changed byte")
			{
				bytes[pages[5] + 100] ^= std::byte{ 0x01 };
				expected = "fails its CRC";
			}
			SUBCASE("A missing page")
			{
				bytes.erase(bytes.begin() + static_cast<std::ptrdiff_t>(pages[10]),
					bytes.begin() + static_cast<std::ptrdiff_t>(pages[11]));
				expected = "pages are missing";
			}
			SUBCASE("Data after the last page")
			{
				const std::vector<std::byte> tag = MakeID3v1Tag();
				bytes.insert(bytes.end(), tag.begin(), tag.end());
				expected = "128 bytes follow the Ogg page that ends the stream";
			}
			SUBCASE("The end-of-stream flag before the last page")
			{
				bytes[pages[10] + 5] |= std::byte{ 0x04 };
				UpdateOggPageCRC(bytes, pages[10]);
				expected = "follow the Ogg page that ends the stream";
			}
			SUBCASE("A first page without the beginning-of-stream flag")
			{
				bytes[pages[0] + 5] &= ~std::byte{ 0x02 };
				UpdateOggPageCRC(bytes, pages[0]);
				expected = "the first Ogg page lacks the beginning-of-stream flag";
			}
			SUBCASE("A page of another logical stream")
			{
				bytes[pages[10] + 14] ^= std::byte{ 0x01 };
				UpdateOggPageCRC(bytes, pages[10]);
				expected = "belongs to another logical stream";
			}
			SUBCASE("A page of another Ogg version")
			{
				bytes[pages[3] + 4] = std::byte{ 0x01 };
				UpdateOggPageCRC(bytes, pages[3]);
				expected = "has version 1";
			}
			SUBCASE("A last page that declares a second more than the stream decodes to")
			{
				const size_t last = pages.back();
				uint64_t granulePosition = 0;
				for (size_t index = 8; index > 0; --index)
					granulePosition = (granulePosition << 8u) | std::to_integer<uint64_t>(bytes[last + 6 + index - 1]);
				WriteLittleEndian(bytes, last + 6, granulePosition + 48000, 8);
				UpdateOggPageCRC(bytes, last);
				expected = "that its last page declares";
			}

			CheckParseError(Buffer::Copy(std::span<const std::byte>(bytes)), expected);
		}

		TEST_CASE("AudioClipProbe: a FLAC stream behind ID3v2 tags is read as dr_flac reads it")
		{
			// dr_flac skips ID3v2 tags before "fLaC"; the probe finds the stream behind them, with or without a total
			const Buffer flac = ReadFixture(Testing::FlacFixture);
			const std::optional<FlacStreamInfo> streamInfo = ReadFlacStreamInfo(flac);
			REQUIRE(streamInfo.has_value());
			const uint64_t totalSamples = streamInfo.value_or(FlacStreamInfo{}).TotalSamples;
			bool hasFooter = false;
			SUBCASE("A tag without a footer")
			{
				hasFooter = false;
			}
			SUBCASE("A tag with a footer")
			{
				hasFooter = true;
			}

			for (const uint64_t declaredTotal : { totalSamples, uint64_t{ 0 } })
			{
				CAPTURE(declaredTotal);
				std::vector<std::byte> bytes = MakeID3v2Tag(32, hasFooter);
				const std::vector<std::byte> stream = CopyBytes(SetFlacTotalSamples(flac, declaredTotal));
				bytes.insert(bytes.end(), stream.begin(), stream.end());
				const Result<CookedClipInfo> probed = ProbeAudioClip(bytes);
				REQUIRE(probed.IsOk());
				CHECK(probed.GetValue().SourceFrames == totalSamples);
				CHECK(probed.GetValue().SourceRate == 44100);
			}
		}

		TEST_CASE("AudioClipProbe: a FLAC stream whose metadata or frames fall short of what it declares is ParseError")
		{
			const Buffer flac = ReadFixture(Testing::FlacFixture);
			const std::optional<FlacStreamInfo> streamInfo = ReadFlacStreamInfo(flac);
			REQUIRE(streamInfo.has_value());
			const uint64_t totalSamples = streamInfo.value_or(FlacStreamInfo{}).TotalSamples;
			SUBCASE("A STREAMINFO total one frame beyond the decoded frames")
			{
				CheckParseError(SetFlacTotalSamples(flac, totalSamples + 1), "fewer than the");
			}
			SUBCASE("A first metadata block that is not STREAMINFO")
			{
				std::vector<std::byte> bytes = CopyBytes(flac);
				bytes[4] |= std::byte{ 0x01 };
				CheckParseError(
					Buffer::Copy(std::span<const std::byte>(bytes)), "does not start with a 34-byte STREAMINFO");
			}
			SUBCASE("Metadata cut short")
			{
				CheckParseError(Buffer::Copy(flac.GetBytes().first(30)), "more than the file holds");
			}
			SUBCASE("A total-0 stream cut inside its last frame")
			{
				const Buffer unknownTotal = ClearFlacTotalSamples(flac);
				CheckParseError(Buffer::Copy(unknownTotal.GetBytes().first(unknownTotal.GetSize() - 1)),
					"no complete FLAC frame ends the file");
			}
		}
	}

}
