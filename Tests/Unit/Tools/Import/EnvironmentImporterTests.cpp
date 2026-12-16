#include "oxpch.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/EnvironmentData.h"
#include "Onyx/Core/Buffer.h"
#include "OnyxTools/Import/EnvironmentImporter.h"
#include "Support/Testing.h"
#include "Unit/Tools/Import/ImportCapture.h"

#include <doctest/doctest.h>
#include <stb_image.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace Onyx {

	namespace {

		constexpr std::string_view EnvironmentPath = "Assets/Environments/Sky.hdr";
		constexpr std::string_view KloofendalFile = "Vendor/PolyHaven/kloofendal_48d_partly_cloudy_puresky_2k.hdr";

		constexpr uint16_t LargestHalf = 0x7BFF; // 65504, the largest finite half
		constexpr uint16_t HalfOne = 0x3C00;
		constexpr float LargestHalfValue = 65504.0f;

		Testing::ImportCapture ImportEnvironment(Buffer bytes)
		{
			const EnvironmentImporter importer{};
			return Testing::CaptureImport(
				importer, Testing::MakeImportSource(EnvironmentPath, std::move(bytes), std::monostate{}));
		}

		// The halves of environment's texels in memory order: R, G, B and A of each texel
		std::vector<uint16_t> GetHalves(const EnvironmentData& environment)
		{
			const std::span<const std::byte> bytes = environment.Pixels.GetBytes();
			std::vector<uint16_t> halves(bytes.size() / 2);
			for (size_t index = 0; index < halves.size(); ++index)
			{
				const auto low = std::to_integer<uint32_t>(bytes[2 * index]);
				const auto high = std::to_integer<uint32_t>(bytes[2 * index + 1]);
				halves[index] = static_cast<uint16_t>(low | (high << 8u));
			}
			return halves;
		}

		bool IsFiniteHalf(uint16_t half)
		{
			const uint32_t bits = half;
			return (bits & 0x7C00u) != 0x7C00u;
		}

		// The exact value of a finite half (IEEE 754 binary16)
		double DecodeHalf(uint16_t half)
		{
			const uint32_t bits = half;
			const auto exponent = static_cast<int>((bits >> 10u) & 0x1Fu);
			const auto mantissa = static_cast<int>(bits & 0x3FFu);
			const double magnitude =
				exponent == 0 ? std::ldexp(mantissa, -24) : std::ldexp(mantissa + 1024, exponent - 25);
			return (bits & 0x8000u) != 0 ? -magnitude : magnitude;
		}

		// A Radiance .hdr file of width × height RGBE texels stored flat (uncompressed), row 0 first. stb_image reads a
		// row flat when its first texel is no run-length marker (2, 2, < 128), which no row here starts with.
		Buffer MakeRgbeFile(uint32_t width, uint32_t height, std::span<const std::array<uint8_t, 4>> texels)
		{
			const std::string header = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y " + std::to_string(height) + " +X "
				+ std::to_string(width) + "\n";
			std::vector<std::byte> bytes;
			bytes.reserve(header.size() + texels.size() * 4);
			for (const char character : header)
				bytes.push_back(static_cast<std::byte>(character));
			for (const std::array<uint8_t, 4>& texel : texels)
			{
				for (const uint8_t component : texel)
					bytes.push_back(static_cast<std::byte>(component));
			}
			return Buffer::Copy(bytes);
		}

		// The value that the importer cooks an RGBE component of mantissa m and exponent e to. stb_image decodes it as
		// (m + 0.5) × 2^(e - 136) (0 for e = 0); the importer clamps that to 65504 and rounds it to the nearest half,
		// ties to even. Below 2^-14 halves are the multiples of 2^-24; above, these values have at most 9 significant
		// bits, which a half holds exactly.
		double GetExpectedHalfValue(uint32_t mantissa, int exponent)
		{
			const double decoded = std::ldexp(mantissa + 0.5, exponent - 136);
			if (decoded > 65504.0)
				return 65504.0;
			if (decoded >= std::ldexp(1.0, -14))
				return decoded;
			const double steps = std::ldexp(decoded, 24);
			const double lower = std::floor(steps);
			const double remainder = steps - lower;
			const bool roundsUp = remainder > 0.5 || (remainder == 0.5 && std::fmod(lower, 2.0) == 1.0);
			return std::ldexp(roundsUp ? lower + 1.0 : lower, -24);
		}

	}

	TEST_SUITE("Tools")
	{
		TEST_CASE(
			"EnvironmentImporter: kloofendal cooks without Inf or NaN and clamps to 65,504" * OX_TEST_PENDING("3.2"))
		{
			// The sun peaks at 73,472 (Assets H1). stb_image's own decode is the reference: every component above 65504
			// becomes the largest half, and only those do, because no RGBE value lies in (65488, 65504]
			Buffer source = Testing::ReadRepositoryFile(KloofendalFile);
			int width = 0;
			int height = 0;
			int channels = 0;
			const std::unique_ptr<float, decltype(&stbi_image_free)> decoded(
				stbi_loadf_from_memory(reinterpret_cast<const stbi_uc*>(source.GetBytes().data()),
					static_cast<int>(source.GetSize()), &width, &height, &channels, 4),
				&stbi_image_free);
			REQUIRE(decoded != nullptr);
			REQUIRE(width == 2048);
			REQUIRE(height == 1024);
			constexpr size_t ComponentCount = size_t{ 2048 } * 1024 * 4;
			const std::span<const float> reference(decoded.get(), ComponentCount);

			const Testing::ImportCapture capture = ImportEnvironment(std::move(source));
			REQUIRE(capture.Succeeded);
			const EnvironmentData environment = Testing::ReadEnvironmentProduct(capture);
			CHECK(environment.Width == 2048);
			CHECK(environment.Height == 1024);
			const std::vector<uint16_t> halves = GetHalves(environment);
			REQUIRE(halves.size() == ComponentCount);
			size_t nonFinite = 0;
			size_t clamped = 0;
			size_t clampMismatches = 0;
			size_t wrongAlphas = 0;
			for (size_t index = 0; index < ComponentCount; ++index)
			{
				const uint16_t half = halves[index];
				if (index % 4 == 3)
				{
					wrongAlphas += half == HalfOne ? 0u : 1u;
					continue;
				}
				const bool isAbove = reference[index] > LargestHalfValue;
				nonFinite += IsFiniteHalf(half) ? 0u : 1u;
				clamped += isAbove ? 1u : 0u;
				clampMismatches += isAbove == (half == LargestHalf) ? 0u : 1u;
			}
			CHECK(nonFinite == 0);
			CHECK(wrongAlphas == 0);
			CHECK(clamped > 0);
			CHECK(clampMismatches == 0);
			// The clamp count is information; the image is 2:1, so nothing warns
			const std::string clampCount = std::to_string(clamped);
			CHECK(capture.FindDiagnosticNaming(DiagnosticSeverity::Info, clampCount) != nullptr);
			CHECK(capture.FindDiagnostic(DiagnosticSeverity::Warning) == nullptr);
		}

		// This case replaces the planned "EnvironmentImporter: NaN becomes 0" (docs/Decisions.md L-o, Design/Assets.md
		// §13). No .hdr file decodes to NaN, a negative value or +Inf: stb_image decodes an RGBE component as
		// (m + 0.5) × 2^(e - 136), or 0 for e = 0, so every value is finite and at least 0 (stb_image.h,
		// stbi__hdr_makelut and stbi__hdr_convert). stbi_write_hdr cannot carry a NaN to the importer either: it writes
		// a NaN component as mantissa 0 and +Inf as FLT_MAX (stb_image_write.h, stbiw__linear_to_rgbe), so the texel
		// (NaN, 1, 1) decodes to (0.0039, 1.0039, 1.0039). WP 3.2 tests the NaN, negative and +Inf rules on its
		// half-float conversion; through the importer, this case covers the extremes that a file can hold.
		TEST_CASE("EnvironmentImporter: a zero exponent cooks to 0 and the largest RGBE value to 65,504"
			* OX_TEST_PENDING("3.2"))
		{
			// Texel 0 has exponent 0 under non-zero mantissas; texel 1 is the largest RGBE value, 255.5 × 2^119
			constexpr std::array<std::array<uint8_t, 4>, 2> Texels = { { { 7, 128, 255, 0 }, { 255, 255, 255, 255 } } };
			const Testing::ImportCapture capture = ImportEnvironment(MakeRgbeFile(2, 1, Texels));
			REQUIRE(capture.Succeeded);
			const EnvironmentData environment = Testing::ReadEnvironmentProduct(capture);
			CHECK(environment.Width == 2);
			CHECK(environment.Height == 1);
			const std::vector<uint16_t> halves = GetHalves(environment);
			CHECK(halves == std::vector<uint16_t>{ 0, 0, 0, HalfOne, LargestHalf, LargestHalf, LargestHalf, HalfOne });
			// Three components were clamped; 2 × 1 is 2:1, so nothing warns
			CHECK(capture.FindDiagnostic(DiagnosticSeverity::Info) != nullptr);
			CHECK(capture.FindDiagnostic(DiagnosticSeverity::Warning) == nullptr);
		}

		TEST_CASE("HalfFloat: every half round-trips and floats round to nearest even" * OX_TEST_PENDING("3.2"))
		{
			// Through the importer until WP 3.2's half-float header exists, whose own cases add the round trip of all
			// 63,488 finite halves and the NaN, negative and +Inf rules. Row r holds the texels (m, m, m,
			// Exponents[r]) for m = 0-255, starting with m = 0, so no row starts with a run-length marker. Exponent
			// 111 rounds quarter steps below 2^-14 to the nearest half, 112 makes every value a tie between two
			// subnormals, 113-145 give values that halves hold exactly, and 145 with m >= 128 exceeds 65504.
			constexpr std::array<int, 7> Exponents = { 111, 112, 113, 120, 136, 144, 145 };
			constexpr uint32_t Width = 256;
			constexpr auto Height = static_cast<uint32_t>(Exponents.size());
			std::vector<std::array<uint8_t, 4>> texels;
			texels.reserve(size_t{ Width } * Height);
			for (const int exponent : Exponents)
			{
				for (uint32_t mantissa = 0; mantissa < Width; ++mantissa)
				{
					const auto component = static_cast<uint8_t>(mantissa);
					texels.push_back({ component, component, component, static_cast<uint8_t>(exponent) });
				}
			}

			const Testing::ImportCapture capture = ImportEnvironment(MakeRgbeFile(Width, Height, texels));
			REQUIRE(capture.Succeeded);
			const EnvironmentData environment = Testing::ReadEnvironmentProduct(capture);
			REQUIRE(environment.Width == Width);
			REQUIRE(environment.Height == Height);
			const std::vector<uint16_t> halves = GetHalves(environment);
			REQUIRE(halves.size() == texels.size() * 4);
			size_t mismatches = 0;
			std::string firstMismatch;
			for (size_t row = 0; row < Exponents.size(); ++row)
			{
				for (uint32_t mantissa = 0; mantissa < Width; ++mantissa)
				{
					const size_t texel = row * Width + mantissa;
					const double expected = GetExpectedHalfValue(mantissa, Exponents[row]);
					for (size_t channel = 0; channel < 4; ++channel)
					{
						const uint16_t half = halves[texel * 4 + channel];
						const bool matches =
							channel == 3 ? half == HalfOne : IsFiniteHalf(half) && DecodeHalf(half) == expected;
						if (!matches && firstMismatch.empty())
						{
							firstMismatch = "exponent " + std::to_string(Exponents[row]) + ", mantissa "
								+ std::to_string(mantissa) + ", channel " + std::to_string(channel) + ": half "
								+ std::to_string(half);
						}
						mismatches += matches ? 0u : 1u;
					}
				}
			}
			CAPTURE(firstMismatch);
			CHECK(mismatches == 0);
			// 128 texels of the last row × 3 channels are clamped; 256 × 7 is not 2:1
			CHECK(capture.FindDiagnosticNaming(DiagnosticSeverity::Info, "384") != nullptr);
			CHECK(capture.CountDiagnostics(DiagnosticSeverity::Warning) == 1);
		}

		TEST_CASE("HalfFloat: NaN and negative values become 0 and values above 65,504 or +Inf become 65,504"
			* OX_TEST_PENDING("3.2"))
		{
			// The per-channel rule of Assets.md section 3.3 for the values that no RGBE file can carry: stb_image
			// decodes every RGBE component as 0 or a positive finite value, so the importer never meets NaN, a
			// negative value or +Inf, and the importer cases above cover the values above 65,504. Only the half-float
			// conversion of WP 3.2's Internal/ header, which does not exist before it, takes such values, so WP 3.2
			// replaces this body; until then the case fails instead of passing without a check.
			FAIL("WP 3.2 checks its half-float conversion here: NaN and negative values give 0, and values above "
				 "65,504 and +Inf give 65,504");
		}
	}

}
