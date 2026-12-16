# Feature Test provenance

Every file of the Feature Test project is CC0-1.0, created for Onyx. No file holds third-party content or bytes copied
from `Vendor/`, and every asset is at most 64 KiB (Design/Testing.md §5.1). This file lies outside `Assets/`, so the
project does not register it.

## Generated binary assets

The binary assets are generated fixtures (Design/Testing.md §3, "Generated fixtures"). The generators in
`Tests/Unit/FeatureTest/FeatureTestAssets.cpp` build each file from integer formulas and compile-time float constants:
little-endian fields are written byte by byte, PNG files by `Image::EncodePNG` and the GLB JSON chunk by
`WriteJSONCompact`, so every platform and compiler gives the same bytes. The case `FeatureTestAssets: every committed
binary asset equals its generator's output and stays within 64 KiB` compares each committed file with its generator's
output; after a generator changes, it writes the new bytes as a candidate below `build/<preset>/TestOutput/Fixtures/`,
which `python3 Scripts/PromoteFixtures.py --preset <preset> <path>` copies into the tree.

### `Assets/Audio/Loop.wav`

- Generator: `MakeLoopWAV`.
- Parameters: RIFF WAVE with a canonical 44-byte header, 16-bit PCM, 1 channel, 8,000 Hz, 24,000 frames (3 s). A
  triangle wave of 200 Hz (period 40 frames) whose peak follows a triangle envelope of period 8,000 frames between
  10,000 and 30,000; both periods divide 24,000, so the clip loops without a seam. Imported with `Stream` true.
- Size: 48,044 bytes.
- Licence: CC0-1.0, created for Onyx.

### `Assets/Audio/Tone.wav`

- Generator: `MakeToneWAV`.
- Parameters: RIFF WAVE with a canonical 44-byte header, 16-bit PCM, 2 channels, 44,100 Hz, 11,025 frames (0.25 s).
  Left a triangle wave of 441 Hz (period 100 frames, peak 8,000), right a square wave of 294 Hz (period 150 frames,
  level 6,000). Imported with `Stream` false.
- Size: 44,144 bytes.
- Licence: CC0-1.0, created for Onyx.

### `Assets/Environments/Tiny.hdr`

- Generator: `MakeTinyHDR`.
- Parameters: Radiance RGBE (`#?RADIANCE`, `FORMAT=32-bit_rle_rgbe`, `-Y 32 +X 64`), 64 × 32 texels, an
  equirectangular map with the zenith in row 0. Every row is a new-style run-length scanline of literal runs only. A
  sky that pales from the zenith to the horizon (exponent 128), brown ground that darkens toward the nadir (exponent
  127) and a sun disc of 21 texels around column 40, row 9, whose brightest channel is 8,160, inside the half-float
  range.
- Size: 8,495 bytes.
- Licence: CC0-1.0, created for Onyx.

### `Assets/Models/Tiny.glb`

- Generator: `MakeTinyGLB`.
- Parameters: binary glTF 2.0 (a 12-byte header, a JSON chunk padded with spaces, a BIN chunk padded with zeros), one
  scene `Tiny`. Node `Base` (mesh `Cube`, a cube 1 m wide; translation (0.25, 0.75, -0.5), rotation (0.2, 0.4, 0.4,
  0.8), scale 1.5) has the child `Top` (mesh `Pyramid`, 0.75 m wide and 0.5 m high; translation (0, 0.75, 0.125),
  rotation (-0.4, 0.2, 0.4, 0.8), scale (0.5, 0.75, 0.5)). The rotations, in (x, y, z, w) order, are the unit
  quaternions (1, 2, 2, 4) / 5 and (-2, 1, 2, 4) / 5, whose canonical Euler angles, about (46.8°, 28.7°, 65.8°) and
  (-38.7°, 39.8°, 38.7°), lie far from the decomposition's branch points. Triangle primitives with POSITION (with min
  and max), NORMAL, TEXCOORD_0 and unsigned short indices; one material `Checker`, whose base color texture is an
  embedded 16 × 16 PNG checkerboard (`image/png` in a buffer view); no extensions, lights or cameras.
- Size: 3,596 bytes.
- Licence: CC0-1.0, created for Onyx.

### `Assets/Textures/Grid.png`

