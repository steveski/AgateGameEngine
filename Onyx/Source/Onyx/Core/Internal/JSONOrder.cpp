#include "oxpch.h"

#include "Onyx/Core/Internal/JSONOrder.h"

#include "Onyx/Core/Assert.h"

#include <algorithm>
#include <cmath>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <type_traits>

namespace Onyx::Utils {

	namespace {

		// CompareObjects walks two objects side by side, so both must yield their members in one order: nlohmann's
		// objects are std::map ordered by std::less<>, ascending key bytes, which CompareStrings orders too
		static_assert(std::is_same_v<JSON::object_t, std::map<std::string, JSON, std::less<>>>,
			"CompareJSON needs JSON objects that keep their members in ascending key order");

		// 2^63 and 2^64, the ends of the int64 and uint64 ranges; doubles represent both exactly
		constexpr double TwoToThe63 = 9223372036854775808.0;
		constexpr double TwoToThe64 = 18446744073709551616.0;

		// The place of a type in the order of CompareJSON; the three number types share one place
		int GetTypeRank(JSON::value_t type)
		{
			switch (type)
			{
				case JSON::value_t::null:
					return 0;
				case JSON::value_t::boolean:
					return 1;
				case JSON::value_t::number_integer:
				case JSON::value_t::number_unsigned:
				case JSON::value_t::number_float:
					return 2;
				case JSON::value_t::string:
					return 3;
				case JSON::value_t::array:
					return 4;
				case JSON::value_t::object:
					return 5;
				case JSON::value_t::binary:
					return 6;
				case JSON::value_t::discarded:
					return 7;
			}
			OX_CORE_ASSERT(false, "CompareJSON has no rank for the JSON type {}", static_cast<int>(type));
			return 7;
		}

		// Orders false before true. It compares with == alone: MSVC's level-1 warning C4804 ("unsafe use of type
		// 'bool'") can report <, > or <=> on bool, and Onyx builds treat warnings as errors.
		std::weak_ordering CompareBooleans(bool left, bool right)
		{
			if (left == right)
				return std::weak_ordering::equivalent;
			return left ? std::weak_ordering::greater : std::weak_ordering::less;
		}

		// NaN is equivalent to NaN and follows every other number; -0 is equivalent to 0
		std::weak_ordering CompareFloats(double left, double right)
		{
			const bool isLeftNaN = std::isnan(left);
			const bool isRightNaN = std::isnan(right);
			if (isLeftNaN || isRightNaN)
				return CompareBooleans(isLeftNaN, isRightNaN);
			if (left < right)
				return std::weak_ordering::less;
			if (right < left)
				return std::weak_ordering::greater;
			return std::weak_ordering::equivalent;
		}

		std::weak_ordering CompareSignedWithUnsigned(int64_t left, uint64_t right)
		{
			if (left < 0)
				return std::weak_ordering::less;
			return static_cast<uint64_t>(left) <=> right;
		}

		// Exact: the integral part of right is compared as an integer, so no integer is rounded to a double
		std::weak_ordering CompareSignedWithFloat(int64_t left, double right)
		{
			if (std::isnan(right) || right >= TwoToThe63)
				return std::weak_ordering::less;
			if (right < -TwoToThe63)
				return std::weak_ordering::greater;
			// -2^63 <= right < 2^63, so its integral part converts to int64 exactly
			const double integralPart = std::trunc(right);
			if (const std::weak_ordering ordering = left <=> static_cast<int64_t>(integralPart); ordering != 0)
				return ordering;
			return CompareFloats(integralPart, right);
		}

		// Exact, as CompareSignedWithFloat
		std::weak_ordering CompareUnsignedWithFloat(uint64_t left, double right)
		{
			if (std::isnan(right) || right >= TwoToThe64)
				return std::weak_ordering::less;
			if (right < 0.0)
				return std::weak_ordering::greater;
			// 0 <= right < 2^64 (-0 included), so its integral part converts to uint64 exactly
			const double integralPart = std::trunc(right);
			if (const std::weak_ordering ordering = left <=> static_cast<uint64_t>(integralPart); ordering != 0)
				return ordering;
			return CompareFloats(integralPart, right);
		}

