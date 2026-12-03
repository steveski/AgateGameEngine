#include "oxpch.h"

#include "Onyx/Core/Internal/JSONNumber.h"

#include "Onyx/Core/Assert.h"

#include <spdlog/fmt/fmt.h>

#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <optional>
#include <string>

namespace Onyx::Utils {

	namespace {

		// The largest decimal exponent that fmt's "{}" writes in fixed notation for a double; for a float it is 6
		// (fmt's exp_upper is min(16, digits10 + 1)), and the canonical text gives both forms a double's notation
		constexpr int MaxFixedNotationExponent = 15;

		// Appends fmt's shortest float32 digits ("{}" of the float) in the notation of a double. fmt writes a float
		// with a decimal exponent from 7 to 15 in exponent form ("1.2345679e+08"); every float32 of that magnitude is
		// an integer, so its fixed notation is its digits followed by zeros ("123456790") and never has a fraction.
		void AppendFloat32(std::string& text, float value)
		{
			const size_t start = text.size();
			fmt::format_to(std::back_inserter(text), "{}", value);

			// The exponent form is "[-]<digit>[.<digits>]e<sign><two or more digits>"
			const size_t exponentAt = text.find('e', start);
			if (exponentAt == std::string::npos || text[exponentAt + 1] != '+')
				return;
			int exponent = 0;
			for (size_t at = exponentAt + 2; at < text.size(); ++at)
				exponent = exponent * 10 + (text[at] - '0');
			if (exponent > MaxFixedNotationExponent)
				return;

			const size_t pointAt = text.find('.', start);
			const size_t fractionDigits = pointAt == std::string::npos ? 0 : exponentAt - pointAt - 1;
			OX_CORE_ASSERT(fractionDigits <= static_cast<size_t>(exponent),
				"The float32 text {} would keep a fraction in fixed notation", text.substr(start));
			text.resize(exponentAt);
			if (pointAt != std::string::npos)
				text.erase(pointAt, 1);
			text.append(static_cast<size_t>(exponent) - fractionDigits, '0');
		}

	}

	bool AppendJSONNumber(std::string& text, double value)
	{
		if (!std::isfinite(value))
			return false;
		if (value == 0.0)
		{
			text += '0'; // -0 too: nlohmann reads "-0" as the integer 0
			return true;
		}

		// A value outside the float range must not reach the cast, whose result would be undefined
		if (std::fabs(value) <= static_cast<double>(std::numeric_limits<float>::max()))
		{
			const float single = static_cast<float>(value);
			if (static_cast<double>(single) == value)
			{
				if ((std::bit_cast<uint32_t>(single) & 0x7FFFFFFFu) == DoubleRoundingFloat32Bits)
					fmt::format_to(std::back_inserter(text), "{:.9g}", single);
				else
					AppendFloat32(text, single);
				return true;
			}
		}
		fmt::format_to(std::back_inserter(text), "{}", value);
		return true;
	}

	bool IsWithinFloatBounds(double number, const FloatBounds& bounds)
	{
		if (!(number >= -FloatRangeLimit && number <= FloatRangeLimit))
			return false;
		// Every value involved lies within ±FloatRangeLimit, so each conversion rounds to a finite float32
		const auto value = static_cast<float>(number);
		const auto minimum = static_cast<float>(bounds.Minimum);
		const auto maximum = static_cast<float>(bounds.Maximum);
		const bool isAboveMinimum = bounds.MinimumExclusive ? value > minimum : value >= minimum;
		return isAboveMinimum && value <= maximum;
	}

	std::optional<double> GetIntegralJSONNumber(const JSON& value)
	{
		if (value.is_number_unsigned())
			return static_cast<double>(value.get<uint64_t>());
		if (value.is_number_integer())
			return static_cast<double>(value.get<int64_t>());
		if (value.is_number_float())
		{
			const double number = value.get<double>();
			if (std::isfinite(number) && std::trunc(number) == number)
				return number;
		}
		return std::nullopt;
	}

}
