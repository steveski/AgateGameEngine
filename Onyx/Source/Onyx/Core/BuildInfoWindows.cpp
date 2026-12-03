#include "oxpch.h"

#include "Onyx/Core/Internal/BuildInfoPlatform.h"

#include <string_view>

namespace Onyx::Detail {

	std::string_view GetBuildPlatform()
	{
		return "Windows";
	}

}
