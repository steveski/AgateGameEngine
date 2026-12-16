#include "oxpch.h"

#include "OnyxTools/Import/EnvironmentImporter.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Asset/EnvironmentData.h"
#include "Onyx/Asset/SubAssets.h"
#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Result.h"
#include "OnyxTools/Cook/CookedWriters.h"
#include "OnyxTools/Import/Internal/HalfFloat.h"
#include "OnyxTools/Import/Internal/ImportDiagnostics.h"
#include "OnyxTools/Import/Internal/StbImage.h"

#include <stb_image.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The environment importer (Design/Assets.md §3.3, Arch §9.2). stb_image reads past the end of a Radiance file as
// zeros (stbi__get8 returns 0 there), so a file whose pixel data stops early would decode to black rows instead of
// failing. The importer therefore first reads the header lines and walks the scanlines exactly as stbi__hdr_load and
// stbi__hdr_load_pixels read them: the size is checked there, before anything is decoded, and a file that ends before
// the last byte that stb_image reads, or whose run-length data it refuses, is an error that names the row. Only then
// does stbi_loadf_from_memory decode the file; each color float is clamped to the half range and rounded to a half.
namespace Onyx {

	static_assert(std::endian::native == std::endian::little, "Cooked texels are written on little-endian hosts only");

	namespace {

		constexpr size_t ChannelCount = 4;      // RGBA16_SFLOAT
		constexpr size_t ColorChannelCount = 3; // RGB; alpha is always 1
		constexpr size_t RgbeSize = 4;          // Bytes of a Radiance texel: R, G and B mantissas and an exponent

		// stbi__hdr_gettoken keeps at most 1023 bytes of a header line (STBI__HDR_BUFLEN - 1) and skips the rest
		constexpr size_t HeaderLineLimit = 1023;
		// stbi__hdr_load assumes run-length rows for widths of 8-32767 until a row proves otherwise
		constexpr size_t MinRunLengthWidth = 8;
		constexpr size_t RunLengthWidthLimit = 32768;

		Error MakeEnvironmentError(std::string message)
		{
			return Error{ .Code = ErrorCode::ParseError, .Message = std::move(message) };
		}

		// The header lines of a Radiance file as stbi__hdr_gettoken reads them
		class HeaderLineReader
		{
		public:
			explicit HeaderLineReader(std::span<const std::byte> bytes)
				: m_Bytes(bytes)
			{}

			// The next line as stb_image compares it: its bytes up to the next '\n', which is consumed, or up to the
			// end of the file, whose last byte stb_image drops; at most HeaderLineLimit of them, the rest of a longer
			// line skipped up to its '\n'; and the whole line cut at its first NUL, where stb_image's C string ends
			std::string_view ReadLine()
			{
				const std::string_view text(reinterpret_cast<const char*>(m_Bytes.data()), m_Bytes.size());
				const size_t start = m_Offset;
				size_t length = 0;
				if (m_Offset < text.size())
				{
					char character = text[m_Offset++];
					while (m_Offset < text.size() && character != '\n')
					{
						++length;
						if (length == HeaderLineLimit)
						{
							const size_t lineEnd = text.find('\n', m_Offset);
							m_Offset = lineEnd == std::string_view::npos ? text.size() : lineEnd + 1;
							break;
						}
						character = text[m_Offset++];
					}
				}
				const std::string_view line(text.data() + start, length);
				return line.substr(0, line.find('\0'));
			}

			// The offset of the first byte after the lines read so far
			size_t GetOffset() const { return m_Offset; }
		private:
			std::span<const std::byte> m_Bytes;
			size_t m_Offset = 0;
		};

		// Whether character is white space in the C locale, which strtol skips (Onyx never calls setlocale, A1)
		bool IsSpace(char character)
		{
			return character == ' ' || (character >= '\t' && character <= '\r');
		}

