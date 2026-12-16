#pragma once

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetMetadata.h"
#include "Onyx/Asset/TextureData.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"

#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

// The image pipeline (Design/Assets.md §3.3, A9, A10): ImageImporter cooks image files with it, and GltfImporter the
// images of a glTF model (§3.2 Image row). Private to OnyxTools' Import area (Arch D28); pure; thread-safe.
namespace Onyx::Utils {

	// The texture of the PNG, JPEG, TGA or BMP file bytes, in settings.ColorSpace with the full mip chain when
	// settings.GenerateMips is set, else mip 0 only. One stbi_info2_from_memory call checks the header before anything
	// is decoded: ParseError for another format or a damaged header, a Radiance HDR file, an iPhone PNG or a side
	// outside 1-MaxTextureDimension, and for a decode that stb_image refuses. 8-bit data imports as RGBA8SRGB or
	// RGBA8UNORM; a 16-bit PNG as RGBA16UNORM for a Linear texture and rounded to 8 bits for an SRGB one, which appends
	// one Info diagnostic naming path to diagnostics. Never logs.
	Result<TextureData> DecodeImageTexture(std::span<const std::byte> bytes, const TextureImportSettings& settings,
		std::vector<AssetDiagnostic>& diagnostics, std::string_view path);

}
