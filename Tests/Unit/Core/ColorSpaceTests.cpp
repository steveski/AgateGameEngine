#include "oxpch.h"

#include "Onyx/Core/ColorSpace.h"

#include <doctest/doctest.h>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>

namespace Onyx {

	namespace {

		// IEC 61966-2-1 in double precision
		double ReferenceSRGBToLinear(double value)
		{
			return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
		}

		double ReferenceLinearToSRGB(double value)
		{
			return value <= 0.0031308 ? value * 12.92 : 1.055 * std::pow(value, 1.0 / 2.4) - 0.055;
		}

		// The position of value on the number line of floats: neighbours differ by 1, and +0 equals -0
		int64_t GetFloatPosition(float value)
		{
			const uint32_t bits = std::bit_cast<uint32_t>(value);
			const auto magnitude = static_cast<int64_t>(bits & 0x7FFFFFFFu);
			return (bits & 0x80000000u) != 0 ? -magnitude : magnitude;
		}

		// The largest distance in float steps between a function and its double reference, with the input
		struct UlpError
		{
			int64_t Distance = 0;
			float Input = 0.0f;
		};

		void Measure(UlpError& error, float input, float actual, double reference)
		{
			const int64_t distance =
				std::abs(GetFloatPosition(actual) - GetFloatPosition(static_cast<float>(reference)));
			if (distance > error.Distance)
				error = UlpError{ .Distance = distance, .Input = input };
		}

		void MeasureBoth(UlpError& eotfError, UlpError& oetfError, float input)
		{
			Measure(eotfError, input, SRGBToLinear(input), ReferenceSRGBToLinear(input));
			Measure(oetfError, input, LinearToSRGB(input), ReferenceLinearToSRGB(input));
		}

		// A conversion of a float input with its correctly rounded float32 result, computed outside the code under
		// test: IEC 61966-2-1 evaluated in 80-digit decimal arithmetic, then rounded to the nearest float32. Unlike the
		// double references above, which share the code's expressions, these catch a wrong exponent or threshold.
		struct Anchor
		{
			float (*Convert)(float) = nullptr;
			float Input = 0.0f;
			float Expected = 0.0f;
		};

		float ConvertSRGBToLinear(float value)
		{
			return SRGBToLinear(value);
		}

		float ConvertLinearToSRGB(float value)
		{
			return LinearToSRGB(value);
		}

	}

