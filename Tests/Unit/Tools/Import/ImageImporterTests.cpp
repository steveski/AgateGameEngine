#include "oxpch.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/TextureData.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Hash.h"
#include "OnyxTools/Import/ImageImporter.h"
#include "OnyxTools/Import/Internal/Mips.h"
#include "OnyxTools/Import/Internal/SRGBTables.h"
#include "Unit/Tools/Import/ImportCapture.h"
#include "Unit/Tools/Import/PNGFiles.h"

#include <doctest/doctest.h>
#include <spdlog/fmt/fmt.h>
#include <stb_image_write.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <optional>
#include <span>
#include <string>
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

		// The other file formats that the importer reads, as stb_image_write writes them
		enum class StbFileFormat
		{
			Tga, // Run-length encoded
			Bmp,
			Jpeg // Quality 100
		};

		// The file of format that stb_image_write encodes from width × height RGB texels, rows top first
		Buffer EncodeRGB(StbFileFormat format, uint32_t width, uint32_t height, std::span<const uint8_t> samples)
		{
			REQUIRE(samples.size() == static_cast<size_t>(width) * height * 3);
			std::vector<std::byte> encoded;
			const auto x = static_cast<int>(width);
			const auto y = static_cast<int>(height);
			int written = 0;
			switch (format)
			{
				case StbFileFormat::Tga:
					written = stbi_write_tga_to_func(&AppendEncodedBytes, &encoded, x, y, 3, samples.data());
					break;
				case StbFileFormat::Bmp:
					written = stbi_write_bmp_to_func(&AppendEncodedBytes, &encoded, x, y, 3, samples.data());
					break;
				case StbFileFormat::Jpeg:
					written = stbi_write_jpg_to_func(&AppendEncodedBytes, &encoded, x, y, 3, samples.data(), 100);
					break;
			}
			REQUIRE(written != 0);
			return Buffer::Copy(std::span<const std::byte>(encoded));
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

		// png with the chunk type inserted at offset, the start of another chunk
		Buffer InsertChunk(const Buffer& png, size_t offset, std::string_view type, std::span<const std::byte> data)
		{
			REQUIRE(offset <= png.GetSize());
			std::vector<std::byte> bytes(png.GetBytes().begin(), png.GetBytes().end());
			std::vector<std::byte> chunk;
			Testing::AppendPNGChunk(chunk, type, data);
			bytes.insert(bytes.begin() + static_cast<std::ptrdiff_t>(offset), chunk.begin(), chunk.end());
			return Buffer::Copy(std::span<const std::byte>(bytes));
		}

		// The 18-byte header of an uncompressed 24-bit TGA image (type 2) of width × height texels, without texels
		Buffer MakeTgaHeader(uint32_t width, uint32_t height)
		{
			REQUIRE(width <= 0xFFFFu);
			REQUIRE(height <= 0xFFFFu);
			std::array<std::byte, 18> header = {};
			header[2] = std::byte{ 2 };
			header[12] = static_cast<std::byte>(width & 0xFFu);
			header[13] = static_cast<std::byte>(width >> 8u);
			header[14] = static_cast<std::byte>(height & 0xFFu);
			header[15] = static_cast<std::byte>(height >> 8u);
			header[16] = std::byte{ 24 };
			return Buffer::Copy(std::span<const std::byte>(header));
		}

		// Appends the byteCount low bytes of value to bytes, least significant first, as BMP and TGA files store
		// integers
		void AppendLittleEndian(std::vector<uint8_t>& bytes, uint64_t value, size_t byteCount)
		{
			for (size_t index = 0; index < byteCount; ++index)
				bytes.push_back(static_cast<uint8_t>((value >> (8u * index)) & 0xFFu));
		}

		// The header of a synthetic BMP file, which MakeBMP lays out as Microsoft's BITMAPFILEHEADER followed by a
		// BITMAPINFOHEADER or a BITMAPCOREHEADER
		struct BMPHeader
		{
			// 40 (BITMAPINFOHEADER), 12 (BITMAPCOREHEADER: 16-bit sides, no compression) or 56 (BITMAPV3INFOHEADER,
			// whose last 16 bytes, its four color masks, are the first bytes of Extra)
			uint32_t InfoSize = 40;
			int32_t Width = 0;
			int32_t Height = 0; // Negative for a top-down image
			uint32_t BitsPerPixel = 24;
			uint32_t Compression = 0; // BI_RGB; 3 is BI_BITFIELDS
			// The bytes after BITMAPINFOHEADER's 40 bytes, or BITMAPCOREHEADER's 12, up to the pixel array: a V3
			// header's masks, BI_BITFIELDS' three color masks, or the palette's colors (blue, green, red and a zero
			// after a BITMAPINFOHEADER; blue, green and red after a BITMAPCOREHEADER)
			std::vector<uint8_t> Extra = {};
		};

		// The BMP file of header and pixelArray, whose rows the caller pads to 4 bytes; bfOffBits names the byte after
		// header.Extra
		Buffer MakeBMP(const BMPHeader& header, std::span<const uint8_t> pixelArray)
		{
			REQUIRE((header.InfoSize == 12 || header.InfoSize == 40 || header.InfoSize == 56));
			REQUIRE((header.InfoSize != 56 || header.Extra.size() >= 16));
			const uint64_t pixelOffset = 14 + uint64_t{ header.InfoSize == 12 ? 12u : 40u } + header.Extra.size();
			std::vector<uint8_t> bytes = { 'B', 'M' };
			AppendLittleEndian(bytes, pixelOffset + pixelArray.size(), 4); // bfSize
			AppendLittleEndian(bytes, 0, 4);                               // Two reserved fields
			AppendLittleEndian(bytes, pixelOffset, 4);                     // bfOffBits
			AppendLittleEndian(bytes, header.InfoSize, 4);
			const size_t sideSize = header.InfoSize == 12 ? 2 : 4;
			AppendLittleEndian(bytes, static_cast<uint32_t>(header.Width), sideSize);
			AppendLittleEndian(bytes, static_cast<uint32_t>(header.Height), sideSize);
			AppendLittleEndian(bytes, 1, 2); // Planes
			AppendLittleEndian(bytes, header.BitsPerPixel, 2);
			if (header.InfoSize != 12)
			{
				AppendLittleEndian(bytes, header.Compression, 4);
				AppendLittleEndian(bytes, pixelArray.size(), 4); // biSizeImage
				AppendLittleEndian(bytes, 2835, 4);              // 72 dpi as pixels per meter, horizontally
				AppendLittleEndian(bytes, 2835, 4);              // and vertically
				AppendLittleEndian(bytes, 0, 8);                 // All palette colors are used and important
			}
			bytes.insert(bytes.end(), header.Extra.begin(), header.Extra.end());
			bytes.insert(bytes.end(), pixelArray.begin(), pixelArray.end());
			return Buffer::Copy(std::as_bytes(std::span<const uint8_t>(bytes)));
		}

		// The header of a synthetic TGA file (Truevision TGA 2.0), which MakeTGA lays out
		struct TGAHeader
		{
			uint8_t ImageType = 10; // 1 color-mapped, 2 true-color, 3 gray; 8 more for run-length data
			uint16_t Width = 0;
			uint16_t Height = 0;
			uint8_t BitsPerPixel = 24;                // Of a color-map index in a color-mapped image
			uint8_t Descriptor = 0x20;                // Bit 5: rows top first
			std::vector<uint8_t> Identification = {}; // The ID field
			// The color map: its first-entry index, which stb_image skips as that many bytes before the entries (the
			// specification makes it an index), the bits per entry (0 without a color map) and the entries
			uint16_t FirstEntry = 0;
			uint8_t MapBits = 0;
			std::vector<uint8_t> ColorMap = {};
		};

		// The TGA file of header and data, the pixels or run-length packets; FirstEntry zero bytes precede the color
		// map, where stb_image looks for it
		Buffer MakeTGA(const TGAHeader& header, std::span<const uint8_t> data)
		{
			REQUIRE(header.Identification.size() <= 0xFFu);
			const bool isColorMapped = header.MapBits != 0;
			const size_t entrySize = (header.MapBits + 7u) / 8u;
			std::vector<uint8_t> bytes = { static_cast<uint8_t>(header.Identification.size()),
				static_cast<uint8_t>(isColorMapped ? 1 : 0), header.ImageType };
			AppendLittleEndian(bytes, header.FirstEntry, 2);
			AppendLittleEndian(bytes, isColorMapped ? header.ColorMap.size() / entrySize : 0, 2);
			bytes.push_back(header.MapBits);
			AppendLittleEndian(bytes, 0, 4); // X and Y origin
			AppendLittleEndian(bytes, header.Width, 2);
			AppendLittleEndian(bytes, header.Height, 2);
			bytes.push_back(header.BitsPerPixel);
			bytes.push_back(header.Descriptor);
			bytes.insert(bytes.end(), header.Identification.begin(), header.Identification.end());
			bytes.insert(bytes.end(), header.FirstEntry, uint8_t{ 0 });
			bytes.insert(bytes.end(), header.ColorMap.begin(), header.ColorMap.end());
			bytes.insert(bytes.end(), data.begin(), data.end());
			return Buffer::Copy(std::as_bytes(std::span<const uint8_t>(bytes)));
		}

		// bytes without their last count bytes
		Buffer DropLastBytes(const Buffer& bytes, size_t count)
		{
			REQUIRE(count <= bytes.GetSize());
			return Buffer::Copy(bytes.GetBytes().first(bytes.GetSize() - count));
		}

		// count copies of the RGBA texel, the expected mip 0 of a solid texture
		std::vector<uint8_t> RepeatTexel(const std::array<uint8_t, 4>& texel, size_t count)
		{
			std::vector<uint8_t> texels;
			for (size_t index = 0; index < count; ++index)
				texels.insert(texels.end(), texel.begin(), texel.end());
			return texels;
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

		// Checks that capture, the import of a file whose data ends early, failed and cooked nothing, with exactly one
		// diagnostic: an Error about the file whose message holds needs ("needs 102 bytes", or "needs at least 22
		// bytes" for run-length data, whose length only the missing packets would tell) and the bytes it holds
		void CheckEndError(const Testing::ImportCapture& capture, std::string_view needs, uint64_t present)
		{
			CHECK_FALSE(capture.Succeeded);
			CHECK(capture.Products.empty());
			REQUIRE(capture.Diagnostics.size() == 1);
			const AssetDiagnostic& error = capture.Diagnostics[0];
			CHECK(error.Severity == DiagnosticSeverity::Error);
			CHECK(error.Path == "Assets/Textures/Test.png");
			CAPTURE(error.Message);
			CHECK(error.Message.find(needs) != std::string::npos);
			CHECK(error.Message.find(fmt::format("but the file holds {}", present)) != std::string::npos);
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

		// The texture whose mip 0 is the width × height texels of format in mip0 and whose mips 1 to mipCount - 1
		// Mips.h computes, without the importer
		TextureData GenerateTextureMips(
			std::span<const uint8_t> mip0, uint32_t width, uint32_t height, uint32_t mipCount, TextureFormat format)
		{
			REQUIRE(mip0.size() == GetMipLevelSize(width, height, format, 0));
			Buffer chain(static_cast<size_t>(Utils::GetMipChainSize(width, height, mipCount, format)));
			std::ranges::copy(std::as_bytes(mip0), chain.GetBytes().begin());
			Utils::GenerateMips(chain.GetBytes(), width, height, mipCount, format);
			return TextureData{
				.Width = width, .Height = height, .MipCount = mipCount, .Format = format, .Pixels = std::move(chain)
			};
		}

		// The exact sRGB EOTF and OETF in double precision, the references of the 256-entry tables
		double ApplySRGBEOTF(double encoded)
		{
			return encoded <= 0.04045 ? encoded / 12.92 : std::pow((encoded + 0.055) / 1.055, 2.4);
		}

		double DecodeSRGB(uint32_t value)
		{
			return ApplySRGBEOTF(value / 255.0);
		}

		uint32_t EncodeSRGB(double linear)
		{
			const double encoded = linear <= 0.0031308 ? 12.92 * linear : 1.055 * std::pow(linear, 1.0 / 2.4) - 0.055;
			return static_cast<uint32_t>(std::lround(255.0 * encoded));
		}

	}

	TEST_SUITE("Tools")
	{
		TEST_CASE("ImageImporter: gray and RGB expand to 4 channels")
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

		TEST_CASE("ImageImporter: a 16-bit PNG stays 16-bit only when Linear")
		{
			// Two gray samples, 0x4040 = 64 × 257 and 0xC0C0 = 192 × 257, so every 16-to-8-bit rounding gives 64 and
			// 192
			constexpr std::array<uint8_t, 5> Scanline = { 0x00, 0x40, 0x40, 0xC0, 0xC0 };

			const Testing::ImportCapture linear =
				ImportImage(Testing::MakePNGFile(2, 1, 16, 0, Scanline), TextureColorSpace::Linear, false);
			REQUIRE(linear.Succeeded);
			const TextureData wide = Testing::ReadTextureProduct(linear, 0);
			CHECK(wide.Format == TextureFormat::RGBA16UNORM);
			const std::vector<uint8_t> wideTexels = GetMipBytes(wide, 0);
			CHECK(wideTexels
				== std::vector<uint8_t>{
					0x40, 0x40, 0x40, 0x40, 0x40, 0x40, 0xFF, 0xFF, 0xC0, 0xC0, 0xC0, 0xC0, 0xC0, 0xC0, 0xFF, 0xFF });

			const Testing::ImportCapture color =
				ImportImage(Testing::MakePNGFile(2, 1, 16, 0, Scanline), TextureColorSpace::SRGB, false);
			REQUIRE(color.Succeeded);
			const TextureData narrow = Testing::ReadTextureProduct(color, 0);
			CHECK(narrow.Format == TextureFormat::RGBA8SRGB);
			const std::vector<uint8_t> narrowTexels = GetMipBytes(narrow, 0);
			CHECK(narrowTexels == std::vector<uint8_t>{ 64, 64, 64, 255, 192, 192, 192, 255 });
			CHECK(color.FindDiagnostic(DiagnosticSeverity::Info) != nullptr);
		}

		TEST_CASE("ImageImporter: a 16-bit PNG imported SRGB rounds each sample to the nearest 8-bit value")
		{
			// Gray samples and their nearest 8-bit values v / 257, where stb_image's own conversion keeps the high
			// byte: 0x40FF (64.74) gives 65, not 64; 0x407F (64.25) 64; 0x0080 (0.498) 0; 0x0081 (0.502) 1, not 0;
			// 0xFFFF 255
			constexpr std::array<uint8_t, 11> Scanline = { 0x00, 0x40, 0xFF, 0x40, 0x7F, 0x00, 0x80, 0x00, 0x81, 0xFF,
				0xFF };
			const Testing::ImportCapture capture =
				ImportImage(Testing::MakePNGFile(5, 1, 16, 0, Scanline), TextureColorSpace::SRGB, false);
			REQUIRE(capture.Succeeded);
			const TextureData texture = Testing::ReadTextureProduct(capture, 0);
			CHECK(texture.Format == TextureFormat::RGBA8SRGB);
			const std::vector<uint8_t> texels = GetMipBytes(texture, 0);
			CHECK(texels
				== std::vector<uint8_t>{
					65, 65, 65, 255, 64, 64, 64, 255, 0, 0, 0, 255, 1, 1, 1, 255, 255, 255, 255, 255 });
			// The info says why the texture lost its 16 bits
			CHECK(capture.FindDiagnosticNaming(DiagnosticSeverity::Info, "Linear") != nullptr);
			CHECK(capture.CountDiagnostics(DiagnosticSeverity::Info) == 1);
		}

		TEST_CASE("ImageImporter: 16385 px fails before decoding")
		{
			// Each file is a header without image data. stb_image refuses a PNG side above STBI_MAX_DIMENSIONS (16384)
			// while it reads the header and then only reports that no format matched, so the importer's error for an
			// unreadable header names the limit; a TGA header holds 16-bit sides, which stb_image's header read
			// accepts, so the importer's own size check refuses those.
			constexpr std::array<std::array<uint32_t, 2>, 2> Sizes = { { { 16385, 1 }, { 1, 16385 } } };
			for (const auto& [width, height] : Sizes)
			{
				CAPTURE(width);
				CAPTURE(height);
				const Testing::ImportCapture png =
					ImportImage(Testing::MakePNGFile(width, height, 8, 2, std::nullopt), TextureColorSpace::SRGB, true);
				CHECK_FALSE(png.Succeeded);
				CHECK(png.Products.empty());
				CHECK(png.FindDiagnosticNaming(DiagnosticSeverity::Error, "16384") != nullptr);

				const Testing::ImportCapture tga =
					ImportImage(MakeTgaHeader(width, height), TextureColorSpace::SRGB, true);
				CHECK_FALSE(tga.Succeeded);
				CHECK(tga.Products.empty());
				CHECK(tga.FindDiagnosticNaming(DiagnosticSeverity::Error, "16384") != nullptr);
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

		TEST_CASE("ImageImporter: a PNG with a damaged chunk is an error, never a crash")
		{
			// MakePNG's 1 x 1 RGBA file: the 8-byte signature, IHDR (25 bytes with its length, type and CRC), then IDAT
			// and IEND. stb_image skips chunk CRCs, so every damage below is one that decoding meets; a changed chunk
			// gets a valid CRC again, so only the damage itself can fail the import.
			constexpr std::array<uint8_t, 5> Scanline = { 0, 10, 20, 30, 255 }; // Filter type 0, then R, G, B and A
			const Buffer valid = Testing::MakePNGFile(1, 1, 8, 6, std::span<const uint8_t>(Scanline));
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
				Testing::AppendPNGChunk(chunk, "ABCD", UnknownData);
				png.insert(png.begin() + static_cast<std::ptrdiff_t>(ImageDataOffset), chunk.begin(), chunk.end());
			}

			const Testing::ImportCapture capture =
				ImportImage(Buffer::Copy(std::span<const std::byte>(png)), TextureColorSpace::SRGB, false);
			CHECK_FALSE(capture.Succeeded);
			CHECK(capture.FindDiagnostic(DiagnosticSeverity::Error) != nullptr);
			CHECK(capture.Products.empty());
		}

		TEST_CASE("ImageImporter: TGA, BMP and JPEG files import with rows top first")
		{
			// Red, green, then blue and white: TGA and BMP store rows bottom first, which the texels must not show
			constexpr std::array<uint8_t, 12> Samples = { 255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 255 };
			const std::vector<uint8_t> expected = { 255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255,
				255 };
			for (const StbFileFormat format : { StbFileFormat::Tga, StbFileFormat::Bmp })
			{
				CAPTURE(static_cast<int>(format));
				const Testing::ImportCapture capture =
					ImportImage(EncodeRGB(format, 2, 2, Samples), TextureColorSpace::Linear, false);
				REQUIRE(capture.Succeeded);
				const TextureData texture = Testing::ReadTextureProduct(capture, 0);
				CHECK(texture.Width == 2);
				CHECK(texture.Height == 2);
				CHECK(texture.Format == TextureFormat::RGBA8UNORM);
				const std::vector<uint8_t> texels = GetMipBytes(texture, 0);
				CHECK(texels == expected);
			}

			// JPEG is lossy: a flat 16 × 16 gray decodes within 2 of its value
			const std::vector<uint8_t> gray(size_t{ 16 } * 16 * 3, 128);
			const Testing::ImportCapture jpeg =
				ImportImage(EncodeRGB(StbFileFormat::Jpeg, 16, 16, gray), TextureColorSpace::SRGB, true);
			REQUIRE(jpeg.Succeeded);
			const TextureData texture = Testing::ReadTextureProduct(jpeg, 0);
			CHECK(texture.Width == 16);
			CHECK(texture.Height == 16);
			CHECK(texture.MipCount == 5);
			CHECK(texture.Format == TextureFormat::RGBA8SRGB);
			const std::vector<uint8_t> texels = GetMipBytes(texture, 0);
			size_t outliers = 0;
			for (size_t index = 0; index < texels.size(); ++index)
			{
				const int expectedValue = index % 4 == 3 ? 255 : 128;
				outliers += std::abs(static_cast<int>(texels[index]) - expectedValue) <= 2 ? 0u : 1u;
			}
			CHECK(outliers == 0);
		}

		TEST_CASE("ImageImporter: gAMA, cHRM, sRGB and iCCP chunks are ignored")
		{
			// Ancillary chunks after IHDR (offset 33) that would change the colors if the importer applied them
			constexpr std::array<uint8_t, 5> Scanline = { 0, 10, 20, 30, 255 };
			const Buffer plain = Testing::MakePNGFile(1, 1, 8, 6, std::span<const uint8_t>(Scanline));
			constexpr size_t ImageDataOffset = 33;
			constexpr std::array<std::byte, 4> Gamma = { std::byte{ 0x00 }, std::byte{ 0x01 }, std::byte{ 0x86 },
				std::byte{ 0xA0 } }; // 1.0, a linear transfer
			constexpr std::array<std::byte, 32> Chromaticities = {};
			constexpr std::array<std::byte, 1> RenderingIntent = {};
			constexpr std::array<std::byte, 8> Profile = { std::byte{ 'I' }, std::byte{ 'C' }, std::byte{ 'C' },
				std::byte{ 0 }, std::byte{ 0 }, std::byte{ 0x78 }, std::byte{ 0x01 }, std::byte{ 0x03 } };
			Buffer tagged = InsertChunk(plain, ImageDataOffset, "gAMA", Gamma);
			tagged = InsertChunk(tagged, ImageDataOffset, "cHRM", Chromaticities);
			tagged = InsertChunk(tagged, ImageDataOffset, "sRGB", RenderingIntent);
			tagged = InsertChunk(tagged, ImageDataOffset, "iCCP", Profile);

			const Testing::ImportCapture reference =
				ImportImage(Buffer::Copy(plain.GetBytes()), TextureColorSpace::SRGB, false);
			const Testing::ImportCapture capture = ImportImage(std::move(tagged), TextureColorSpace::SRGB, false);
			REQUIRE(reference.Succeeded);
			REQUIRE(capture.Succeeded);
			CHECK(capture.Diagnostics.empty());
			const std::vector<uint8_t> texels = GetMipBytes(Testing::ReadTextureProduct(capture, 0), 0);
			CHECK(texels == std::vector<uint8_t>{ 10, 20, 30, 255 });
			const std::vector<uint8_t> referenceTexels = GetMipBytes(Testing::ReadTextureProduct(reference, 0), 0);
			CHECK(texels == referenceTexels);
		}

		TEST_CASE("ImageImporter: an empty file or one of another format is an error")
		{
			SUBCASE("An empty file, which never reaches stb_image")
			{
				const Testing::ImportCapture capture = ImportImage(Buffer(), TextureColorSpace::SRGB, true);
				CHECK_FALSE(capture.Succeeded);
				CHECK(capture.Products.empty());
				CHECK(capture.FindDiagnosticNaming(DiagnosticSeverity::Error, "empty") != nullptr);
			}
			SUBCASE("Text")
			{
				const Testing::ImportCapture capture =
					ImportImage(Buffer::Copy(std::string_view("not an image\n")), TextureColorSpace::SRGB, true);
				CHECK_FALSE(capture.Succeeded);
				CHECK(capture.Products.empty());
				CHECK(capture.FindDiagnosticNaming(DiagnosticSeverity::Error, "header") != nullptr);
			}
		}

		TEST_CASE("ImageImporter: Radiance HDR data and iPhone PNGs are errors")
		{
			SUBCASE("A Radiance file, which stb_image would map to 8 bits through pow and global settings")
			{
				std::string radiance = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 2\n";
				radiance.append({ '\x80', '\x80', '\x80', '\x81', '\x80', '\x80', '\x80', '\x81' });
				const Testing::ImportCapture capture =
					ImportImage(Buffer::Copy(std::string_view(radiance)), TextureColorSpace::Linear, false);
				CHECK_FALSE(capture.Succeeded);
				CHECK(capture.Products.empty());
				CHECK(capture.FindDiagnosticNaming(DiagnosticSeverity::Error, "Environment") != nullptr);
			}
			SUBCASE("An iPhone PNG, whose texels stb_image would return as premultiplied BGR")
			{
				// The CgBI chunk comes before IHDR, right after the signature
				constexpr std::array<uint8_t, 5> Scanline = { 0, 10, 20, 30, 255 };
				constexpr std::array<std::byte, 4> Flags = {};
				const Buffer iphone =
					InsertChunk(Testing::MakePNGFile(1, 1, 8, 6, std::span<const uint8_t>(Scanline)), 8, "CgBI", Flags);
				const Testing::ImportCapture capture =
					ImportImage(Buffer::Copy(iphone.GetBytes()), TextureColorSpace::SRGB, false);
				CHECK_FALSE(capture.Succeeded);
				CHECK(capture.Products.empty());
				CHECK(capture.FindDiagnosticNaming(DiagnosticSeverity::Error, "CgBI") != nullptr);
			}
		}

		TEST_CASE("ImageImporter: a BMP or run-length TGA cut short is an error naming the bytes needed and present")
		{
			// stb_image reads zeros past the end of both, so each used to cook with black texels and no diagnostic
			const std::vector<uint8_t> red = RepeatTexel({ 255, 0, 0, 255 }, 16);
			SUBCASE("A 4 × 4 24-bit BMP without its last 24 bytes")
			{
				// Four rows of 12 bytes from byte 54: blue, green and red per pixel
				std::vector<uint8_t> pixels;
				for (size_t pixel = 0; pixel < 16; ++pixel)
					pixels.insert(pixels.end(), { 0, 0, 255 });
				const Buffer bmp = MakeBMP(BMPHeader{ .Width = 4, .Height = 4 }, pixels);
				REQUIRE(bmp.GetSize() == 102);
				const Testing::ImportCapture intact =
					ImportImage(Buffer::Copy(bmp.GetBytes()), TextureColorSpace::SRGB, false);
				REQUIRE(intact.Succeeded);
				CHECK(intact.Diagnostics.empty());
				const std::vector<uint8_t> texels = GetMipBytes(Testing::ReadTextureProduct(intact, 0), 0);
				CHECK(texels == red);
				CheckEndError(
					ImportImage(DropLastBytes(bmp, 24), TextureColorSpace::SRGB, false), "needs 102 bytes", 78);
			}
			SUBCASE("A 4 × 4 run-length TGA of one 16-pixel run without its pixel")
			{
				// The header (18 bytes), the run's header byte (the high bit for a run, and 16 - 1 pixels), then its
				// one pixel: blue, green and red
				constexpr std::array<uint8_t, 4> Run = { 0x8F, 0, 0, 255 };
				const Buffer tga = MakeTGA(TGAHeader{ .Width = 4, .Height = 4, .Descriptor = 0 }, Run);
				REQUIRE(tga.GetSize() == 22);
				const Testing::ImportCapture intact =
					ImportImage(Buffer::Copy(tga.GetBytes()), TextureColorSpace::SRGB, false);
				REQUIRE(intact.Succeeded);
				CHECK(intact.Diagnostics.empty());
				const std::vector<uint8_t> texels = GetMipBytes(Testing::ReadTextureProduct(intact, 0), 0);
				CHECK(texels == red);
				CheckEndError(
					ImportImage(DropLastBytes(tga, 3), TextureColorSpace::SRGB, false), "needs at least 22 bytes", 19);
			}
		}

		TEST_CASE(
			"ImageImporter: a BMP must hold its pixel array, rows padded to 4 bytes from bfOffBits, at each depth "
			"that stb_image decodes")
		{
			// 9 × 2 images, so most rows end in padding. The pixel arrays are zero: palette color 0, or black. The last
			// case is a V3 header whose compression of 2^31 stb_image takes for none, at 17 bits per pixel, which it
			// reads as 32-bit pixels through the header's masks.
			struct DepthCase
			{
				uint32_t InfoSize = 40;
				uint32_t BitsPerPixel = 24;
				uint32_t Compression = 0;
				size_t PaletteColors = 0;
				size_t RowSize = 0; // The bytes of each row, padding included
			};
			constexpr std::array<DepthCase, 12> Cases = { { { .BitsPerPixel = 1, .PaletteColors = 2, .RowSize = 4 },
				{ .BitsPerPixel = 4, .PaletteColors = 16, .RowSize = 8 },
				{ .BitsPerPixel = 8, .PaletteColors = 4, .RowSize = 12 }, { .BitsPerPixel = 16, .RowSize = 20 },
				{ .BitsPerPixel = 16, .Compression = 3, .RowSize = 20 }, { .BitsPerPixel = 24, .RowSize = 28 },
				{ .BitsPerPixel = 32, .RowSize = 36 }, { .BitsPerPixel = 32, .Compression = 3, .RowSize = 36 },
				{ .InfoSize = 12, .BitsPerPixel = 1, .PaletteColors = 2, .RowSize = 4 },
				{ .InfoSize = 12, .BitsPerPixel = 8, .PaletteColors = 4, .RowSize = 12 },
				{ .InfoSize = 12, .BitsPerPixel = 24, .RowSize = 28 },
				{ .InfoSize = 56, .BitsPerPixel = 17, .Compression = 0x80000000u, .RowSize = 36 } } };
			for (const DepthCase& depth : Cases)
			{
				CAPTURE(depth.InfoSize);
				CAPTURE(depth.BitsPerPixel);
				CAPTURE(depth.Compression);
				BMPHeader header{ .InfoSize = depth.InfoSize,
					.Width = 9,
					.Height = 2,
					.BitsPerPixel = depth.BitsPerPixel,
					.Compression = depth.Compression };
				const size_t colorSize = depth.InfoSize == 12 ? 3 : 4;
				for (size_t color = 0; color < depth.PaletteColors; ++color)
				{
					for (size_t index = 0; index < colorSize; ++index)
						header.Extra.push_back(static_cast<uint8_t>(index < 3 ? 40 * color + 10 * index : 0));
				}
				// Red, green and blue masks (and alpha in a V3 header): 5-6-5 for 16 bits, 8-8-8 otherwise
				const std::array<uint64_t, 4> masks = depth.BitsPerPixel == 16
					? std::array<uint64_t, 4>{ 0xF800u, 0x07E0u, 0x001Fu, 0 }
					: std::array<uint64_t, 4>{ 0xFF0000u, 0x00FF00u, 0x0000FFu, 0 };
				const size_t maskCount = depth.InfoSize == 56 ? 4 : (depth.Compression == 3 ? 3 : 0);
				for (size_t mask = 0; mask < maskCount; ++mask)
					AppendLittleEndian(header.Extra, masks[mask], 4);
				const std::vector<uint8_t> pixels(depth.RowSize * 2, 0);
				const Buffer bmp = MakeBMP(header, pixels);
				const uint64_t needed =
					14 + uint64_t{ depth.InfoSize == 12 ? 12u : 40u } + header.Extra.size() + pixels.size();
				REQUIRE(bmp.GetSize() == needed);

				const Testing::ImportCapture intact =
					ImportImage(Buffer::Copy(bmp.GetBytes()), TextureColorSpace::Linear, false);
				CAPTURE(intact.Diagnostics.empty() ? std::string() : intact.Diagnostics[0].Message);
				REQUIRE(intact.Succeeded);
				const TextureData texture = Testing::ReadTextureProduct(intact, 0);
				CHECK(texture.Width == 9);
				CHECK(texture.Height == 2);
				// One byte short, even where that byte is the last row's padding, which stb_image skips unread: the
				// pixel array includes it
				CheckEndError(ImportImage(DropLastBytes(bmp, 1), TextureColorSpace::Linear, false),
					fmt::format("needs {} bytes", needed), needed - 1);
			}
		}

		TEST_CASE("ImageImporter: a top-down BMP cooks with rows top first, and one cut short is an error")
		{
			// stb_image refuses a negative height, so the importer decodes a copy whose height is positive and flips
			// the rows back. 2 × 3 pixels, stored top row first: red and green, blue and white, then black and red;
			// each pixel is blue, green and red, and each row ends in 2 bytes of padding. The end check counts the
			// rows by the height's magnitude.
			constexpr std::array<uint8_t, 24> Pixels = { 0, 0, 255, 0, 255, 0, 0, 0, 255, 0, 0, 255, 255, 255, 0, 0, 0,
				0, 0, 0, 0, 255, 0, 0 };
			const Buffer bmp = MakeBMP(BMPHeader{ .Width = 2, .Height = -3 }, Pixels);
			const Testing::ImportCapture capture =
				ImportImage(Buffer::Copy(bmp.GetBytes()), TextureColorSpace::Linear, true);
			CAPTURE(capture.Diagnostics.empty() ? std::string() : capture.Diagnostics[0].Message);
			REQUIRE(capture.Succeeded);
			CHECK(capture.Diagnostics.empty());
			const TextureData texture = Testing::ReadTextureProduct(capture, 0);
			CHECK(texture.Width == 2);
			CHECK(texture.Height == 3);
			CHECK(texture.MipCount == 2);
			const std::vector<uint8_t> texels = GetMipBytes(texture, 0);
			CHECK(texels
				== std::vector<uint8_t>{
					255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255, 0, 0, 0, 255, 255, 0, 0, 255 });
			CheckEndError(ImportImage(DropLastBytes(bmp, 1), TextureColorSpace::Linear, true), "needs 78 bytes", 77);
		}

		TEST_CASE(
			"ImageImporter: a BMP whose headers end past the file is an error naming the bytes needed and present")
		{
			// stb_image reads the missing fields as zeros: here the bit count after a BITMAPCOREHEADER's planes, and
			// the rest of a BITMAPINFOHEADER after its first 40 bytes
			const std::vector<uint8_t> pixels(16, 0);
			SUBCASE("A BITMAPCOREHEADER without its bit count")
			{
				const Buffer bmp = MakeBMP(BMPHeader{ .InfoSize = 12, .Width = 2, .Height = 2 }, pixels);
				CheckEndError(ImportImage(Buffer::Copy(bmp.GetBytes().first(24)), TextureColorSpace::Linear, false),
					"the BMP headers need at least 26 bytes", 24);
			}
			SUBCASE("A BITMAPINFOHEADER cut after 40 bytes")
			{
				const Buffer bmp = MakeBMP(BMPHeader{ .Width = 2, .Height = 2 }, pixels);
				CheckEndError(ImportImage(Buffer::Copy(bmp.GetBytes().first(40)), TextureColorSpace::Linear, false),
					"the BMP headers need 54 bytes", 40);
			}
		}

		TEST_CASE(
			"ImageImporter: a run-length TGA that mixes run and literal packets cooks, and one whose last literal "
			"packet is cut short is an error")
		{
			SUBCASE("Runs and literal packets across a row end, after an ID field")
			{
				// 4 × 2 pixels, rows top first: a run of 3 red, a literal green and blue (crossing into row 1), a run
				// of 2 white and a literal black; each pixel is blue, green and red
				constexpr std::array<uint8_t, 19> Packets = { 0x82, 0, 0, 255, 0x01, 0, 255, 0, 255, 0, 0, 0x81, 255,
					255, 255, 0x00, 0, 0, 0 };
				const Buffer tga =
					MakeTGA(TGAHeader{ .Width = 4, .Height = 2, .Identification = { 'O', 'n', 'y', 'x' } }, Packets);
				REQUIRE(tga.GetSize() == 41);
				const Testing::ImportCapture intact =
					ImportImage(Buffer::Copy(tga.GetBytes()), TextureColorSpace::Linear, false);
				REQUIRE(intact.Succeeded);
				const std::vector<uint8_t> texels = GetMipBytes(Testing::ReadTextureProduct(intact, 0), 0);
				CHECK(texels
					== std::vector<uint8_t>{ 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255,
						255, 255, 255, 255, 255, 255, 255, 255, 255, 0, 0, 0, 255 });
				CheckEndError(ImportImage(DropLastBytes(tga, 1), TextureColorSpace::Linear, false),
					"needs at least 41 bytes", 40);

				// Bytes after the last packet, such as a TGA 2.0 footer, are no part of the pixel data
				std::vector<uint8_t> footed;
				for (const std::byte byte : tga.GetBytes())
					footed.push_back(std::to_integer<uint8_t>(byte));
				AppendLittleEndian(footed, 0, 8); // No extension area and no developer directory
				constexpr std::string_view Signature = "TRUEVISION-XFILE.";
				footed.insert(footed.end(), Signature.begin(), Signature.end());
				footed.push_back(0);
				const Testing::ImportCapture withFooter = ImportImage(
					Buffer::Copy(std::as_bytes(std::span<const uint8_t>(footed))), TextureColorSpace::Linear, false);
				REQUIRE(withFooter.Succeeded);
				const std::vector<uint8_t> footedTexels = GetMipBytes(Testing::ReadTextureProduct(withFooter, 0), 0);
				CHECK(footedTexels == texels);
			}
			SUBCASE("A last literal packet that declares more pixels than are left")
			{
				// 2 × 1 pixels and a literal packet of 4: stb_image reads the 2 pixels that the image has, and so does
				// the end check
				constexpr std::array<uint8_t, 7> Packet = { 0x03, 0, 0, 255, 0, 255, 0 };
				const Buffer tga = MakeTGA(TGAHeader{ .Width = 2, .Height = 1 }, Packet);
				const Testing::ImportCapture intact =
					ImportImage(Buffer::Copy(tga.GetBytes()), TextureColorSpace::Linear, false);
				REQUIRE(intact.Succeeded);
				const std::vector<uint8_t> texels = GetMipBytes(Testing::ReadTextureProduct(intact, 0), 0);
				CHECK(texels == std::vector<uint8_t>{ 255, 0, 0, 255, 0, 255, 0, 255 });
				CheckEndError(ImportImage(DropLastBytes(tga, 1), TextureColorSpace::Linear, false),
					"needs at least 25 bytes", 24);
			}
		}

		TEST_CASE("ImageImporter: a run-length TGA cut between packets names the fewest bytes that could complete it")
		{
			// The bytes that its packets so far take, then the remaining pixels as runs of 128, each a header byte and
			// one pixel: no shorter file holds the whole image
			SUBCASE("Before the header of a last packet of one pixel")
			{
				// A run of 3 red and a run of 1 green, 3 bytes per pixel: 18 + 4 + 4 bytes
				constexpr std::array<uint8_t, 8> Packets = { 0x82, 0, 0, 255, 0x80, 0, 255, 0 };
				const Buffer tga = MakeTGA(TGAHeader{ .Width = 2, .Height = 2 }, Packets);
				CheckEndError(ImportImage(DropLastBytes(tga, 4), TextureColorSpace::Linear, false),
					"needs at least 26 bytes", 22);
			}
			SUBCASE("With 199 of 200 pixels left after the first packet")
			{
				// 20 × 10 pixels, of which a run of 1 holds the first: two more runs could hold the other 199
				constexpr std::array<uint8_t, 4> Packet = { 0x80, 0, 0, 255 };
				CheckEndError(ImportImage(MakeTGA(TGAHeader{ .Width = 20, .Height = 10 }, Packet),
								  TextureColorSpace::Linear, false),
					"needs at least 30 bytes", 22);
			}
		}

		TEST_CASE(
			"ImageImporter: a TGA shorter than its 18-byte header is an error naming the bytes needed and present")
		{
			// stb_image reads the missing image descriptor as zero; the end check refuses the file whatever its form,
			// an uncompressed one included
			SUBCASE("Run-length")
			{
				constexpr std::array<uint8_t, 4> Run = { 0x83, 64, 64, 64 };
				const Buffer tga = MakeTGA(TGAHeader{ .Width = 2, .Height = 2 }, Run);
				CheckEndError(ImportImage(Buffer::Copy(tga.GetBytes().first(17)), TextureColorSpace::Linear, false),
					"the TGA header needs 18 bytes", 17);
			}
			SUBCASE("Uncompressed")
			{
				const std::vector<uint8_t> pixels(12, 64);
				const Buffer tga = MakeTGA(TGAHeader{ .ImageType = 2, .Width = 2, .Height = 2 }, pixels);
				CheckEndError(ImportImage(Buffer::Copy(tga.GetBytes().first(17)), TextureColorSpace::Linear, false),
					"the TGA header needs 18 bytes", 17);
			}
		}

		TEST_CASE("ImageImporter: TGA data that stb_image reads without an end check must reach the last pixel, and "
				  "other uncompressed TGAs keep stb_image's error")
		{
			// 2 × 2 images. stb_image reads run-length packets, color-map indices and 15- and 16-bit RGB pixels one
			// pixel at a time, filling texels past the end with zeros, so the end check measures those forms; it reads
			// the other uncompressed forms row by row and reports their end itself. Each file is intact, and without
			// its last byte names the bytes needed, or stb_image's "premature EOF".
			constexpr std::array<uint8_t, 6> ColorMap = { 0, 0, 255, 255, 0, 0 }; // Red, then blue (24-bit entries)
			struct FormCase
			{
				std::string_view Name = {};
				TGAHeader Header = {};
				std::vector<uint8_t> Data = {};
				std::string_view Needs = {}; // Empty for stb_image's own error
			};
			const std::vector<uint8_t> colorMap(ColorMap.begin(), ColorMap.end());
			const std::vector<FormCase> forms = {
				{ "Run-length 32-bit", TGAHeader{ .BitsPerPixel = 32 }, { 0x83, 0, 0, 255, 128 },
					"needs at least 23 bytes" },
				{ "Run-length 16-bit", TGAHeader{ .BitsPerPixel = 16 }, { 0x83, 0x00, 0x7C },
					"needs at least 21 bytes" },
				{ "Run-length gray", TGAHeader{ .ImageType = 11, .BitsPerPixel = 8 }, { 0x83, 200 },
					"needs at least 20 bytes" },
				{ "Run-length color-mapped",
					TGAHeader{ .ImageType = 9, .BitsPerPixel = 8, .MapBits = 24, .ColorMap = colorMap }, { 0x83, 1 },
					"needs at least 26 bytes" },
				{ "Run-length color-mapped from entry 2",
					TGAHeader{
						.ImageType = 9, .BitsPerPixel = 8, .FirstEntry = 2, .MapBits = 24, .ColorMap = colorMap },
					{ 0x83, 1 }, "needs at least 28 bytes" },
				{ "Color-mapped", TGAHeader{ .ImageType = 1, .BitsPerPixel = 8, .MapBits = 24, .ColorMap = colorMap },
					{ 0, 1, 1, 0 }, "needs 28 bytes" },
				{ "16-bit", TGAHeader{ .ImageType = 2, .BitsPerPixel = 16 },
					{ 0x00, 0x7C, 0x1F, 0x00, 0xE0, 0x03, 0xFF, 0x7F }, "needs 26 bytes" },
				{ "15-bit gray, which stb_image reads as RGB", TGAHeader{ .ImageType = 3, .BitsPerPixel = 15 },
					{ 0x00, 0x7C, 0x1F, 0x00, 0xE0, 0x03, 0xFF, 0x7F }, "needs 26 bytes" },
				{ "24-bit", TGAHeader{ .ImageType = 2 }, std::vector<uint8_t>(12, 64), {} },
				{ "16-bit gray and alpha", TGAHeader{ .ImageType = 3, .BitsPerPixel = 16 }, std::vector<uint8_t>(8, 64),
					{} },
			};
			for (FormCase form : forms)
			{
				CAPTURE(form.Name);
				form.Header.Width = 2;
				form.Header.Height = 2;
				const Buffer tga = MakeTGA(form.Header, form.Data);
				const Testing::ImportCapture intact =
					ImportImage(Buffer::Copy(tga.GetBytes()), TextureColorSpace::Linear, false);
				REQUIRE(intact.Succeeded);
				const TextureData texture = Testing::ReadTextureProduct(intact, 0);
				CHECK(texture.Width == 2);
				CHECK(texture.Height == 2);

				const Testing::ImportCapture cut = ImportImage(DropLastBytes(tga, 1), TextureColorSpace::Linear, false);
				if (!form.Needs.empty())
				{
					CheckEndError(cut, form.Needs, tga.GetSize() - 1);
					continue;
				}
				CHECK_FALSE(cut.Succeeded);
				CHECK(cut.Products.empty());
				CHECK(cut.FindDiagnosticNaming(DiagnosticSeverity::Error, "premature EOF") != nullptr);
			}
		}

		TEST_CASE("Mips: 3x3 odd-size weights equal the golden values")
		{
			// Each subcase runs Mips.h on the texels directly and then the importer on a PNG of them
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
				const std::vector<uint8_t> golden = { 120, 28, 11, 255 }; // 1080 / 9, 255 / 9 and 100 / 9, rounded
				const TextureData direct = GenerateTextureMips(pixels, 3, 3, 2, TextureFormat::RGBA8UNORM);
				const std::vector<uint8_t> directMip = GetMipBytes(direct, 1);
				CHECK(directMip == golden);

				const Testing::ImportCapture capture =
					ImportImage(EncodePNG(3, 3, 4, pixels), TextureColorSpace::Linear, true);
				REQUIRE(capture.Succeeded);
				const TextureData texture = Testing::ReadTextureProduct(capture, 0);
				REQUIRE(texture.MipCount == 2);
				const std::vector<uint8_t> mip = GetMipBytes(texture, 1);
				CHECK(mip == golden);
			}
			SUBCASE("5x1 to 2x1: weights (0.4, 0.4, 0.2) and (0.2, 0.4, 0.4), then pairs")
			{
				constexpr std::array<uint8_t, 20> Pixels = { 0, 0, 0, 255, 50, 0, 0, 255, 100, 0, 0, 255, 150, 0, 0,
					255, 250, 0, 0, 255 };
				const std::vector<uint8_t> secondGolden = { 40, 0, 0, 255, 180, 0, 0, 255 };
				const std::vector<uint8_t> thirdGolden = { 110, 0, 0, 255 };
				const TextureData direct = GenerateTextureMips(Pixels, 5, 1, 3, TextureFormat::RGBA8UNORM);
				const std::vector<uint8_t> directSecond = GetMipBytes(direct, 1);
				const std::vector<uint8_t> directThird = GetMipBytes(direct, 2);
				CHECK(directSecond == secondGolden);
				CHECK(directThird == thirdGolden);

				const Testing::ImportCapture capture =
					ImportImage(EncodePNG(5, 1, 4, Pixels), TextureColorSpace::Linear, true);
				REQUIRE(capture.Succeeded);
				const TextureData texture = Testing::ReadTextureProduct(capture, 0);
				REQUIRE(texture.MipCount == 3);
				const std::vector<uint8_t> second = GetMipBytes(texture, 1);
				const std::vector<uint8_t> third = GetMipBytes(texture, 2);
				CHECK(second == secondGolden);
				CHECK(third == thirdGolden);
			}
		}

		TEST_CASE("Mips: sRGB data is filtered in linear space")
		{
			// Black and white average to linear 0.5, encoded 187.52, where averaging the encoded values would give
			// 127.5; alpha (255, 1) averages as stored
			constexpr std::array<uint8_t, 8> Pixels = { 0, 0, 255, 255, 255, 0, 255, 1 };
			const std::vector<uint8_t> golden = { 188, 0, 255, 128 };
			const TextureData direct = GenerateTextureMips(Pixels, 2, 1, 2, TextureFormat::RGBA8SRGB);
			const std::vector<uint8_t> directMip = GetMipBytes(direct, 1);
			CHECK(directMip == golden);

			const Testing::ImportCapture capture =
				ImportImage(EncodePNG(2, 1, 4, Pixels), TextureColorSpace::SRGB, true);
			REQUIRE(capture.Succeeded);
			const TextureData texture = Testing::ReadTextureProduct(capture, 0);
			CHECK(texture.Format == TextureFormat::RGBA8SRGB);
			REQUIRE(texture.MipCount == 2);
			const std::vector<uint8_t> mip = GetMipBytes(texture, 1);
			CHECK(mip == golden);
		}

		TEST_CASE("Mips: RGBA16UNORM levels are filtered as stored and kept little-endian")
		{
			// Three texels (65535, 1, 2, 65535), (65535, 0, 0, 65535) and (0, 0, 0, 65535) average to 43690 (0xAAAA),
			// 1/3 → 0, 2/3 → 1 and 65535
			const std::vector<uint8_t> golden = { 0xAA, 0xAA, 0x00, 0x00, 0x01, 0x00, 0xFF, 0xFF };
			constexpr std::array<uint8_t, 24> LittleEndian = { 0xFF, 0xFF, 0x01, 0x00, 0x02, 0x00, 0xFF, 0xFF, 0xFF,
				0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF };
			const TextureData direct = GenerateTextureMips(LittleEndian, 3, 1, 2, TextureFormat::RGBA16UNORM);
			const std::vector<uint8_t> directMip = GetMipBytes(direct, 1);
			CHECK(directMip == golden);

			// The same texels as a 16-bit RGBA PNG, whose samples are big-endian
			constexpr std::array<uint8_t, 25> Scanline = { 0x00, 0xFF, 0xFF, 0x00, 0x01, 0x00, 0x02, 0xFF, 0xFF, 0xFF,
				0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF };
			const Testing::ImportCapture capture =
				ImportImage(Testing::MakePNGFile(3, 1, 16, 6, Scanline), TextureColorSpace::Linear, true);
			REQUIRE(capture.Succeeded);
			const TextureData texture = Testing::ReadTextureProduct(capture, 0);
			CHECK(texture.Format == TextureFormat::RGBA16UNORM);
			REQUIRE(texture.MipCount == 2);
			const std::vector<uint8_t> mip0 = GetMipBytes(texture, 0);
			const std::vector<uint8_t> mip1 = GetMipBytes(texture, 1);
			CHECK(mip0 == std::vector<uint8_t>(LittleEndian.begin(), LittleEndian.end()));
			CHECK(mip1 == golden);
		}

		TEST_CASE("Mips: a solid texture keeps its texel at every level of every chain")
		{
			// The weights of every texel sum to 1 within float rounding, so each level must reproduce the texel
			// exactly; the sizes cover odd, even and 1-texel axes down to 1 × 1
			constexpr std::array<std::array<uint32_t, 2>, 6> Sizes = { { { 7, 5 }, { 1, 9 }, { 6, 1 }, { 16, 16 },
				{ 3, 2 }, { 11, 13 } } };
			constexpr std::array<TextureFormat, 3> Formats = { TextureFormat::RGBA8UNORM, TextureFormat::RGBA8SRGB,
				TextureFormat::RGBA16UNORM };
			constexpr std::array<uint8_t, 4> Narrow = { 37, 128, 250, 99 };
			constexpr std::array<uint8_t, 8> Wide = { 0xE8, 0x03, 0x00, 0x80, 0xFF, 0xFF, 0x07, 0x00 };
			for (const TextureFormat format : Formats)
			{
				const std::span<const uint8_t> texel = format == TextureFormat::RGBA16UNORM
					? std::span<const uint8_t>(Wide)
					: std::span<const uint8_t>(Narrow);
				for (const auto& [width, height] : Sizes)
				{
					CAPTURE(static_cast<uint32_t>(format));
					CAPTURE(width);
					CAPTURE(height);
					std::vector<uint8_t> mip0;
					for (uint32_t index = 0; index < width * height; ++index)
						mip0.insert(mip0.end(), texel.begin(), texel.end());
					const uint32_t mipCount = GetFullMipCount(width, height);
					const TextureData texture = GenerateTextureMips(mip0, width, height, mipCount, format);
					size_t mismatches = 0;
					for (uint32_t mip = 1; mip < mipCount; ++mip)
					{
						const std::vector<uint8_t> level = GetMipBytes(texture, mip);
						for (size_t index = 0; index < level.size(); ++index)
							mismatches += level[index] == texel[index % texel.size()] ? 0u : 1u;
					}
					CHECK(mismatches == 0);
				}
			}
		}

		TEST_CASE("SRGBTables: equal double-precision pow")
		{
			// The tables directly: every decode value is the double-precision EOTF rounded to float, every code
			// survives a decode and encode, and at each boundary between two codes the smallest float at or above the
			// exact boundary encodes to the upper code and the float below it to the lower one. Every boundary lies at
			// least 2.8e-11 of its value from a float, so pow's rounding cannot move it.
			const std::span<const float, 256> decode = Utils::GetSRGBDecodeTable();
			size_t decodeMismatches = 0;
			size_t encodeMismatches = 0;
			for (uint32_t code = 0; code < 256; ++code)
			{
				decodeMismatches += decode[code] == static_cast<float>(DecodeSRGB(code)) ? 0u : 1u;
				encodeMismatches += Utils::EncodeSRGB(decode[code]) == code ? 0u : 1u;
			}
			for (uint32_t code = 0; code < 255; ++code)
			{
				const double boundary = ApplySRGBEOTF((code + 0.5) / 255.0);
				float above = static_cast<float>(boundary);
				if (static_cast<double>(above) < boundary)
					above = std::nextafter(above, 2.0f);
				const float below = std::nextafter(above, 0.0f);
				encodeMismatches += Utils::EncodeSRGB(above) == code + 1 ? 0u : 1u;
				encodeMismatches += Utils::EncodeSRGB(below) == code ? 0u : 1u;
			}
			CHECK(decodeMismatches == 0);
			CHECK(encodeMismatches == 0);
			CHECK(Utils::EncodeSRGB(-1.0f) == 0);
			CHECK(Utils::EncodeSRGB(std::numeric_limits<float>::quiet_NaN()) == 0);
			CHECK(Utils::EncodeSRGB(2.0f) == 255);
			CHECK(Utils::EncodeSRGB(std::numeric_limits<float>::infinity()) == 255);

			// Through the importer: texel 2v is (v, v, v, 255) and texel 2v + 1 is (255, 128, 255, 255), so mip 1 texel
			// v holds the linear averages of v with 255 (R, B) and with 128 (G). Every exact result lies at least
			// 0.00065 of a step from a rounding boundary, so the tables and float filtering must reproduce
			// double-precision pow exactly.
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
