#include "oxpch.h"

#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Core/Result.h"
#include "OnyxTools/Import/Internal/StbImage.h"

#include <doctest/doctest.h>
#include <stb_image.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <thread>

namespace Onyx {

	TEST_SUITE("Tools")
	{
		TEST_CASE("StbImage: an empty source or one above MaxSourceFileSize is ParseError")
		{
			// The importers pass every length through GetStbImageLength, so stb_image never sees a null buffer or a
			// length that its int cannot hold
			const Result<int> empty = Utils::GetStbImageLength(0);
			REQUIRE_FALSE(empty.IsOk());
			CHECK(empty.GetError().Code == ErrorCode::ParseError);
			CHECK(empty.GetError().Message.find("empty") != std::string::npos);

			const Result<int> one = Utils::GetStbImageLength(1);
			REQUIRE(one.IsOk());
			CHECK(one.GetValue() == 1);

			const Result<int> largest = Utils::GetStbImageLength(static_cast<size_t>(MaxSourceFileSize));
			REQUIRE(largest.IsOk());
			CHECK(largest.GetValue() == std::numeric_limits<int>::max());

			for (const size_t size : { static_cast<size_t>(MaxSourceFileSize) + 1, std::numeric_limits<size_t>::max() })
			{
				CAPTURE(size);
				const Result<int> tooLarge = Utils::GetStbImageLength(size);
				REQUIRE_FALSE(tooLarge.IsOk());
				CHECK(tooLarge.GetError().Code == ErrorCode::ParseError);
				CHECK(tooLarge.GetError().Message.find("MaxSourceFileSize") != std::string::npos);
				CHECK(tooLarge.GetError().Message.find(std::to_string(size)) != std::string::npos);
			}
		}

		TEST_CASE("StbImage: the failure reason is stb_image's last one on this thread")
		{
			// Bytes of no format that stb_image reads
			constexpr std::array<stbi_uc, 4> Garbage = { 0x01, 0x02, 0x03, 0x04 };
			int width = 0;
			int height = 0;
			int channels = 0;
			const Utils::StbImagePixels<stbi_uc> decoded(
				stbi_load_from_memory(Garbage.data(), static_cast<int>(Garbage.size()), &width, &height, &channels, 4),
				&stbi_image_free);
			REQUIRE(decoded == nullptr);
			CHECK(Utils::GetStbImageFailureReason() == "unknown image type");

			// A thread on which stb_image has not failed has no reason, whatever this one recorded
			std::string otherReason;
			std::thread other([&otherReason]() { otherReason = Utils::GetStbImageFailureReason(); });
			other.join();
			CHECK(otherReason == "no reason given");
			CHECK(Utils::GetStbImageFailureReason() == "unknown image type");
		}
	}

}
