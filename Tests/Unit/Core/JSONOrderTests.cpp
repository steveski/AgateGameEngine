#include "oxpch.h"

#include "Onyx/Core/Internal/JSONOrder.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/JSONWriter.h"
#include "Onyx/Core/Result.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>
#include <spdlog/fmt/fmt.h>

#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>
#include <version>

namespace Onyx {

	namespace {

		// json.hpp #undefs JSON_HAS_THREE_WAY_COMPARISON at its end; whether basic_json declares operator<=> shows it
		template<typename T>
		constexpr bool HasThreeWayComparisonMember = requires(const T& value) { value.operator<=>(value); };

		// What <=> gives for two values of T: nlohmann's own operator<=> gives std::partial_ordering, while the
		// built-in <=> of its implicit conversion to value_t, which compares types alone, gives std::strong_ordering
		template<typename T>
		std::string_view DescribeThreeWayComparison()
		{
			if constexpr (!std::three_way_comparable<T>)
				return "has no <=>";
			else if constexpr (std::is_same_v<decltype(std::declval<const T&>() <=> std::declval<const T&>()),
								   std::partial_ordering>)
				return "<=> is std::partial_ordering";
			else if constexpr (std::is_same_v<decltype(std::declval<const T&>() <=> std::declval<const T&>()),
								   std::strong_ordering>)
				return "<=> is std::strong_ordering";
			else
				return "<=> is another ordering";
		}

		// The standard library and the comparison that nlohmann chose with it, for the failure messages, as "libc++
		// 180100, no __cpp_lib_three_way_comparison, JSON_HAS_THREE_WAY_COMPARISON 0, JSON <=> is std::strong_ordering"
		std::string DescribeComparisonEnvironment()
		{
#if defined(_LIBCPP_VERSION)
			std::string text = fmt::format("libc++ {}", _LIBCPP_VERSION);
#elif defined(__GLIBCXX__)
			std::string text = fmt::format("libstdc++ {}", __GLIBCXX__);
#elif defined(_MSVC_STL_VERSION)
			std::string text = fmt::format("MSVC STL {}", _MSVC_STL_VERSION);
#else
			std::string text = "an unknown standard library";
#endif
#if defined(__cpp_lib_three_way_comparison)
			text += fmt::format(", __cpp_lib_three_way_comparison {}", __cpp_lib_three_way_comparison);
#else
			text += ", no __cpp_lib_three_way_comparison";
#endif
			text += fmt::format(", JSON_HAS_THREE_WAY_COMPARISON {}", HasThreeWayComparisonMember<JSON> ? 1 : 0);
			text += fmt::format(", JSON {}", DescribeThreeWayComparison<JSON>());
			return text;
		}

		// The value, or a JSON string with the error in angle brackets, which equals no value a test expects; it never
		// throws, so a CHECK may compare it
		JSON Parse(std::string_view text)
		{
			Result<JSON> parsed = ParseJSON(text);
			if (!parsed.IsOk())
				return JSON("<" + parsed.GetError().ToString() + ">");
			return std::move(parsed).GetValue();
		}

		// The exact text of value for the failure messages, which the canonical text is not (it writes 1 and 1.0 alike,
		// and a double that is exactly a float32 in float32 digits): compact JSON whose numbers name their
		// representation ("int64 -1", "uint64 18446744073709551615", "double 9007199254740992", "double nan"), binary
		// data as its bytes and subtype, a discarded value as "discarded", and null, booleans and strings as the
		// canonical writer writes them. It never throws, so an INFO may call it.
		std::string DescribeValue(const JSON& value)
		{
			switch (value.type())
			{
				case JSON::value_t::discarded:
					return "discarded";
				case JSON::value_t::number_integer:
					return fmt::format("int64 {}", value.get<int64_t>());
				case JSON::value_t::number_unsigned:
					return fmt::format("uint64 {}", value.get<uint64_t>());
				case JSON::value_t::number_float:
					return fmt::format("double {}", value.get<double>());
				case JSON::value_t::array:
				{
					std::string text = "[";
					for (const JSON& element : value.get_ref<const JSON::array_t&>())
					{
						if (text.size() > 1)
							text += ", ";
						text += DescribeValue(element);
					}
					return text + ']';
				}
				case JSON::value_t::object:
				{
					std::string text = "{";
					for (const auto& [key, member] : value.get_ref<const JSON::object_t&>())
					{
						if (text.size() > 1)
							text += ", ";
						text += DescribeValue(JSON(key)) + ": " + DescribeValue(member);
					}
					return text + '}';
				}
				case JSON::value_t::binary:
				{
					const JSON::binary_t& binary = value.get_binary();
					std::string text = "binary [";
					for (size_t index = 0; index < binary.size(); ++index)
						text += fmt::format("{}{}", index == 0 ? "" : ", ", binary[index]);
					text += ']';
					if (binary.has_subtype())
						text += fmt::format(" subtype {}", binary.subtype());
					return text;
				}
				default:
				{
					Result<std::string> text = WriteJSONCompact(value);
					if (!text.IsOk())
						return "<" + text.GetError().ToString() + ">";
					return std::move(text).GetValue();
				}
			}
		}