		// Reads a decimal number from the start of text as strtol(…, 10) reads it: white space, an optional sign, then
		// digits, text keeping what follows; without a digit nothing is read and the number is 0. A magnitude above
		// MaxTextureDimension stops growing at MaxTextureDimension + 1, which is all that the size check needs.
		int64_t ReadDecimal(std::string_view& text)
		{
			size_t index = 0;
			while (index < text.size() && IsSpace(text[index]))
				++index;
			const bool isNegative = index < text.size() && text[index] == '-';
			if (index < text.size() && (text[index] == '+' || text[index] == '-'))
				++index;
			const size_t firstDigit = index;
			int64_t magnitude = 0;
			for (; index < text.size() && text[index] >= '0' && text[index] <= '9'; ++index)
				magnitude = std::min(magnitude * 10 + (text[index] - '0'), int64_t{ MaxTextureDimension } + 1);
			if (index == firstDigit)
				return 0;
			text.remove_prefix(index);
			return isNegative ? -magnitude : magnitude;
		}

		// The size that a Radiance header declares and where its pixel data starts
		struct RadianceLayout
		{
			uint32_t Width = 0;
			uint32_t Height = 0;
			size_t PixelOffset = 0;
		};

		// The header as stbi__hdr_load reads it: the signature line, which stbi_is_hdr_from_memory has checked, lines
		// up to an empty one, among them FORMAT=32-bit_rle_rgbe, then the resolution line "-Y <height> +X <width>"
		Result<RadianceLayout> ReadHeader(std::span<const std::byte> bytes)
		{
			HeaderLineReader reader(bytes);
			reader.ReadLine();
			bool hasFormat = false;
			for (std::string_view line = reader.ReadLine(); !line.empty(); line = reader.ReadLine())
				hasFormat = hasFormat || line == "FORMAT=32-bit_rle_rgbe";
			if (!hasFormat)
			{
				return MakeEnvironmentError(
					"the header has no FORMAT=32-bit_rle_rgbe line, the only pixel format that stb_image reads");
			}

			// Spaces only between the two sides, as stbi__hdr_load skips them
			std::string_view resolution = reader.ReadLine();
			const bool hasHeight = resolution.starts_with("-Y ");
			int64_t height = 0;
			if (hasHeight)
			{
				resolution.remove_prefix(3);
				height = ReadDecimal(resolution);
				while (resolution.starts_with(' '))
					resolution.remove_prefix(1);
			}
			if (!hasHeight || !resolution.starts_with("+X "))
			{
				return MakeEnvironmentError("the resolution line after the header is not '-Y <height> +X <width>', the "
											"only orientation that stb_image reads (rows from the top, texels from the "
											"left)");
			}
			resolution.remove_prefix(3);
			const int64_t width = ReadDecimal(resolution);

			const auto isValidSide = [](int64_t side) { return side >= 1 && side <= int64_t{ MaxTextureDimension }; };
			if (!isValidSide(width) || !isValidSide(height))
			{
				return MakeEnvironmentError(
					fmt::format("the resolution line declares a side outside 1-{} texels (MaxTextureDimension)",
						MaxTextureDimension));
			}
			return RadianceLayout{ .Width = static_cast<uint32_t>(width),
				.Height = static_cast<uint32_t>(height),
				.PixelOffset = reader.GetOffset() };
		}

		// stb_image decodes into one allocation of 4 floats per texel, whose size it holds in an int
		Result<void> CheckDecodedSize(const RadianceLayout& layout)
		{
			const uint64_t decodedSize = uint64_t{ layout.Width } * layout.Height * ChannelCount * sizeof(float);
			if (decodedSize > static_cast<uint64_t>(std::numeric_limits<int>::max()))
			{
				return MakeEnvironmentError(fmt::format("the environment is {} × {} texels, which stb_image cannot "
														"decode: as 4 floats per texel they take {} bytes, more than "
														"the {} that it allocates",
					layout.Width, layout.Height, decodedSize, std::numeric_limits<int>::max()));
			}
			return {};
		}

