#include "oxpch.h"

#include "OnyxTools/Import/Internal/GltfWarnings.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Core/Log.h"

#include <algorithm>
#include <cmath>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx::Utils {

	GltfWarnings::GltfWarnings(std::string_view sourcePath, std::vector<AssetDiagnostic>& diagnostics)
		: m_SourcePath(sourcePath), m_Diagnostics(&diagnostics)
	{}

	void GltfWarnings::Warn(std::string pointer, std::string message) const
	{
		m_Diagnostics->push_back(AssetDiagnostic{ .Severity = DiagnosticSeverity::Warning,
			.Path = std::string(m_SourcePath),
			.Pointer = std::move(pointer),
			.Message = std::move(message) });
	}

	double GltfWarnings::Clamp(double value, double minimum, double maximum, double fallback, std::string pointer,
		std::string_view field) const
	{
		if (std::isnan(value))
		{
			Warn(std::move(pointer), fmt::format("{} is not a number, so it takes its default, {}", field, fallback));
			return fallback;
		}
		if (value >= minimum && value <= maximum)
			return value;
		const double clamped = value < minimum ? minimum : maximum;
		Warn(std::move(pointer),
			fmt::format(
				"{} {} lies outside [{}, {}], so it was clamped to {}", field, value, minimum, maximum, clamped));
		return clamped;
	}

	void GltfWarnings::ClampChannels(
		std::span<float> channels, float fallback, std::string pointer, std::string_view field) const
	{
		bool isChanged = false;
		for (float& channel : channels)
		{
			const float clamped = std::isnan(channel) ? fallback : std::clamp(channel, 0.0f, 1.0f);
			isChanged = isChanged || clamped != channel || std::isnan(channel);
			channel = clamped;
		}
		if (isChanged)
		{
			Warn(std::move(pointer),
				fmt::format(
					"{} has channels outside [0, 1], so each was clamped to [0, 1] (NaN to {})", field, fallback));
		}
	}

}
