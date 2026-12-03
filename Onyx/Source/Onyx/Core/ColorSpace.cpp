#include "oxpch.h"

#include "Onyx/Core/ColorSpace.h"

#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <cmath>

namespace Onyx {

	// Both functions evaluate the IEC 61966-2-1 formulas in double and round once to float: a float evaluation rounds
	// the base of the power, and the power multiplies that relative error by up to 2.4, more than the 1 ulp that the
	// tests allow against the double-precision references (Core.md §9).

	float SRGBToLinear(float value)
	{
		const double encoded = value;
		if (encoded <= 0.04045)
			return static_cast<float>(encoded / 12.92);
		return static_cast<float>(std::pow((encoded + 0.055) / 1.055, 2.4));
	}

	float LinearToSRGB(float value)
	{
		const double linear = value;
		if (linear <= 0.0031308)
			return static_cast<float>(linear * 12.92);
		return static_cast<float>(1.055 * std::pow(linear, 1.0 / 2.4) - 0.055);
	}

	glm::vec3 SRGBToLinear(const glm::vec3& color)
	{
		return { SRGBToLinear(color.r), SRGBToLinear(color.g), SRGBToLinear(color.b) };
	}

	glm::vec4 SRGBToLinear(const glm::vec4& color)
	{
		return { SRGBToLinear(color.r), SRGBToLinear(color.g), SRGBToLinear(color.b), color.a };
	}

	glm::vec3 LinearToSRGB(const glm::vec3& color)
	{
		return { LinearToSRGB(color.r), LinearToSRGB(color.g), LinearToSRGB(color.b) };
	}

	glm::vec4 LinearToSRGB(const glm::vec4& color)
	{
		return { LinearToSRGB(color.r), LinearToSRGB(color.g), LinearToSRGB(color.b), color.a };
	}

}
