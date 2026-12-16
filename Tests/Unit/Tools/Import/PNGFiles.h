#pragma once

#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Hash.h"

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

// PNG files built by hand for what stb_image_write cannot write (Design/Assets.md §13): 16-bit samples, chosen chunks
// and damaged ones. Integer arithmetic only, so the bytes are the same on every platform, and the generated fixtures
// of Tests/Data (Design/Testing.md §3) may use them. Pure; any thread.
namespace Onyx::Testing {

	// Appends value as 4 big-endian bytes, the byte order of every PNG field
	inline void AppendBigEndian32(std::vector<std::byte>& bytes, uint32_t value)
	{
		for (uint32_t shift = 32; shift > 0; shift -= 8)
			bytes.push_back(static_cast<std::byte>((value >> (shift - 8)) & 0xFFu));
	}

	// Appends the PNG chunk type: its length, type, data and the CRC-32 of type and data (Core's CRC-32 is PNG's)
	inline void AppendPNGChunk(std::vector<std::byte>& png, std::string_view type, std::span<const std::byte> data)
	{
		CRC32 crc;
		crc.Update(type);
		crc.Update(data);
		AppendBigEndian32(png, static_cast<uint32_t>(data.size()));
		for (const char character : type)
			png.push_back(static_cast<std::byte>(character));
		png.insert(png.end(), data.begin(), data.end());
		AppendBigEndian32(png, crc.GetValue());
	}

	// The Adler-32 checksum of a zlib stream's data (RFC 1950)
	inline uint32_t ComputeAdler32(std::span<const uint8_t> bytes)
	{
		uint32_t low = 1;
		uint32_t high = 0;
		for (const uint8_t byte : bytes)
		{
			low = (low + byte) % 65521u;
			high = (high + low) % 65521u;
		}
		return (high << 16u) | low;
	}

	// A PNG of a width × height image of bitDepth and colorType: the signature, the IHDR, an IDAT holding scanlines
	// (each row's filter byte, then its big-endian samples) as one stored zlib block unless scanlines is nullopt, and
	// IEND. At most 65,535 bytes of scanlines, the size of one stored block (REQUIREd).
	inline Buffer MakePNGFile(uint32_t width, uint32_t height, uint8_t bitDepth, uint8_t colorType,
		std::optional<std::span<const uint8_t>> scanlines)
	{
		constexpr std::array<uint8_t, 8> Signature = { 0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A };
		std::vector<std::byte> png;
		png.reserve(Signature.size());
		for (const uint8_t byte : Signature)
			png.push_back(static_cast<std::byte>(byte));

		std::vector<std::byte> header;
		AppendBigEndian32(header, width);
		AppendBigEndian32(header, height);
		// Bit depth, color type, then compression, filter and interlace methods 0
		header.push_back(static_cast<std::byte>(bitDepth));
		header.push_back(static_cast<std::byte>(colorType));
		header.resize(header.size() + 3, std::byte{ 0 });
		AppendPNGChunk(png, "IHDR", header);

		if (scanlines)
		{
			// CMF 0x78 and FLG 0x01 (a multiple of 31), then one final stored block: LEN, its complement, the bytes
			REQUIRE(scanlines->size() <= 0xFFFFu);
			const auto length = static_cast<uint16_t>(scanlines->size());
			const auto complement = static_cast<uint16_t>(~length);
			std::vector<std::byte> stream = { std::byte{ 0x78 }, std::byte{ 0x01 }, std::byte{ 0x01 },
				static_cast<std::byte>(length & 0xFFu), static_cast<std::byte>(length >> 8u),
				static_cast<std::byte>(complement & 0xFFu), static_cast<std::byte>(complement >> 8u) };
			for (const uint8_t byte : *scanlines)
				stream.push_back(static_cast<std::byte>(byte));
			AppendBigEndian32(stream, ComputeAdler32(*scanlines));
			AppendPNGChunk(png, "IDAT", stream);
		}
		AppendPNGChunk(png, "IEND", {});
		return Buffer::Copy(std::span<const std::byte>(png));
	}

}
