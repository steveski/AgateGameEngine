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
	// outside 1-MaxTextureDimension. Still before decoding, ParseError naming the bytes needed and the bytes present
	// for a BMP whose headers or pixel array end past the file (|height| rows of ((bits × width + 31) / 32) × 4 bytes
	// from bfOffBits, bits being the bits per pixel, or 32 for a depth above 16 other than 24, which stb_image reads
	// as 32-bit pixels), and for a TGA whose 18-byte header does, or whose run-length data (image types 9-11),
	// color-map indices (type 1) or 15- and 16-bit RGB pixels end before width × height pixels; the other uncompressed
	// TGAs keep stb_image's "premature EOF". Then ParseError for a decode that stb_image refuses. A top-down BMP
	// (negative height) imports like a bottom-up one. 8-bit data imports as RGBA8SRGB or RGBA8UNORM; a 16-bit PNG as
	// RGBA16UNORM for a Linear texture and rounded to 8 bits for an SRGB one, which appends one Info diagnostic naming
	// path to diagnostics. Never logs.
	Result<TextureData> DecodeImageTexture(std::span<const std::byte> bytes, const TextureImportSettings& settings,
		std::vector<AssetDiagnostic>& diagnostics, std::string_view path);

}
