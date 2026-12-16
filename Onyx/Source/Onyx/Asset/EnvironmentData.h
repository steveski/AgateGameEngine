#pragma once

#include "Onyx/Asset/AssetType.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Buffer.h"

#include <cstdint>

// The CPU form of an environment (Design/Assets.md §4, §7): the equirectangular .oxenv texels that the Renderer's IBL
// bake reads. Plain values; thread-compatible.
namespace Onyx {

	// An equirectangular HDR environment (AssetManager::Get<EnvironmentData>)
	struct EnvironmentData
	{
		static constexpr AssetType StaticType = AssetType::Environment;

		uint32_t Width = 0;  // Texels, 1-MaxTextureDimension; 2 × Height for a full equirectangular image
		uint32_t Height = 0; // Row 0 is the zenith
		Buffer Pixels = {};  // Width × Height RGBA16_SFLOAT texels (8 bytes, little-endian), finite, <= 65504, alpha 1
	};

}
