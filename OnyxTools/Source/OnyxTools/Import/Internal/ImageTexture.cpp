#include "oxpch.h"

#include "OnyxTools/Import/Internal/ImageTexture.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Asset/TextureData.h"
#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Result.h"
#include "OnyxTools/Import/Internal/Mips.h"
#include "OnyxTools/Import/Internal/StbImage.h"

#include <stb_image.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// One stbi_info2_from_memory call reads the header before anything is decoded: it is stbi_info_from_memory's and
// stbi_is_16_bit_from_memory's header read, and it also tells Radiance files and iPhone PNGs apart, which the pipeline
// refuses. The end checks follow: stb_image reads the pixels of a BMP and those of some TGA forms without asking
// whether the file still holds them, and would decode zeros past its end, so a BMP or TGA that ends before its last
// pixel is refused before stb_image sees it. stb_image then decodes to 4 channels, without its global flip, gamma
// or iPhone settings: 8-bit data with stbi_load_from_memory, a 16-bit PNG with stbi_load_16_from_memory, which keeps
// it 16-bit for a Linear texture and rounds it to the nearest 8-bit value for an SRGB one. A top-down BMP, which
// stb_image refuses, decodes from a copy with a positive height and has its rows flipped back (IsTopDownBMP). The mips
// are computed from mip 0 (Mips.h).
namespace Onyx::Utils {

	static_assert(std::endian::native == std::endian::little, "Cooked texels are written on little-endian hosts only");

	namespace {

		constexpr size_t ChannelCount = 4; // Every texture is RGBA: gray, gray-alpha and RGB expand

		Error MakeImageError(std::string message)
		{
			return Error{ .Code = ErrorCode::ParseError, .Message = std::move(message) };
		}

		// A side of 1-MaxTextureDimension texels (§10)
		bool IsValidSide(int side)
		{
			return side >= 1 && static_cast<uint32_t>(side) <= MaxTextureDimension;
		}

		// The header's checks, before anything is decoded
		Result<void> CheckImageHeader(const stbi_info_res& info)
		{
			// stb_image refuses a PNG or JPEG side above STBI_MAX_DIMENSIONS (16384) while reading the header, and then
			// reports only that no format matched, so this message names the limit too
			if (info.type == STBI_type_unsupported)
			{
				return MakeImageError(
					fmt::format("stb_image reads no PNG, JPEG, TGA or BMP header in the file: it is of "
								"another format, its header is damaged, or a side exceeds {} texels "
								"(MaxTextureDimension)",
						MaxTextureDimension));
			}
			if (info.is_hdr != 0)
				return MakeImageError(
					"the file is a Radiance HDR image, which imports as an Environment, not a Texture");
			if (info.is_iphone_png != 0)
			{
				return MakeImageError(
					"the file is an iPhone PNG (CgBI chunk), whose BGR texels with premultiplied alpha "
					"the importer does not convert; save it as a standard PNG");
			}
			if (!IsValidSide(info.x) || !IsValidSide(info.y))
			{
				return MakeImageError(fmt::format("the image is {} × {} texels; each side must be 1-{} "
												  "(MaxTextureDimension)",
					info.x, info.y, MaxTextureDimension));
			}
			return {};
		}

		// Little-endian reads of the header fields of a BMP or TGA file for the end checks. Holds is the data check
		// that every caller makes first; a read outside the file is a programmer error and asserts.
		class ImageBytes
		{
		public:
			explicit ImageBytes(std::span<const std::byte> bytes)
				: m_Bytes(bytes)
			{}

			uint64_t GetSize() const { return m_Bytes.size(); }
			// Whether size bytes at offset lie inside the file
			bool Holds(uint64_t offset, uint64_t size) const
			{
				return offset <= m_Bytes.size() && size <= m_Bytes.size() - offset;
			}

