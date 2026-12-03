#include "oxpch.h"

#include "Onyx/Core/RenderTypes.h"

#include "Onyx/Core/Internal/EnumNameTable.h"

#include <array>
#include <span>
#include <string_view>

namespace Onyx {

	namespace {

		// The names of the render enums (Arch D30), built with Internal/EnumNameTable.h
		constexpr std::array CameraProjectionNames = {
			OX_ENUM_NAME(CameraProjection, Perspective),
			OX_ENUM_NAME(CameraProjection, Orthographic),
		};

		constexpr std::array ExposureModeNames = {
			OX_ENUM_NAME(ExposureMode, Manual),
			OX_ENUM_NAME(ExposureMode, Automatic),
		};

		constexpr std::array TonemapperNames = {
			OX_ENUM_NAME(Tonemapper, None),
			OX_ENUM_NAME(Tonemapper, PBRNeutral),
			OX_ENUM_NAME(Tonemapper, AgX),
		};

		constexpr std::array TextAlignmentNames = {
			OX_ENUM_NAME(TextAlignment, Left),
			OX_ENUM_NAME(TextAlignment, Center),
			OX_ENUM_NAME(TextAlignment, Right),
		};

		constexpr std::array QualityPresetNames = {
			OX_ENUM_NAME(QualityPreset, Low),
			OX_ENUM_NAME(QualityPreset, Medium),
			OX_ENUM_NAME(QualityPreset, High),
			OX_ENUM_NAME(QualityPreset, Test),
		};

		// These enums have no Count, so the tests compare each table with the JSON names
		static_assert(Utils::IsInValueOrder(CameraProjectionNames), "CameraProjectionNames lists the values in order");
		static_assert(Utils::IsInValueOrder(ExposureModeNames), "ExposureModeNames lists the values in order");
		static_assert(Utils::IsInValueOrder(TonemapperNames), "TonemapperNames lists the values in order");
		static_assert(Utils::IsInValueOrder(TextAlignmentNames), "TextAlignmentNames lists the values in order");
		static_assert(Utils::IsInValueOrder(QualityPresetNames), "QualityPresetNames lists the values in order");

	}

	template<>
	std::span<const std::string_view> GetEnumNames<CameraProjection>()
	{
		static constexpr std::array Names = Utils::ExtractNames(CameraProjectionNames);
		return Names;
	}

	template<>
	std::span<const std::string_view> GetEnumNames<ExposureMode>()
	{
		static constexpr std::array Names = Utils::ExtractNames(ExposureModeNames);
		return Names;
	}

	template<>
	std::span<const std::string_view> GetEnumNames<Tonemapper>()
	{
		static constexpr std::array Names = Utils::ExtractNames(TonemapperNames);
		return Names;
	}

	template<>
	std::span<const std::string_view> GetEnumNames<TextAlignment>()
	{
		static constexpr std::array Names = Utils::ExtractNames(TextAlignmentNames);
		return Names;
	}

	template<>
	std::span<const std::string_view> GetEnumNames<QualityPreset>()
	{
		static constexpr std::array Names = Utils::ExtractNames(QualityPresetNames);
		return Names;
	}

}
