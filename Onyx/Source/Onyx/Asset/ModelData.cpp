#include "oxpch.h"

#include "Onyx/Asset/ModelData.h"

#include <span>
#include <string_view>

// WP 3.0's stub definition (Arch D109): the engine and the test executables link before WP 3.1 replaces this file.
// The enumerator name list is empty.
namespace Onyx {

	template<>
	std::span<const std::string_view> GetEnumNames<ModelLightType>()
	{
		return {};
	}

}
