#include "oxpch.h"

#include "Onyx/Audio/AudioClipProbe.h"

#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Log.h"

#include <miniaudio.h>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The audio clip probe (Design/Assets.md §3.3, A14; Audio.md §6.4). miniaudio decodes, but cannot tell a complete clip
// from a cut or damaged one: dr_wav clamps a data chunk to the bytes that exist, stb_vorbis in pull mode ends at the
// first packet that it cannot decode, and dr_flac skips a frame whose CRC fails. So the probe first reads each
// container's own structure (the RIFF chunks up to the data chunk, every Ogg page with its CRC), decodes every frame,
// then compares the count with what the container declares: the WAV data chunk's frames, the last Ogg page's granule
// position, the FLAC STREAMINFO total, or for a total of 0 the end of the FLAC stream's last frame.
namespace Onyx {

	namespace {

		constexpr uint64_t ClipFrameRate = 48000;     // Hz: the rate of LengthFrames (Arch D59)
		constexpr ma_uint64 DecodeChunkFrames = 4096; // PCM frames per read, so memory does not grow with the clip

		// A clip that is not complete, or that no decoder accepts, is bad data (Audio.md §6.4)
		Error MakeClipError(std::string message)
		{
			return Error{ .Code = ErrorCode::ParseError, .Message = std::move(message) };
		}

		// Whether size bytes at offset lie inside bytes
		bool Holds(std::span<const std::byte> bytes, uint64_t offset, uint64_t size)
		{
			return offset <= bytes.size() && size <= bytes.size() - offset;
		}

		uint32_t ReadByte(std::span<const std::byte> bytes, size_t offset)
		{
			OX_CORE_ASSERT(offset < bytes.size(), "The clip probe reads byte {} of {}", offset, bytes.size());
			return std::to_integer<uint32_t>(bytes[offset]);
		}

		// size bytes at offset as an unsigned integer, the first byte least significant
		uint64_t ReadLittleEndian(std::span<const std::byte> bytes, size_t offset, size_t size)
		{
			uint64_t value = 0;
			for (size_t index = size; index > 0; --index)
				value = (value << 8u) | ReadByte(bytes, offset + index - 1);
			return value;
		}

		uint32_t ReadLittleEndian32(std::span<const std::byte> bytes, size_t offset)
		{
			return static_cast<uint32_t>(ReadLittleEndian(bytes, offset, 4));
		}

		// size bytes at offset as an unsigned integer, the first byte most significant
		uint64_t ReadBigEndian(std::span<const std::byte> bytes, size_t offset, size_t size)
		{
			uint64_t value = 0;
			for (size_t index = 0; index < size; ++index)
				value = (value << 8u) | ReadByte(bytes, offset + index);
			return value;
		}

		// Whether the bytes at offset spell tag
		bool HasTag(std::span<const std::byte> bytes, size_t offset, std::string_view tag)
		{
			if (!Holds(bytes, offset, tag.size()))
				return false;
			for (size_t index = 0; index < tag.size(); ++index)
			{
				if (std::to_integer<char>(bytes[offset + index]) != tag[index])
					return false;
			}
			return true;
		}

		// ceil(frames × 48000 / rate) without overflow; nullopt when it does not fit 64 bits
		std::optional<uint64_t> GetLengthAt48kHz(uint64_t frames, uint32_t rate)
		{
			constexpr uint64_t MaxValue = std::numeric_limits<uint64_t>::max();
			const uint64_t quotient = frames / rate;
			const uint64_t remainder = frames % rate;
			if (quotient > MaxValue / ClipFrameRate)
				return std::nullopt;
			const uint64_t whole = quotient * ClipFrameRate;
			const uint64_t part = (remainder * ClipFrameRate + rate - 1) / rate;
			if (part > MaxValue - whole)
				return std::nullopt;
			return whole + part;
		}

		// What a full decode found
		struct DecodedClip
		{
			uint64_t Frames = 0;         // PCM frames, counted by decoding to the end
			uint64_t DeclaredFrames = 0; // The decoder's reported length: what the file declares, 0 when unknown
			uint32_t SampleRate = 0;     // Hz
			uint32_t Channels = 0;
		};

		// Uninitializes a decoder that ma_decoder_init_memory initialized, when the scope ends
		class DecoderScope
		{
		public:
			explicit DecoderScope(ma_decoder& decoder)
				: m_Decoder(decoder)
			{}
			~DecoderScope() { ma_decoder_uninit(&m_Decoder); }