			uint32_t ReadUInt8(uint64_t offset) const { return Read(offset, 1); }
			uint32_t ReadUInt16(uint64_t offset) const { return Read(offset, 2); }
			uint32_t ReadUInt32(uint64_t offset) const { return Read(offset, 4); }
		private:
			uint32_t Read(uint64_t offset, size_t size) const
			{
				OX_CORE_ASSERT(Holds(offset, size), "The image end checks read {} bytes at offset {} of a {}-byte file",
					size, offset, m_Bytes.size());
				uint32_t value = 0;
				for (size_t index = size; index > 0; --index)
					value = (value << 8u) | std::to_integer<uint32_t>(m_Bytes[static_cast<size_t>(offset) + index - 1]);
				return value;
			}
		private:
			std::span<const std::byte> m_Bytes;
		};

		// A BMP whose headers or pixel array end past the file, which stb_image would decode with zeros for the
		// missing bytes. The array starts at bfOffBits and holds height rows of ((bits × width + 31) / 32) × 4
		// bytes, the last row's padding included, where bits is the bits per pixel up to 16 and at 24, and 32 at
		// every other depth above 16, which stb_image reads as 32-bit pixels: 32 itself, and the odd depths that a V3
		// to V5 header lets through when stb_image takes its compression of 2^31 or more for none. stb_image refuses
		// the compressed forms itself while reading the header, and depths below 16 other than 1, 4 and 8 before it
		// reads a pixel, so a complete file of such a depth keeps that error.
		Result<void> CheckBMPEnd(const ImageBytes& file, uint32_t width, uint32_t height)
		{
			// The 14-byte BITMAPFILEHEADER, with bfOffBits at byte 10, then the info header, whose size is at byte 14
			// and whose bit count is at byte 24 in a 12-byte BITMAPCOREHEADER and at byte 28 in the larger ones
			constexpr uint64_t CoreHeaderEnd = 14 + 12;
			if (!file.Holds(0, CoreHeaderEnd))
			{
				return MakeImageError(fmt::format(
					"the BMP headers need at least {} bytes, but the file holds {}", CoreHeaderEnd, file.GetSize()));
			}
			const uint32_t infoSize = file.ReadUInt32(14);
			const uint64_t bitCountOffset = infoSize == 12 ? 24 : 28;
			const uint64_t headerEnd = std::max(14 + uint64_t{ infoSize }, bitCountOffset + 2);
			if (!file.Holds(0, headerEnd))
			{
				return MakeImageError(
					fmt::format("the BMP headers need {} bytes, but the file holds {}", headerEnd, file.GetSize()));
			}

			const uint32_t bitsPerPixel = file.ReadUInt16(bitCountOffset);
			const uint64_t pixelBits = bitsPerPixel > 16 && bitsPerPixel != 24 ? 32 : bitsPerPixel;
			const uint64_t rowSize = (pixelBits * width + 31) / 32 * 4;
			const uint64_t pixelOffset = file.ReadUInt32(10);
			const uint64_t needed = pixelOffset + rowSize * height;
			if (needed <= file.GetSize())
				return {};
			return MakeImageError(
				fmt::format("the BMP pixel array, {} rows of {} bytes from byte {} (bfOffBits), needs "
							"{} bytes, but the file holds {}",
					height, rowSize, pixelOffset, needed, file.GetSize()));
		}

