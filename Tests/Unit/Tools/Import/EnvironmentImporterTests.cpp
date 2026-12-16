#include "oxpch.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/EnvironmentData.h"
#include "Onyx/Core/Buffer.h"
#include "OnyxTools/Import/EnvironmentImporter.h"
#include "OnyxTools/Import/Internal/HalfFloat.h"
#include "Support/Testing.h"
#include "Unit/Tools/Import/ImportCapture.h"

#include <doctest/doctest.h>
#include <stb_image.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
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

		// The header of a width × height Radiance file, its resolution line ending in a line feed
		std::string MakeHeader(uint32_t width, uint32_t height)
		{
			return "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y " + std::to_string(height) + " +X " + std::to_string(width)
				+ "\n";
		}

		// A file of header text followed by the pixel bytes
		Buffer MakeRadianceFile(std::string_view header, std::span<const uint8_t> pixels)
		{
			std::vector<std::byte> bytes;
			bytes.reserve(header.size() + pixels.size());
			for (const char character : header)
				bytes.push_back(static_cast<std::byte>(character));
			for (const uint8_t byte : pixels)
				bytes.push_back(static_cast<std::byte>(byte));
			return Buffer::Copy(bytes);
		}

		// The flat pixel bytes of count texels (64, 64, 64, 128), each 0.25 + 1/512
		std::vector<uint8_t> MakeFlatPixels(size_t count)
		{
			std::vector<uint8_t> pixels;
			pixels.reserve(count * 4);
			for (size_t texel = 0; texel < count; ++texel)
				pixels.insert(pixels.end(), { 64, 64, 64, 128 });
			return pixels;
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

		// The import of bytes failed with an Error naming part and wrote nothing. Never throws, so a CHECK may call it.
		bool FailsNaming(const Testing::ImportCapture& capture, std::string_view part)
		{
			return !capture.Succeeded && capture.Products.empty()
				&& capture.FindDiagnosticNaming(DiagnosticSeverity::Error, part) != nullptr;
		}

	}

	TEST_SUITE("Tools")
	{
		TEST_CASE("EnvironmentImporter: kloofendal cooks without Inf or NaN and clamps to 65,504")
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
		TEST_CASE("EnvironmentImporter: a zero exponent cooks to 0 and the largest RGBE value to 65,504")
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

		TEST_CASE("HalfFloat: every half round-trips and floats round to nearest even")
		{
			// HalfFloat.h directly: every finite half (63,488 of them) converts to its exact value and back; between it
			// and the next half of larger magnitude, the midpoint rounds to the one with the even mantissa and the
			// floats on either side of the midpoint to the nearer one. Past the largest half, 65520 is that midpoint
			// and rounds to infinity; below the smallest subnormal, 2^-25 rounds to zero.
			size_t finiteHalves = 0;
			size_t sweepMismatches = 0;
			std::string firstSweepMismatch;
			const auto record = [&](bool matches, uint32_t bits, std::string_view what) {
				if (!matches && firstSweepMismatch.empty())
					firstSweepMismatch = std::string(what) + " of half " + std::to_string(bits);
				sweepMismatches += matches ? 0u : 1u;
			};
			for (uint32_t bits = 0; bits <= 0xFFFFu; ++bits)
			{
				const auto half = static_cast<uint16_t>(bits);
				if (!IsFiniteHalf(half))
					continue;
				++finiteHalves;
				const float value = Utils::ConvertHalfToFloat(half);
				record(static_cast<double>(value) == DecodeHalf(half) && std::signbit(value) == ((bits & 0x8000u) != 0),
					bits, "the value");
				record(Utils::ConvertFloatToHalf(value) == half, bits, "the round trip");

				const auto larger = static_cast<uint16_t>(bits + 1);
				const float midpoint = (bits & 0x7FFFu) == 0x7BFFu ? std::copysign(65520.0f, value)
																   : (value + Utils::ConvertHalfToFloat(larger)) / 2.0f;
				const uint16_t even = (bits & 1u) == 0 ? half : larger;
				record(Utils::ConvertFloatToHalf(midpoint) == even, bits, "the midpoint");
				record(Utils::ConvertFloatToHalf(std::nextafter(midpoint, value)) == half, bits,
					"the float below the midpoint");
				record(Utils::ConvertFloatToHalf(std::nextafter(midpoint, 2.0f * midpoint)) == larger, bits,
					"the float above the midpoint");
			}
			CAPTURE(firstSweepMismatch);
			CHECK(finiteHalves == 63488);
			CHECK(sweepMismatches == 0);

			// Through the importer: row r holds the texels (m, m, m, Exponents[r]) for m = 0-255, starting with m = 0,
			// so no row starts with a run-length marker. Exponent 111 rounds quarter steps below 2^-14 to the nearest
			// half, 112 makes every value a tie between two subnormals, 113-145 give values that halves hold exactly,
			// and 145 with m >= 128 exceeds 65504.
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

		TEST_CASE("HalfFloat: NaN and negative values become 0 and values above 65,504 or +Inf become 65,504")
		{
			// The per-channel rule of Assets.md section 3.3 for the values that no RGBE file can carry (see the note
			// above "EnvironmentImporter: a zero exponent cooks to 0 and the largest RGBE value to 65,504"), on
			// HalfFloat.h: ClampToHalfRange gives the value that the importer converts, IsOutsideHalfRange whether it
			// counts as clamped, and the clamped value converts to the half in Half
			struct Rule
			{
				float Value = 0.0f;
				float Clamped = 0.0f;
				bool IsOutside = false;
				uint16_t Half = 0;
			};
			constexpr float Infinity = std::numeric_limits<float>::infinity();
			constexpr float QuietNan = std::numeric_limits<float>::quiet_NaN();
			const std::array<Rule, 20> rules = { {
				{ QuietNan, 0.0f, true, 0 },
				{ -QuietNan, 0.0f, true, 0 },
				{ std::numeric_limits<float>::signaling_NaN(), 0.0f, true, 0 },
				{ -Infinity, 0.0f, true, 0 },
				{ -std::numeric_limits<float>::max(), 0.0f, true, 0 },
				{ -65504.0f, 0.0f, true, 0 },
				{ -1.0f, 0.0f, true, 0 },
				{ -std::numeric_limits<float>::denorm_min(), 0.0f, true, 0 },
				{ -0.0f, 0.0f, false, 0 }, // Loses its sign, which is no clamp
				{ 0.0f, 0.0f, false, 0 },
				{ 0x1p-24f, 0x1p-24f, false, 0x0001 },
				{ 1.0f, 1.0f, false, HalfOne },
				{ 65504.0f, 65504.0f, false, LargestHalf },
				{ std::nextafter(65504.0f, Infinity), 65504.0f, true, LargestHalf },
				{ 65519.0f, 65504.0f, true, LargestHalf },
				{ 65520.0f, 65504.0f, true, LargestHalf }, // Without the clamp, infinity
				{ 73472.0f, 65504.0f, true, LargestHalf }, // The kloofendal sun
				{ 1.0e10f, 65504.0f, true, LargestHalf },
				{ std::numeric_limits<float>::max(), 65504.0f, true, LargestHalf },
				{ Infinity, 65504.0f, true, LargestHalf },
			} };
			for (size_t index = 0; index < rules.size(); ++index)
			{
				const Rule& rule = rules[index];
				CAPTURE(index);
				const float clamped = Utils::ClampToHalfRange(rule.Value);
				CHECK(clamped == rule.Clamped);
				CHECK_FALSE(std::signbit(clamped));
				CHECK(Utils::IsOutsideHalfRange(rule.Value) == rule.IsOutside);
				CHECK(Utils::ConvertFloatToHalf(clamped) == rule.Half);
			}

			// The conversion alone keeps what the clamp removes: NaN stays a quiet NaN, infinities stay infinite and
			// 65520 rounds to infinity; and the importer's constants are the half values they name
			const uint16_t nanHalf = Utils::ConvertFloatToHalf(QuietNan);
			CHECK((nanHalf & 0x7C00u) == 0x7C00u);
			CHECK((nanHalf & 0x0200u) != 0);
			CHECK(std::isnan(Utils::ConvertHalfToFloat(nanHalf)));
			CHECK(Utils::ConvertFloatToHalf(Infinity) == 0x7C00);
			CHECK(Utils::ConvertFloatToHalf(-Infinity) == 0xFC00);
			CHECK(Utils::ConvertFloatToHalf(65520.0f) == 0x7C00);
			CHECK(Utils::ConvertHalfToFloat(0x7C00) == Infinity);
			CHECK(Utils::ConvertHalfToFloat(0xFC00) == -Infinity);
			CHECK(Utils::ConvertHalfToFloat(LargestHalf) == Utils::LargestHalfValue);
			CHECK(Utils::ConvertHalfToFloat(Utils::HalfOne) == 1.0f);
		}

		TEST_CASE("EnvironmentImporter: data that stbi_is_hdr_from_memory rejects is an error")
		{
			const std::string pixels(8, '\x40');
			SUBCASE("An empty file, which never reaches stb_image")
			{
				CHECK(FailsNaming(ImportEnvironment(Buffer()), "empty"));
			}
			SUBCASE("A signature without its line feed")
			{
				CHECK(FailsNaming(ImportEnvironment(Buffer::Copy(std::string_view("#?RADIANCE"))), "Radiance"));
			}
			SUBCASE("A PNG signature")
			{
				CHECK(FailsNaming(ImportEnvironment(Buffer::Copy(std::string_view("\x89PNG\r\n\x1a\n"))), "Radiance"));
			}
			SUBCASE("Text")
			{
				CHECK(FailsNaming(
					ImportEnvironment(Buffer::Copy(std::string_view("RADIANCE\n-Y 1 +X 2\n"))), "Radiance"));
			}
			SUBCASE("The other signature, #?RGBE, imports")
			{
				const std::string file = "#?RGBE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 2\n" + pixels;
				const Testing::ImportCapture capture = ImportEnvironment(Buffer::Copy(std::string_view(file)));
				CHECK(capture.Succeeded);
				CHECK(capture.Products.size() == 1);
			}
		}

		TEST_CASE("EnvironmentImporter: a header without FORMAT or with another orientation is an error")
		{
			// stb_image reads only 32-bit_rle_rgbe texels in rows from the top, texels from the left
			const std::string pixels(8, '\x40');
			std::string file;
			std::string_view part;
			SUBCASE("No FORMAT line")
			{
				file = "#?RADIANCE\nEXPOSURE=1.0\n\n-Y 1 +X 2\n" + pixels;
				part = "FORMAT";
			}
			SUBCASE("Another FORMAT")
			{
				file = "#?RADIANCE\nFORMAT=32-bit_rle_xyze\n\n-Y 1 +X 2\n" + pixels;
				part = "FORMAT";
			}
			SUBCASE("Rows from the bottom")
			{
				file = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n+Y 1 +X 2\n" + pixels;
				part = "resolution line";
			}
			SUBCASE("Texels from the right")
			{
				file = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 -X 2\n" + pixels;
				part = "resolution line";
			}
			SUBCASE("Columns first")
			{
				file = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n+X 2 -Y 1\n" + pixels;
				part = "resolution line";
			}
			SUBCASE("A tab between the sides, which stb_image does not skip")
			{
				file = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1\t+X 2\n" + pixels;
				part = "resolution line";
			}
			SUBCASE("No resolution line")
			{
				file = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n";
				part = "resolution line";
			}
			CHECK(FailsNaming(ImportEnvironment(Buffer::Copy(std::string_view(file))), part));
		}

		TEST_CASE("EnvironmentImporter: header lines are read as stb_image reads them")
		{
			// stb_image keeps 1023 bytes of a line and skips the rest up to its line feed, compares a line up to its
			// first NUL, and drops the last byte of a file that ends inside a line; the importer finds the pixel data
			// where stb_image does, so a file that it accepts imports, and one whose pixel data it would invent fails
			const std::string pixels(8, '\x40');
			const std::string format = "FORMAT=32-bit_rle_rgbe";
			SUBCASE("A 1023-byte line, then FORMAT")
			{
				const std::string file =
					"#?RADIANCE\n" + std::string(1023, 'x') + "\n" + format + "\n\n-Y 1 +X 2\n" + pixels;
				const Testing::ImportCapture capture = ImportEnvironment(Buffer::Copy(std::string_view(file)));
				CHECK(capture.Succeeded);
			}
			SUBCASE("A 3000-byte line, then FORMAT")
			{
				const std::string file =
					"#?RADIANCE\n" + std::string(3000, 'x') + "\n" + format + "\n\n-Y 1 +X 2\n" + pixels;
				const Testing::ImportCapture capture = ImportEnvironment(Buffer::Copy(std::string_view(file)));
				CHECK(capture.Succeeded);
			}
			SUBCASE("FORMAT beyond the 1023 bytes of its line, which stb_image never sees")
			{
				const std::string file = "#?RADIANCE\n" + std::string(1022, 'x') + format + "\n\n-Y 1 +X 2\n" + pixels;
				CHECK(FailsNaming(ImportEnvironment(Buffer::Copy(std::string_view(file))), "FORMAT"));
			}
			SUBCASE("FORMAT followed by a NUL and more bytes on its line")
			{
				std::string file = "#?RADIANCE\n" + format;
				file.push_back('\0');
				file += "ignored\n\n-Y 1 +X 2\n" + pixels;
				const Testing::ImportCapture capture = ImportEnvironment(Buffer::Copy(std::string_view(file)));
				CHECK(capture.Succeeded);
			}
			SUBCASE("A resolution line that ends the file, whose last digit stb_image drops")
			{
				const std::string file = "#?RADIANCE\n" + format + "\n\n-Y 1 +X 2";
				CHECK(FailsNaming(ImportEnvironment(Buffer::Copy(std::string_view(file))), "16384"));
			}
		}

		TEST_CASE("EnvironmentImporter: a side outside 1-16384 fails before decoding")
		{
			// No file below holds pixel data: the size check comes first
			for (const std::string_view resolution : { "-Y 1 +X 16385", "-Y 16385 +X 1", "-Y 1 +X 99999999999999999999",
					 "-Y 4294967297 +X 2", "-Y 0 +X 2", "-Y -1 +X 2", "-Y 1 +X ", "-Y 1 +X x2" })
			{
				CAPTURE(resolution);
				const std::string file = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n" + std::string(resolution) + "\n";
				CHECK(FailsNaming(ImportEnvironment(Buffer::Copy(std::string_view(file))), "16384"));
			}

			// A size within the limit whose floats stb_image cannot allocate: 16384 × 8192 × 16 bytes is 2^31
			const Testing::ImportCapture tooLarge =
				ImportEnvironment(Buffer::Copy(std::string_view(MakeHeader(16384, 8192))));
			CHECK(FailsNaming(tooLarge, "stb_image"));

			// The limit itself imports, with a warning, as it is not 2:1
			const std::vector<uint8_t> row = MakeFlatPixels(16384);
			const Testing::ImportCapture widest = ImportEnvironment(MakeRadianceFile(MakeHeader(16384, 1), row));
			REQUIRE(widest.Succeeded);
			const EnvironmentData environment = Testing::ReadEnvironmentProduct(widest);
			CHECK(environment.Width == 16384);
			CHECK(environment.Height == 1);
			CHECK(widest.CountDiagnostics(DiagnosticSeverity::Warning) == 1);
			CHECK(widest.FindDiagnostic(DiagnosticSeverity::Info) == nullptr);
		}

		TEST_CASE("EnvironmentImporter: pixel data that ends early is an error")
		{
			// stb_image reads missing bytes as zeros, so only the importer's walk over the rows can refuse these
			const std::vector<uint8_t> flat = MakeFlatPixels(4);
			SUBCASE("No pixel data")
			{
				CHECK(FailsNaming(ImportEnvironment(MakeRadianceFile(MakeHeader(2, 1), {})), "row 0 of 1"));
			}
			SUBCASE("A flat row without its last byte")
			{
				const std::span<const uint8_t> pixels = std::span<const uint8_t>(flat).first(7);
				CHECK(FailsNaming(ImportEnvironment(MakeRadianceFile(MakeHeader(2, 1), pixels)), "row 0 of 1"));
			}
			SUBCASE("A missing second row")
			{
				const std::span<const uint8_t> pixels = std::span<const uint8_t>(flat).first(8);
				CHECK(FailsNaming(ImportEnvironment(MakeRadianceFile(MakeHeader(2, 2), pixels)), "row 1 of 2"));
			}
			SUBCASE("A run-length row that ends after its marker")
			{
				constexpr std::array<uint8_t, 4> Pixels = { 2, 2, 0, 8 };
				CHECK(FailsNaming(ImportEnvironment(MakeRadianceFile(MakeHeader(8, 1), Pixels)), "row 0 of 1"));
			}
			SUBCASE("A run without its value byte")
			{
				constexpr std::array<uint8_t, 5> Pixels = { 2, 2, 0, 8, 136 };
				CHECK(FailsNaming(ImportEnvironment(MakeRadianceFile(MakeHeader(8, 1), Pixels)), "row 0 of 1"));
			}
			SUBCASE("A dump that ends early")
			{
				constexpr std::array<uint8_t, 9> Pixels = { 2, 2, 0, 8, 8, 1, 2, 3, 4 };
				CHECK(FailsNaming(ImportEnvironment(MakeRadianceFile(MakeHeader(8, 1), Pixels)), "row 0 of 1"));
			}
			SUBCASE("A run-length row without its last component")
			{
				constexpr std::array<uint8_t, 10> Pixels = { 2, 2, 0, 8, 136, 10, 136, 20, 136, 30 };
				CHECK(FailsNaming(ImportEnvironment(MakeRadianceFile(MakeHeader(8, 1), Pixels)), "row 0 of 1"));
			}
			SUBCASE("Bytes after the last row are ignored, as stb_image ignores them")
			{
				std::vector<uint8_t> pixels = MakeFlatPixels(2);
				pixels.insert(pixels.end(), { 1, 2, 3 });
				const Testing::ImportCapture capture = ImportEnvironment(MakeRadianceFile(MakeHeader(2, 1), pixels));
				CHECK(capture.Succeeded);
			}
		}

		TEST_CASE("EnvironmentImporter: run-length rows decode like flat rows")
		{
			// An 8 × 2 image: row 0 run-length encoded with runs and dumps, row 1 flat, after which stb_image reads
			// flat; the same texels stored flat must cook to the same halves
			std::vector<std::array<uint8_t, 4>> texels;
			texels.reserve(16);
			for (uint8_t x = 0; x < 8; ++x)
				texels.push_back({ 100, static_cast<uint8_t>(10 * x), x < 4 ? uint8_t{ 50 } : uint8_t{ 60 }, 128 });
			for (uint8_t x = 0; x < 8; ++x)
				texels.push_back({ static_cast<uint8_t>(10 + x), 20, 30, 129 });

			std::vector<uint8_t> pixels = { 2, 2, 0, 8 };
			pixels.insert(pixels.end(), { 136, 100 });                         // R: a run of 8
			pixels.insert(pixels.end(), { 8, 0, 10, 20, 30, 40, 50, 60, 70 }); // G: a dump of 8
			pixels.insert(pixels.end(), { 132, 50, 132, 60 });                 // B: two runs of 4
			pixels.insert(pixels.end(), { 136, 128 });                         // E: a run of 8
			for (size_t texel = 8; texel < 16; ++texel)
				pixels.insert(pixels.end(), texels[texel].begin(), texels[texel].end());

			const Testing::ImportCapture runLength = ImportEnvironment(MakeRadianceFile(MakeHeader(8, 2), pixels));
			const Testing::ImportCapture flat = ImportEnvironment(MakeRgbeFile(8, 2, texels));
			REQUIRE(runLength.Succeeded);
			REQUIRE(flat.Succeeded);
			const std::vector<uint16_t> runLengthHalves = GetHalves(Testing::ReadEnvironmentProduct(runLength));
			const std::vector<uint16_t> flatHalves = GetHalves(Testing::ReadEnvironmentProduct(flat));
			CHECK(runLengthHalves == flatHalves);
			REQUIRE(runLengthHalves.size() == 16 * 4);
			CHECK(DecodeHalf(runLengthHalves[0]) == GetExpectedHalfValue(100, 128));
			CHECK(DecodeHalf(runLengthHalves[4 * 7 + 1]) == GetExpectedHalfValue(70, 128));
		}

		TEST_CASE("EnvironmentImporter: damaged run-length data is an error")
		{
			std::vector<uint8_t> pixels;
			std::string_view part;
			SUBCASE("A marker of another width")
			{
				pixels = std::vector<uint8_t>{ 2, 2, 0, 9 };
				part = "not of the width";
			}
			SUBCASE("A dump of 0 bytes")
			{
				pixels = std::vector<uint8_t>{ 2, 2, 0, 8, 0 };
				part = "component 0 of row 0";
			}
			SUBCASE("A run past the end of the row")
			{
				pixels = std::vector<uint8_t>{ 2, 2, 0, 8, 136, 1, 136, 2, 132, 3, 133, 4 };
				part = "component 2 of row 0";
			}
			SUBCASE("A dump past the end of the row")
			{
				pixels = std::vector<uint8_t>{ 2, 2, 0, 8, 9, 1, 2, 3, 4, 5, 6, 7, 8, 9 };
				part = "component 0 of row 0";
			}
			SUBCASE("Damage in the second row")
			{
				pixels = std::vector<uint8_t>{ 2, 2, 0, 8, 136, 1, 136, 2, 136, 3, 136, 4, 2, 2, 0, 8, 137, 1 };
				part = "component 0 of row 1";
			}
			CHECK(FailsNaming(ImportEnvironment(MakeRadianceFile(MakeHeader(8, 2), pixels)), part));
		}
	}

}