			DecoderScope(const DecoderScope&) = delete;
			DecoderScope& operator=(const DecoderScope&) = delete;
		private:
			ma_decoder& m_Decoder;
		};

		// Decodes every frame of bytes with miniaudio's decoder for encodingFormat alone, in its native sample format,
		// in chunks of DecodeChunkFrames
		Result<DecodedClip> DecodeClip(
			std::span<const std::byte> bytes, ma_encoding_format encodingFormat, std::string_view formatName)
		{
			ma_decoder_config config = ma_decoder_config_init(ma_format_unknown, 0, 0);
			config.encodingFormat = encodingFormat;
			ma_decoder decoder{};
			const ma_result opened = ma_decoder_init_memory(bytes.data(), bytes.size(), &config, &decoder);
			if (opened != MA_SUCCESS)
			{
				return MakeClipError(fmt::format(
					"the {} decoder does not accept the data ({})", formatName, ma_result_description(opened)));
			}
			const DecoderScope scope(decoder);

			ma_format format = ma_format_unknown;
			ma_uint32 channels = 0;
			ma_uint32 sampleRate = 0;
			const ma_result described =
				ma_decoder_get_data_format(&decoder, &format, &channels, &sampleRate, nullptr, 0);
			if (described != MA_SUCCESS)
			{
				return MakeClipError(fmt::format(
					"the {} decoder reports no data format ({})", formatName, ma_result_description(described)));
			}
			if (channels == 0 || sampleRate == 0)
			{
				return MakeClipError(fmt::format("the {} stream has {} channels at {} Hz; a clip needs at least one "
												 "channel and a sample rate",
					formatName, channels, sampleRate));
			}
			const ma_uint32 frameSize = ma_get_bytes_per_frame(format, channels);
			if (frameSize == 0)
				return MakeClipError(fmt::format("the {} decoder reports no sample format", formatName));

			DecodedClip clip{ .SampleRate = sampleRate, .Channels = channels };
			ma_uint64 declaredFrames = 0;
			if (ma_decoder_get_length_in_pcm_frames(&decoder, &declaredFrames) == MA_SUCCESS)
				clip.DeclaredFrames = declaredFrames;

			std::vector<std::byte> chunk(static_cast<size_t>(DecodeChunkFrames) * frameSize);
			for (;;)
			{
				ma_uint64 framesRead = 0;
				const ma_result result =
					ma_decoder_read_pcm_frames(&decoder, chunk.data(), DecodeChunkFrames, &framesRead);
				clip.Frames += framesRead;
				if (result == MA_AT_END || (result == MA_SUCCESS && framesRead == 0))
					break;
				if (result != MA_SUCCESS)
				{
					return MakeClipError(fmt::format("the {} decoder fails after {} frames ({})", formatName,
						clip.Frames, ma_result_description(result)));
				}
			}
			if (clip.Frames == 0)
				return MakeClipError(
					fmt::format("the {} stream decodes to no frames; a clip needs at least one", formatName));
			return clip;
		}

		// A RIFF chunk ID for messages: 'data', or its hex value when a byte is not printable ASCII
		std::string DescribeChunkID(std::span<const std::byte> bytes, size_t offset)
		{
			std::string text;
			for (size_t index = 0; index < 4; ++index)
			{
				const uint32_t character = ReadByte(bytes, offset + index);
				if (character < 0x20u || character > 0x7Eu)
					return fmt::format("0x{:08X}", ReadBigEndian(bytes, offset, 4));
				text.push_back(static_cast<char>(character));
			}
			return fmt::format("'{}'", text);
		}

		// The RIFF chunks of a WAV file up to its data chunk, and the data chunk itself, lie inside the file: dr_wav
		// clamps a data chunk that runs past the end, so a cut file would otherwise decode short without an error
		Result<void> CheckWavChunks(std::span<const std::byte> bytes)
		{
			size_t offset = 12; // After "RIFF", the RIFF size and "WAVE"
			while (Holds(bytes, offset, 8))
			{
				const uint64_t size = ReadLittleEndian32(bytes, offset + 4);
				const size_t body = offset + 8;
				if (!Holds(bytes, body, size))
				{
					return MakeClipError(fmt::format(
						"the WAV {} chunk at byte {} declares {} bytes, but only {} follow its header: the file is cut "
						"short",
						DescribeChunkID(bytes, offset), offset, size, bytes.size() - body));
				}
				if (HasTag(bytes, offset, "data"))
					return {};
				offset = body + size + (size & 1u); // Chunks are padded to an even size
			}
			return MakeClipError("the WAV file has no data chunk");
		}