		// A TGA whose pixel data ends past the file in a form that stb_image reads pixel by pixel without an end
		// check, so that it would decode zeros for the missing bytes: run-length data (image types 9, 10 and 11),
		// color-map indices (type 1) and 15- or 16-bit RGB pixels (type 2 at 15 or 16 bits per pixel, type 3 at 15).
		// stb_image reads the other uncompressed forms row by row and refuses a short file itself ("premature EOF").
		// Every pixel takes (bits per pixel + 7) / 8 bytes, a color-map index too.
		Result<void> CheckTGAEnd(const ImageBytes& file, uint32_t width, uint32_t height)
		{
			constexpr uint64_t HeaderSize = 18;
			if (!file.Holds(0, HeaderSize))
			{
				return MakeImageError(
					fmt::format("the TGA header needs {} bytes, but the file holds {}", HeaderSize, file.GetSize()));
			}
			const uint32_t idLength = file.ReadUInt8(0);
			const bool isColorMapped = file.ReadUInt8(1) == 1;
			const uint32_t imageType = file.ReadUInt8(2);
			const uint32_t bitsPerPixel = file.ReadUInt8(16);
			const bool isRunLength = imageType >= 8;
			const bool isGray = imageType % 8 == 3;
			const bool isRGB16 = !isColorMapped && (bitsPerPixel == 15 || (bitsPerPixel == 16 && !isGray));
			if (!isColorMapped && !isRunLength && !isRGB16)
				return {};

			// The pixel data follows the ID field and the color map: its entries of (bits + 7) / 8 bytes, before which
			// stb_image skips as many bytes as the first entry's index, which the format makes an index, not an offset
			uint64_t start = HeaderSize + idLength;
			if (isColorMapped)
				start += file.ReadUInt16(3) + uint64_t{ file.ReadUInt16(5) } * ((file.ReadUInt8(7) + 7) / 8);
			const uint64_t pixelSize = (bitsPerPixel + 7) / 8;
			const uint64_t pixelCount = uint64_t{ width } * height;
			if (!isRunLength)
			{
				const uint64_t needed = start + pixelCount * pixelSize;
				if (needed <= file.GetSize())
					return {};
				return MakeImageError(
					fmt::format("the TGA pixel data, {} × {} pixels of {} bytes from byte {}, needs {} "
								"bytes, but the file holds {}",
						width, height, pixelSize, start, needed, file.GetSize()));
			}

			// Each packet is a header byte, whose low 7 bits are its pixel count minus 1, then one pixel for a run (the
			// high bit set) or that many literal pixels; stb_image reads only the pixels that the image still needs
			uint64_t position = start;
			uint64_t remaining = pixelCount;
			while (remaining > 0 && file.Holds(position, 1))
			{
				const uint32_t header = file.ReadUInt8(position);
				const uint64_t count = std::min<uint64_t>((header & 0x7Fu) + 1, remaining);
				position += 1 + ((header & 0x80u) != 0 ? 1 : count) * pixelSize;
				remaining -= count;
			}
			if (remaining == 0 && position <= file.GetSize())
				return {};
			// The fewest bytes that could complete the data: what the packets read so far take, then the remaining
			// pixels as runs of 128, a header byte and a pixel each
			const uint64_t needed = position + (remaining + 127) / 128 * (1 + pixelSize);
			return MakeImageError(fmt::format("the TGA run-length data for {} × {} pixels of {} bytes from byte {} "
											  "needs at least {} bytes, but the file holds {}",
				width, height, pixelSize, start, needed, file.GetSize()));
		}

		// The end checks of the formats whose data stb_image reads past the end of the file as zeros, before it
		// decodes anything; info passed CheckImageHeader, so its sides are 1-MaxTextureDimension
		Result<void> CheckImageEnd(std::span<const std::byte> bytes, const stbi_info_res& info)
		{
			const ImageBytes file(bytes);
			const auto width = static_cast<uint32_t>(info.x);
			const auto height = static_cast<uint32_t>(info.y);
			if (info.type == STBI_type_bmp)
				return CheckBMPEnd(file, width, height);
			if (info.type == STBI_type_tga)
				return CheckTGAEnd(file, width, height);
			return {};
		}

		// stb_image refuses a BMP whose height is negative, a top-down image, which the format allows in an
		// uncompressed BITMAPINFOHEADER or later header: stbi__bmp_load compares the height with STBI_MAX_DIMENSIONS
		// as an unsigned number. DecodeImageTexture decodes such a file from a copy whose biHeight, the int32 at byte
		// 22, is positive, which stb_image reads as rows bottom first, and then flips the rows back (FlipRows).
		bool IsTopDownBMP(const stbi_info_res& info)
		{
			return info.type == STBI_type_bmp && info.y < 0 && info.y >= -static_cast<int>(MaxTextureDimension);
		}

