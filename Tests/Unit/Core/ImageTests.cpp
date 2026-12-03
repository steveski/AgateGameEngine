#include "oxpch.h"

#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Image.h"
#include "Onyx/Core/Result.h"
#include "Support/FixtureFile.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>
#include <stb_image.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <utility>

namespace Onyx {

	namespace {

		// The committed encoding of MakePatternImage(), written by Image::EncodePNG: a byte-for-byte comparison proves
		// that equal pixels give equal bytes on every compiler and OS that runs this case
		constexpr std::string_view PatternFixture = "Tests/Data/Core/ImagePattern.png";

		constexpr uint32_t PatternWidth = 37; // Odd, so a row is no multiple of 8 bytes
		constexpr uint32_t PatternHeight = 23;

		// Every channel varies, and some pixels are translucent
		Image MakePatternImage()
		{
			Image image(PatternWidth, PatternHeight, ImageFormat::RGBA8);
			const std::span<std::byte> pixels = image.GetPixels();
			for (uint32_t y = 0; y < PatternHeight; ++y)
			{
				for (uint32_t x = 0; x < PatternWidth; ++x)
				{
					const size_t offset = static_cast<size_t>(y) * image.GetRowPitch() + static_cast<size_t>(x) * 4;
					pixels[offset + 0] = static_cast<std::byte>(static_cast<uint8_t>(x * 7 + y * 3));
					pixels[offset + 1] = static_cast<std::byte>(static_cast<uint8_t>(x * y));
					pixels[offset + 2] = static_cast<std::byte>(static_cast<uint8_t>(255 - x * 5));
					pixels[offset + 3] = static_cast<std::byte>((x + y) % 3 == 0 ? 255 : 96);
				}
			}
			return image;
		}

		// The RGBA8 pixels stb_image decodes from png, with their size; null pixels when decoding fails
		struct DecodedImage
		{
			std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> Pixels = { nullptr, &stbi_image_free };
			int Width = 0;
			int Height = 0;
			int Channels = 0;
		};

		DecodedImage DecodePNG(std::span<const std::byte> png)
		{
			DecodedImage decoded;
			decoded.Pixels.reset(stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(png.data()),
				static_cast<int>(png.size()), &decoded.Width, &decoded.Height, &decoded.Channels, 4));
			return decoded;
		}

		bool HasSamePixels(const DecodedImage& decoded, const Image& image)
		{
			const std::span<const std::byte> pixels = image.GetPixels();
			return decoded.Pixels != nullptr
				&& std::equal(pixels.begin(), pixels.end(), reinterpret_cast<const std::byte*>(decoded.Pixels.get()));
		}

	}

	TEST_SUITE("Core")
	{
		TEST_CASE("Image: EncodePNG decodes to identical pixels and is byte-stable")
		{
			const Image image = MakePatternImage();
			const Result<Buffer> encoded = image.EncodePNG();
			REQUIRE(encoded.IsOk());
			const std::span<const std::byte> png = encoded.GetValue().GetBytes();
			constexpr std::array<uint8_t, 8> Signature = { 0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A };
			REQUIRE(png.size() > Signature.size());
			CHECK(std::equal(Signature.begin(), Signature.end(), png.begin(),
				[](uint8_t expected, std::byte actual) { return static_cast<std::byte>(expected) == actual; }));

			const DecodedImage decoded = DecodePNG(png);
			REQUIRE(decoded.Pixels != nullptr);
			CHECK(decoded.Width == static_cast<int>(PatternWidth));
			CHECK(decoded.Height == static_cast<int>(PatternHeight));
			CHECK(decoded.Channels == 4);
			CHECK(HasSamePixels(decoded, image));

			// Equal pixels give equal bytes: again, from another image, and as committed
			const Result<Buffer> again = image.EncodePNG();
			REQUIRE(again.IsOk());
			CHECK(again.GetValue().GetText() == encoded.GetValue().GetText());
			const Result<Buffer> other = MakePatternImage().EncodePNG();
			REQUIRE(other.IsOk());
			CHECK(other.GetValue().GetText() == encoded.GetValue().GetText());
			const Result<std::string> fixture = Testing::ReadFixtureFile(PatternFixture);
			REQUIRE(fixture.IsOk());
			CHECK(fixture.GetValue() == encoded.GetValue().GetText());
		}

		TEST_CASE("Image: a new image is zero-filled and a moved-from image is 0 × 0")
		{
			CHECK(GetBytesPerPixel(ImageFormat::RGBA8) == 4);
			CHECK(GetBytesPerPixel(ImageFormat::RGBA16F) == 8);
			CHECK(GetBytesPerPixel(ImageFormat::RGBA32F) == 16);

			Image image(5, 3, ImageFormat::RGBA16F);
			CHECK(image.GetWidth() == 5);
			CHECK(image.GetHeight() == 3);
			CHECK(image.GetFormat() == ImageFormat::RGBA16F);
			CHECK(image.GetRowPitch() == 40);
			REQUIRE(image.GetPixels().size() == 120);
			CHECK(std::all_of(image.GetPixels().begin(), image.GetPixels().end(),
				[](std::byte value) { return value == std::byte{ 0 }; }));
			image.GetPixels()[119] = std::byte{ 9 };

			Image moved(std::move(image));
			CHECK(moved.GetWidth() == 5);
			CHECK(moved.GetPixels()[119] == std::byte{ 9 });
			Image assigned(1, 1, ImageFormat::RGBA8);
			assigned = std::move(moved);
			CHECK(assigned.GetFormat() == ImageFormat::RGBA16F);
			CHECK(assigned.GetRowPitch() == 40);
			// NOLINTBEGIN(bugprone-use-after-move): the moved-from state is what this case checks
			for (const Image* movedFrom : { &image, &moved })
			{
				CHECK(movedFrom->GetWidth() == 0);
				CHECK(movedFrom->GetHeight() == 0);
				CHECK(movedFrom->GetRowPitch() == 0);
				CHECK(movedFrom->GetPixels().empty());
			}
			// NOLINTEND(bugprone-use-after-move)

			// A zero dimension gives an empty image
			const Image empty(0, 4, ImageFormat::RGBA32F);
			CHECK(empty.GetPixels().empty());
		}

		TEST_CASE("Image: EncodePNG asserts other formats and fails on an empty image")
		{
			const Image floatImage(2, 2, ImageFormat::RGBA32F);
			CHECK_THROWS_AS(static_cast<void>(floatImage.EncodePNG()), Testing::AssertionFailure);
			CHECK_THROWS_AS(
				static_cast<void>(Image(Image::MaxDimension + 1, 1, ImageFormat::RGBA8)), Testing::AssertionFailure);

			// No PNG holds an empty image: an error, never an assertion, since a minimized window reads back 0 × 0
			const Result<Buffer> empty = Image(0, 0, ImageFormat::RGBA8).EncodePNG();
			REQUIRE_FALSE(empty.IsOk());
			CHECK(empty.GetError().Code == ErrorCode::InvalidArgument);

			// The largest width encodes
			Image wide(Image::MaxDimension, 1, ImageFormat::RGBA8);
			wide.GetPixels()[4 * Image::MaxDimension - 1] = std::byte{ 200 };
			const Result<Buffer> encoded = wide.EncodePNG();
			REQUIRE(encoded.IsOk());
			const DecodedImage decoded = DecodePNG(encoded.GetValue().GetBytes());
			CHECK(decoded.Width == static_cast<int>(Image::MaxDimension));
			CHECK(HasSamePixels(decoded, wide));
		}
	}

}
