#include "oxpch.h"

#include "Onyx/Core/RenderTypes.h"

#include <doctest/doctest.h>

#include <span>
#include <string_view>
#include <vector>

namespace Onyx {

	namespace {

		template<typename E>
		std::vector<std::string_view> GetNames()
		{
			const std::span<const std::string_view> names = GetEnumNames<E>();
			return { names.begin(), names.end() };
		}

	}

	TEST_SUITE("Core")
	{
		TEST_CASE("RenderTypes: enumerator names equal the JSON names")
		{
			// Index = value; the names of Core.md §2.7, which components, settings and Lua use
			CHECK(GetNames<CameraProjection>() == std::vector<std::string_view>{ "Perspective", "Orthographic" });
			CHECK(GetNames<ExposureMode>() == std::vector<std::string_view>{ "Manual", "Automatic" });
			CHECK(GetNames<Tonemapper>() == std::vector<std::string_view>{ "None", "PBRNeutral", "AgX" });
			CHECK(GetNames<TextAlignment>() == std::vector<std::string_view>{ "Left", "Center", "Right" });
			CHECK(GetNames<QualityPreset>() == std::vector<std::string_view>{ "Low", "Medium", "High", "Test" });

			CHECK(static_cast<int>(CameraProjection::Orthographic) == 1);
			CHECK(static_cast<int>(ExposureMode::Automatic) == 1);
			CHECK(static_cast<int>(Tonemapper::AgX) == 2);
			CHECK(static_cast<int>(TextAlignment::Right) == 2);
			CHECK(static_cast<int>(QualityPreset::Test) == 3);
		}
	}

}
