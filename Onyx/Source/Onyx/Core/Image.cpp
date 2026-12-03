#include "oxpch.h"

#include "Onyx/Core/Image.h"

#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Result.h"

#include <stb_image_write.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		// The size of a width × height image of format; asserts the dimension limit (a programmer error)
		size_t GetPixelBytes(uint32_t width, uint32_t height, ImageFormat format)
		{
			OX_CORE_ASSERT(width <= Image::MaxDimension && height <= Image::MaxDimension,
				"An image is at most {0} × {0} pixels, not {1} × {2}", Image::MaxDimension, width, height);
			return static_cast<size_t>(width) * height * GetBytesPerPixel(format);
		}

		// stb_image_write's output callback: appends the bytes it produced to the std::vector<std::byte> in context
		void AppendEncodedBytes(void* context, void* data, int size)
		{
			auto& bytes = *static_cast<std::vector<std::byte>*>(context);
			const auto* first = static_cast<const std::byte*>(data);
			bytes.insert(bytes.end(), first, first + size);
		}

	}

	uint32_t GetBytesPerPixel(ImageFormat format)
	{
		switch (format)
		{
			case ImageFormat::RGBA8:
				return 4;
			case ImageFormat::RGBA16F:
				return 8;
			case ImageFormat::RGBA32F:
				return 16;
		}
		OX_CORE_ASSERT(false, "ImageFormat {} does not exist", static_cast<uint32_t>(format));
		return 4;
	}

	Image::Image(uint32_t width, uint32_t height, ImageFormat format)
		: m_Pixels(GetPixelBytes(width, height, format)), m_Width(width), m_Height(height), m_Format(format)
	{
		const std::span<std::byte> pixels = m_Pixels.GetBytes();
		if (!pixels.empty())
			std::memset(pixels.data(), 0, pixels.size());
	}

	Image::Image(Image&& other) noexcept
		: m_Pixels(std::move(other.m_Pixels)),
		  m_Width(std::exchange(other.m_Width, 0)),
		  m_Height(std::exchange(other.m_Height, 0)),
		  m_Format(std::exchange(other.m_Format, ImageFormat::RGBA8))
	{}

	Image& Image::operator=(Image&& other) noexcept
	{
		if (this != &other)
		{
			m_Pixels = std::move(other.m_Pixels);
			m_Width = std::exchange(other.m_Width, 0);
			m_Height = std::exchange(other.m_Height, 0);
			m_Format = std::exchange(other.m_Format, ImageFormat::RGBA8);
		}
		return *this;
	}

	uint32_t Image::GetRowPitch() const
	{
		return m_Width * GetBytesPerPixel(m_Format);
	}

	Result<Buffer> Image::EncodePNG() const
	{
		OX_CORE_ASSERT(m_Format == ImageFormat::RGBA8, "EncodePNG needs an RGBA8 image, not format {}",
			static_cast<uint32_t>(m_Format));
		// PNG has no empty images (its header requires a width and a height of at least 1)
		if (m_Width == 0 || m_Height == 0)
		{
			return Error{ .Code = ErrorCode::InvalidArgument,
				.Message = fmt::format("A {} × {} image has no pixels to encode as PNG", m_Width, m_Height) };
		}

		// stb's defaults and none of its process-global setters (Auto §8 #8), so equal pixels give equal bytes. The
		// sizes fit in int: MaxDimension × 4 bytes per row.
		std::vector<std::byte> encoded;
		const int result = stbi_write_png_to_func(&AppendEncodedBytes, &encoded, static_cast<int>(m_Width),
			static_cast<int>(m_Height), 4, m_Pixels.GetBytes().data(), static_cast<std::ptrdiff_t>(GetRowPitch()));
		if (result == 0 || encoded.empty())
		{
			return Error{ .Code = ErrorCode::Internal,
				.Message = fmt::format("stb_image_write could not encode a {} × {} image as PNG", m_Width, m_Height) };
		}
		return Buffer::Copy(std::span<const std::byte>(encoded));
	}

}