		// The Ogg page layout (RFC 3533 §6): "OggS", the version, header type flags, the granule position, the
		// serial number, the page sequence number, the CRC, the segment count and its lacing values
		constexpr size_t OggPageHeaderSize = 27;
		constexpr uint32_t OggFirstPageFlag = 0x02; // Beginning of stream
		constexpr uint32_t OggLastPageFlag = 0x04;  // End of stream
		constexpr uint64_t OggNoGranulePosition = std::numeric_limits<uint64_t>::max();

		// The Ogg CRC-32: polynomial 0x04C11DB7, initial value 0, no reflection and no final XOR
		constexpr std::array<uint32_t, 256> MakeOggCRCTable()
		{
			std::array<uint32_t, 256> table{};
			for (uint32_t index = 0; index < table.size(); ++index)
			{
				uint32_t value = index << 24u;
				for (uint32_t bit = 0; bit < 8; ++bit)
					value = (value & 0x80000000u) != 0 ? (value << 1u) ^ 0x04C11DB7u : value << 1u;
				table[index] = value;
			}
			return table;
		}

		constexpr std::array<uint32_t, 256> OggCRCTable = MakeOggCRCTable();

		// The CRC of an Ogg page, whose CRC field counts as zeros
		uint32_t ComputeOggPageCRC(std::span<const std::byte> page)
		{
			uint32_t crc = 0;
			for (size_t index = 0; index < page.size(); ++index)
			{
				const uint32_t byte = index >= 22 && index < 26 ? 0 : std::to_integer<uint32_t>(page[index]);
				crc = (crc << 8u) ^ OggCRCTable[((crc >> 24u) ^ byte) & 0xFFu];
			}
			return crc;
		}

		// Every page of an Ogg file: whole and contiguous to the file's end, its CRC valid, one logical stream whose
		// pages are numbered without gaps, the beginning-of-stream flag on the first page only and the end-of-stream
		// flag on the last page only. Returns the last page's granule position: the stream's end in PCM frames.
		Result<uint64_t> CheckOggPages(std::span<const std::byte> bytes)
		{
			size_t offset = 0;
			uint32_t serialNumber = 0;
			uint32_t sequenceNumber = 0;
			uint64_t granulePosition = OggNoGranulePosition;
			bool hasEnded = false;
			for (uint64_t page = 0; offset < bytes.size(); ++page)
			{
				if (hasEnded)
				{
					return MakeClipError(fmt::format("{} bytes follow the Ogg page that ends the stream, at byte {}",
						bytes.size() - offset, offset));
				}
				if (!Holds(bytes, offset, OggPageHeaderSize))
				{
					return MakeClipError(
						fmt::format("the Ogg page at byte {} is cut short: the file ends inside its header", offset));
				}
				if (!HasTag(bytes, offset, "OggS"))
					return MakeClipError(fmt::format("byte {} does not start an Ogg page", offset));
				if (ReadByte(bytes, offset + 4) != 0)
				{
					return MakeClipError(fmt::format("the Ogg page at byte {} has version {}; Ogg pages have version 0",
						offset, ReadByte(bytes, offset + 4)));
				}
				const uint32_t segmentCount = ReadByte(bytes, offset + 26);
				uint64_t pageSize = OggPageHeaderSize + segmentCount;
				if (Holds(bytes, offset, pageSize))
				{
					for (size_t segment = 0; segment < segmentCount; ++segment)
						pageSize += ReadByte(bytes, offset + OggPageHeaderSize + segment);
				}
				if (!Holds(bytes, offset, pageSize))
				{
					return MakeClipError(fmt::format(
						"the Ogg page at byte {} is cut short: its {} bytes end beyond the file", offset, pageSize));
				}
				if (ComputeOggPageCRC(bytes.subspan(offset, pageSize)) != ReadLittleEndian32(bytes, offset + 22))
					return MakeClipError(fmt::format("the Ogg page at byte {} fails its CRC: it is damaged", offset));

				const uint32_t flags = ReadByte(bytes, offset + 5);
				const uint32_t pageSerialNumber = ReadLittleEndian32(bytes, offset + 14);
				const uint32_t pageSequenceNumber = ReadLittleEndian32(bytes, offset + 18);
				const bool isFirst = (flags & OggFirstPageFlag) != 0;
				if (page == 0)
				{
					if (!isFirst)
						return MakeClipError("the first Ogg page lacks the beginning-of-stream flag");
					serialNumber = pageSerialNumber;
				}
				else if (isFirst || pageSerialNumber != serialNumber)
				{
					return MakeClipError(fmt::format(
						"the Ogg page at byte {} belongs to another logical stream; a clip holds one stream", offset));
				}
				else if (pageSequenceNumber != sequenceNumber + 1u)
				{
					return MakeClipError(
						fmt::format("the Ogg page at byte {} has sequence number {} after {}: pages are missing",
							offset, pageSequenceNumber, sequenceNumber));
				}
				sequenceNumber = pageSequenceNumber;
				granulePosition = ReadLittleEndian(bytes, offset + 6, 8);
				hasEnded = (flags & OggLastPageFlag) != 0;
				offset += pageSize;
			}
			if (!hasEnded)
				return MakeClipError("the last Ogg page lacks the end-of-stream flag: the stream is cut short");
			if (granulePosition == OggNoGranulePosition)
				return MakeClipError("the last Ogg page has no granule position, so the stream declares no length");
			return granulePosition;
		}

