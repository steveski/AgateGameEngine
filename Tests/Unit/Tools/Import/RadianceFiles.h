#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

// Radiance .hdr files for the generated fixtures of Tests/Data (Design/Testing.md §3, Assets.md §13): headers and
// flat scanlines of printable ASCII bytes, so no byte reads as a run-length marker and the files need no encoder.
// Integer arithmetic only, the same bytes on every platform. Pure; any thread.
namespace Onyx::Testing {

	// The header of a Radiance file: the "#?RADIANCE" signature line unless withSignature is false, the FORMAT line,
	// the blank line that ends the header and resolutionLine ("-Y <height> +X <width>") with its newline
	inline std::string MakeRadianceHeader(std::string_view resolutionLine, bool withSignature = true)
	{
		std::string header = withSignature ? "#?RADIANCE\n" : "";
		header += "FORMAT=32-bit_rle_rgbe\n\n";
		header += resolutionLine;
		header += '\n';
		return header;
	}

	// rows flat scanlines of width RGBE texels, rows top first. Every byte lies in 0x20-0x7E: texel (x, y) is R 0x20 +
	// (3x mod 95), G 0x20 + (7y mod 95), B 0x7E - (5(x + y) mod 95) and the exponent 0x7E - (y mod 16), values between
	// about 1e-6 and 0.12. A flat scanline of width 8-32,767 must not start with the bytes 2, 2 of a run-length one,
	// and no texel may be 1, 1, 1 (an old-style run), which printable bytes rule out.
	inline std::string MakeASCIIScanlines(uint32_t width, uint32_t rows)
	{
		std::string texels;
		texels.reserve(static_cast<size_t>(width) * rows * 4);
		for (uint32_t y = 0; y < rows; ++y)
		{
			for (uint32_t x = 0; x < width; ++x)
			{
				texels += static_cast<char>(0x20u + (3u * x) % 95u);
				texels += static_cast<char>(0x20u + (7u * y) % 95u);
				texels += static_cast<char>(0x7Eu - (5u * (x + y)) % 95u);
				texels += static_cast<char>(0x7Eu - y % 16u);
			}
		}
		return texels;
	}

}
