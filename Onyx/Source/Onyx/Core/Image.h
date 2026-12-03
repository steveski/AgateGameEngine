#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Result.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace Onyx {

	// Pixel layout of an Image: four channels R, G, B, A in that byte order
	enum class ImageFormat : uint8_t
	{
		RGBA8 = 0, // 4 × uint8: 4 bytes per pixel (screenshots, goldens, PNG)
		RGBA16F,   // 4 × IEEE half float: 8 bytes per pixel (HDR readbacks)
		RGBA32F    // 4 × float: 16 bytes per pixel (numeric tests)
	};

	// Bytes per pixel of format: 4, 8 or 16
	uint32_t GetBytesPerPixel(ImageFormat format);

	// CPU pixels: rows top first, tightly packed (row pitch = width × bytes per pixel). Owning and move-only; a
	// moved-from image is 0 × 0. Screenshots, golden images and readbacks (Core.md §2.7). One owner thread at a time.
	class Image
	{
	public:
		static constexpr uint32_t MaxDimension = 16384;

		// A zero-filled image; asserts width and height <= MaxDimension (0 gives an empty image)
		Image(uint32_t width, uint32_t height, ImageFormat format);

		Image(Image&& other) noexcept;
		Image& operator=(Image&& other) noexcept;
		Image(const Image&) = delete;
		Image& operator=(const Image&) = delete;
		~Image() = default;

		uint32_t GetWidth() const { return m_Width; }
		uint32_t GetHeight() const { return m_Height; }
		ImageFormat GetFormat() const { return m_Format; }
		// Bytes per row: width × GetBytesPerPixel(format)
		uint32_t GetRowPitch() const;
		// Every pixel, rows top first: height × GetRowPitch() bytes
		std::span<std::byte> GetPixels() { return m_Pixels.GetBytes(); }
		std::span<const std::byte> GetPixels() const { return m_Pixels.GetBytes(); }

		// A PNG file of an RGBA8 image (asserted): stbi_write_png_to_func with stb's defaults and none of its
		// process-global setters (Auto §8 #8), so identical pixels give identical bytes. Internal when stb fails.
		Result<Buffer> EncodePNG() const;
	private:
		Buffer m_Pixels;
		uint32_t m_Width = 0;
		uint32_t m_Height = 0;
		ImageFormat m_Format = ImageFormat::RGBA8;
	};

}
