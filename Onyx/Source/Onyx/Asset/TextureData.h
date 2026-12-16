#pragma once

#include "Onyx/Asset/AssetType.h"
#include "Onyx/Core/Base.h"
#include "Onyx/Core/Buffer.h"

#include <cstdint>

// The CPU form of a texture (Design/Assets.md §4, §7): the .oxtex texels that the Renderer uploads. Plain values;
// thread-compatible.
namespace Onyx {

	// The texel format of a texture; the value is the .oxtex Format field (persisted: append only)
	enum class TextureFormat : uint32_t
	{
		RGBA8UNORM = 0, // 4 bytes per texel, linear data
		RGBA8SRGB,      // 4 bytes per texel, sRGB-encoded color
		RGBA16UNORM     // 8 bytes per texel, little-endian; 16-bit linear PNGs (Arch D41)
	};

	// A texture (AssetManager::Get<TextureData>, BuiltinAssets::CreateTexture)
	struct TextureData
	{
		static constexpr AssetType StaticType = AssetType::Texture;

		uint32_t Width = 0; // Texels of mip 0, 1-MaxTextureDimension
		uint32_t Height = 0;
		uint32_t MipCount = 0; // 1 to GetFullMipCount(Width, Height)
		TextureFormat Format = TextureFormat::RGBA8UNORM;
		// Mips 0 to MipCount - 1, each max(1, Width >> i) × max(1, Height >> i) texels, rows top first
		Buffer Pixels = {};
	};

	// Bytes per texel of format: 4 for RGBA8UNORM and RGBA8SRGB, 8 for RGBA16UNORM. Pure; any thread.
	uint32_t GetTexelSize(TextureFormat format);
	// The mip count of the full chain down to 1 × 1: floor(log2(max(width, height))) + 1. Asserts that both are at
	// least 1. Pure; any thread.
	uint32_t GetFullMipCount(uint32_t width, uint32_t height);
	// Bytes of mip level mip of a width × height texture of format: max(1, width >> mip) × max(1, height >> mip) ×
	// GetTexelSize(format), a mip of 32 or more being 1 × 1 (no shift by the type's width). Pure; any thread.
	uint64_t GetMipLevelSize(uint32_t width, uint32_t height, TextureFormat format, uint32_t mip);

}