		std::string DescribeOrdering(std::weak_ordering ordering)
		{
			if (ordering < 0)
				return "less";
			if (ordering > 0)
				return "greater";
			return "equivalent";
		}

		// CompareJSON orders left against right as expected, and right against left the other way
		void CheckOrder(const JSON& left, const JSON& right, std::weak_ordering expected)
		{
			INFO(DescribeValue(left), " against ", DescribeValue(right));
			CHECK(DescribeOrdering(Utils::CompareJSON(left, right)) == DescribeOrdering(expected));
			CHECK(DescribeOrdering(Utils::CompareJSON(right, left)) == DescribeOrdering(0 <=> expected));
		}

	}

	TEST_SUITE("Core")
	{
		TEST_CASE("CompareJSON: arrays and objects whose elements differ only in value are ordered by those values")
		{
			// nlohmann's own < compares these by the types of their elements alone where JSON_HAS_THREE_WAY_COMPARISON
			// is 0, as with the libc++ of Xcode 16.0
			INFO(DescribeComparisonEnvironment());
			CheckOrder(Parse("[0, 0, 0]"), Parse("[0, 90, 0]"), std::weak_ordering::less);
			CheckOrder(Parse(R"({"A": 1})"), Parse(R"({"A": 2})"), std::weak_ordering::less);
			CheckOrder(Parse(R"({"A": "x"})"), Parse(R"({"A": "y"})"), std::weak_ordering::less);
			CheckOrder(Parse("[[true]]"), Parse("[[false]]"), std::weak_ordering::greater);
			CheckOrder(Parse(R"({"Rotation": [0, 0, 0], "Scale": [1, 1, 1], "Translation": [1, 0, 0]})"),
				Parse(R"({"Rotation": [0, 90, 0], "Scale": [1, 1, 1], "Translation": [0, 0, 0]})"),
				std::weak_ordering::less);

			// Members compare key first, in key order, and a prefix precedes what extends it
			CheckOrder(Parse(R"({"A": 2})"), Parse(R"({"B": 1})"), std::weak_ordering::less);
			CheckOrder(Parse(R"({"A": 1})"), Parse(R"({"A": 1, "B": 0})"), std::weak_ordering::less);
			CheckOrder(Parse("[1, 2]"), Parse("[1, 2, 0]"), std::weak_ordering::less);
			CheckOrder(Parse(R"({"A": [1, {"B": null}]})"), Parse(R"({"A": [1.0, {"B": null}]})"),
				std::weak_ordering::equivalent);
		}

		TEST_CASE("CompareJSON: numbers compare by their exact values, whatever their representation")
		{
			INFO(DescribeComparisonEnvironment());
			// JSON Schema's equality: 1, 1u and 1.0 are one number, and -0 is 0
			CheckOrder(JSON(int64_t{ 1 }), JSON(uint64_t{ 1 }), std::weak_ordering::equivalent);
			CheckOrder(JSON(int64_t{ 1 }), JSON(1.0), std::weak_ordering::equivalent);
			CheckOrder(JSON(uint64_t{ 1 }), JSON(1.0), std::weak_ordering::equivalent);
			CheckOrder(JSON(-0.0), JSON(int64_t{ 0 }), std::weak_ordering::equivalent);
			CheckOrder(Parse("[2, 2, 2]"), Parse("[2.0, 2, 2]"), std::weak_ordering::equivalent);

			// No conversion loses a value, where nlohmann's mixed comparisons cast 2^64 - 1 to -1 and 2^53 + 1 to 2^53
			CheckOrder(JSON(std::numeric_limits<uint64_t>::max()), JSON(int64_t{ -1 }), std::weak_ordering::greater);
			CheckOrder(JSON(int64_t{ 9007199254740993 }), JSON(9007199254740992.0), std::weak_ordering::greater);
			CheckOrder(JSON(uint64_t{ 9007199254740993 }), JSON(9007199254740992.0), std::weak_ordering::greater);
			CheckOrder(
				JSON(std::numeric_limits<uint64_t>::max()), JSON(18446744073709551616.0), std::weak_ordering::less);
			CheckOrder(
				JSON(std::numeric_limits<int64_t>::max()), JSON(9223372036854775808.0), std::weak_ordering::less);
			CheckOrder(JSON(std::numeric_limits<int64_t>::min()), JSON(-9223372036854775808.0),
				std::weak_ordering::equivalent);
			CheckOrder(
				JSON(std::numeric_limits<int64_t>::min()), JSON(-9223372036854777856.0), std::weak_ordering::greater);

			// Fractions against integers on both sides of 0
			CheckOrder(JSON(int64_t{ 0 }), JSON(0.5), std::weak_ordering::less);
			CheckOrder(JSON(int64_t{ 0 }), JSON(-0.5), std::weak_ordering::greater);
			CheckOrder(JSON(int64_t{ -1 }), JSON(-1.5), std::weak_ordering::greater);
			CheckOrder(JSON(uint64_t{ 0 }), JSON(-0.5), std::weak_ordering::greater);
			CheckOrder(JSON(uint64_t{ 3 }), JSON(2.75), std::weak_ordering::greater);

			// Infinities and NaN, which only values built in memory hold: NaN equals NaN and follows every number
			const double infinity = std::numeric_limits<double>::infinity();
			const double nan = std::numeric_limits<double>::quiet_NaN();
			CheckOrder(JSON(infinity), JSON(std::numeric_limits<uint64_t>::max()), std::weak_ordering::greater);
			CheckOrder(JSON(-infinity), JSON(std::numeric_limits<int64_t>::min()), std::weak_ordering::less);
			CheckOrder(JSON(nan), JSON(nan), std::weak_ordering::equivalent);
			CheckOrder(JSON(nan), JSON(infinity), std::weak_ordering::greater);
			CheckOrder(JSON(nan), JSON(int64_t{ 0 }), std::weak_ordering::greater);
			CheckOrder(JSON(nan), JSON(uint64_t{ 0 }), std::weak_ordering::greater);
		}

		TEST_CASE("CompareJSON: types order null to discarded, and every pair of a sorted corpus agrees")
		{
			INFO(DescribeComparisonEnvironment());
			// Classes of equivalent values in ascending order: comparing every value with every other one against the
			// class order checks totality, antisymmetry and transitivity on these values
			const std::vector<std::vector<JSON>> classes = {
				{ JSON(nullptr) },
				{ JSON(false) },
				{ JSON(true) },
				{ JSON(-std::numeric_limits<double>::infinity()) },
				{ JSON(std::numeric_limits<int64_t>::min()), JSON(-9223372036854775808.0) },
				{ JSON(int64_t{ -1 }), JSON(-1.0) },
				{ JSON(-0.5) },
				{ JSON(int64_t{ 0 }), JSON(uint64_t{ 0 }), JSON(0.0), JSON(-0.0) },
				{ JSON(0.5) },
				{ JSON(9007199254740992.0), JSON(int64_t{ 9007199254740992 }), JSON(uint64_t{ 9007199254740992 }) },
				{ JSON(int64_t{ 9007199254740993 }), JSON(uint64_t{ 9007199254740993 }) },
				{ JSON(std::numeric_limits<uint64_t>::max()) },
				{ JSON(18446744073709551616.0) },
				{ JSON(std::numeric_limits<double>::infinity()) },
				{ JSON(std::numeric_limits<double>::quiet_NaN()) },
				{ JSON("") },
				{ JSON("A") },
				{ JSON("a") },
				// Bytes compare unsigned on every platform, so UTF-8 sorts by code point: ä after every ASCII letter
				{ JSON("\xC3\xA4") },
				{ JSON::array() },
				{ Parse("[0]"), Parse("[0.0]") },
				{ Parse("[0, 0]") },
				{ Parse("[1]") },
				{ JSON::object() },
				{ Parse(R"({"A": 0})"), Parse(R"({"A": -0.0})") },
				{ Parse(R"({"A": 0, "B": 0})") },
				{ Parse(R"({"A": 1})") },
				{ Parse(R"({"B": 0})") },
				{ JSON::binary({ 1 }) },
				{ JSON::binary({ 1 }, 0) },
				{ JSON::binary({ 1 }, 7) },
				{ JSON::binary({ 1, 0 }) },
				{ JSON::binary({ 2 }) },
				// What nlohmann's parse returns for invalid text (ParseJSON makes that a ParseError) follows every
				// other type, and two discarded values are equivalent, though nlohmann's == calls no two of them equal
				{ JSON(JSON::value_t::discarded) },
			};
			for (size_t leftClass = 0; leftClass < classes.size(); ++leftClass)
			{
				for (size_t rightClass = 0; rightClass < classes.size(); ++rightClass)
				{
					for (const JSON& left : classes[leftClass])
					{
						for (const JSON& right : classes[rightClass])
						{
							INFO("class ", leftClass, " against class ", rightClass, ": ", DescribeValue(left),
								" against ", DescribeValue(right));
							CHECK(DescribeOrdering(Utils::CompareJSON(left, right))
								== DescribeOrdering(leftClass <=> rightClass));
						}
					}
				}
			}
		}
	}

}
