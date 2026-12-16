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
