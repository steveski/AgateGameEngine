#pragma once

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Core/Base.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

// The warnings of the values that a glTF import replaces (Design/Assets.md §3.2): every value becomes one that its
// Onyx field accepts, and each replaced field gets one warning at its JSON Pointer. Private to OnyxTools' Import area
// (Arch D28); one instance per import, used on one thread.
namespace Onyx::Utils {

	class GltfWarnings
	{
	public:
		// Warnings name the source at sourcePath and go to diagnostics; both must outlive the instance
		GltfWarnings(std::string_view sourcePath, std::vector<AssetDiagnostic>& diagnostics);

		// Appends one warning at pointer
		void Warn(std::string pointer, std::string message) const;

		// value when it lies in [minimum, maximum]; otherwise the nearest bound (±Inf included), or fallback for NaN
		// (§3.2's non-finite numbers), with one warning at pointer that names field ("the metallic factor")
		double Clamp(double value, double minimum, double maximum, double fallback, std::string pointer,
			std::string_view field) const;
		// Each channel clamped to [0, 1], NaN taking fallback, with one warning at pointer that names field when any
		// channel changes (a color factor)
		void ClampChannels(
			std::span<float> channels, float fallback, std::string pointer, std::string_view field) const;

	private:
		std::string_view m_SourcePath;
		std::vector<AssetDiagnostic>* m_Diagnostics = nullptr;
	};

}
