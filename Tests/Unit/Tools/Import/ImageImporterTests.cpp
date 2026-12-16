#include "oxpch.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/TextureData.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Hash.h"
#include "OnyxTools/Import/ImageImporter.h"
#include "Unit/Tools/Import/ImportCapture.h"

#include <doctest/doctest.h>
#include <stb_image_write.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		// stb_image_write's output callback: appends the bytes it produced to the std::vector<std::byte> in context
		void AppendEncodedBytes(void* context, void* data, int size)
		{
			auto& bytes = *static_cast<std::vector<std::byte>*>(context);
			const auto* first = static_cast<const std::byte*>(data);
			bytes.insert(bytes.end(), first, first + size);
		}

		// The PNG that stb_image_write encodes from width × height pixels of channels 8-bit samples (1 gray, 2
		// gray-alpha, 3 RGB, 4 RGBA), rows top first
		Buffer EncodePNG(uint32_t width, uint32_t height, uint32_t channels, std::span<const uint8_t> samples)
		{
			REQUIRE(samples.size() == static_cast<size_t>(width) * height * channels);
			std::vector<std::byte> encoded;
			const int written =
				stbi_write_png_to_func(&AppendEncodedBytes, &encoded, static_cast<int>(width), static_cast<int>(height),
					static_cast<int>(channels), samples.data(), static_cast<int>(width * channels));
			REQUIRE(written != 0);
			return Buffer::Copy(std::span<const std::byte>(encoded));
		}

		void AppendBigEndian(std::vector<std::byte>& bytes, uint32_t value)
		{
			for (uint32_t shift = 32; shift > 0; shift -= 8)
				bytes.push_back(static_cast<std::byte>((value >> (shift - 8)) & 0xFFu));
		}

		// Appends the PNG chunk type: its length, type, data and the CRC-32 of type and data (Core's CRC-32 is PNG's)
		void AppendChunk(std::vector<std::byte>& png, std::string_view type, std::span<const std::byte> data)
		{
			CRC32 crc;
			crc.Update(type);
			crc.Update(data);
			AppendBigEndian(png, static_cast<uint32_t>(data.size()));
			for (const char character : type)
				png.push_back(static_cast<std::byte>(character));
			png.insert(png.end(), data.begin(), data.end());
			AppendBigEndian(png, crc.GetValue());
		}

		// The Adler-32 checksum of a zlib stream's data (RFC 1950)
		uint32_t ComputeAdler32(std::span<const uint8_t> bytes)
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

		// A PNG built by hand for what stb_image_write cannot write: the IHDR of a width × height image of bitDepth and
		// colorType, an IDAT holding scanlines (each row's filter byte, then its big-endian samples) as one stored zlib
		// block unless scanlines is nullopt, and IEND
		Buffer MakePNG(uint32_t width, uint32_t height, uint8_t bitDepth, uint8_t colorType,
			std::optional<std::span<const uint8_t>> scanlines)
		{
			constexpr std::array<uint8_t, 8> Signature = { 0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A };
			std::vector<std::byte> png;
			png.reserve(Signature.size());
			for (const uint8_t byte : Signature)
				png.push_back(static_cast<std::byte>(byte));

			std::vector<std::byte> header;
			AppendBigEndian(header, width);
			AppendBigEndian(header, height);
			// Bit depth, color type, then compression, filter and interlace methods 0
			header.push_back(static_cast<std::byte>(bitDepth));
			header.push_back(static_cast<std::byte>(colorType));
			header.resize(header.size() + 3, std::byte{ 0 });
			AppendChunk(png, "IHDR", header);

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
				AppendBigEndian(stream, ComputeAdler32(*scanlines));
				AppendChunk(png, "IDAT", stream);
			}
			AppendChunk(png, "IEND", {});
			return Buffer::Copy(std::span<const std::byte>(png));
		}

		// Recomputes the CRC-32 of the PNG chunk whose length field starts at offset in png, after a change to its data
		void UpdateChunkCRC(std::vector<std::byte>& png, size_t offset)
		{
			REQUIRE(offset + 12 <= png.size());
			uint32_t length = 0;
			for (size_t index = offset; index < offset + 4; ++index)
				length = (length << 8u) | std::to_integer<uint32_t>(png[index]);
			REQUIRE(offset + 12 + length <= png.size());
			CRC32 crc;
			crc.Update(std::span<const std::byte>(png).subspan(offset + 4, size_t{ length } + 4));
			const uint32_t value = crc.GetValue();
			const size_t crcOffset = offset + 8 + length;
			for (size_t index = 0; index < 4; ++index)
				png[crcOffset + index] = static_cast<std::byte>((value >> (24u - 8u * index)) & 0xFFu);
		}

		// Imports bytes as the texture Assets/Textures/Test.png
		Testing::ImportCapture ImportImage(Buffer bytes, TextureColorSpace colorSpace, bool generateMips)
		{
			TextureImportSettings settings;
			settings.ColorSpace = colorSpace;
			settings.GenerateMips = generateMips;
			const ImageImporter importer{};
			return Testing::CaptureImport(
				importer, Testing::MakeImportSource("Assets/Textures/Test.png", std::move(bytes), settings));
		}

		// The bytes of mip level mip of texture; a texture without them fails the running case
		std::vector<uint8_t> GetMipBytes(const TextureData& texture, uint32_t mip)
		{
			REQUIRE(mip < texture.MipCount);
			uint64_t offset = 0;
			for (uint32_t level = 0; level < mip; ++level)
				offset += GetMipLevelSize(texture.Width, texture.Height, texture.Format, level);
			const uint64_t size = GetMipLevelSize(texture.Width, texture.Height, texture.Format, mip);
			const std::span<const std::byte> pixels = texture.Pixels.GetBytes();
			REQUIRE(offset + size <= pixels.size());
			std::vector<uint8_t> bytes;
			for (const std::byte byte : pixels.subspan(offset, size))
				bytes.push_back(std::to_integer<uint8_t>(byte));
			return bytes;
		}

		// The exact sRGB EOTF and OETF in double precision, the references of the 256-entry tables
		double DecodeSRGB(uint32_t value)
		{
			const double encoded = value / 255.0;
			return encoded <= 0.04045 ? encoded / 12.92 : std::pow((encoded + 0.055) / 1.055, 2.4);
		}

		uint32_t EncodeSRGB(double linear)
		{
			const double encoded = linear <= 0.0031308 ? 12.92 * linear : 1.055 * std::pow(linear, 1.0 / 2.4) - 0.055;
			return static_cast<uint32_t>(std::lround(255.0 * encoded));
		}

	}

	TEST_SUITE("Tools")
	{
		TEST_CASE("ImageImporter: gray and RGB expand to 4 channels" * OX_TEST_PENDING("3.2"))
		{
			Buffer png;
			// Each subcase assigns a whole vector: at -O3, GCC's -Wstringop-overflow reports a false overflow for the
			// assignment of an initializer list
			std::vector<uint8_t> expected;
			SUBCASE("Gray")
			{
				constexpr std::array<uint8_t, 2> Samples = { 10, 200 };
				png = EncodePNG(2, 1, 1, Samples);
				expected = std::vector<uint8_t>{ 10, 10, 10, 255, 200, 200, 200, 255 };
			}
			SUBCASE("Gray with alpha")
			{
				constexpr std::array<uint8_t, 4> Samples = { 10, 20, 200, 40 };
				png = EncodePNG(2, 1, 2, Samples);
				expected = std::vector<uint8_t>{ 10, 10, 10, 20, 200, 200, 200, 40 };
			}
			SUBCASE("RGB")
			{
				constexpr std::array<uint8_t, 6> Samples = { 1, 2, 3, 4, 5, 6 };
				png = EncodePNG(2, 1, 3, Samples);
				expected = std::vector<uint8_t>{ 1, 2, 3, 255, 4, 5, 6, 255 };
			}

			// The same texels in either color space; only the format says how to sample them
			const Testing::ImportCapture linear =
				ImportImage(Buffer::Copy(png.GetBytes()), TextureColorSpace::Linear, false);
			const Testing::ImportCapture color = ImportImage(std::move(png), TextureColorSpace::SRGB, false);
			REQUIRE(linear.Succeeded);
			REQUIRE(color.Succeeded);
			const TextureData linearTexture = Testing::ReadTextureProduct(linear, 0);
			const TextureData colorTexture = Testing::ReadTextureProduct(color, 0);
			CHECK(linearTexture.Width == 2);
			CHECK(linearTexture.Height == 1);
			CHECK(linearTexture.MipCount == 1);
			CHECK(linearTexture.Format == TextureFormat::RGBA8UNORM);
			CHECK(colorTexture.Format == TextureFormat::RGBA8SRGB);
			const std::vector<uint8_t> linearTexels = GetMipBytes(linearTexture, 0);
			const std::vector<uint8_t> colorTexels = GetMipBytes(colorTexture, 0);
			CHECK(linearTexels == expected);
			CHECK(colorTexels == expected);
		}

		TEST_CASE("ImageImporter: a 16-bit PNG stays 16-bit only when Linear" * OX_TEST_PENDING("3.2"))
		{
			// Two gray samples, 0x4040 = 64 × 257 and 0xC0C0 = 192 × 257, so every 16-to-8-bit rounding gives 64 and
			// 192
			constexpr std::array<uint8_t, 5> Scanline = { 0x00, 0x40, 0x40, 0xC0, 0xC0 };

			const Testing::ImportCapture linear =
				ImportImage(MakePNG(2, 1, 16, 0, Scanline), TextureColorSpace::Linear, false);
			REQUIRE(linear.Succeeded);
			const TextureData wide = Testing::ReadTextureProduct(linear, 0);
			CHECK(wide.Format == TextureFormat::RGBA16UNORM);
			const std::vector<uint8_t> wideTexels = GetMipBytes(wide, 0);
			CHECK(wideTexels
				== std::vector<uint8_t>{
					0x40, 0x40, 0x40, 0x40, 0x40, 0x40, 0xFF, 0xFF, 0xC0, 0xC0, 0xC0, 0xC0, 0xC0, 0xC0, 0xFF, 0xFF });

			const Testing::ImportCapture color =
				ImportImage(MakePNG(2, 1, 16, 0, Scanline), TextureColorSpace::SRGB, false);
			REQUIRE(color.Succeeded);
			const TextureData narrow = Testing::ReadTextureProduct(color, 0);
			CHECK(narrow.Format == TextureFormat::RGBA8SRGB);
			const std::vector<uint8_t> narrowTexels = GetMipBytes(narrow, 0);
			CHECK(narrowTexels == std::vector<uint8_t>{ 64, 64, 64, 255, 192, 192, 192, 255 });
			CHECK(color.FindDiagnostic(DiagnosticSeverity::Info) != nullptr);
		}

		TEST_CASE("ImageImporter: 16385 px fails before decoding" * OX_TEST_PENDING("3.2"))
		{
			// Each file is an IHDR without image data: stbi_info reads the size, and only the size check names the
			// limit
			constexpr std::array<std::array<uint32_t, 2>, 2> Sizes = { { { 16385, 1 }, { 1, 16385 } } };
			for (const auto& [width, height] : Sizes)
			{
				CAPTURE(width);
				CAPTURE(height);
				const Testing::ImportCapture capture =
					ImportImage(MakePNG(width, height, 8, 2, std::nullopt), TextureColorSpace::SRGB, true);
				CHECK_FALSE(capture.Succeeded);
				CHECK(capture.Products.empty());
				CHECK(capture.FindDiagnosticNaming(DiagnosticSeverity::Error, "16384") != nullptr);
			}

			// The limit itself imports
			const std::vector<uint8_t> row(size_t{ 16384 } * 4, 0x80);
			const Testing::ImportCapture widest =
				ImportImage(EncodePNG(16384, 1, 4, row), TextureColorSpace::Linear, false);
			REQUIRE(widest.Succeeded);
			const TextureData texture = Testing::ReadTextureProduct(widest, 0);
			CHECK(texture.Width == 16384);
			CHECK(texture.Height == 1);
		}

		TEST_CASE("ImageImporter: a PNG with a damaged chunk is an error, never a crash" * OX_TEST_PENDING("3.2"))
		{
			// MakePNG's 1 x 1 RGBA file: the 8-byte signature, IHDR (25 bytes with its length, type and CRC), then IDAT
			// and IEND. stb_image skips chunk CRCs, so every damage below is one that decoding meets; a changed chunk
			// gets a valid CRC again, so only the damage itself can fail the import.
			constexpr std::array<uint8_t, 5> Scanline = { 0, 10, 20, 30, 255 }; // Filter type 0, then R, G, B and A
			const Buffer valid = MakePNG(1, 1, 8, 6, std::span<const uint8_t>(Scanline));
			std::vector<std::byte> png(valid.GetBytes().begin(), valid.GetBytes().end());
			constexpr size_t HeaderOffset = 8;
			constexpr size_t ImageDataOffset = 33;
			REQUIRE(png.size() == ImageDataOffset + 28 + 12); // IDAT holds 16 bytes of zlib data; IEND none
			const Testing::ImportCapture undamaged =
				ImportImage(Buffer::Copy(valid.GetBytes()), TextureColorSpace::SRGB, false);
			REQUIRE(undamaged.Succeeded);

			SUBCASE("An IHDR with a bit depth of 3")
			{
				png[HeaderOffset + 16] = std::byte{ 3 }; // Width and height come first
				UpdateChunkCRC(png, HeaderOffset);
			}
			SUBCASE("An IDAT whose zlib header names no DEFLATE")
			{
				png[ImageDataOffset + 8] = std::byte{ 0x79 }; // CMF method 9, which also fails the header check
				UpdateChunkCRC(png, ImageDataOffset);
			}
			SUBCASE("An IDAT whose length runs past the end of the file")
			{
				png[ImageDataOffset + 2] = std::byte{ 0x03 }; // 1000 bytes, where 32 are left
				png[ImageDataOffset + 3] = std::byte{ 0xE8 };
			}
			SUBCASE("A file that ends inside IDAT")
			{
				png.resize(ImageDataOffset + 8 + 6);
			}
			SUBCASE("An unknown critical chunk before IDAT")
			{
				// An upper-case first letter marks a chunk as critical: a decoder that does not know it must fail
				constexpr std::array<std::byte, 4> UnknownData = {};
				std::vector<std::byte> chunk;
				AppendChunk(chunk, "ABCD", UnknownData);
				png.insert(png.begin() + static_cast<std::ptrdiff_t>(ImageDataOffset), chunk.begin(), chunk.end());
			}

			const Testing::ImportCapture capture =
				ImportImage(Buffer::Copy(std::span<const std::byte>(png)), TextureColorSpace::SRGB, false);
			CHECK_FALSE(capture.Succeeded);
			CHECK(capture.FindDiagnostic(DiagnosticSeverity::Error) != nullptr);
			CHECK(capture.Products.empty());
		}

		TEST_CASE("Mips: 3x3 odd-size weights equal the golden values" * OX_TEST_PENDING("3.2"))
		{
			SUBCASE("3x3 to 1x1: weights (1/3, 1/3, 1/3) on both axes")
			{
				// R 0, 30 … 240 in row order; G 255 in the top-left corner only; B 100 in the center only; A 255
				std::vector<uint8_t> pixels;
				for (uint32_t texel = 0; texel < 9; ++texel)
				{
					pixels.push_back(static_cast<uint8_t>(30 * texel));
					pixels.push_back(texel == 0 ? uint8_t{ 255 } : uint8_t{ 0 });
					pixels.push_back(texel == 4 ? uint8_t{ 100 } : uint8_t{ 0 });
					pixels.push_back(255);
				}
				const Testing::ImportCapture capture =
					ImportImage(EncodePNG(3, 3, 4, pixels), TextureColorSpace::Linear, true);
				REQUIRE(capture.Succeeded);
				const TextureData texture = Testing::ReadTextureProduct(capture, 0);
				REQUIRE(texture.MipCount == 2);
				const std::vector<uint8_t> mip = GetMipBytes(texture, 1);
				CHECK(mip == std::vector<uint8_t>{ 120, 28, 11, 255 }); // 1080 / 9, 255 / 9 and 100 / 9, rounded
			}
			SUBCASE("5x1 to 2x1: weights (0.4, 0.4, 0.2) and (0.2, 0.4, 0.4), then pairs")
			{
				constexpr std::array<uint8_t, 20> Pixels = { 0, 0, 0, 255, 50, 0, 0, 255, 100, 0, 0, 255, 150, 0, 0,
					255, 250, 0, 0, 255 };
				const Testing::ImportCapture capture =
					ImportImage(EncodePNG(5, 1, 4, Pixels), TextureColorSpace::Linear, true);
				REQUIRE(capture.Succeeded);
				const TextureData texture = Testing::ReadTextureProduct(capture, 0);
				REQUIRE(texture.MipCount == 3);
				const std::vector<uint8_t> second = GetMipBytes(texture, 1);
				const std::vector<uint8_t> third = GetMipBytes(texture, 2);
				CHECK(second == std::vector<uint8_t>{ 40, 0, 0, 255, 180, 0, 0, 255 });
				CHECK(third == std::vector<uint8_t>{ 110, 0, 0, 255 });
			}
		}

		TEST_CASE("Mips: sRGB data is filtered in linear space" * OX_TEST_PENDING("3.2"))
		{
			// Black and white average to linear 0.5, encoded 187.52, where averaging the encoded values would give
			// 127.5; alpha (255, 1) averages as stored
			constexpr std::array<uint8_t, 8> Pixels = { 0, 0, 255, 255, 255, 0, 255, 1 };
			const Testing::ImportCapture capture =
				ImportImage(EncodePNG(2, 1, 4, Pixels), TextureColorSpace::SRGB, true);
			REQUIRE(capture.Succeeded);
			const TextureData texture = Testing::ReadTextureProduct(capture, 0);
			CHECK(texture.Format == TextureFormat::RGBA8SRGB);
			REQUIRE(texture.MipCount == 2);
			const std::vector<uint8_t> mip = GetMipBytes(texture, 1);
			CHECK(mip == std::vector<uint8_t>{ 188, 0, 255, 128 });
		}

		TEST_CASE("SRGBTables: equal double-precision pow" * OX_TEST_PENDING("3.2"))
		{
			// Through the importer until WP 3.2's table header exists: texel 2v is (v, v, v, 255) and texel 2v + 1 is
			// (255, 128, 255, 255), so mip 1 texel v holds the linear averages of v with 255 (R, B) and with 128 (G).
			// Every exact result lies at least 0.00065 of a step from a rounding boundary, so the tables and float
			// filtering must reproduce double-precision pow exactly.
			std::vector<uint8_t> pixels;
			for (uint32_t value = 0; value < 256; ++value)
			{
				const auto sample = static_cast<uint8_t>(value);
				pixels.insert(pixels.end(), { sample, sample, sample, 255, 255, 128, 255, 255 });
			}
			const Testing::ImportCapture capture =
				ImportImage(EncodePNG(512, 1, 4, pixels), TextureColorSpace::SRGB, true);
			REQUIRE(capture.Succeeded);
			const TextureData texture = Testing::ReadTextureProduct(capture, 0);
			const std::vector<uint8_t> mip = GetMipBytes(texture, 1);
			REQUIRE(mip.size() == 256 * 4);

			size_t mismatches = 0;
			for (uint32_t value = 0; value < 256; ++value)
			{
				const uint32_t withWhite = EncodeSRGB((DecodeSRGB(value) + DecodeSRGB(255)) / 2.0);
				const uint32_t withGray = EncodeSRGB((DecodeSRGB(value) + DecodeSRGB(128)) / 2.0);
				const std::array<uint32_t, 4> expected = { withWhite, withGray, withWhite, 255 };
				for (uint32_t channel = 0; channel < 4; ++channel)
					mismatches += mip[4 * value + channel] != expected[channel] ? 1u : 0u;
			}
			CHECK(mismatches == 0);
		}
	}

}