		// The stb_image error of a failed decode
		Error MakeDecodeError()
		{
			return MakeImageError(fmt::format("stb_image cannot decode the image: {}", GetStbImageFailureReason()));
		}

		// Mip 0 and the room for the mips of a width × height texture of format
		struct TextureChain
		{
			uint32_t Width = 0;
			uint32_t Height = 0;
			uint32_t MipCount = 0;
			TextureFormat Format = TextureFormat::RGBA8UNORM;
			Buffer Pixels = {};
		};

		// A chain for the size that stb_image decoded, which is the header's: it reads the same header again
		Result<TextureChain> MakeChain(int width, int height, TextureFormat format, bool generateMips)
		{
			if (!IsValidSide(width) || !IsValidSide(height))
			{
				return MakeImageError(fmt::format("stb_image decoded {} × {} texels; each side must be 1-{} "
												  "(MaxTextureDimension)",
					width, height, MaxTextureDimension));
			}
			TextureChain chain{
				.Width = static_cast<uint32_t>(width), .Height = static_cast<uint32_t>(height), .Format = format
			};
			chain.MipCount = generateMips ? GetFullMipCount(chain.Width, chain.Height) : 1;
			OX_CORE_ASSERT(chain.MipCount <= MaxTextureMipCount, "A {} × {} texture has {} mips, more than {}",
				chain.Width, chain.Height, chain.MipCount, MaxTextureMipCount);
			chain.Pixels =
				Buffer(static_cast<size_t>(GetMipChainSize(chain.Width, chain.Height, chain.MipCount, chain.Format)));
			return chain;
		}

		// 8-bit data: RGBA8SRGB or RGBA8UNORM as stored
		Result<TextureChain> DecodeImage8(
			const stbi_uc* data, int length, TextureFormat format, const TextureImportSettings& settings)
		{
			int width = 0;
			int height = 0;
			int channels = 0;
			const StbImagePixels<stbi_uc> decoded(
				stbi_load_from_memory(data, length, &width, &height, &channels, static_cast<int>(ChannelCount)),
				&stbi_image_free);
			if (decoded == nullptr)
				return MakeDecodeError();
			Result<TextureChain> chain = MakeChain(width, height, format, settings.GenerateMips);
			if (!chain.IsOk())
				return chain;

			const size_t size =
				static_cast<size_t>(GetMipLevelSize(chain.GetValue().Width, chain.GetValue().Height, format, 0));
			std::memcpy(chain.GetValue().Pixels.GetBytes().data(), decoded.get(), size);
			return chain;
		}

		// A 16-bit PNG: kept as RGBA16UNORM for a Linear texture, rounded to the nearest 8-bit value (v / 257) for an
		// SRGB one, where stb_image's own conversion would truncate
		Result<TextureChain> DecodeImage16(const stbi_uc* data, int length, const TextureImportSettings& settings,
			std::vector<AssetDiagnostic>& diagnostics, std::string_view path)
		{
			int width = 0;
			int height = 0;
			int channels = 0;
			const StbImagePixels<stbi_us> decoded(
				stbi_load_16_from_memory(data, length, &width, &height, &channels, static_cast<int>(ChannelCount)),
				&stbi_image_free);
			if (decoded == nullptr)
				return MakeDecodeError();
			const bool isLinear = settings.ColorSpace == TextureColorSpace::Linear;
			Result<TextureChain> chain = MakeChain(
				width, height, isLinear ? TextureFormat::RGBA16UNORM : TextureFormat::RGBA8SRGB, settings.GenerateMips);
			if (!chain.IsOk())
				return chain;

			const size_t sampleCount = size_t{ chain.GetValue().Width } * chain.GetValue().Height * ChannelCount;
			const stbi_us* samples = decoded.get();
			std::byte* texels = chain.GetValue().Pixels.GetBytes().data();
			if (isLinear)
			{
				for (size_t index = 0; index < sampleCount; ++index)
				{
					texels[2 * index] = static_cast<std::byte>(samples[index] & 0xFFu);
					texels[2 * index + 1] = static_cast<std::byte>(samples[index] >> 8u);
				}
				return chain;
			}

			// v × 255 / 65535 is v / 257, and (v + 128) / 257 rounds it to nearest: no v lies halfway
			for (size_t index = 0; index < sampleCount; ++index)
				texels[index] = static_cast<std::byte>((uint32_t{ samples[index] } + 128u) / 257u);
			diagnostics.push_back(AssetDiagnostic{ .Severity = DiagnosticSeverity::Info,
				.Path = std::string(path),
				.Message =
					"the 16-bit PNG imports as 8-bit, because its ColorSpace is SRGB; only a Linear texture keeps "
					"16 bits per channel (RGBA16UNORM)" });
			return chain;
		}

