#include "oxpch.h"

#include "OnyxTools/Import/Internal/GltfLightBuilder.h"

#include "Onyx/Asset/CookedFormats.h"
#include "Onyx/Asset/ModelData.h"
#include "Onyx/Core/Assert.h"
#include "Onyx/Core/ColorSpace.h"
#include "Onyx/Core/JSON.h"
#include "Onyx/Core/Log.h"

#include <cgltf.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Onyx::Utils {

	namespace {

		constexpr double DegreesPerRadian = 180.0 / std::numbers::pi;
		// Arch §10.3: DirectionalLight's lux and the PointLight and SpotLight candela ranges
		constexpr double MaxIlluminance = 1.0e6;
		constexpr double MaxLuminousIntensity = 1.0e7;
		// The illuminance below which a light without a range no longer reaches (§3.2)
		constexpr double RangeIlluminance = 0.01;
		constexpr double MinDefaultRange = 0.1;

		// value × scale as a float when that product is positive and finite as a float
		std::optional<float> ScaleRange(float value, float scale)
		{
			const double product = static_cast<double>(value) * scale;
			if (!(product > 0.0) || product > static_cast<double>(std::numeric_limits<float>::max()))
				return std::nullopt;
			const auto range = static_cast<float>(product);
			if (!(range > 0.0f))
				return std::nullopt;
			return range;
		}

	}

	Result<std::vector<bool>> FindGltfLightRanges(const cgltf_data& data, std::string_view sourcePath)
	{
		std::vector<bool> isPresent(data.lights_count, false);
		if (data.json == nullptr)
			return isPresent;

		// cgltf's tokenizer ends the text at its first NUL byte, and FindGltfDependencies reads the same text
		std::string_view text(data.json, data.json_size);
		text = text.substr(0, text.find('\0'));
		const Result<JSON> document =
			ParseJSON(text, JSONParseOptions{ .SourceName = std::string(sourcePath), .MaxBytes = MaxSourceFileSize });
		if (!document.IsOk())
			return document.GetError();

		const JSON& root = document.GetValue();
		const auto extensions = root.find("extensions");
		if (extensions == root.end())
			return isPresent;
		const auto punctual = extensions->find("KHR_lights_punctual");
		if (punctual == extensions->end())
			return isPresent;
		const auto lights = punctual->find("lights");
		if (lights == punctual->end() || !lights->is_array())
			return isPresent;
		for (size_t index = 0; index < std::min(isPresent.size(), lights->size()); ++index)
		{
			const JSON& light = (*lights)[index];
			isPresent[index] = light.is_object() && light.contains("range");
		}
		return isPresent;
	}

	std::optional<ModelLight> BuildGltfLight(
		const cgltf_data& data, size_t index, bool isRangePresent, float scale, const GltfWarnings& warnings)
	{
		OX_CORE_ASSERT(index < data.lights_count, "Light {} does not exist ({} lights)", index, data.lights_count);
		const cgltf_light& light = data.lights[index];
		const std::string pointer = AppendJSONPointer("/extensions/KHR_lights_punctual/lights", index);

		ModelLight result;
		double maxIntensity = MaxLuminousIntensity;
		std::string_view intensityField = "The luminous intensity in candela (intensity)";
		switch (light.type)
		{
			case cgltf_light_type_directional:
				result.Type = ModelLightType::Directional;
				maxIntensity = MaxIlluminance;
				intensityField = "The illuminance in lux (intensity)";
				break;
			case cgltf_light_type_point:
				result.Type = ModelLightType::Point;
				break;
			case cgltf_light_type_spot:
				result.Type = ModelLightType::Spot;
				break;
			case cgltf_light_type_invalid:
			case cgltf_light_type_max_enum:
				warnings.Warn(AppendJSONPointer(pointer, "type"),
					fmt::format("light {} has no type that KHR_lights_punctual defines ('directional', 'point' or "
								"'spot'), so the nodes that use it carry no light",
						index));
				return std::nullopt;
		}

		// The linear color, clamped, becomes sRGB-encoded floats (exact OETF)
		std::array<float, 3> color = { light.color[0], light.color[1], light.color[2] };
		warnings.ClampChannels(color, 1.0f, AppendJSONPointer(pointer, "color"), "The light color (color)");
		result.Color = { LinearToSRGB(color[0]), LinearToSRGB(color[1]), LinearToSRGB(color[2]) };
		result.Intensity = static_cast<float>(warnings.Clamp(
			light.intensity, 0.0, maxIntensity, 1.0, AppendJSONPointer(pointer, "intensity"), intensityField));

		// Where the illuminance falls below 0.01 lx, unless a valid range is given
		const double defaultRange =
			std::max(std::sqrt(static_cast<double>(result.Intensity) / RangeIlluminance), MinDefaultRange);
		result.Range = static_cast<float>(defaultRange);
		if (isRangePresent)
		{
			if (const std::optional<float> range = ScaleRange(light.range, scale))
				result.Range = *range;
			else
			{
				warnings.Warn(AppendJSONPointer(pointer, "range"),
					fmt::format("the range {} m times the Scale of {} is no positive float, so the light takes the "
								"default range max(sqrt(intensity / 0.01 lx), 0.1 m) = {} m",
						light.range, scale, result.Range));
			}
		}

		if (result.Type == ModelLightType::Spot)
		{
			const std::string spotPointer = AppendJSONPointer(pointer, "spot");
			result.OuterConeAngle = static_cast<float>(warnings.Clamp(light.spot_outer_cone_angle * DegreesPerRadian,
				1.0, 89.0, 45.0, AppendJSONPointer(spotPointer, "outerConeAngle"),
				"The outer cone angle in degrees (outerConeAngle)"));
			result.InnerConeAngle = static_cast<float>(warnings.Clamp(light.spot_inner_cone_angle * DegreesPerRadian,
				0.0, static_cast<double>(result.OuterConeAngle) - 1.0, 0.0,
				AppendJSONPointer(spotPointer, "innerConeAngle"), "The inner cone angle in degrees (innerConeAngle)"));
		}
		return result;
	}

}