		// Walks the scanlines from layout.PixelOffset as stbi__hdr_load_pixels reads them: a row that starts with the
		// run-length marker (2, 2, width as 2 big-endian bytes) holds the 4 components one after another as runs (a
		// count above 128, then one value byte) and dumps (a count of 1-128, then that many bytes); any other row
		// holds width flat 4-byte texels, and from it on stb_image reads every row flat. Bytes after the last row are
		// ignored.
		Result<void> CheckPixelData(std::span<const std::byte> bytes, const RadianceLayout& layout)
		{
			const auto* data = reinterpret_cast<const uint8_t*>(bytes.data());
			const size_t size = bytes.size();
			const size_t width = layout.Width;
			size_t offset = layout.PixelOffset;
			bool isRunLength = width >= MinRunLengthWidth && width < RunLengthWidthLimit;
			for (uint32_t row = 0; row < layout.Height; ++row)
			{
				const auto makeTruncatedError = [&]() {
					return MakeEnvironmentError(fmt::format(
						"the file ends in the pixel data of row {} of {} (row 0 is the top)", row, layout.Height));
				};
				const auto makeRunLengthError = [&](size_t component) {
					return MakeEnvironmentError(fmt::format("the run-length data of component {} of row {} holds a run "
															"that is empty or longer than the rest of the row",
						component, row));
				};

				if (size - offset < RgbeSize)
					return makeTruncatedError();
				const uint8_t* first = data + offset;
				offset += RgbeSize;
				if (!isRunLength || first[0] != 2 || first[1] != 2 || (first[2] & 0x80u) != 0)
				{
					isRunLength = false;
					if ((size - offset) / RgbeSize < width - 1)
						return makeTruncatedError();
					offset += (width - 1) * RgbeSize;
					continue;
				}
				const size_t declaredWidth = (size_t{ first[2] } << 8u) | first[3];
				if (declaredWidth != width)
				{
					return MakeEnvironmentError(fmt::format("row {} starts run-length data of {} texels, not of the "
															"width, {}",
						row, declaredWidth, width));
				}

				for (size_t component = 0; component < RgbeSize; ++component)
				{
					size_t texel = 0;
					while (texel < width)
					{
						if (offset == size)
							return makeTruncatedError();
						size_t count = data[offset++];
						if (count > 128)
						{
							// A run: one value byte for count - 128 texels
							if (offset == size)
								return makeTruncatedError();
							++offset;
							count -= 128;
							if (width - texel < count)
								return makeRunLengthError(component);
						}
						else
						{
							// A dump: count value bytes
							if (count == 0 || width - texel < count)
								return makeRunLengthError(component);
							if (size - offset < count)
								return makeTruncatedError();
							offset += count;
						}
						texel += count;
					}
				}
			}
			return {};
		}

		// Stores half at the little-endian position of destination
		void WriteHalf(std::byte* destination, uint16_t half)
		{
			destination[0] = static_cast<std::byte>(half & 0xFFu);
			destination[1] = static_cast<std::byte>(half >> 8u);
		}