		// Reverses the order of the rows of chain's mip 0, the only level decoded so far; MakeChain made its Height 1
		// or more
		void FlipRows(TextureChain& chain)
		{
			const auto rowSize =
				static_cast<size_t>(GetMipLevelSize(chain.Width, chain.Height, chain.Format, 0) / chain.Height);
			const std::span<std::byte> pixels = chain.Pixels.GetBytes();
			for (uint32_t row = 0; row < chain.Height / 2; ++row)
			{
				std::ranges::swap_ranges(pixels.subspan(size_t{ row } * rowSize, rowSize),
					pixels.subspan(size_t{ chain.Height - 1 - row } * rowSize, rowSize));
			}
		}

	}

	Result<TextureData> DecodeImageTexture(std::span<const std::byte> bytes, const TextureImportSettings& settings,
		std::vector<AssetDiagnostic>& diagnostics, std::string_view path)
	{
		const Result<int> length = GetStbImageLength(bytes.size());
		if (!length.IsOk())
			return length.GetError();
		const auto* data = reinterpret_cast<const stbi_uc*>(bytes.data());
		stbi_info_res info = stbi_info2_from_memory(data, length.GetValue());
		const bool isTopDownBMP = IsTopDownBMP(info);
		if (isTopDownBMP)
			info.y = -info.y;
		OX_TRY(CheckImageHeader(info));
		OX_TRY(CheckImageEnd(bytes, info));

		Buffer bottomUpCopy; // What a top-down BMP decodes from (IsTopDownBMP)
		if (isTopDownBMP)
		{
			bottomUpCopy = Buffer::Copy(bytes);
			const std::span<std::byte> copy = bottomUpCopy.GetBytes();
			// Only an info header of 40 bytes or more has a signed height, at bytes 22-25, and CheckBMPEnd found its
			// bit count, at bytes 28-29, inside the file
			OX_CORE_ASSERT(copy.size() >= 30, "A top-down BMP of {} bytes passed the end check", copy.size());
			for (size_t index = 0; index < 4; ++index)
				copy[22 + index] = static_cast<std::byte>((static_cast<uint32_t>(info.y) >> (8u * index)) & 0xFFu);
			data = reinterpret_cast<const stbi_uc*>(copy.data());
		}
		Result<TextureChain> decoded = info.is_16_bit != 0
			? DecodeImage16(data, length.GetValue(), settings, diagnostics, path)
			: DecodeImage8(data, length.GetValue(),
				  settings.ColorSpace == TextureColorSpace::SRGB ? TextureFormat::RGBA8SRGB : TextureFormat::RGBA8UNORM,
				  settings);
		if (!decoded.IsOk())
			return decoded.GetError();
		TextureChain& chain = decoded.GetValue();
		if (isTopDownBMP)
			FlipRows(chain);
		GenerateMips(chain.Pixels.GetBytes(), chain.Width, chain.Height, chain.MipCount, chain.Format);
		return TextureData{ .Width = chain.Width,
			.Height = chain.Height,
			.MipCount = chain.MipCount,
			.Format = chain.Format,
			.Pixels = std::move(chain.Pixels) };
	}

}