		// Two numbers of any of the three representations, by their exact values
		std::weak_ordering CompareNumbers(const JSON& left, const JSON& right)
		{
			switch (left.type())
			{
				case JSON::value_t::number_integer:
				{
					const auto value = left.get<int64_t>();
					switch (right.type())
					{
						case JSON::value_t::number_integer:
							return value <=> right.get<int64_t>();
						case JSON::value_t::number_unsigned:
							return CompareSignedWithUnsigned(value, right.get<uint64_t>());
						default:
							return CompareSignedWithFloat(value, right.get<double>());
					}
				}
				case JSON::value_t::number_unsigned:
				{
					const auto value = left.get<uint64_t>();
					switch (right.type())
					{
						case JSON::value_t::number_integer:
							return 0 <=> CompareSignedWithUnsigned(right.get<int64_t>(), value);
						case JSON::value_t::number_unsigned:
							return value <=> right.get<uint64_t>();
						default:
							return CompareUnsignedWithFloat(value, right.get<double>());
					}
				}
				default:
				{
					const auto value = left.get<double>();
					switch (right.type())
					{
						case JSON::value_t::number_integer:
							return 0 <=> CompareSignedWithFloat(right.get<int64_t>(), value);
						case JSON::value_t::number_unsigned:
							return 0 <=> CompareUnsignedWithFloat(right.get<uint64_t>(), value);
						default:
							return CompareFloats(value, right.get<double>());
					}
				}
			}
		}

		// Byte order: char_traits<char> compares chars as unsigned char everywhere, which is code point order for UTF-8
		std::weak_ordering CompareStrings(const std::string& left, const std::string& right)
		{
			return left.compare(right) <=> 0;
		}

		std::weak_ordering CompareArrays(const JSON::array_t& left, const JSON::array_t& right)
		{
			const size_t count = std::min(left.size(), right.size());
			for (size_t index = 0; index < count; ++index)
			{
				if (const std::weak_ordering ordering = CompareJSON(left[index], right[index]); ordering != 0)
					return ordering;
			}
			return left.size() <=> right.size();
		}

		// Both objects yield their members in ascending key order (the static_assert above)
		std::weak_ordering CompareObjects(const JSON::object_t& left, const JSON::object_t& right)
		{
			auto rightMember = right.begin();
			for (auto leftMember = left.begin(); leftMember != left.end() && rightMember != right.end();
				++leftMember, ++rightMember)
			{
				if (const std::weak_ordering ordering = CompareStrings(leftMember->first, rightMember->first);
					ordering != 0)
					return ordering;
				if (const std::weak_ordering ordering = CompareJSON(leftMember->second, rightMember->second);
					ordering != 0)
					return ordering;
			}
			return left.size() <=> right.size();
		}

		// Bytes, then size, then subtype: equivalent exactly when nlohmann's == calls the two equal
		std::weak_ordering CompareBinaries(const JSON::binary_t& left, const JSON::binary_t& right)
		{
			const size_t count = std::min(left.size(), right.size());
			for (size_t index = 0; index < count; ++index)
			{
				if (const std::weak_ordering ordering = left[index] <=> right[index]; ordering != 0)
					return ordering;
			}
			if (const std::weak_ordering ordering = left.size() <=> right.size(); ordering != 0)
				return ordering;
			if (left.has_subtype() != right.has_subtype())
				return left.has_subtype() ? std::weak_ordering::greater : std::weak_ordering::less;
			return left.has_subtype() ? left.subtype() <=> right.subtype() : std::weak_ordering::equivalent;
		}

	}

	std::weak_ordering CompareJSON(const JSON& left, const JSON& right)
	{
		if (const std::weak_ordering ordering = GetTypeRank(left.type()) <=> GetTypeRank(right.type()); ordering != 0)
			return ordering;
		switch (left.type())
		{
			case JSON::value_t::boolean:
				return CompareBooleans(left.get<bool>(), right.get<bool>());
			case JSON::value_t::number_integer:
			case JSON::value_t::number_unsigned:
			case JSON::value_t::number_float:
				return CompareNumbers(left, right);
			case JSON::value_t::string:
				return CompareStrings(left.get_ref<const JSON::string_t&>(), right.get_ref<const JSON::string_t&>());
			case JSON::value_t::array:
				return CompareArrays(left.get_ref<const JSON::array_t&>(), right.get_ref<const JSON::array_t&>());
			case JSON::value_t::object:
				return CompareObjects(left.get_ref<const JSON::object_t&>(), right.get_ref<const JSON::object_t&>());
			case JSON::value_t::binary:
				return CompareBinaries(left.get_binary(), right.get_binary());
			case JSON::value_t::null:
			case JSON::value_t::discarded:
				break;
		}
		return std::weak_ordering::equivalent;
	}

}
