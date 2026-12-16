#include "oxpch.h"

#include "Onyx/Asset/TextureData.h"

#include <cstdint>

// WP 3.0's stub definitions (Arch D109): the engine and the test executables link before WP 3.1 replaces this file.
// Every size query returns 0.
namespace Onyx {

	uint32_t GetTexelSize(TextureFormat)
	{
		return 0;
	}

	uint32_t GetFullMipCount(uint32_t, uint32_t)
	{
		return 0;
	}

	uint64_t GetMipLevelSize(uint32_t, uint32_t, TextureFormat, uint32_t)
	{
		return 0;
	}

}
