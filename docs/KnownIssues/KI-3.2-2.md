# KI-3.2-2: Truncated BMP and run-length TGA textures import without an error

- **Status:** Closed (Work-Package 3.amend-9)
- **Area:** Tools
- **Plan:** Done: at the end of Phase 3 the orchestrator chose end checks before decoding, and orchestrator amendment
  3.amend-9 landed them in Design/Assets.md §3.3's Texture row and
  `OnyxTools/Source/OnyxTools/Import/Internal/ImageTexture.cpp` (`docs/Decisions.md`, "2026-12-17 — Import limits and
  Phase 3 notes (3.amend-9)", X-c to X-e); accepting the limitation was rejected, since a texture that silently turns
  black in part is a wrong result without a diagnostic (Arch §7)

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
None needed since the fix.

## Resolution
Closed by orchestrator amendment 3.amend-9 (decisions X-c to X-e and X-v). Before stb_image decodes anything,
`Utils::DecodeImageTexture` refuses with a `ParseError` whose one diagnostic names the file, the bytes needed and the
bytes present:
- a BMP whose headers end past the file, or whose pixel array does: height rows of ((bits × width + 31) / 32) × 4
  bytes from `bfOffBits`, the last row's padding included, bits being 32 for a depth above 16 other than 24, which
  stb_image reads as 32-bit pixels;
- a TGA shorter than its 18-byte header;
- a run-length TGA (image types 9–11) whose packets, walked from the pixel data's start after the header, the ID field
  and the color map, end before width × height pixels, and a color-mapped TGA (type 1) or one of 15- or 16-bit RGB
  pixels whose data does, since stb_image reads those one pixel at a time without an end check too.

The other uncompressed TGAs keep stb_image's "premature EOF". Every header field is read bounds-checked, with 64-bit
arithmetic. A top-down BMP, which the pinned stb_image refuses, now imports from a copy with a positive height whose
rows are flipped back (Design/Assets.md §3.3). The reproduction above now exits 1 for both files, with "the BMP pixel
array, 4 rows of 12 bytes from byte 54 (bfOffBits), needs 102 bytes, but the file holds 78" and "the TGA run-length
data for 4 × 4 pixels of 3 bytes from byte 18 needs at least 22 bytes, but the file holds 19". These cases of
`Tests/Unit/Tools/Import/ImageImporterTests.cpp`, which build every byte with integer code in the test, so no corrupt
fixture is committed, cover the checks:
- `ImageImporter: a BMP or run-length TGA cut short is an error naming the bytes needed and present` (this file's two
  reproductions, whose intact files cook to the expected texels)
- `ImageImporter: a BMP must hold its pixel array, rows padded to 4 bytes from bfOffBits, at each depth that stb_image decodes`
- `ImageImporter: a top-down BMP cooks with rows top first, and one cut short is an error`
- `ImageImporter: a BMP whose headers end past the file is an error naming the bytes needed and present`
- `ImageImporter: a run-length TGA that mixes run and literal packets cooks, and one whose last literal packet is cut short is an error`
- `ImageImporter: a run-length TGA cut between packets names the fewest bytes that could complete it`
- `ImageImporter: a TGA shorter than its 18-byte header is an error naming the bytes needed and present`
- `ImageImporter: TGA data that stb_image reads without an end check must reach the last pixel, and other uncompressed TGAs keep stb_image's error`

Cached products are cooked again once: the amendment raised `ImporterVersion::Texture` and `ImporterVersion::Model` to
2 (X-v), so the entries that the old importers cooked match no key, the editor's next scan cooks every texture and model
once more, and a cut file that cooked with black texels, alone or as a glTF image, then gets its error (as a glTF image,
a warning, and the material slots that use it stay empty) instead of keeping those texels.
