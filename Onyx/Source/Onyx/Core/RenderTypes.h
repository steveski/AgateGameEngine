#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Reflection/Declarations.h"

#include <cstdint>
#include <span>
#include <string_view>

// The render vocabulary shared by Scene components, ProjectSettings, UserSettings and the Renderer, which cannot
// include each other (Arch D30). Each enum is dense from 0 and its enumerator names are the JSON and Lua names. A
// member named like its type uses the qualified type: Onyx::Tonemapper Tonemapper (CodeStyle §1).
namespace Onyx {

	// CameraComponent.Projection
	enum class CameraProjection : uint8_t
	{
		Perspective = 0, // VerticalFieldOfView
		Orthographic     // OrthographicSize
	};

	// PostProcessComponent.ExposureMode
	enum class ExposureMode : uint8_t
	{
		Manual = 0, // EV100
		Automatic   // Adapts between AutoExposureMinEV100 and AutoExposureMaxEV100
	};

	// PostProcessComponent.Tonemapper: the curve from HDR to the display (Renderer.md §12)
	enum class Tonemapper : uint8_t
	{
		None = 0,   // Clamp
		PBRNeutral, // Khronos PBR Neutral
		AgX         // AgX (Filament)
	};

	// UITextComponent.Alignment: horizontal alignment of each line
	enum class TextAlignment : uint8_t
	{
		Left = 0,
		Center,
		Right
	};

	// ProjectSettings Rendering.Quality and the user's override: a row of Renderer.md §15
	enum class QualityPreset : uint8_t
	{
		Low = 0,
		Medium,
		High,
		Test // The fixed settings of golden images (Arch §16.3)
	};

	// The enumerator names, index = value (Core.md §2.6)
	template<>
	std::span<const std::string_view> GetEnumNames<CameraProjection>();
	template<>
	std::span<const std::string_view> GetEnumNames<ExposureMode>();
	template<>
	std::span<const std::string_view> GetEnumNames<Tonemapper>();
	template<>
	std::span<const std::string_view> GetEnumNames<TextAlignment>();
	template<>
	std::span<const std::string_view> GetEnumNames<QualityPreset>();

}
