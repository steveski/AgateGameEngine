# KI-3.2-2: Truncated BMP and run-length TGA textures import without an error

- **Status:** Open
- **Area:** Tools
- **Plan:** The orchestrator decides at the Phase 3 gate whether the image pipeline gains end checks before decoding,
  as `EnvironmentImporter` walks Radiance scanlines (Design/Assets.md §3.3): a BMP's pixel array size from its header,
  a run-length TGA's packets walked to the last pixel. Either is a change to Design/Assets.md §3.3's Texture row and
  `OnyxTools/Source/OnyxTools/Import/Internal/ImageTexture.cpp`, with a corrupt fixture each, or the user accepts the
  limitation.

## Problem
`stbi__get8` (`Vendor/Stb/stb_image.h` line 1677) returns 0 past the end of a memory source instead of failing, so
stb_image decodes a BMP whose pixel array, or a run-length TGA (image type 10) whose packets, stop early, and the
missing texels are filled from those zeros. `Utils::DecodeImageTexture`
(`OnyxTools/Source/OnyxTools/Import/Internal/ImageTexture.cpp`), which `ImageImporter` and `GltfImporter` share, checks
the header and the decode result only, so such a file cooks with no diagnostic. PNG (zlib and chunk checks), JPEG (a
scan that ends without a marker fails in `stbi__decode_jpeg_image`) and uncompressed TGA ("premature EOF") fail as they
should.

To reproduce, write a 4 × 4 24-bit BMP and a run-length TGA of one 16-pixel run packet, drop their last bytes and cook
them with the Clang Debug build:

```
TMP=build/linux-clang-debug/TestOutput/Tmp
python3 -c "
import struct, sys
w = h = 4
pixels = bytes([0, 0, 255] * (w * h))
bmp = b'BM' + struct.pack('<IHHI', 54 + len(pixels), 0, 0, 54)
bmp += struct.pack('<IiiHHIIiiII', 40, w, h, 1, 24, 0, len(pixels), 2835, 2835, 0, 0) + pixels
open(sys.argv[1] + '/Truncated.bmp', 'wb').write(bmp[:-24])
tga = struct.pack('<BBBHHBHHHHBB', 0, 0, 10, 0, 0, 0, 0, 0, w, h, 24, 0) + bytes([0x80 | 15])
open(sys.argv[1] + '/Truncated.tga', 'wb').write(tga)
" "$TMP"
build/linux-clang-debug/bin/OnyxCooker --input "$TMP/Truncated.bmp" --output "$TMP/out"
build/linux-clang-debug/bin/OnyxCooker --input "$TMP/Truncated.tga" --output "$TMP/out"
```

Both exit 0 with an empty `Diagnostics` list and one `.oxtex` product; the uncompressed TGA of the same texels with 24
bytes dropped exits 1 with "stb_image cannot decode the image: premature EOF".

## Impact
A BMP or run-length TGA that a copy or download cut short becomes a texture whose last rows (BMP stores rows bottom
up, so the top of the image) or last pixels are black, and nothing reports it. Every other check of the image pipeline
still holds: the size, the format and the decoded data are valid, so nothing reads out of bounds.

## Workaround
Prefer PNG for textures, or re-save a suspect BMP or TGA in an image editor, which reports the damage.

## Resolution
None yet.