		// The environment of a Radiance file; diagnostics receives the clamp count
		Result<EnvironmentData> ReadEnvironment(
			std::span<const std::byte> bytes, std::vector<AssetDiagnostic>& diagnostics, std::string_view path)
		{
			const Result<int> length = Utils::GetStbImageLength(bytes.size());
			if (!length.IsOk())
				return length.GetError();
			const auto* data = reinterpret_cast<const stbi_uc*>(bytes.data());
			if (stbi_is_hdr_from_memory(data, length.GetValue()) == 0)
			{
				return MakeEnvironmentError("the file is no Radiance HDR image: it starts with neither '#?RADIANCE' "
											"nor '#?RGBE' and a line feed");
			}
			const Result<RadianceLayout> layout = ReadHeader(bytes);
			if (!layout.IsOk())
				return layout.GetError();
			OX_TRY(CheckDecodedSize(layout.GetValue()));
			OX_TRY(CheckPixelData(bytes, layout.GetValue()));

			// stb_image reads the same header, so it decodes the checked size; the texels are read with its own values
			int width = 0;
			int height = 0;
			int channels = 0;
			const Utils::StbImagePixels<float> decoded(stbi_loadf_from_memory(data, length.GetValue(), &width, &height,
														   &channels, static_cast<int>(ChannelCount)),
				&stbi_image_free);
			if (decoded == nullptr)
			{
				return MakeEnvironmentError(
					fmt::format("stb_image cannot decode the image: {}", Utils::GetStbImageFailureReason()));
			}

			EnvironmentData environment{ .Width = static_cast<uint32_t>(width),
				.Height = static_cast<uint32_t>(height) };
			const size_t texelCount = size_t{ environment.Width } * environment.Height;
			environment.Pixels = Buffer(texelCount * ChannelCount * sizeof(uint16_t));
			const float* source = decoded.get();
			std::byte* destination = environment.Pixels.GetBytes().data();
			uint64_t clampedCount = 0;
			for (size_t texel = 0; texel < texelCount; ++texel)
			{
				const float* value = source + texel * ChannelCount;
				std::byte* half = destination + texel * ChannelCount * sizeof(uint16_t);
				for (size_t channel = 0; channel < ColorChannelCount; ++channel)
				{
					clampedCount += Utils::IsOutsideHalfRange(value[channel]) ? 1u : 0u;
					WriteHalf(half + channel * sizeof(uint16_t),
						Utils::ConvertFloatToHalf(Utils::ClampToHalfRange(value[channel])));
				}
				WriteHalf(half + ColorChannelCount * sizeof(uint16_t), Utils::HalfOne);
			}

			if (clampedCount > 0)
			{
				diagnostics.push_back(AssetDiagnostic{ .Severity = DiagnosticSeverity::Info,
					.Path = std::string(path),
					.Message = fmt::format("{} of the {} color values lie outside the half range and were clamped: NaN "
										   "and negative values to 0, values above 65504 to 65504",
						clampedCount, texelCount * ColorChannelCount) });
			}
			if (uint64_t{ environment.Width } != uint64_t{ environment.Height } * 2)
			{
				diagnostics.push_back(AssetDiagnostic{ .Severity = DiagnosticSeverity::Warning,
					.Path = std::string(path),
					.Message =
						fmt::format("the environment is {} × {} texels, not 2:1: an equirectangular map is twice "
									"as wide as it is high, so this one is sampled stretched",
							environment.Width, environment.Height) });
			}
			return environment;
		}

	}

	Result<std::vector<SubAssetDescriptor>> EnvironmentImporter::ListSubAssets(const ImportSource&) const
	{
		return std::vector<SubAssetDescriptor>();
	}

	ImportResult EnvironmentImporter::Import(
		const ImportSource& source, std::span<const SubAssetRecord>, IProductSink& sink) const
	{
		OX_CORE_ASSERT(IsImportSettingsOf(AssetType::Environment, source.Settings),
			"An Environment source takes no import settings (std::monostate), not settings alternative {}",
			source.Settings.index());

		std::vector<AssetDiagnostic> diagnostics;
		const Result<EnvironmentData> environment = ReadEnvironment(source.Bytes.GetBytes(), diagnostics, source.Path);
		if (!environment.IsOk())
		{
			diagnostics.push_back(Utils::MakeErrorDiagnostic(source.Path, environment.GetError()));
			return Utils::MakeImportResult(std::move(diagnostics));
		}
		Result<Buffer> product = WriteCookedEnvironment(environment.GetValue());
		if (!product.IsOk())
		{
			diagnostics.push_back(Utils::MakeErrorDiagnostic(source.Path, product.GetError()));
			return Utils::MakeImportResult(std::move(diagnostics));
		}
		const Result<void> written = sink.Write(AssetType::Environment, 0, std::move(product).GetValue());
		if (!written.IsOk())
			diagnostics.push_back(Utils::MakeErrorDiagnostic(source.Path, written.GetError()));
		return Utils::MakeImportResult(std::move(diagnostics));
	}

}