	TEST_SUITE("Core")
	{
		TEST_CASE("ColorSpace: the EOTF and OETF match double-precision references within 1 ulp")
		{
			UlpError eotfError;
			UlpError oetfError;
			// Every 61st float of [0, 1]: most bit patterns are tiny values on the linear segments, so the power
			// segments above both thresholds get every 7th float as well
			const uint32_t oneBits = std::bit_cast<uint32_t>(1.0f);
			for (uint32_t bits = 0; bits <= oneBits; bits += 61)
				MeasureBoth(eotfError, oetfError, std::bit_cast<float>(bits));
			for (uint32_t bits = std::bit_cast<uint32_t>(0.0031308f); bits <= oneBits; bits += 7)
				MeasureBoth(eotfError, oetfError, std::bit_cast<float>(bits));
			// Both thresholds and 1 with their neighbours, and finite values outside [0, 1], which follow the same
			// piecewise formula
			for (const float center : { 0.0031308f, 0.04045f, 1.0f, 0.0f })
			{
				float below = center;
				float above = center;
				for (int step = 0; step < 64; ++step)
				{
					MeasureBoth(eotfError, oetfError, below);
					MeasureBoth(eotfError, oetfError, above);
					below = std::nextafter(below, -1.0f);
					above = std::nextafter(above, 2.0f);
				}
			}
			for (const float outside : { -1.0f, -0.5f, -0.001f, 1.5f, 2.0f, 100.0f })
				MeasureBoth(eotfError, oetfError, outside);

			INFO("EOTF worst input ", eotfError.Input, ", OETF worst input ", oetfError.Input);
			CHECK(eotfError.Distance <= 1);
			CHECK(oetfError.Distance <= 1);

			// Independent anchors on both segments of both functions and next to both thresholds
			const std::array<Anchor, 10> anchors = { {
				{ .Convert = &ConvertSRGBToLinear, .Input = 0.25f, .Expected = 0.0508760884f },
				{ .Convert = &ConvertSRGBToLinear, .Input = 0.5f, .Expected = 0.214041144f },
				{ .Convert = &ConvertSRGBToLinear, .Input = 0.75f, .Expected = 0.522521555f },
				{ .Convert = &ConvertSRGBToLinear, .Input = 0.04045f, .Expected = 0.00313080498f }, // Linear segment
				{ .Convert = &ConvertSRGBToLinear, .Input = 0.04046f, .Expected = 0.00313159474f }, // Power segment
				{ .Convert = &ConvertLinearToSRGB, .Input = 0.25f, .Expected = 0.537098706f },
				{ .Convert = &ConvertLinearToSRGB, .Input = 0.5f, .Expected = 0.735356987f },
				{ .Convert = &ConvertLinearToSRGB, .Input = 0.75f, .Expected = 0.880825043f },
				{ .Convert = &ConvertLinearToSRGB, .Input = 0.0031308f, .Expected = 0.0404499099f }, // Linear segment
				{ .Convert = &ConvertLinearToSRGB, .Input = 0.0031309f, .Expected = 0.0404511765f }, // Power segment
			} };
			for (const Anchor& anchor : anchors)
			{
				const float actual = anchor.Convert(anchor.Input);
				CAPTURE(anchor.Input);
				CAPTURE(actual);
				CHECK(std::abs(GetFloatPosition(actual) - GetFloatPosition(anchor.Expected)) <= 1);
			}

			// The fixed points and the 8-bit sRGB values, which survive a round trip through linear
			CHECK(SRGBToLinear(0.0f) == 0.0f);
			CHECK(SRGBToLinear(1.0f) == 1.0f);
			CHECK(LinearToSRGB(0.0f) == 0.0f);
			CHECK(LinearToSRGB(1.0f) == doctest::Approx(1.0f));
			bool isRoundTripExact = true;
			for (int level = 0; level <= 255; ++level)
			{
				const float encoded = static_cast<float>(level) / 255.0f;
				const float roundTrip = LinearToSRGB(SRGBToLinear(encoded)) * 255.0f;
				isRoundTripExact = isRoundTripExact && std::lround(roundTrip) == level;
			}
			CHECK(isRoundTripExact);
		}

		TEST_CASE("ColorSpace: vector overloads convert R, G and B and keep alpha")
		{
			const glm::vec3 encoded = { 0.0f, 0.5f, 1.0f };
			const glm::vec3 linear = SRGBToLinear(encoded);
			CHECK(linear.r == SRGBToLinear(0.0f));
			CHECK(linear.g == SRGBToLinear(0.5f));
			CHECK(linear.b == SRGBToLinear(1.0f));
			const glm::vec3 back = LinearToSRGB(linear);
			CHECK(back.g == LinearToSRGB(linear.g));

			const glm::vec4 translucent = { 0.2f, 0.4f, 0.6f, 0.5f };
			const glm::vec4 translucentLinear = SRGBToLinear(translucent);
			CHECK(translucentLinear.r == SRGBToLinear(0.2f));
			CHECK(translucentLinear.b == SRGBToLinear(0.6f));
			CHECK(translucentLinear.a == 0.5f);
			const glm::vec4 translucentEncoded = LinearToSRGB(translucentLinear);
			CHECK(translucentEncoded.g == LinearToSRGB(translucentLinear.g));
			CHECK(translucentEncoded.a == 0.5f);
		}
	}

}
