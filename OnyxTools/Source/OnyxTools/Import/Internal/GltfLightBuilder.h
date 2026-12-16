#pragma once

#include "Onyx/Asset/ModelData.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"
#include "OnyxTools/Import/Internal/GltfWarnings.h"

#include <cgltf.h>

#include <cstddef>
#include <optional>
#include <string_view>
#include <vector>

// The node lights of a glTF document (Design/Assets.md §3.2, row KHR_lights_punctual). Private to OnyxTools' Import
// area (Arch D28); pure; thread-safe for distinct documents.
namespace Onyx::Utils {

	// Per light of data, whether its JSON object has a "range" member: cgltf stores an absent range as 0, which an
	// explicit 0 also gives, and only a present range that is replaced warns. Parses the document's JSON text (the
	// .gltf file or the .glb's JSON chunk, up to its first NUL byte, as FindGltfDependencies reads it) with ParseJSON,
	// so it costs a parse; call it only when a light's range is 0. ParseError naming sourcePath when that parse fails,
	// which FindGltfDependencies has already excluded for a document that GltfSource::Parse accepted.
	Result<std::vector<bool>> FindGltfLightRanges(const cgltf_data& data, std::string_view sourcePath);

	// The ModelLight of light index of data, at "/extensions/KHR_lights_punctual/lights/<index>", with scale, the
	// Model Scale, baked into its range; isRangePresent tells whether the light names a range. Type: directional,
	// point or spot; an invalid type gives nullopt with a warning, so the nodes that use the light carry none. Color:
	// each channel clamped to [0, 1] (NaN to 1), with one warning when any changes, then the exact OETF (LinearToSRGB).
	// Intensity: clamped to Arch §10.3's range, [0, 1e6] lux for Directional and [0, 1e7] cd for Point and Spot (NaN to
	// 1), with a warning. Range: range × scale when that product is positive and finite as a float, else
	// max(sqrt(Intensity / 0.01 lx), 0.1) m, the default that an absent range takes quietly and a present one with a
	// warning. Spot cones: radians to degrees, OuterConeAngle clamped to [1, 89] and InnerConeAngle to
	// [0, OuterConeAngle - 1], each clamp with a warning; the other types keep ModelLight's cone defaults.
	std::optional<ModelLight> BuildGltfLight(
		const cgltf_data& data, size_t index, bool isRangePresent, float scale, const GltfWarnings& warnings);

}
