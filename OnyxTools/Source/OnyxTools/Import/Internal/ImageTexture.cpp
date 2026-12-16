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
// refuses. stb_image then decodes to 4 channels, without its global flip, gamma or iPhone settings: 8-bit data with
// stbi_load_from_memory, a 16-bit PNG with stbi_load_16_from_memory, which keeps it 16-bit for a Linear texture and
// rounds it to the nearest 8-bit value for an SRGB one. The mips are computed from mip 0 (Mips.h).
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

	}

	Result<TextureData> DecodeImageTexture(std::span<const std::byte> bytes, const TextureImportSettings& settings,
		std::vector<AssetDiagnostic>& diagnostics, std::string_view path)
	{
		const Result<int> length = GetStbImageLength(bytes.size());
		if (!length.IsOk())
			return length.GetError();
		const auto* data = reinterpret_cast<const stbi_uc*>(bytes.data());
		const stbi_info_res info = stbi_info2_from_memory(data, length.GetValue());
		OX_TRY(CheckImageHeader(info));

		Result<TextureChain> decoded = info.is_16_bit != 0
			? DecodeImage16(data, length.GetValue(), settings, diagnostics, path)
			: DecodeImage8(data, length.GetValue(),
				  settings.ColorSpace == TextureColorSpace::SRGB ? TextureFormat::RGBA8SRGB : TextureFormat::RGBA8UNORM,
				  settings);
		if (!decoded.IsOk())
			return decoded.GetError();
		TextureChain& chain = decoded.GetValue();
		GenerateMips(chain.Pixels.GetBytes(), chain.Width, chain.Height, chain.MipCount, chain.Format);
		return TextureData{ .Width = chain.Width,
			.Height = chain.Height,
			.MipCount = chain.MipCount,
			.Format = chain.Format,
			.Pixels = std::move(chain.Pixels) };
	}

}
