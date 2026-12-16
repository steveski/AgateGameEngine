#pragma once

#include "Onyx/Core/Result.h"

#include <stb_image.h>

#include <cstddef>
#include <memory>
#include <string>

// What the image and environment importers share around stb_image (Design/Assets.md §3.3, §10): its int input length,
// its decoded memory and its failure reason. Private to OnyxTools' Import area (Arch D28); thread-safe, as stb_image
// keeps its failure reason per thread.
namespace Onyx::Utils {

	// Texels that a stbi_load* function returned, freed with stbi_image_free; null when decoding failed
	template<typename T>
	using StbImagePixels = std::unique_ptr<T, decltype(&stbi_image_free)>;

	// The length of a source of size bytes as the int that stb_image's *_from_memory functions take, at least 1:
	// ParseError for an empty source, as an empty Buffer has no bytes to point at and stb_image computes the end of
	// its input from that pointer (null + 0 is undefined in C), and for a source above MaxSourceFileSize (2^31 - 1
	// bytes), whose length no int holds
	Result<int> GetStbImageLength(size_t size);

	// stb_image's reason for the last failure on this thread ("unknown image type"), or "no reason given" when it
	// recorded none
	std::string GetStbImageFailureReason();

}