- Generator: `MakeGridPNG` (texels from `MakeGridImage`).
- Parameters: 64 × 64 RGBA8, opaque. 8 × 8 cells of 7 × 7 texels whose red rises with the cell column and green with
  the cell row, blue alternating like a checkerboard, separated by light gray lines one texel wide on every eighth row
  and column. Imported as an SRGB texture with its full mip chain.
- Size: 660 bytes.
- Licence: CC0-1.0, created for Onyx.

## Text files

The project document, the materials, prefabs and scenes and every `.meta` file are JSON written for Onyx in the layout
of the canonical writer, and the scripts are Lua written for Onyx; text files need no generator (Design/Testing.md §3).
Each `.meta` holds its file's fixed handle and import settings. The `SubAssets` table of `Assets/Models/Tiny.glb.meta`
is the one that AssetCooker writes for `Tiny.glb`: its handles are the first-import handles of Design/Assets.md §2.3.
The case `FeatureTestAssets: cooking a copy of the project reports only the clips' Info lines and leaves every .meta
byte-identical` proves that a full cook rewrites no `.meta`. `Project.oxproj` names the game `FeatureTest`, starts it
with `Assets/Scenes/FeatureTest.oxscene` in a 640 × 360 window with the `Test` quality preset, and holds the layers
`Default`, `Player` and `Trigger`, of which only `Player` and `Trigger` do not collide.

### `Assets/Materials/Crate.oxmat`

- Generator: written for Onyx.
- Parameters: handle `fea7000000050001`; Lit and Opaque, an untextured wood color (base color (0.62, 0.42, 0.24, 1)),
  roughness 0.7, no texture in any slot.
- Licence: CC0-1.0, created for Onyx.

### `Assets/Materials/Floor.oxmat`

- Generator: written for Onyx.
- Parameters: handle `fea7000000050002`; Lit and Opaque, base color (0.9, 0.9, 0.9, 1) with `Grid.png` in the base
  color slot, tiled 8 × 8, roughness 0.85, no texture in any other slot.
- Licence: CC0-1.0, created for Onyx.

### `Assets/Prefabs/Crate.oxprefab`

- Generator: written for Onyx.
- Parameters: handle `fea7000000060001`; the root `Crate`, the built-in cube with `Crate.oxmat`, a box collider and a
  dynamic rigid body, and its child `Lid`.
- Licence: CC0-1.0, created for Onyx.

### `Assets/Scenes/FeatureTest.oxscene`

- Generator: written for Onyx.
- Parameters: handle `fea7000000070001`, the start scene; 41 entities with the IDs `fea7e00000000001` to
  `fea7e00000000041`. Every registered component sits on an entity active in the hierarchy, every field holds a
  non-default value on some instance and every enumerator appears (Arch §16.4, D54); the copies that would take over
  the final frame sit on inactive children of `Copies`. The final frame of Design/Testing.md §5.2: the `Tiny`
  hierarchy on a floor that uses `Floor.oxmat`, a shadowed directional light, a shadowed spot light, a point light,
  the `Tiny.hdr` sky, bodies at rest on the floor, two audio sources, the `ScriptTests.lua` entity, three visible
  `UIText`s and a `UIImage` of `Grid.png`. The `Tiny` entity and its descendants are the hierarchy that
  `Scene::InstantiateModel` builds from the cooked `Tiny.glb`, Euler angles included, with only the root's Transform
  moved onto the floor; after a change to `MakeTinyGLB`, the case `FeatureTest: the Tiny entities match the
  instantiated cooked Tiny.glb` prints the hierarchy that the scene must hold.
- Licence: CC0-1.0, created for Onyx.

### `Assets/Scenes/Second.oxscene`

- Generator: written for Onyx.
- Parameters: handle `fea7000000070002`, the scene-switch target; a primary camera, a shadowed directional light and
  a centered `UIText`.
- Licence: CC0-1.0, created for Onyx.

### `Assets/Tests/ScriptTests.lua`

- Generator: written for Onyx.
- Parameters: handle `fea7000000080001`, the `Script` area script; an inert class whose `Properties` declare all ten
  declarable field types and which defines no callbacks (docs/Decisions.md, 3.amend-5, Q-p).
- Licence: CC0-1.0, created for Onyx.
