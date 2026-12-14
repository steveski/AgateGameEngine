#include "oxpch.h"

#include "Onyx/Core/Internal/JSONNumber.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Random.h"
#include "Onyx/Core/Result.h"
#include "Support/FixtureFile.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>
#include <spdlog/fmt/fmt.h>

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		constexpr uint64_t TestSeed = 1234;

		struct Float32Vector
		{
			uint32_t Bits = 0;
			std::string_view Text = {};
		};

		// Scripts/OnyxJSON.py's self-test vectors in its order: Core.md §2.5's examples, then values with the digits
		// that fmt 12.1.0 prints: subnormals, the normal range limits, two ties broken to the even digit (2097152.25
		// and 2097152.75), the neighbours of the double-rounding magnitude, which keep their shortest form, and fixed
		// notation from 1e7 up to the switch to exponent notation at 1e16, where fmt writes a float in exponent
		// notation from 1e7 on: 1e7 and its neighbours, 2^24 and the float32 below it, 123456792 and its negative, 1e8,
		// 1e10 and the next float32, 1e15, and the float32 values below, nearest to and above 1e16
		constexpr std::array<Float32Vector, 41> Float32Vectors = { {
			{ 0x3DCCCCCD, "0.1" },
			{ 0x3F800000, "1" },
			{ 0x47C35000, "100000" },
			{ 0x4B189680, "10000000" },
			{ 0x4CEB79A3, "123456790" },
			{ 0x5A0E1BCA, "1e+16" },
			{ 0x377BA882, "1.5e-05" },
			{ 0x3EAAAAAB, "0.33333334" },
			{ 0x15AE43FD, "7.03853069e-26" },
			{ 0x95AE43FD, "-7.03853069e-26" },
			{ 0x00000001, "1e-45" },
			{ 0x00000002, "3e-45" },
			{ 0x00000007, "1e-44" },
			{ 0x007FFFFF, "1.1754942e-38" },
			{ 0x00800000, "1.1754944e-38" },
			{ 0x7F7FFFFF, "3.4028235e+38" },
			{ 0xFF7FFFFF, "-3.4028235e+38" },
			{ 0x4A000001, "2097152.2" },
			{ 0x4A000003, "2097152.8" },
			{ 0x4B800000, "16777216" },
			{ 0x4B7FFFFF, "16777215" },
			{ 0x3F800001, "1.0000001" },
			{ 0x3F7FFFFF, "0.99999994" },
			{ 0x3E4CCCCD, "0.2" },
			{ 0x38D1B717, "0.0001" },
			{ 0x38D1B716, "9.999999e-05" },
			{ 0x501502F9, "10000000000" },
			{ 0x2EDBE6FF, "1e-10" },
			{ 0x15AE43FC, "7.03853e-26" },
			{ 0x15AE43FE, "7.0385313e-26" },
			{ 0x42F6E979, "123.456" },
			{ 0xC2F6E979, "-123.456" },
			{ 0x4CBEBC20, "100000000" },
			{ 0x461C4000, "10000" },
			{ 0x4B18967F, "9999999" },
			{ 0x4B189681, "10000001" },
			{ 0xCCEB79A3, "-123456790" },
			{ 0x501502FA, "10000001000" },
			{ 0x58635FA9, "1000000000000000" },
			{ 0x5A0E1BC9, "9999999000000000" },
			{ 0x5A0E1BCB, "1.0000001e+16" },
		} };

		struct DoubleVector
		{
			double Value = 0.0;
			std::string_view Text = {};
		};

		// Doubles that are not float32 values, OnyxJSON.py's self-test vectors in its order: Core.md §2.5's examples
		// first; the last two are the texts of 123456792f and of the float32 below 1e16 read as doubles, which keep
		// those texts
		constexpr std::array<DoubleVector, 14> DoubleVectors = { {
			{ 0.1 + 0.2, "0.30000000000000004" },
			{ 1e16, "1e+16" },
			{ 0.1, "0.1" },
			{ 1e15 + 0.5, "1000000000000000.5" },
			{ 1412.6, "1412.6" },
			{ -2.5e-300, "-2.5e-300" },
			{ 5e-324, "5e-324" },
			{ 1.7976931348623157e308, "1.7976931348623157e+308" },
			{ 16777217.0, "16777217" },
			{ 123456789012.0, "123456789012" },
			{ 0.00012345678901, "0.00012345678901" },
			{ 1.2345678901e-5, "1.2345678901e-05" },
			{ 123456790.0, "123456790" },
			{ 9999999000000000.0, "9999999000000000" },
		} };

		// The float32 bit patterns of 1e7f and of 1e16f: from the first up to the float32 below the second, a float32's
		// shortest digits have a decimal exponent from 7 to 15, and its text is an integer
		constexpr uint32_t Float32Bits1e7 = 0x4B189680;
		constexpr uint32_t Float32Bits1e16 = 0x5A0E1BCA;

		// The text, or the error in angle brackets; it never throws, so a CHECK may compare it
		std::string WriteCompact(const JSON& value)
		{
			Result<std::string> written = WriteJSONCompact(value);
			if (!written.IsOk())
				return "<" + written.GetError().ToString() + ">";
			return std::move(written).GetValue();
		}

		// The text, or the error in angle brackets; it never throws, so a CHECK may compare it
		std::string WriteCanonical(const JSON& value)
		{
			Result<std::string> written = WriteJSON(value);
			if (!written.IsOk())
				return "<" + written.GetError().ToString() + ">";
			return std::move(written).GetValue();
		}

		// Both writers fail with InvalidArgument at pointer
		void CheckWriteError(const JSON& value, std::string_view pointer, std::string_view messagePart)
		{
			for (const bool compact : { false, true })
			{
				CAPTURE(compact);
				const Result<std::string> written = compact ? WriteJSONCompact(value) : WriteJSON(value);
				REQUIRE_FALSE(written.IsOk());
				CHECK(written.GetError().Code == ErrorCode::InvalidArgument);
				CHECK(written.GetError().Pointer == pointer);
				CHECK_MESSAGE(
					written.GetError().Message.find(messagePart) != std::string::npos, written.GetError().Message);
			}
		}

		// One load and save of a number's text as a generic JSON value: what ParseJSON reads, as a double, and the
		// compact canonical text that the writer gives it
		struct RereadNumber
		{
			double Value = 0.0;
			std::string Text = {};
		};

		// A text that is no number reads back as NaN with the reason in angle brackets; it never throws, so a CHECK may
		// compare it
		RereadNumber Reread(std::string_view text)
		{
			Result<JSON> parsed = ParseJSON(text);
			if (!parsed.IsOk())
				return { std::numeric_limits<double>::quiet_NaN(), "<" + parsed.GetError().ToString() + ">" };
			if (!parsed.GetValue().is_number())
				return { std::numeric_limits<double>::quiet_NaN(), "<not a number>" };
			return { parsed.GetValue().get<double>(), WriteCompact(parsed.GetValue()) };
		}

		// The float that the canonical text of value reads back as through ParseJSON, the engine's reader
		float RoundTripThroughText(float value)
		{
			const std::string text = WriteCanonical(JSON(static_cast<double>(value)));
			Result<JSON> parsed = ParseJSON(text);
			REQUIRE_MESSAGE(parsed.IsOk(), parsed.GetError().ToString());
			REQUIRE(parsed.GetValue().is_number());
			return static_cast<float>(parsed.GetValue().get<double>());
		}

		// The bits a value must read back as: itself, except that -0 is written and read as +0
		uint32_t GetExpectedBits(float value)
		{
			return value == 0.0f ? 0u : std::bit_cast<uint32_t>(value);
		}

		// True for a value that is exactly a float32, which the writer gives the float32 form; false for NaN,
		// infinities and every other double
		bool IsFloat32(double value)
		{
			return std::fabs(value) <= static_cast<double>(std::numeric_limits<float>::max())
				&& static_cast<double>(static_cast<float>(value)) == value;
		}

		// Up to eight hex digits ("7f800000"), for the sweep's optional range
		std::optional<uint32_t> ParseHex32(std::string_view text)
		{
			if (text.empty() || text.size() > 8)
				return std::nullopt;
			uint32_t value = 0;
			for (const char digit : text)
			{
				uint32_t nibble = 0;
				if (digit >= '0' && digit <= '9')
					nibble = static_cast<uint32_t>(digit - '0');
				else if (digit >= 'a' && digit <= 'f')
					nibble = static_cast<uint32_t>(digit - 'a' + 10);
				else if (digit >= 'A' && digit <= 'F')
					nibble = static_cast<uint32_t>(digit - 'A' + 10);
				else
					return std::nullopt;
				value = (value << 4u) | nibble;
			}
			return value;
		}

	}

	TEST_SUITE("Core")
	{
		TEST_CASE("JSONWriter: writes 0.1f as 0.1")
		{
			for (const Float32Vector& vector : Float32Vectors)
			{
				const float value = std::bit_cast<float>(vector.Bits);
				CAPTURE(vector.Text);
				CHECK(WriteCompact(JSON(static_cast<double>(value))) == vector.Text);
				CHECK(WriteCanonical(JSON(static_cast<double>(value))) == std::string(vector.Text) + "\n");
			}
			for (const DoubleVector& vector : DoubleVectors)
			{
				CAPTURE(vector.Text);
				CHECK_FALSE(IsFloat32(vector.Value));
				CHECK(WriteCompact(JSON(vector.Value)) == vector.Text);
				CHECK(WriteCanonical(JSON(vector.Value)) == std::string(vector.Text) + "\n");
			}

			// Core.md §2.5's examples written as C++ literals, then -0 and integers
			CHECK(WriteCompact(JSON(static_cast<double>(0.1f))) == "0.1");
			CHECK(WriteCompact(JSON(static_cast<double>(1.0f))) == "1");
			CHECK(WriteCompact(JSON(static_cast<double>(100000.0f))) == "100000");
			CHECK(WriteCompact(JSON(static_cast<double>(1e7f))) == "10000000");
			CHECK(WriteCompact(JSON(static_cast<double>(123456792.0f))) == "123456790");
			CHECK(WriteCompact(JSON(static_cast<double>(1e16f))) == "1e+16");
			CHECK(WriteCompact(JSON(static_cast<double>(1.5e-5f))) == "1.5e-05");
			CHECK(WriteCompact(JSON(static_cast<double>(1.0f / 3.0f))) == "0.33333334");
			CHECK(WriteCompact(JSON(static_cast<double>(7.038531e-26f))) == "7.03853069e-26");
			CHECK(WriteCompact(JSON(0.1 + 0.2)) == "0.30000000000000004");
			CHECK(WriteCompact(JSON(1e16)) == "1e+16");
			CHECK(WriteCompact(JSON(-0.0)) == "0");
			CHECK(WriteCompact(JSON(static_cast<double>(-0.0f))) == "0");
			CHECK(WriteCompact(JSON(-12)) == "-12");
			CHECK(WriteCompact(JSON(std::numeric_limits<int64_t>::min())) == "-9223372036854775808");
			CHECK(WriteCompact(JSON(std::numeric_limits<uint64_t>::max())) == "18446744073709551615");

			// The shared number formatter rejects what the writer rejects
			std::string text;
			CHECK_FALSE(Utils::AppendJSONNumber(text, std::numeric_limits<double>::quiet_NaN()));
			CHECK_FALSE(Utils::AppendJSONNumber(text, -std::numeric_limits<double>::infinity()));
			CHECK(text.empty());
		}

		TEST_CASE("JSONWriter: the layout of objects, arrays and strings")
		{
			// Core.md §2.5's example: tabs, sorted keys, one-line scalar arrays, multi-line containers
			const JSON example = { { "C", "x\ty" }, { "A", JSON::array({ 1, 0.5 }) },
				{ "B", JSON::array({ JSON::object() }) } };
			CHECK(
				WriteCanonical(example) == "{\n\t\"A\": [1, 0.5],\n\t\"B\": [\n\t\t{}\n\t],\n\t\"C\": \"x\\ty\"\n}\n");
			CHECK(WriteCompact(example) == "{\"A\":[1,0.5],\"B\":[{}],\"C\":\"x\\ty\"}");

			CHECK(WriteCanonical(JSON::object()) == "{}\n");
			CHECK(WriteCanonical(JSON::array()) == "[]\n");
			CHECK(WriteCanonical(JSON()) == "null\n");
			CHECK(WriteCanonical(JSON(true)) == "true\n");
			CHECK(WriteCompact(JSON::array({ JSON::array(), JSON::object() })) == "[[],{}]");
			CHECK(WriteCanonical(JSON::array({ JSON::array() })) == "[\n\t[]\n]\n");

			// Escapes: the two-character forms, \u00xx for other control characters; "/", DEL and UTF-8 verbatim
			const std::string escaped = WriteCompact(JSON(std::string("\"\\\b\f\n\r\t\x01\x1f/\x7f\xC3\xA9", 13)));
			CHECK(escaped == "\"\\\"\\\\\\b\\f\\n\\r\\t\\u0001\\u001f/\x7f\xC3\xA9\"");
			CHECK(WriteCompact(JSON(std::string(1, '\0'))) == "\"\\u0000\"");

			// Keys sort by UTF-8 bytes: upper case before lower case, ASCII before the rest
			JSON keys = JSON::object();
			keys["b"] = 1;
			keys["\xC3\xA9"] = 2;
			keys["B"] = 3;
			keys[""] = 4;
			CHECK(WriteCompact(keys) == "{\"\":4,\"B\":3,\"b\":1,\"\xC3\xA9\":2}");
		}

		TEST_CASE("JSONWriter: 100,000 random float32 values round-trip exactly")
		{
			constexpr size_t ValueCount = 100000;

			// The extremes first: zeros, subnormal and normal limits, the double-rounding magnitude
			for (const uint32_t bits : { 0x00000000u, 0x80000000u, 0x00000001u, 0x80000001u, 0x007FFFFFu, 0x00800000u,
					 0x7F7FFFFFu, 0xFF7FFFFFu, 0x15AE43FDu, 0x95AE43FDu, 0x3DCCCCCDu, 0x4B800001u })
			{
				const float value = std::bit_cast<float>(bits);
				CAPTURE(bits);
				// RoundTripThroughText stops the case when the text does not read back, so it runs as a statement
				const float roundTripped = RoundTripThroughText(value);
				CHECK(std::bit_cast<uint32_t>(roundTripped) == GetExpectedBits(value));
			}

			// Random bit patterns cover every exponent, subnormals included; non-finite patterns are skipped
			Random random(TestSeed);
			size_t checked = 0;
			size_t subnormals = 0;
			size_t mismatches = 0;
			while (checked < ValueCount)
			{
				const auto bits = static_cast<uint32_t>(random.NextUInt64() >> 32u);
				const float value = std::bit_cast<float>(bits);
				if (!std::isfinite(value))
					continue;
				++checked;
				if (std::fpclassify(value) == FP_SUBNORMAL)
					++subnormals;
				if (std::bit_cast<uint32_t>(RoundTripThroughText(value)) != GetExpectedBits(value))
				{
					++mismatches;
					FAIL_CHECK(fmt::format("0x{:08X} does not round-trip", bits));
				}
			}
			CHECK(mismatches == 0);
			CHECK(subnormals > 0);
		}

		TEST_CASE("JSONWriter: a rewrite keeps the text of every number")
		{
			// Core.md §4 invariant 2, WriteJSON(ParseJSON(WriteJSON(x))) = WriteJSON(x), for every number without
			// exception; the text of a float32 value also reads back as the same float32 (-0 as +0) and that of any
			// other double as the same double. From 1e7 up to 1e16 a float32 is written as its shortest digits followed
			// by zeros (Core/JSONWriter.h), which ParseJSON reads as an integer that the writer copies and a Float
			// field reads as the same float32 again. fmt's exponent form of the float, 1.2345679e+08 for 123456792f,
			// would read back as the double 123456790, which is no float32 value, so the next write would give
			// 123456790.
			CHECK(WriteCompact(JSON(123456792.0)) == "123456790");
			CHECK(Reread("123456790").Text == "123456790");
			CHECK(static_cast<float>(Reread("123456790").Value) == 123456792.0f);
			CHECK(WriteCompact(JSON(123456790.0)) == "123456790");
			CHECK(WriteCompact(JSON(10000001024.0)) == "10000001000");
			CHECK(Reread("10000001000").Text == "10000001000");
			CHECK(static_cast<float>(Reread("10000001000").Value) == 10000001024.0f);

			// Finite random bit patterns, random values of both signs from 1e7 up to 1e16 and the five float32 values
			// around each power of ten from 1e7 to 1e16 with both signs (the patterns of OnyxJSON.py's rewrite case)
			constexpr size_t ValueCount = 100000;
			constexpr uint32_t SignBit = 0x80000000u;
			constexpr std::array<float, 10> PowersOfTen = { 1e7f, 1e8f, 1e9f, 1e10f, 1e11f, 1e12f, 1e13f, 1e14f, 1e15f,
				1e16f };
			Random random(TestSeed);
			std::vector<uint32_t> patterns;
			while (patterns.size() < ValueCount)
			{
				const auto bits = static_cast<uint32_t>(random.NextUInt64() >> 32u);
				if (std::isfinite(std::bit_cast<float>(bits)))
					patterns.push_back(bits);
			}
			for (size_t index = 0; index < ValueCount; ++index)
			{
				const auto bits = static_cast<uint32_t>(random.Integer(Float32Bits1e7, Float32Bits1e16 - 1));
				patterns.push_back(index % 2 == 0 ? bits : bits | SignBit);
			}
			for (const float power : PowersOfTen)
			{
				const auto center = std::bit_cast<uint32_t>(power);
				for (uint32_t bits = center - 2; bits <= center + 2; ++bits)
				{
					patterns.push_back(bits);
					patterns.push_back(bits | SignBit);
				}
			}

			JSON document = JSON::array();
			size_t failures = 0;
			for (const uint32_t bits : patterns)
			{
				const float value = std::bit_cast<float>(bits);
				document.push_back(static_cast<double>(value));
				const std::string text = WriteCompact(document.back());
				const RereadNumber reread = Reread(text);
				const auto readBits = std::bit_cast<uint32_t>(static_cast<float>(reread.Value));
				if ((reread.Text != text || readBits != GetExpectedBits(value)) && ++failures <= 10)
				{
					FAIL_CHECK(
						fmt::format("0x{:08X} is written as {}, which reads back as 0x{:08X} and is written as {}",
							bits, text, readBits, reread.Text));
				}
			}
			CHECK(failures == 0);

			// Doubles that are no float32 values: random bit patterns, then random magnitudes of both signs from 1e7 up
			// to 1e16, where the double form is fixed notation, and their integer parts
			Random doubles(TestSeed + 1);
			std::vector<double> doubleValues;
			while (doubleValues.size() < ValueCount)
			{
				const double value = std::bit_cast<double>(doubles.NextUInt64());
				if (std::isfinite(value) && !IsFloat32(value))
					doubleValues.push_back(value);
			}
			for (size_t index = 0; index < ValueCount / 10; ++index)
			{
				const double value = std::pow(10.0, doubles.Range(7.0, 16.0));
				for (const double candidate : { value, -value, std::trunc(value), -std::trunc(value) })
				{
					if (!IsFloat32(candidate))
						doubleValues.push_back(candidate);
				}
			}

			size_t doubleFailures = 0;
			for (const double value : doubleValues)
			{
				document.push_back(value);
				const std::string text = WriteCompact(document.back());
				const RereadNumber reread = Reread(text);
				const bool isSameValue = std::bit_cast<uint64_t>(reread.Value) == std::bit_cast<uint64_t>(value);
				if ((reread.Text != text || !isSameValue) && ++doubleFailures <= 10)
				{
					FAIL_CHECK(fmt::format("{} is written as {}, which reads back as {} and is written as {}", value,
						text, reread.Value, reread.Text));
				}
			}
			CHECK(doubleFailures == 0);

			// All of them in one document in the canonical layout. A bool keeps doctest from printing megabytes.
			const std::string canonical = WriteCanonical(document);
			Result<JSON> parsed = ParseJSON(canonical);
			REQUIRE_MESSAGE(parsed.IsOk(), parsed.GetError().ToString());
			const bool isUnchanged = WriteCanonical(parsed.GetValue()) == canonical;
			CHECK(isUnchanged);
		}

		TEST_CASE("JSONWriter: Canonical.json and its compact form match byte for byte")
		{
			// Both fixtures were written by Scripts/OnyxJSON.py (dumps and dumps_compact plus a final LF), so the C++
			// writer reproduces the Python tools' bytes (Arch §8.2)
			const std::string_view canonicalPath = "Tests/Data/Core/Canonical.json";
			const std::string_view compactPath = "Tests/Data/Core/CanonicalCompact.json";
			Result<std::string> canonical = Testing::ReadFixtureFile(canonicalPath);
			REQUIRE_MESSAGE(canonical.IsOk(), canonical.GetError().ToString());
			Result<std::string> compact = Testing::ReadFixtureFile(compactPath);
			REQUIRE_MESSAGE(compact.IsOk(), compact.GetError().ToString());
			REQUIRE(compact.GetValue().ends_with('\n'));
			const std::string compactLine = compact.GetValue().substr(0, compact.GetValue().size() - 1);

			JSONParseOptions options;
			options.SourceName = canonicalPath;
			Result<JSON> parsed = ParseJSON(canonical.GetValue(), options);
			REQUIRE_MESSAGE(parsed.IsOk(), parsed.GetError().ToString());
			CHECK(WriteCanonical(parsed.GetValue()) == canonical.GetValue());
			CHECK(WriteCompact(parsed.GetValue()) == compactLine);

			// The compact text parses to the same value; writing a written text again changes nothing
			Result<JSON> parsedCompact = ParseJSON(compactLine);
			REQUIRE_MESSAGE(parsedCompact.IsOk(), parsedCompact.GetError().ToString());
			CHECK(parsedCompact.GetValue() == parsed.GetValue());
			CHECK(WriteCanonical(parsedCompact.GetValue()) == canonical.GetValue());

			// ParseJSON reads a number without a fraction or exponent as an integer, which the writer copies, so the
			// texts of float32 values from 1e7 up to 1e16 (10000000, 123456790) reach the number formatter only as the
			// values that the Python tools wrote: the members of /Floats/Float32 as float32 values, as a Float field
			// reads them, and those of /Floats/Double as doubles. Written from those values the document keeps its
			// bytes, so the fixtures cover both notations of both number forms.
			JSON typed = parsed.GetValue();
			REQUIRE(typed.contains("Floats"));
			JSON& floats = typed["Floats"];
			REQUIRE(floats.contains("Float32"));
			REQUIRE(floats.contains("Double"));
			for (JSON& number : floats["Float32"])
			{
				REQUIRE(number.is_number());
				number = JSON(static_cast<double>(static_cast<float>(number.get<double>())));
			}
			for (JSON& number : floats["Double"])
			{
				REQUIRE(number.is_number());
				number = JSON(number.get<double>());
			}
			CHECK(WriteCanonical(typed) == canonical.GetValue());
			CHECK(WriteCompact(typed) == compactLine);
		}

		TEST_CASE("JSONWriter: NaN, Inf and invalid UTF-8 fail with pointers")
		{
			const double nan = std::numeric_limits<double>::quiet_NaN();
			const double infinity = std::numeric_limits<double>::infinity();

			JSON value = JSON::object();
			value["A"] = JSON::array({ 1, nan });
			CheckWriteError(value, "/A/1", "NaN");

			value = JSON::object();
			value["B"]["C"] = infinity;
			value["B"]["D"] = 1; // Written after C: the first failure in key order wins
			CheckWriteError(value, "/B/C", "Infinity");

			value = JSON::array({ JSON::object(), JSON::array({ JSON::object({ { "x/y", -infinity } }) }) });
			CheckWriteError(value, "/1/0/x~1y", "-Infinity");
			CheckWriteError(JSON(nan), "", "the root");

			// Ill-formed UTF-8: a truncated sequence, an overlong form, an encoded surrogate, a stray continuation
			for (const std::string_view bytes : { std::string_view("\xC3"), std::string_view("\xC0\x80"),
					 std::string_view("\xED\xA0\x80"), std::string_view("ok\x80") })
			{
				value = JSON::object();
				value["List"] = JSON::array({ "fine", std::string(bytes) });
				CheckWriteError(value, "/List/1", "not valid UTF-8");
			}

			// A key with ill-formed UTF-8 points at its object, so the pointer itself stays valid UTF-8
			value = JSON::object();
			value["Outer"][std::string("bad\xFF")] = 1;
			CheckWriteError(value, "/Outer", "not valid UTF-8");

			// Binary values have no JSON text
			value = JSON::object();
			value["Data"] = JSON::binary({ 1, 2, 3 });
			CheckWriteError(value, "/Data", "binary");
		}

		TEST_CASE("JSONWriter: nesting deeper than the stack would allow writes iteratively")
		{
			// 100,000 levels would overflow a recursive writer's stack; the canonical form indents every level, so its
			// size grows with the square of the depth and a shallower value checks the indentation
			const auto makeNested = [](size_t depth) {
				JSON value = JSON::array();
				for (size_t level = 1; level < depth; ++level)
					value = JSON::array({ std::move(value) });
				return value;
			};
			constexpr size_t Depth = 100000;
			const std::string compact = WriteCompact(makeNested(Depth));
			CHECK(compact == std::string(Depth, '[') + std::string(Depth, ']'));

			constexpr size_t CanonicalDepth = 300;
			const std::string canonical = WriteCanonical(makeNested(CanonicalDepth));
			std::string expected;
			for (size_t level = 0; level < CanonicalDepth - 1; ++level)
				expected += std::string(level, '\t') + "[\n";
			expected += std::string(CanonicalDepth - 1, '\t') + "[]\n";
			for (size_t level = CanonicalDepth - 1; level > 0; --level)
				expected += std::string(level - 1, '\t') + "]\n";
			CHECK(canonical == expected);
		}
	}

	// Sweep: every finite float32 round-trips (Core.md §2.5, §9; label fuzz, registered in Tests.cmake). Writes every
	// finite float32 bit pattern with the writer's number formatter and reads it back with strtod, which gives the
	// double that ParseJSON's integer or floating-point reading gives, then casts to float: the bits must match (-0
	// reads as +0). Optional arguments limit the sweep to the hex bit patterns <first> <last> (inclusive) for manual
	// runs.
	OX_TEST_HELPER(Float32Sweep)
	{
		uint32_t first = 0;
		uint32_t last = std::numeric_limits<uint32_t>::max();
		if (!arguments.empty())
		{
			const std::optional<uint32_t> firstArgument = ParseHex32(arguments[0]);
			const std::optional<uint32_t> lastArgument =
				arguments.size() == 2 ? ParseHex32(arguments[1]) : std::optional<uint32_t>();
			if (arguments.size() != 2 || !firstArgument || !lastArgument || *firstArgument > *lastArgument)
			{
				std::fputs(
					"Usage: --onyx-helper Float32Sweep [<first> <last>] (hex bit patterns, inclusive)\n", stderr);
				return Testing::HelperUsageExitCode;
			}
			first = *firstArgument;
			last = *lastArgument;
		}

		constexpr uint64_t MaxReportedFailures = 10;
		std::string text;
		uint64_t checked = 0;
		uint64_t failures = 0;
		for (uint64_t bits = first; bits <= last; ++bits)
		{
			const float value = std::bit_cast<float>(static_cast<uint32_t>(bits));
			if (!std::isfinite(value))
				continue;
			++checked;
			text.clear();
			if (!Utils::AppendJSONNumber(text, static_cast<double>(value)))
			{
				++failures;
				Testing::Detail::ReportFailure(fmt::format("0x{:08X} has no JSON text", bits));
				continue;
			}
			char* end = nullptr;
			const double parsed = std::strtod(text.c_str(), &end);
			const bool isWhole = end == text.c_str() + text.size();
			if (!isWhole || std::bit_cast<uint32_t>(static_cast<float>(parsed)) != GetExpectedBits(value))
			{
				if (++failures <= MaxReportedFailures)
				{
					Testing::Detail::ReportFailure(fmt::format(
						"0x{:08X} is written as {}, which reads back as {}", bits, text, static_cast<float>(parsed)));
				}
			}
		}
		fmt::print(stderr, "Float32Sweep: {} finite float32 values from 0x{:08X} to 0x{:08X}, {} failures\n", checked,
			first, last, failures);
		return failures == 0 ? 0 : 1;
	}

}
