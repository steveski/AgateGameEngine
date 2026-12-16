#include "oxpch.h"

#include "Onyx/Asset/ModelData.h"

#include <array>
#include <span>
#include <string_view>

namespace Onyx {

	template<>
	std::span<const std::string_view> GetEnumNames<ModelLightType>()
	{
		static constexpr std::array<std::string_view, 3> Names = { "Directional", "Point", "Spot" };
		return Names;
	}

}