		// The FLAC stream's STREAMINFO (RFC 9639 §8.2) and where its frames start
		struct FlacStreamInfo
		{
			size_t FirstFrameOffset = 0; // The byte after the last metadata block
			uint64_t TotalSamples = 0;   // PCM frames; 0 when the encoder did not know them
			uint32_t SampleRate = 0;     // Hz
			uint32_t Channels = 0;
			uint32_t BitsPerSample = 0;
		};

		// The offset of "fLaC" after the ID3v2 tags that dr_flac skips; nullopt when no FLAC stream starts there
		std::optional<size_t> FindFlacMarker(std::span<const std::byte> bytes)
		{
			size_t offset = 0;
			while (HasTag(bytes, offset, "ID3"))
			{
				// A 10-byte header: "ID3", the version (2 bytes), flags and a synchsafe size of 4 × 7 bits; a 10-byte
				// footer follows the tag when flag 0x10 is set
				if (!Holds(bytes, offset, 10))
					return std::nullopt;
				uint64_t size = 0;
				for (size_t index = 6; index < 10; ++index)
					size = (size << 7u) | (ReadByte(bytes, offset + index) & 0x7Fu);
				if ((ReadByte(bytes, offset + 5) & 0x10u) != 0)
					size += 10;
				offset += 10 + size;
			}
			if (!HasTag(bytes, offset, "fLaC"))
				return std::nullopt;
			return offset;
		}

		// The metadata blocks after the "fLaC" at marker: STREAMINFO first, as dr_flac requires, and every block
		// inside the file
		Result<FlacStreamInfo> ReadFlacMetadata(std::span<const std::byte> bytes, size_t marker)
		{
			FlacStreamInfo info;
			size_t offset = marker + 4;
			for (bool isFirst = true;; isFirst = false)
			{
				if (!Holds(bytes, offset, 4))
				{
					return MakeClipError(fmt::format(
						"the FLAC metadata block header at byte {} is cut short: the file ends inside it", offset));
				}
				const uint32_t header = ReadByte(bytes, offset);
				const uint64_t size = ReadBigEndian(bytes, offset + 1, 3);
				const size_t body = offset + 4;
				if (!Holds(bytes, body, size))
				{
					return MakeClipError(
						fmt::format("the FLAC metadata block at byte {} declares {} bytes, more than the file holds",
							offset, size));
				}
				if (isFirst)
				{
					// STREAMINFO: block sizes and frame sizes (10 bytes), then the sample rate (20 bits), channels - 1
					// (3 bits), bits per sample - 1 (5 bits) and the total samples (36 bits)
					if ((header & 0x7Fu) != 0 || size != 34)
						return MakeClipError("the FLAC stream does not start with a 34-byte STREAMINFO block");
					const uint64_t packed = ReadBigEndian(bytes, body + 10, 8);
					info.SampleRate = static_cast<uint32_t>(packed >> 44u);
					info.Channels = static_cast<uint32_t>((packed >> 41u) & 0x7u) + 1;
					info.BitsPerSample = static_cast<uint32_t>((packed >> 36u) & 0x1Fu) + 1;
					info.TotalSamples = packed & ((uint64_t{ 1 } << 36u) - 1);
				}
				offset = body + size;
				if ((header & 0x80u) != 0) // The last metadata block
					break;
			}
			info.FirstFrameOffset = offset;
			return info;
		}

