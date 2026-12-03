#pragma once

#include "Onyx/Core/Base.h"

#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

// The exact piecewise sRGB transfer functions of IEC 61966-2-1, in float (Core.md §2.7): one implementation for the
// Renderer, glTF import and tests (D15: authored colors are sRGB; the Renderer linearizes them once). Values in [0, 1];
// other finite values follow the same piecewise formula. Pure and thread-safe.
namespace Onyx {

	// The EOTF: value <= 0.04045 ? value / 12.92 : ((value + 0.055) / 1.055)^2.4
	float SRGBToLinear(float value);
	// The OETF: value <= 0.0031308 ? value × 12.92 : 1.055 × value^(1 / 2.4) - 0.055
	float LinearToSRGB(float value);

	// Per channel
	glm::vec3 SRGBToLinear(const glm::vec3& color);
	// R, G and B per channel; alpha is linear and passes through untouched
	glm::vec4 SRGBToLinear(const glm::vec4& color);
	// Per channel
	glm::vec3 LinearToSRGB(const glm::vec3& color);
	// R, G and B per channel; alpha passes through untouched
	glm::vec4 LinearToSRGB(const glm::vec4& color);

}