		// A FLAC frame header (RFC 9639 §9.1), as far as the end check needs it
		struct FlacFrameHeader
		{
			uint64_t Number = 0; // The frame's number (fixed block size) or the number of its first sample (variable)
			uint32_t BlockSize = 0; // PCM frames
			bool IsVariableBlockSize = false;
		};

		// The sample rates and sample sizes of the frame header's codes; 0 where the code defers to STREAMINFO, is
		// reserved or has an extension
		constexpr std::array<uint32_t, 12> FlacSampleRates = { 0, 88200, 176400, 192000, 8000, 16000, 22050, 24000,
			32000, 44100, 48000, 96000 };
		constexpr std::array<uint32_t, 8> FlacSampleSizes = { 0, 8, 12, 0, 16, 20, 24, 32 };

		// The frame header's CRC-8: polynomial x^8 + x^2 + x + 1, initial value 0, no reflection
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

		// The frame header at offset, when one starts there: the sync code, codes that are defined and agree with
		// STREAMINFO, a coded number of 1 to 7 bytes and a matching CRC-8
		std::optional<FlacFrameHeader> ReadFlacFrameHeader(
			std::span<const std::byte> bytes, size_t offset, const FlacStreamInfo& info)
		{
			if (!Holds(bytes, offset, 5))
				return std::nullopt;
			const uint32_t syncEnd = ReadByte(bytes, offset + 1);
			if (ReadByte(bytes, offset) != 0xFFu || (syncEnd & 0xFEu) != 0xF8u)
				return std::nullopt;
			FlacFrameHeader header{ .IsVariableBlockSize = (syncEnd & 0x01u) != 0 };
			const uint32_t blockSizeCode = ReadByte(bytes, offset + 2) >> 4u;
			const uint32_t rateCode = ReadByte(bytes, offset + 2) & 0x0Fu;
			const uint32_t channelCode = ReadByte(bytes, offset + 3) >> 4u;
			const uint32_t sampleSizeCode = (ReadByte(bytes, offset + 3) >> 1u) & 0x07u;
			const bool hasReservedBit = (ReadByte(bytes, offset + 3) & 0x01u) != 0;
			if (blockSizeCode == 0 || rateCode == 15 || channelCode > 10 || sampleSizeCode == 3 || hasReservedBit)
				return std::nullopt;
			// Codes 0-7 are 1-8 independent channels; 8-10 are stereo as left/side, side/right or mid/side
			const uint32_t channels = channelCode < 8 ? channelCode + 1 : 2;
			if (channels != info.Channels)
				return std::nullopt;
			if (sampleSizeCode != 0 && FlacSampleSizes[sampleSizeCode] != info.BitsPerSample)
				return std::nullopt;
			if (rateCode != 0 && rateCode < FlacSampleRates.size() && FlacSampleRates[rateCode] != info.SampleRate)
				return std::nullopt;

			// The coded number, like UTF-8: a lead byte whose leading ones count the bytes, then continuation bytes
			size_t position = offset + 4;
			const uint32_t lead = ReadByte(bytes, position++);
			const auto length = static_cast<uint32_t>(std::countl_one(static_cast<uint8_t>(lead)));
			if (length == 1 || length > 7)
				return std::nullopt;
			uint64_t number = lead & (0x7Fu >> length);
			for (uint32_t index = 1; index < length; ++index)
			{
				if (!Holds(bytes, position, 1))
					return std::nullopt;
				const uint32_t continuation = ReadByte(bytes, position++);
				if ((continuation & 0xC0u) != 0x80u)
					return std::nullopt;
				number = (number << 6u) | (continuation & 0x3Fu);
			}
			// A frame number has at most 31 bits
			if (!header.IsVariableBlockSize && number >= (uint64_t{ 1 } << 31u))
				return std::nullopt;
			header.Number = number;

			if (blockSizeCode == 1)
				header.BlockSize = 192;
			else if (blockSizeCode <= 5)
				header.BlockSize = 576u << (blockSizeCode - 2);
			else if (blockSizeCode <= 7)
			{
				// An 8-bit or 16-bit block size minus 1 follows the coded number
				const size_t size = blockSizeCode == 6 ? 1 : 2;
				if (!Holds(bytes, position, size))
					return std::nullopt;
				header.BlockSize = static_cast<uint32_t>(ReadBigEndian(bytes, position, size)) + 1;
				position += size;
			}
			else
				header.BlockSize = 256u << (blockSizeCode - 8);

			if (rateCode >= 12)
			{
				// An 8-bit rate in kHz, or a 16-bit rate in Hz or in tens of Hz
				const size_t size = rateCode == 12 ? 1 : 2;
				if (!Holds(bytes, position, size))
					return std::nullopt;
				const auto value = static_cast<uint32_t>(ReadBigEndian(bytes, position, size));
				position += size;
				const uint32_t rate = rateCode == 12 ? value * 1000 : (rateCode == 13 ? value : value * 10);
				if (rate != info.SampleRate)
					return std::nullopt;
			}

			if (!Holds(bytes, position, 1)
				|| ComputeFlacCRC8(bytes.subspan(offset, position - offset)) != ReadByte(bytes, position))
				return std::nullopt;
			return header;
		}

		// The residue of the FLAC CRC-16 (polynomial x^16 + x^15 + x^2 + 1, initial value 0, no reflection) of the
		// bytes from an offset to the file's end, kept multiplied by x^(-8 × (end - offset - 1)) so a step back takes
		// one table lookup: residue(offset) = byte(offset) + residue(offset + 1) × x^-8. A frame's CRC-16 footer
		// matches exactly when the residue from its first byte over the frame is 0, and frames concatenate, so the
		// residue from a frame's start to the file's end is 0 exactly when every footer from there on matches. The
		// table holds x^-8 times each low byte; x^-1 is x^15 + x^14 + x (0xC002).
		constexpr std::array<uint32_t, 256> MakeFlacResidueTable()
		{
			std::array<uint32_t, 256> table{};
			for (uint32_t index = 0; index < table.size(); ++index)
			{
				uint32_t value = index;
				for (uint32_t bit = 0; bit < 8; ++bit)
					value = (value >> 1u) ^ ((value & 1u) != 0 ? 0xC002u : 0u);
				table[index] = value;
			}
			return table;
		}

		constexpr std::array<uint32_t, 256> FlacResidueTable = MakeFlacResidueTable();

		// For a FLAC stream whose STREAMINFO total is 0 (Audio.md §6.4): dr_flac skips a frame whose CRC-16 fails and
		// ends at a cut without an error, so the probe finds the last frame itself. It is the last offset where a
		// valid frame header starts and from which every CRC-16 footer to the file's end matches; the decoded frames
		// must reach its last sample. A cut or damaged last frame, or other data after it (an ID3v1 tag), leaves no
		// such offset.
		Result<void> CheckFlacEnd(std::span<const std::byte> bytes, const FlacStreamInfo& info, uint64_t decodedFrames)
		{
			const std::optional<FlacFrameHeader> first = ReadFlacFrameHeader(bytes, info.FirstFrameOffset, info);
			if (!first.has_value())
			{
				return MakeClipError(fmt::format(
					"no valid FLAC frame header starts at byte {}, after the metadata", info.FirstFrameOffset));
			}
			// The number of a frame's first sample: frames of a fixed-block-size stream all have the first's size
			const auto getFirstSample = [&first](const FlacFrameHeader& header) {
				return header.IsVariableBlockSize ? header.Number : header.Number * first->BlockSize;
			};

			uint32_t residue = 0;
			for (size_t offset = bytes.size(); offset > info.FirstFrameOffset;)
			{
				--offset;
				residue = ReadByte(bytes, offset) ^ (residue >> 8u) ^ FlacResidueTable[residue & 0xFFu];
				if (residue != 0)
					continue;
				const std::optional<FlacFrameHeader> last = ReadFlacFrameHeader(bytes, offset, info);
				if (!last.has_value() || last->IsVariableBlockSize != first->IsVariableBlockSize
					|| getFirstSample(*last) < getFirstSample(*first))
					continue;
				const uint64_t endFrame = getFirstSample(*last) - getFirstSample(*first) + last->BlockSize;
				if (decodedFrames < endFrame)
				{
					return MakeClipError(
						fmt::format("the FLAC stream decodes to {} frames, but its last frame, at byte "
									"{}, ends at frame {}: a frame before it is damaged",
							decodedFrames, offset, endFrame));
				}
				return {};
			}
			return MakeClipError("no complete FLAC frame ends the file: its last frame is cut short or damaged, or "
								 "other data follows it");
		}

		Result<DecodedClip> ProbeWav(std::span<const std::byte> bytes)
		{
			OX_TRY(CheckWavChunks(bytes));
			Result<DecodedClip> decoded = DecodeClip(bytes, ma_encoding_format_wav, "WAV");
			if (decoded.IsOk() && decoded.GetValue().Frames < decoded.GetValue().DeclaredFrames)
			{
				return MakeClipError(fmt::format("the WAV data decodes to {} frames, fewer than the {} it declares",
					decoded.GetValue().Frames, decoded.GetValue().DeclaredFrames));
			}
			return decoded;
		}

		Result<DecodedClip> ProbeOggVorbis(std::span<const std::byte> bytes)
		{
			const Result<uint64_t> granulePosition = CheckOggPages(bytes);
			if (!granulePosition.IsOk())
				return granulePosition.GetError();
			Result<DecodedClip> decoded = DecodeClip(bytes, ma_encoding_format_vorbis, "Ogg Vorbis");
			if (decoded.IsOk() && decoded.GetValue().Frames < granulePosition.GetValue())
			{
				return MakeClipError(fmt::format("the Ogg Vorbis stream decodes to {} frames, fewer than the {} that "
												 "its last page declares: a packet before it cannot be decoded",
					decoded.GetValue().Frames, granulePosition.GetValue()));
			}
			return decoded;
		}

		Result<DecodedClip> ProbeFlac(std::span<const std::byte> bytes, size_t marker)
		{
			const Result<FlacStreamInfo> info = ReadFlacMetadata(bytes, marker);
			if (!info.IsOk())
				return info.GetError();
			Result<DecodedClip> decoded = DecodeClip(bytes, ma_encoding_format_flac, "FLAC");
			if (!decoded.IsOk())
				return decoded;
			const uint64_t frames = decoded.GetValue().Frames;
			if (info.GetValue().TotalSamples == 0)
			{
				OX_TRY(CheckFlacEnd(bytes, info.GetValue(), frames));
			}
			else if (frames < info.GetValue().TotalSamples)
			{
				return MakeClipError(fmt::format("the FLAC stream decodes to {} frames, fewer than the {} that its "
												 "STREAMINFO declares",
					frames, info.GetValue().TotalSamples));
			}
			return decoded;
		}

		// The container that the first bytes name, its structure checked, every frame decoded and the count compared
		// with what the container declares
		Result<DecodedClip> ProbeContainer(std::span<const std::byte> bytes)
		{
			if (bytes.empty())
				return MakeClipError("the clip holds no bytes");
			if (HasTag(bytes, 0, "RIFF") && HasTag(bytes, 8, "WAVE"))
				return ProbeWav(bytes);
			if (HasTag(bytes, 0, "OggS"))
				return ProbeOggVorbis(bytes);
			if (const std::optional<size_t> marker = FindFlacMarker(bytes); marker.has_value())
				return ProbeFlac(bytes, *marker);
			return MakeClipError("no decoder accepts the data: it is no WAV (RIFF WAVE), FLAC or Ogg Vorbis file, and "
								 "MP3 is not supported");
		}

	}

	Result<CookedClipInfo> ProbeAudioClip(std::span<const std::byte> bytes)
	{
		const Result<DecodedClip> decoded = ProbeContainer(bytes);
		if (!decoded.IsOk())
			return decoded.GetError();

		const DecodedClip& clip = decoded.GetValue();
		const std::optional<uint64_t> lengthFrames = GetLengthAt48kHz(clip.Frames, clip.SampleRate);
		if (!lengthFrames.has_value())
		{
			return MakeClipError(fmt::format(
				"{} frames at {} Hz last more than 2^64 - 1 frames at 48 kHz", clip.Frames, clip.SampleRate));
		}
		return CookedClipInfo{ .LengthFrames = *lengthFrames,
			.SourceFrames = clip.Frames,
			.SourceRate = clip.SampleRate,
			.Channels = clip.Channels };
	}

}
