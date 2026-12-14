# Onyx Design: Assets and Import Pipeline

Status: Phase 1 design, 2026-12-01. Refines `docs/Architecture.md` (authoritative, cited as Arch §x) and the Phase 3
work packages of `docs/Roadmap.md`; it never contradicts them, and any change they need goes to the orchestrator for a
`docs/Decisions.md` entry. Facts come from `docs/Research/AssetsAndBuild.md` (Assets §x), `Rendering.md` (Rendering §x)
and the pinned sources and specs under `.cache/research/` (cgltf v1.15, glTF 2.0, stb, MikkTSpace, Vulkan
`formats.adoc`/`features.adoc`, MoltenVK 1.4.2).

## 0. Decisions

| # | Decision | Rationale |
|---|---|---|
| A1 | `AssetHandle` is a distinct 64-bit type (not an alias of `UUID`), declared in Core beside `UUID` (Arch D32, Core.md §2.4) and drawn from the edit-time UUID generator | Reflection must tell asset fields from entity fields (Arch §10.1); Core cannot include Asset |
| A2 | A `.meta` holds identity, import settings and the sub-asset table only, never derived data | Committed files cannot drift from their sources |
| A3 | A Model's node tree is the Model's own product, addressed by the file's handle; `SubAssets` lists meshes, materials, textures | One handle per concept |
| A4 | The cook key hashes SHA-256 digests of the source and its glTF dependencies, canonical settings, the sub-asset table, both versions and the product id (§5) | Every input change misses the cache; each file is hashed once |
| A5 | glTF dependencies come from an Onyx-side scan of `buffers[].uri` and `images[].uri` | The player computes keys in directory mode and contains no cgltf (Arch D2) |
| A6 | `.oxmesh`, `.oxtex`, `.oxenv` hold no handles; `.oxmodel` and cooked glTF materials do, and A4 covers them | Mesh and texture bytes stay pure functions of their source |
| A7 | The Model `Scale` setting is baked into positions, node translations, light ranges and camera distances | Instantiated entities have unit scale, so colliders, bounds and gizmos agree |
| A8 | Lights and cameras import by default; imported cameras are never `Primary` | Dropping a model into a scene never steals the game camera |
| A9 | Mips use a per-channel box filter in linear space, without alpha weighting | Whether a texture will be blended or opaque is unknown when it is cooked |
| A10 | Cookers convert sRGB through literal 256-entry tables, never `pow` | Cooked texture bytes do not depend on the platform libm |
| A11 | The `AssetManager` cache is strong; `ReleaseUnused()` drops unheld entries at defined points | Deterministic; no reload thrash |
| A12 | A failed cook is remembered per source until a key input changes; a failed load per handle until it changes | A broken asset costs one import, not one per frame |
| A13 | Fonts pass a bounded sfnt check, `stbtt_InitFont` and an SDF render of ASCII 32–126 at import | stb_truetype is unsafe on malformed fonts (Assets §2.4); failures surface in the editor, not in a shipped game |
| A14 | Audio is validated through Audio's `ProbeAudioClip` (`O/Audio/AudioClipProbe.h`, frozen by WP 3.0, implemented by WP 3.2); `OnyxTools` links `OnyxStbRuntime` privately for font validation only (Arch §3.1) | Phase 3 validates fonts before the Renderer's text code (Phase 6) exists; miniaudio stays inside Audio (Arch §4) |
| A15 | glTF values are converted at import (Arch D35): `.oxmodel` and `ModelData` carry Onyx units and conventions, and `Scene::InstantiateModel` only maps records | Cooked data is deterministic; one conversion |
| A16 | Audio clips are WAV, OGG Vorbis and FLAC (Arch D42); an `.mp3` registers as `Other` with a warning ("convert to .ogg") | Every supported format has a redistributable test fixture |
| A17 | Scripts load only through `AssetManager::Get<ScriptAsset>` (Arch §11.1) | Hot-reload notifications, remembered failures and directory/pak parity have one source |

## 1. Scope

| Part | Contents | Location (Roadmap WP) |
|---|---|---|
| Asset core (`Onyx`) | Handles, types, `.meta` I/O and migrations, registry scan, reference rule, sub-asset matching, glTF dependency scan, `AssetManager`, data sources, CPU asset types, cooked-format readers and version constants, cook keys, built-ins | `O/Asset/` (headers 3.0, sources 3.1) |
| Import and cooking (`OnyxTools`) | Importers, MikkTSpace and mip generation, cooked-format writers, `AssetCooker`, `OnyxCooker`, build-time cooking | `OT/{Import,Cook}/`, `Tools/OnyxCooker/`, `cmake/OnyxResources.cmake` (headers 3.0, sources 3.2) |

Headers frozen by WP 3.0: `O/Asset/{AssetType, AssetMetadata, AssetRegistry, AssetReference, SubAssets, AssetManager,
AssetDataSource, AssetDiagnostics, CookKey, CookedFormats, MeshData, TextureData, EnvironmentData, ModelData,
MaterialAsset, ScriptAsset, FontAsset, AudioClipAsset, BuiltinAssets}.h` and `O/Audio/AudioClipProbe.h`;
`OT/Import/{AssetImporter, GltfImporter, ImageImporter, EnvironmentImporter, AudioClipImporter, FontImporter,
ScriptImporter}.h`; `OT/Cook/{AssetCooker, CookedWriters}.h`. `AssetHandle` is Core's (Core.md §2.4).

**Referenced, not specified:** pak format and writer (Phase 2, Assets §6.1), export (`Export.md`), model and prefab
instantiation (`Scene.md`, Arch §10.5), GPU uploads and IBL bake (`Renderer.md`), playback (`Audio.md`), command
parameters (`Automation.md`). **Non-goals (v1):** texture compression, streaming or async loads, an import worker (Arch
§6), skins, morphs, animation, KTX2/WebP/Draco/meshopt, EXR, cache garbage collection, cross-platform identical cooks.

## 2. Identity (Arch D7, §9.1)

### 2.1 Handles, types and source files
`AssetHandle` is 64-bit, `0` = null, written as 16 lowercase hex characters (Arch §8.2). `0x01`–`0xff` are built-ins
(§8), `0x100`–`0xffff` are reserved, and generated or derived handles are always `≥ 0x10000`. `AssetType` values are
persisted in cooked headers and keys, so the enum is append-only.

| `AssetType` (value) | Source files (extension, any case) | Import settings (`.meta` `Importer`) | Runtime form | CPU type |
|---|---|---|---|---|
| `Texture` (1) | `.png .jpg .jpeg .tga .bmp`; glTF images | `ColorSpace` {SRGB, Linear} = SRGB; `GenerateMips` = true | `.oxtex` | `TextureData` |
| `Environment` (2) | `.hdr` (equirectangular) | — | `.oxenv` | `EnvironmentData` |
| `Model` (3) | `.gltf .glb` | `Scale` = 1 (0.0001–10000); `GenerateTangents` {IfMissing, Always} = IfMissing; `ImportLights` = true; `ImportCameras` = true | `.oxmodel` + sub-assets | `ModelData` |
| `Mesh` (4) | glTF sub-asset; built-in | — | `.oxmesh` | `MeshData` |
| `Material` (5) | `.oxmat`; glTF sub-asset; built-in | — | JSON | `MaterialAsset` |
| `Prefab` (6), `Scene` (7) | `.oxprefab`, `.oxscene` | — | JSON as-is | parsed by Scene (`ReadRuntimeData`) |
| `Script` (8) | `.lua` | — | UTF-8 text | `ScriptAsset` |
| `AudioClip` (9) | `.wav .ogg .flac` (Arch D42) | `Stream` = false | file as-is + `.oxclip` clip info (length, Arch D59) | `AudioClipAsset` |
| `Font` (10) | `.ttf .otf` | — | file as-is | `FontAsset` |
| `Other` (11) | any other file, e.g. a glTF `.bin` or an `.mp3` (warning: "MP3 is not supported in v1; convert to .ogg") | — | never loaded, never packed | — |

`GetImportExtensions()` (a read-only accessor that WP 10.0 adds by amendment) lists every source extension an importer
handles in this build (the `Texture`, `Environment`, `Model`, `Script`, `AudioClip` and `Font` rows): the
`Import:<extension>` universe of the Feature Test's `FeatureMatrix.json` (Arch D93, Testing.md §6.3).

### 2.2 The `.meta` document
Every file under `Assets/` has a sibling `<file>.meta`, except names starting with `.`, `*.meta`, `Thumbs.db`,
`desktop.ini` and Platform's atomic-write temporaries. Root keys: `AssetType`, `FormatVersion` (1), `Handle`, `Importer`
(the type's settings, `{}` when it has none), `SubAssets` (sorted by Kind name, then Index), `Type: "AssetMeta"`. C++:
`AssetMeta {AssetType, Handle, Importer, SubAssets}` (the field is declared `Onyx::AssetType AssetType`, as it shares
the enum's name) with `ImportSettings` = a `std::variant` of the §2.1 setting structs, each reflected (D4). It is
written canonically only when its content changes, read strictly (an unknown setting is an error with a JSON Pointer
and a suggestion), and migrated by Arch §8.2 rules with fixtures in `Tests/Data/Migrations/AssetMeta/`.

```json
{
	"AssetType": "Texture",
	"FormatVersion": 1,
	"Handle": "3f9a0c4e1b2d5e67",
	"Importer": {
		"ColorSpace": "SRGB",
		"GenerateMips": true
	},
	"SubAssets": [],
	"Type": "AssetMeta"
}
```
`Importer` of the other types: Model `{"GenerateTangents": "IfMissing", "ImportCameras": true, "ImportLights": true,
"Scale": 1}`; AudioClip `{"Stream": false}`; Environment, Material, Prefab, Scene, Script, Font and Other `{}`. A Model
(objects compacted here; the handles are the real §2.3 values for parent `8f3a6c1e2b4d5f70`):

```json
{ "AssetType": "Model", "FormatVersion": 1, "Handle": "8f3a6c1e2b4d5f70", "Type": "AssetMeta",
  "Importer": { "GenerateTangents": "IfMissing", "ImportCameras": true, "ImportLights": true, "Scale": 1 },
  "SubAssets": [ { "Handle": "be8d73ba35f9fef5", "Index": 0, "Kind": "Material", "Name": "Wood" },
	{ "Handle": "ae7b8d32da1f0fff", "Index": 0, "Kind": "Mesh", "Name": "Hull" },
	{ "Handle": "22cef15cb85f3a7d", "Index": 1, "Kind": "Mesh", "Name": "Mast" },
	{ "Handle": "7eae51859a74ba89", "Index": 0, "Kind": "Texture", "Name": "Wood_BaseColor" },
	{ "Handle": "5b3a7cfab576912f", "Index": 3, "Kind": "Texture", "Name": "Wood_Normal" } ] }
```

| Scan finding (entries sorted by byte-wise path, so scans are deterministic) | Editor (writable) | Player (read-only) |
|---|---|---|
| File without `.meta` | Writes one (new handle, default settings); a Model is imported at once so its sub-assets exist | Not registered; warning "open the project in the editor" |
| Orphan `.meta` (no file) | Warning with a hint (move it next to its file or delete it); never deleted | Warning |
| Corrupt or too-new `.meta` | Error with pointer; the asset is unavailable; the file is never overwritten | Same |
| `AssetType` disagrees with the extension | Rewritten with the new type and default settings, handle kept; warning | Error |
| Duplicate handle (a copied file + `.meta`) | The byte-smaller path keeps it, so every clone of a repository decides alike (file times never decide); every other path gets a new handle and regenerated sub-asset handles; warning naming both paths | Error for the byte-larger path |
| Handle `0` or `< 0x10000` | Re-keyed; warning | Error |
| Paths that collide under Platform's `ProjectPathSet` folding (ASCII, Latin-1 Supplement, Greek, Cyrillic), also through a directory (`textures/B.png` beside `Textures/A.png`; Core.md §3.1, C11, Arch §9.1) | The second one in byte order is rejected (error) | Same |

Commands that create files under `Assets/` (`asset.import`, `material.create`, `prefab.create`) write the `.meta` in the
same operation, so their results carry the handle.

### 2.3 Sub-assets
| Kind | `Index` | `Name` |
|---|---|---|
| `Mesh` | glTF mesh index | `mesh.name` |
| `Material` | glTF material index; `4294967295` (`DefaultMaterialIndex`) = the glTF default material (spec "Default Material": metallic 1, roughness 1), created only when a primitive has no material | `material.name` |
| `Texture` | `2 × image index + (0 = SRGB, 1 = Linear)`: one per (image, color space) used by any material slot (Assets A3) | `image.name`, else the decoded URI file name, else empty |

- **First import:** `Handle` = Core's `FNV1a64` over `UpdateUInt64(parent handle)`, `UpdateString(Kind)`,
  `UpdateString(identity)` and, only when the salt is non-zero, `UpdateUInt32(salt)` (Core.md: little-endian, strings
  length-prefixed). The identity is `Name` when it is non-empty and unique among the source's entries of that Kind, else
  `#<Index>`; the salt starts at 0 and increments while the result is `< 0x10000` or already registered.
- **Re-import** (`MatchSubAssets(parent, recorded SubAssetRecord {Handle, Kind, Index, Name}[], found
  SubAssetDescriptor {Kind, Index, Name}[], isTaken)`, Onyx, pure): (1) match by (Kind, Name) where the name is
  non-empty and unique in both sets; (2) match the rest by (Kind, Index); (3) new entries get first-import handles;
  (4) unmatched recorded entries vanish. Each entry is reported as `Kept`, `Renamed` (index match), `Reindexed` (name
  match), `Added` or `Vanished`; references to vanished handles fail with `NotFound` and render fallbacks.
- **Sub-asset paths** (accepted by §2.4, never written): `<file>/{Mesh,Material,Texture}/<Name>` or
  `<file>/{Mesh,Material,Texture}/#<Index>` (singular kinds), e.g. `Assets/Models/Ship.glb/Mesh/Hull`; unambiguous
  because a file is not a folder; a duplicated name errs with `#` hints. Built-ins use plural folders instead
  (`Builtin/{Meshes,Materials,Textures,Environments,Fonts}/<Name>`, §8); a failed lookup's hint suggests the other
  form (`Mesh` ↔ `Meshes`), because agents mix them up (Arch §9.1).

### 2.4 Handle, registry and references (Arch §9.1)
```cpp
namespace Onyx {

	// Asset/AssetType.h. AssetHandle itself is Core's (Core/UUID.h, Arch D32): 0x01-0xff built-ins, 0x100-0xffff
	// reserved, generated handles >= AssetHandle::FirstGenerated.
	enum class AssetType : uint32_t // Persisted (cooked headers, cook keys): append only
	{
		None = 0, Texture, Environment, Model, Mesh, Material, Prefab, Scene, Script, AudioClip, Font, Other
	};

	struct AssetMetadata // Registry record of a file, sub-asset or built-in; not serialized
	{
		AssetHandle Handle;
		AssetType Type = AssetType::None;
		std::string Path;   // "Assets/..." or "Builtin/..."; sub-assets carry their parent's path
		AssetHandle Parent; // Null unless a sub-asset
		uint32_t SubAssetIndex = 0;
		std::string Name;
		ImportSettings Settings;
	};

	// Handle and path index; main thread only. GetAll is in path order, then (Kind, Index) (never hash order, Arch §14).
	class AssetRegistry
	{
	public:
		const AssetMetadata* Find(AssetHandle handle) const;
		AssetHandle FindByPath(std::string_view path) const; // File, sub-asset or Builtin/ path; exact bytes
		AssetHandle FindSubAsset(AssetHandle parent, AssetType kind, uint32_t index) const;
		std::vector<const AssetMetadata*> GetAll() const;
		Result<void> Add(AssetMetadata metadata);            // Rejects duplicate handles and case-folded collisions
		void Remove(AssetHandle handle);                     // With its sub-assets
	};

	// The reference rule, used by every JSON reader, command and Lua binding. "^[0-9a-f]{16}$" is a handle; anything else
	// must be an exact registered path: Assets/<file>, a §2.3 sub-asset path (singular kinds: <file>/Mesh/Hull), or
	// Builtin/{Meshes,Materials,Textures,Environments,Fonts}/<Name> (plural folders). expected = None
	// accepts any type. Errors carry `pointer` (the caller's JSON Pointer) and a Hint: `code` (the caller's, Arch D33:
	// InvalidArgument for params and Lua, ParseError for documents) for malformed text ("..", "\", empty segments,
	// uppercase hex, Engine/ or absolute paths) and for a wrong type ("Assets/Ship.glb is a Model; Mesh expected", hint:
	// its Mesh sub-asset paths); NotFound for unknown handles and paths (hint: the case-insensitive match, if any).
	// Writers store the returned handle, never the path.
	Result<AssetHandle> ResolveAssetReference(const AssetRegistry& registry, std::string_view reference,
		AssetType expected = AssetType::None, std::string_view pointer = {},
		ErrorCode code = ErrorCode::InvalidArgument);

}
```

## 3. Import (OnyxTools; Arch D6, §9.2)

### 3.1 Importer contract
Importers are pure: equal source bytes, dependency bytes, settings and sub-asset table give equal diagnostics and
product bytes. They never throw (the libraries are C; `AssetCooker` catches `std::bad_alloc`) and never assert on data:
every problem is an `AssetDiagnostic {Severity (Info, Warning, Error), Path, Pointer, Message}`, with an RFC 6901
Pointer into the glTF JSON, `.meta` or `.oxmat` when there is one. `AssetDiagnostic`, `ImportResult`, `CookResult`,
`SubAssetChange` and `AssetRefreshReport` are declared in the Onyx header `O/Asset/AssetDiagnostics.h` (frozen by WP
3.0), which both `OnyxTools` and `AssetManager` include, because an Onyx header may never name an `OnyxTools` type
(layering rule L3). `ImportSource {Path (diagnostics only), Bytes,
Handle, Settings, Files}` reads siblings only through `Files`, which serves only the §5 dependency list; `ImportResult`
is `{Succeeded, Diagnostics}`. `AssetCooker::Cook(source) → CookResult {Succeeded, Diagnostics, SubAssetChanges}`
runs `ListSubAssets` → `MatchSubAssets` → `Import`, stages each product as a temporary file, publishes all of them by
atomic rename only if no error occurred (all-or-nothing), then rewrites the `.meta` if the table changed. OnyxEditorLib
installs `Cook` as `ProjectDirectorySource`'s `CookFunction`.

```cpp
namespace Onyx {

	// Receives each product as soon as it is ready, in (Type, Index) order, so memory stays bounded.
	class IProductSink
	{
	public:
		virtual ~IProductSink() = default;
		virtual Result<void> Write(AssetType type, uint32_t index, Buffer cookedBytes) = 0;
	};

	// Pure and stateless; main thread in v1. Never throws; every problem is a diagnostic.
	class IAssetImporter
	{
	public:
		virtual ~IAssetImporter() = default;
		virtual AssetType GetSourceType() const = 0;
		// Sub-assets the source defines (glTF: JSON only, no buffers). Empty for single-product types.
		virtual Result<std::vector<SubAssetDescriptor>> ListSubAssets(const ImportSource& source) const = 0;
		// Validates and cooks with the final handle table (§2.3). ImportResult::Succeeded is false iff an error occurred.
		virtual ImportResult Import(const ImportSource& source, std::span<const SubAssetRecord> subAssets,
			IProductSink& sink) const = 0;
	};

}
```

### 3.2 glTF 2.0 (cgltf, Assets §2)
1. Size ≤ 2 GiB − 1. `cgltf_parse` runs with a counting allocator (≤ 4 GiB in total) and sandboxed `file.read`/`release`
   callbacks: a path must be on the §5 dependency list, and when cgltf passes a non-zero `*size` (the buffer's
   `byteLength`) a shorter file is an error, because `cgltf_validate` trusts `byteLength`.
2. Reject any `extensions_required` entry other than KHR_texture_transform, KHR_mesh_quantization, KHR_materials_unlit,
   KHR_materials_emissive_strength and KHR_lights_punctual (cgltf parses the list but never enforces it, Assets §2.1).
3. Check each `data:` buffer's `byteLength` against its decodable base64 length (cgltf allocates `byteLength` first),
   then `cgltf_load_buffers`.
4. Range-check every buffer view, accessor (`offset + stride × (count − 1) + element size ≤ view size`) and sparse view
   with checked 64-bit arithmetic, then `cgltf_validate`, whose own arithmetic is unchecked (Assets §2.2).
5. Map as below; cook products in (Type, Index) order; `cgltf_free` always runs (RAII).

| glTF | Onyx |
|---|---|
| Scene | `data->scene`, else `scenes[0]`, else every root node; nodes in depth-first pre-order (a parent's index precedes its children's); nodes outside the scene are dropped |
| Node | `Name` = node name, else mesh name, else `Node <index>`; `matrix` decomposed (warning if recomposition differs by > 1e-4); quaternion → Euler degrees by the inverse of `glm::quat(glm::radians(Rotation))` (Arch §10.3); translation × `Scale` |
| Primitive | One submesh per triangle primitive; strips `{v_i, v_(i+1+i%2), v_(i+2−i%2)}` and fans `{v_(i+1), v_(i+2), v_0}` become lists (spec formulas); missing indices are generated; index-degenerate triangles are removed; points and lines are dropped (warning); no POSITION → skipped (warning) |
| Attributes | `cgltf_accessor_unpack_floats` (sparse, normalized and KHR_mesh_quantization data); `TEXCOORD_0/1` and `COLOR_0` (VEC3 → alpha 1, clamped, linear) are kept, others dropped; sparse indices are an error (`cgltf_accessor_unpack_indices` returns 0); non-finite positions are an error |
| Normals | Absent, non-finite or zero-length → the primitive is unwelded, gets flat (counter-clockwise face) normals and its TANGENTs are ignored (spec) |
| Tangents | A valid TANGENT is kept under `IfMissing` (renormalized, `w` snapped to ±1). Otherwise `genTangSpaceDefault` per primitive on the UV set of its material's normal texture (the KHR_texture_transform `texCoord` wins; UV0 without a normal texture; the other set if that one is absent), fed `(u, 1 − v)` (Rendering §3), unwelded per corner, then re-welded by bit-exact equality of all attributes in first-occurrence order. No UVs → an orthonormal tangent (Duff et al. 2017), `w = +1` |
| Mesh | All primitives of a glTF mesh → one `.oxmesh`; ≤ 16,777,215 vertices, else error; skinned → bind pose + warning (placement may differ, Assets §2.3); morph targets ignored (warning) |
| Material | `baseColorFactor` RGB and `emissiveFactor` (linear) → sRGB-encoded floats (exact OETF in double, rounded once; the round trip is within 2e-6, not bit-exact); alpha, metallic, roughness, normal scale, occlusion strength, alpha mode and cutoff, double-sided copied (glTF defaults written explicitly); KHR_materials_unlit → `Unlit`; KHR_materials_emissive_strength → `EmissiveStrength` |
| Texture slot | `Texture` = the (image, color space) sub-asset: BaseColor and Emissive SRGB, the other three Linear; `TexCoord` = the transform's `texCoord`, else the slot's (≥ 2 → 0 + warning); KHR_texture_transform `offset`, `rotation` (rad → deg), `scale`; `wrapS`/`wrapT` 10497, 33071, 33648 → Repeat, ClampToEdge, MirroredRepeat; `magFilter` 9728 → Nearest, else Linear; no sampler → Repeat, Repeat, Linear (spec) |
| Image | `bufferView` (`cgltf_buffer_view_data`), `data:` (`cgltf_load_buffer_base64`) or a dependency file, decoded as §3.3; missing or undecodable, or only KHR_texture_basisu/EXT_texture_webp without a core `source` → the slot stays null + warning |
| KHR_lights_punctual (`ImportLights`) | Directional, Point, Spot; color linear → sRGB (exact OETF, Core `ColorSpace.h`); intensity as-is (lux, cd), clamped to Arch §10.3 with a warning; `range × Scale`, absent → `max(√(intensity / 0.01 lx), 0.1)` m (where illuminance falls below 0.01 lx); cones rad → deg, outer clamped to [1, 89] and inner to [0, outer − 1], each clamp with a warning |
| Camera (`ImportCameras`) | `yfov` → `VerticalFieldOfView` (deg); `OrthographicSize = 2 × ymag × Scale`; `NearClip = max(znear × Scale, 0.001)`; `FarClip = zfar × Scale`, absent (infinite) → 1000; `aspectRatio` and `xmag` ignored (aspect comes from the viewport, Arch §10.3); out-of-range values clamped with a warning |
| Other extensions | One warning each; required → error (step 2); EXT_mesh_gpu_instancing → one instance + warning |

### 3.3 Other importers
| Type | Rules |
|---|---|
| Texture | `stbi_info_from_memory` first (≤ 16384 per side, also `STBI_MAX_DIMENSIONS`); always 4 channels (RGB8 is not a mandatory sampled format, Assets §2.4); a 16-bit PNG (`stbi_is_16_bit_from_memory`) → RGBA16_UNORM only when Linear, else 8-bit (info); ICC and gamma chunks ignored; never the global flip setters or `stbi_loadf` on LDR data |
| Mips | Full chain to 1×1, `size(i+1) = max(1, ⌊size(i)/2⌋)`; separable box: an even axis averages pairs; an odd axis n = 2m+1 gives texel j the sources 2j, 2j+1, 2j+2 with weights ((m−j)/n, m/n, (j+1)/n), the exact area weights; SRGB data decoded and re-encoded by table (round to nearest), filtered in float; alpha and Linear data filtered as-is; fixed loop order |
| Environment | `stbi_is_hdr_from_memory` required; `stbi_loadf_from_memory(…, 4)`; per channel NaN → 0, negative → 0, > 65,504 or +Inf → 65,504 (Assets H1: the kloofendal sun peaks at 73,472), clamp count reported (info); float → half, round to nearest even; width ≠ 2 × height → warning |
| AudioClip | `ProbeAudioClip(bytes)` (Audio.md; WP 3.0 freezes it, 3.2 implements it) decodes every frame from memory (pull mode, so Vorbis lengths are exact), so corrupt data is an error; channels, rate and length reported (info); the product is the `.oxclip` clip info with the length in 48 kHz frames (§4, Arch D59), which Audio uses for every clip because push-mode Vorbis streams report none; a length of 0 is an error and a non-stream clip over 300 s a warning (Audio refuses both, Audio.md); the file stays as-is |
| Font | ≤ 64 MiB; sfnt table directory in bounds, with `cmap head hhea hmtx` and `glyf`+`loca` or `CFF `; `stbtt_InitFont` on face 0 (collections warn); SDF render of ASCII 32–126 (A13); the file stays as-is |
| Script | ≤ 16 MiB, valid UTF-8; a leading `0x1B` (binary chunk) is an error; stored as-is (syntax: `script.check`) |
| `.oxmat`, Prefab, Scene | Not imported; `asset.refresh` parses `.oxmat` files and reports diagnostics; `project.validate` checks scenes and prefabs |

## 4. Cooked formats (readers in Onyx, writers in `OT/Cook/CookedWriters.h`)

Common header, 32 bytes, little-endian, no pointers, timestamps or paths (Arch §8.3): magic `4F 58 43 4B` ("OXCK") @0;
`AssetType` u32 @4; format version u32 @8; reserved 0 @12; payload size u64 @16 (= file size − 32); CRC-32 (IEEE, Core)
of the payload u32 @24; reserved 0 @28. Payloads are tightly packed u32/f32 little-endian fields.

| Format | Payload |
|---|---|
| `.oxmesh` | `VertexCount, IndexCount, SubmeshCount, Reserved` (u32); `BoundsMin, BoundsMax, SphereCenter` (f32×3), `SphereRadius` (f32); submeshes {`IndexOffset, IndexCount, MaterialIndex, Reserved`} (u32); position stream f32×3 per vertex; attribute stream 52 bytes per vertex: Normal f32×3 @0, Tangent f32×4 @12, TexCoord0 f32×2 @28, TexCoord1 f32×2 @36, Color RGBA16 UNORM @44; indices u32. Size = 56 + 16S + 64V + 4I |
| `.oxtex` | `Width, Height, Format (0 RGBA8_UNORM, 1 RGBA8_SRGB, 2 RGBA16_UNORM), MipCount` (u32); mips 0…n−1 of `max(1, W >> i) × max(1, H >> i)` texels, rows top first (glTF UV origin, no flip) |
| `.oxenv` | `Width, Height, Format (0 = RGBA16_SFLOAT), Reserved` (u32); W × H texels, alpha 1, row 0 = zenith (Rendering §4 equirect convention) |
| `.oxmodel` | A canonical JSON document `Type: "Model"` whose `FormatVersion` equals the header's |
| `.oxclip` | `LengthFrames` (u64: the clip's length resampled to 48 kHz, `ceil(SourceFrames × 48000 / SourceRate)`), `SourceFrames` (u64), `SourceRate`, `Channels` (u32); from `ProbeAudioClip`'s full decode (Arch D59) |

- **Mesh rules.** Absent attributes take defaults (TexCoord1 = TexCoord0, Color white); bounds are the positions' AABB
  and a sphere around its center through the farthest vertex; an empty mesh has zero counts. `MaterialIndex` is the
  parent's Material sub-asset `Index`; `DefaultMaterialIndex` means the parent's glTF default material, or
  `Builtin/Materials/Default` for parentless meshes. Streams upload unchanged: stride 52 and all offsets are multiples
  of 4, as MoltenVK's `minVertexInputBindingStrideAlignment` requires (`MVKDevice.mm:2433`), and RGBA16 UNORM is a
  mandatory vertex format (`formats.adoc:3635`).
- **Readers** check magic, type, exact version (cooked data is re-cooked, never migrated), size, CRC, count limits,
  `IndexCount % 3 == 0`, every index `< VertexCount`, submesh ranges and finite floats, else `ParseError`.
- **`.oxmodel` nodes:** `Name`; `Parent` (node index or null); `Translation` (m), `Rotation` (deg, Arch §10.3), `Scale`;
  `Mesh` (handle or null); `Materials` (one handle per submesh); `Light` (`Type` {Directional, Point, Spot}, `Color`
  sRGB, `Intensity`, `Range`, `InnerConeAngle`, `OuterConeAngle`, named like the light components) or null; `Camera`
  (`Projection`, `VerticalFieldOfView`, `OrthographicSize`, `NearClip`, `FarClip`) or null. The root `Name` is the glTF
  scene name or empty, never the file name; it is metadata only (`asset.get`, the inspector), because the instantiated
  root entity is named by the caller's `Name`, else the file stem (Arch §10.5). `Scene::InstantiateModel` (`Scene.md`)
  maps nodes to entities and creates cameras with `Primary = false` (A8).

```json
{ "FormatVersion": 1, "Name": "Ship", "Type": "Model", "Nodes": [
	{ "Camera": null, "Light": null, "Materials": ["be8d73ba35f9fef5"], "Mesh": "ae7b8d32da1f0fff", "Name": "Hull",
	  "Parent": null, "Rotation": [0, 0, 0], "Scale": [1, 1, 1], "Translation": [0, 0, 0] },
	{ "Camera": null, "Light": { "Color": [1, 0.9, 0.8], "InnerConeAngle": 0, "Intensity": 800, "OuterConeAngle": 45,
	  "Range": 12, "Type": "Spot" }, "Materials": [], "Mesh": null, "Name": "Lantern", "Parent": 0,
	  "Rotation": [-90, 0, 0], "Scale": [1, 1, 1], "Translation": [0, 2.5, -4] } ] }
```
(Compacted; the canonical writer sorts keys and puts one key per line.)

## 5. Cook cache and keys (Arch D6, §9.2)

- **Entries:** `<project>/.onyx/Cache/Cooked/<key>.<ext>`, one per product: (Texture, 0), (Environment, 0), (Model, 0)
  or (AudioClip, 0) for the file itself plus (Kind, Index) per sub-asset; `ext` by type (`.oxtex .oxenv .oxmesh .oxmodel
  .oxclip`; glTF materials are plain canonical `.oxmat` JSON, so one reader serves authored and imported materials).
  Entries are immutable; publishing onto an existing entry keeps it (same key ⇒ same bytes), so two editor processes on
  one project are safe. A corrupt entry (size or CRC) is deleted and re-cooked with a warning; deleting the directory
  (`asset.clear_cache`) is always safe.
- **Dependencies:** `FindGltfDependencies` (Onyx, A5) checks `.glb` header and chunk bounds, pre-scans JSON depth, takes
  `buffers[].uri` then `images[].uri` minus `data:` URIs, percent-decodes them exactly like `cgltf_decode_uri`, resolves
  them against the source's folder and validates them with `ValidateProjectPath` (`..`, absolute and `://` are errors).
  The importer's file sandbox serves only this list, so the key covers every byte the importer reads.
- **Key** = SHA-256 over this exact byte sequence (integers little-endian):

| # | Bytes |
|---|---|
| 1 | ASCII `OnyxCookKey` followed by `0x00` (12 bytes); u32 `CookKeyLayoutVersion` (1) |
| 2 | u32 product `AssetType`; u32 product `Index` |
| 3 | u32 `ImporterVersion` of the source's type; u32 `CookedFormatVersion` of the product's type |
| 4 | u64 length, then the canonical JSON of the `.meta` `Importer` object (JSONWriter, no trailing newline) |
| 5 | u64 length, then the canonical JSON of the `.meta` `SubAssets` array (`[]` when empty) |
| 6 | u32 source count; per source (the file, then its dependencies in list order): u8 1 + its 32-byte SHA-256, or u8 0 if missing |

  This realizes Arch §9.2's formula: digests stand in for the bytes (each file is hashed once per change, memoized by
  path, size and mtime), item 5 covers the sibling handles of A6, and item 6 covers external glTF files. Paths, the
  `.meta` file's own bytes and the source's own handle are not inputs, so moves and line-ending changes keep the cache.
- **Miss:** the editor's `CookFunction` cooks every product of the source; the player has none and gets `NotFound`
  "`<path>`: not imported: run asset.refresh". **Determinism:** fixed iteration orders, canonical JSON, field-by-field
  little-endian writes (never a struct `memcpy` with padding), no timestamps, `-ffp-contract=off` (Arch §3.3).

```cpp
namespace Onyx {

	// Asset/CookedFormats.h (the player computes keys too, so these constants live in Onyx)
	struct ImporterVersion // In every cook key; bump when an importer's output can change for the same input
	{
		static constexpr uint32_t Texture = 1, Environment = 1, Model = 1, AudioClip = 1;
	};

	struct CookedFormatVersion // In every cook key; readers accept exactly these values
	{
		static constexpr uint32_t Texture = 1, Environment = 1, Model = 1, Mesh = 1, AudioClip = 1;
		static constexpr uint32_t Material = MaterialFormatVersion; // The .oxmat document version (1)
	};

	constexpr uint32_t DefaultMaterialIndex = 0xffffffff; // The §10 limits live here too (MaxMeshVertices, ...)
	Result<MeshData> ReadCookedMesh(const Buffer& bytes); // Fully validated; likewise Texture, Environment, Model

	// Asset/CookKey.h
	using Digest256 = std::array<std::byte, 32>; // A Core SHA256 result

	struct CookKeyInputs
	{
		AssetType ProductType = AssetType::None;
		uint32_t ProductIndex = 0;                     // 0 for the file's own product
		uint32_t ImporterVersion = 0;
		uint32_t FormatVersion = 0;
		std::string CanonicalSettings;                 // JSONWriter output of the .meta "Importer" object
		std::string CanonicalSubAssets;                // JSONWriter output of "SubAssets"
		std::vector<std::optional<Digest256>> Sources; // The file, then its dependencies; nullopt = missing
	};

	using CookKey = Digest256;                           // ToHex(key), 64 lowercase characters, is the file stem
	CookKey ComputeCookKey(const CookKeyInputs& inputs); // Pure: SHA-256 over the §5 byte sequence
	// Project paths of a .gltf/.glb's external buffers and images, in buffers[] then images[] order, de-duplicated.
	Result<std::vector<std::string>> FindGltfDependencies(const Buffer& source, std::string_view sourcePath);

}
```

## 6. AssetManager and data sources (Arch §9.3)

```cpp
namespace Onyx {

	using CookFunction = std::function<CookResult(const AssetMetadata& source)>; // Installed by OnyxEditorLib

	// Registry entries and runtime bytes; main thread; data problems become diagnostics. ProjectDirectorySource: Assets/,
	// .meta files and the cook cache (SetCookFunction in the editor only); PakSource: a .oxpak with AssetRegistry.json.
	class IAssetDataSource
	{
	public:
		virtual ~IAssetDataSource() = default;
		virtual AssetRefreshReport Scan(AssetRegistry& registry) = 0;              // §2.2 rules
		virtual Result<Buffer> ReadRuntimeData(const AssetMetadata& metadata) = 0; // Cooked entry or file bytes
		virtual bool IsReadOnly() const = 0;
	};

	// Loads, caches and reloads assets. Main thread only, synchronous, no streaming; never throws or asserts on data.
	// Loaded assets are immutable: a reload replaces the cached object and holders keep the old one.
	class AssetManager
	{
	public:
		explicit AssetManager(Scope<IAssetDataSource> source); // Registers built-ins, then scans
		// T is a §7 CPU type. NotFound, InvalidArgument (wrong type), ParseError, VersionTooNew, IOError.
		template<typename T>
		Result<Ref<const T>> Get(AssetHandle handle);
		// Texture, Material, Mesh and Font only: Get, else Checker, Default, empty mesh or Default font; logs once.
		template<typename T>
		Ref<const T> GetOrFallback(AssetHandle handle);
		Result<Buffer> ReadRuntimeData(AssetHandle handle); // Uncached bytes (prefabs, scenes)
		Result<AssetHandle> Resolve(std::string_view reference, AssetType expected = AssetType::None,
			std::string_view pointer = {}) const;           // §2.4 on this registry
		const AssetRegistry& GetRegistry() const;

		AssetRefreshReport Refresh();                       // Editor: rescan, re-hash, cook, reload; queues changes
		void Reload(AssetHandle handle);                    // Editor: after a command rewrote the asset's file
		void PollForChanges(float budgetMilliseconds);      // GUI editor only, once per frame (1 ms)
		void DispatchChanges();                             // Frame end; listeners in registration order
		void ReleaseUnused();                               // Drops entries nobody else holds
		void AddListener(IAssetListener* listener);         // Non-owning; remove before destruction
		void RemoveListener(IAssetListener* listener);
	};

}
```

- **Get:** registry lookup, `T::StaticType` check, cache hit or remembered failure (A12), else built-ins (code or
  `Engine/`) or `ReadRuntimeData` → reader → cache. Get never loads what an asset references (a material does not load
  its textures); for a mesh it fills `DefaultMaterials` via `FindSubAsset(parent, Material, MaterialIndex)`. Without a
  fallback the caller handles the error: Environment → constant ambient, AudioClip → silence, Script → faulted
  instance, Model, Prefab and Scene → a failed command or Lua error. Loads follow first use (Arch §14).
- **ProjectDirectorySource** computes the product key (§5), reads `<key>.<ext>`, and on a miss calls the cook function
  (once per source and key inputs, A12) and reads again. In the player it writes nothing and has no cook function.
- **Refresh:** rescan (§2.2); re-hash files whose size or mtime changed, plus files whose mtime lies within 2 s of the
  previous scan (git's "racy clean" rule, for coarse timestamps); cook every source with a missing product; reload
  changed loaded assets; return `AssetRefreshReport {Changes, Diagnostics, SubAssetChanges}` sorted by path.
- **Hot reload (GUI editor only):** `PollForChanges` stats every registered file, `.meta` and directory under `Assets/`
  round-robin within the budget and only detects; on a change the GUI submits `asset.refresh` (origin `GUI`) through
  its command queue (Arch §9.3, D11), so the re-cook and reload of that file and the models depending on it run
  inside a command. Headless editors and the player never poll; agents call `asset.refresh`.
- **Notifications:** `IAssetListener::OnAssetsChanged(std::span<const AssetChange>)` with `AssetChange {Handle, Type,
  Kind: Added, Modified or Removed}`, at frame end only (Application after `OnRender`; the headless editor after each
  command), never inside `Get`. `ReleaseUnused` runs after a scene switch and optionally after uploads (`Renderer.md`);
  reloads are deterministic, so `StateHash` is unaffected. **PakSource** reads `AssetRegistry.json` and each entry's
  `Data`; the pak reader and the cooked readers each verify their CRC.

## 7. CPU asset types

```cpp
namespace Onyx {

	struct MeshVertexAttributes // Attribute-stream element, 52 bytes, uploaded unchanged
	{
		glm::vec3 Normal;
		glm::vec4 Tangent;   // xyz unit; w = +1 or -1; bitangent = w * cross(Normal, Tangent.xyz) (glTF)
		glm::vec2 TexCoord0;
		glm::vec2 TexCoord1;
		glm::u16vec4 Color;  // Linear RGBA16 UNORM (glTF COLOR_0)
	};
	static_assert(sizeof(MeshVertexAttributes) == 52);

	struct MeshData // Renderer uploads it; Physics builds mesh colliders from it
	{
		static constexpr AssetType StaticType = AssetType::Mesh;
		std::vector<glm::vec3> Positions;          // Position stream, 12 bytes per vertex
		std::vector<MeshVertexAttributes> Attributes;
		std::vector<uint32_t> Indices;             // Triangle lists, counter-clockwise front faces
		std::vector<Submesh> Submeshes;            // {IndexOffset, IndexCount, MaterialIndex = DefaultMaterialIndex}
		std::vector<AssetHandle> DefaultMaterials; // One per submesh, resolved at load
		glm::vec3 BoundsMin = { 0.0f, 0.0f, 0.0f };
		glm::vec3 BoundsMax = { 0.0f, 0.0f, 0.0f };
		glm::vec3 SphereCenter = { 0.0f, 0.0f, 0.0f };
		float SphereRadius = 0.0f;
	};

}
```

| Type (each has `static constexpr AssetType StaticType`) | Fields | Consumer |
|---|---|---|
| `TextureData` | `Width`, `Height`, `MipCount`, `Format` {RGBA8UNORM, RGBA8SRGB, RGBA16UNORM}, `Pixels` (mips 0…n−1, rows top first) | Renderer |
| `EnvironmentData` | `Width`, `Height`, `Pixels` (RGBA16_SFLOAT, ≤ 65,504) | Renderer IBL bake (Rendering §4) |
| `ModelData` | `Name`, `Nodes` (§4 node fields; `Light` and `Camera` as `std::optional`) | `Scene::InstantiateModel` |
| `MaterialAsset` | §7.1 | Renderer |
| `ScriptAsset` | `Source` (UTF-8, BOM stripped), `ChunkName` (`@Assets/...`, Arch §11.1) | Script: the only path scripts load through (A17) |
| `FontAsset` | `Data` (face 0) | Renderer SDF atlas (Rendering §9) |
| `AudioClipAsset` | `DataPath` (the VFS path of the encoded file, `Assets/<path>` for project directories and paks alike), `Stream`, `LengthFrames` (from the `.oxclip` product, Arch D59) | Audio opens it through `AudioVFS` (Audio.md A6); stream pages are read on miniaudio's job thread, which the thread-safe VFS reads allow (Arch §6) |

### 7.1 `MaterialAsset` (`.oxmat`, `MaterialFormatVersion` 1; also the cooked form of glTF materials; Arch §9.4)
Reflected (D4); colors are sRGB-encoded (D15), alpha is linear. glTF materials and built-ins are read-only; copy one
into an `.oxmat` to edit it. Validation (load, `material.*`, `project.validate`) warns when a slot's texture has the
other color space (an sRGB normal map is a common mistake).

| Field | Type = default | Range | Meaning (glTF source) |
|---|---|---|---|
| `ShadingModel` | {Lit, Unlit} = Lit | — | Unlit: base color × texture × vertex color + emissive, no lighting (KHR_materials_unlit) |
| `BaseColor` | color4 = (1, 1, 1, 1) | 0–1 | Multiplies `BaseColorTexture` and `COLOR_0`; alpha = opacity (`baseColorFactor`) |
| `Metallic` | float = 0 | 0–1 | × texture B (`metallicFactor`) |
| `Roughness` | float = 0.5 | 0–1 | Perceptual; × texture G (`roughnessFactor`) |
| `Emissive` | color3 = (0, 0, 0) | 0–1 | × `EmissiveTexture` (`emissiveFactor`) |
| `EmissiveStrength` | float = 1 | 0–1e6 | Multiplier; exposure-independent (Rendering §3; KHR_materials_emissive_strength) |
| `NormalScale` | float = 1 | −100–100 | Scales the tangent-space normal's XY (`normalTexture.scale`) |
| `OcclusionStrength` | float = 1 | 0–1 | `1 + s·(ao − 1)`, indirect light only (`occlusionTexture.strength`) |
| `AlphaMode` | {Opaque, Mask, Blend} = Opaque | — | `alphaMode` |
| `AlphaCutoff` | float = 0.5 | 0–1 | Mask threshold (`alphaCutoff`) |
| `DoubleSided` | bool = false | — | No culling; back faces flip the normal (`doubleSided`) |
| `BaseColorTexture`, `EmissiveTexture` | TextureSlot | — | SRGB textures; a null slot samples white |
| `MetallicRoughnessTexture`, `OcclusionTexture` | TextureSlot | — | Linear; a null slot samples white |
| `NormalTexture` | TextureSlot | — | Linear; a null slot leaves the normal unperturbed |

| `TextureSlot` field | Type = default | Meaning |
|---|---|---|
| `Texture` | AssetRef = null | A `Texture` asset (handle, or a path when authored) |
| `TexCoord` | uint = 0 (0–1) | UV set |
| `Offset`, `Scale` | vec2 = (0, 0), (1, 1) (finite) | KHR_texture_transform: `uv' = T(Offset) · R(Rotation) · S(Scale) · uv` |
| `Rotation` | float = 0 (deg, counter-clockwise, finite) | As above |
| `WrapU`, `WrapV` | {Repeat, ClampToEdge, MirroredRepeat} = Repeat | Sampler addressing |
| `Filter` | {Linear, Nearest} = Linear | Linear = trilinear + the quality preset's anisotropy; Nearest for pixel art |

## 8. Built-ins, OnyxCooker and build-time cooking

`BuiltinAssets` (`O/Asset/BuiltinAssets.h`) holds a `static constexpr AssetHandle` per row, named `<Name><Kind>`:
`CubeMesh` … `CylinderMesh` (`0x01`–`0x05`), `DefaultMaterial` … `PurpleMaterial` (`0x10`–`0x19`), `WhiteTexture`,
`BlackTexture`, `FlatNormalTexture`, `CheckerTexture` (`0x20`–`0x23`), `StudioEnvironment`, `OutdoorEnvironment`
(`0x30`, `0x31`), `DefaultFont`, `MonoFont` (`0x40`, `0x41`); plus `Register(AssetRegistry&)` and
`CreateMesh(AssetHandle)`. Built-ins are read-only and a released handle never changes meaning. Material colors are
`#RRGGBB / 255` (sRGB), Metallic 0, Roughness 0.5, Lit, Opaque.

| Handle | `Builtin/` path | Content |
|---|---|---|
| `0x01`–`0x05` | `Meshes/Cube`, `Sphere`, `Plane`, `Capsule`, `Cylinder` | Analytic geometry below (`0x06`–`0x0f` reserved) |
| `0x10`–`0x19` | `Materials/Default`, `White`, `Black`, `Gray`, `Red`, `Green`, `Blue`, `Yellow`, `Orange`, `Purple` | `#CCCCCC`, `#FFFFFF`, `#000000`, `#808080`, `#E53935`, `#43A047`, `#1E88E5`, `#FDD835`, `#FB8C00`, `#8E24AA` (`0x1a`–`0x1f` reserved) |
| `0x20`–`0x23` | `Textures/White`, `Black`, `FlatNormal`, `Checker` | 1×1 RGBA8_UNORM (255,255,255,255), (0,0,0,255), (128,128,255,255); Checker 64×64 RGBA8_SRGB with 8-px squares `#FF00FF`/`#202020`, 7 mips: the error fallback |
| `0x30`, `0x31` | `Environments/Studio`, `Outdoor` | `Engine/Environments/{Studio,Outdoor}.oxenv`, cooked from `Vendor/PolyHaven/studio_small_09_2k.hdr` and `kloofendal_48d_partly_cloudy_puresky_2k.hdr` |
| `0x40`, `0x41` | `Fonts/Default`, `Mono` | `Engine/Fonts/{Roboto-Medium,Cousine-Regular}.ttf`, copied from `Vendor/ImGui/misc/fonts/` (D26) |
| `0x50`–`0xff` | — | Reserved |

| Mesh | Analytic construction: one submesh (`DefaultMaterialIndex`); counter-clockwise outward winding; `u` runs along the tangent and `v` against the bitangent, so every `w = +1` |
|---|---|
| Cube | 1 m edge, centered; 24 vertices, 12 triangles; each face UV 0–1, image up = +Y on the sides, −Z on top, +Z below |
| Sphere | r 0.5; θ = πj/16, φ = 2πi/32 (i ≤ 32, j ≤ 16); `p = r(−sinθ sinφ, cosθ, −sinθ cosφ)`, `u = i/32`, `v = j/16`, seam at −Z; 561 vertices, 960 triangles (zero-area pole triangles dropped) |
| Plane | 1 × 1 m in XZ at y = 0, normal +Y; `u = x + 0.5`, `v = z + 0.5`; 4 vertices, 2 triangles |
| Capsule | r 0.5, height 2 along Y (cylinder half-height 0.5); 32 segments, 8 rings per hemisphere plus the cylinder band; `v` proportional to arc length from the top |
| Cylinder | r 0.5, height 1 along Y; 32 segments; side `u = i/32`, `v` top to bottom; flat caps with planar UVs (top as Plane, bottom mirrored in v) |

Collider defaults match: BoxCollider half-extents 0.5, SphereCollider radius 0.5, CapsuleCollider and CylinderCollider
radius 0.5 with half-height 0.5 (Arch §10.3). Tangents are analytic because `Onyx` must not contain MikkTSpace (D2).

**OnyxCooker** (host tool, `Tools/OnyxCooker/`): `--input <source> --output <dir> [--meta <file.meta>] [--report
<file.json>]` cooks every product of one source into `<dir>/<key>.<ext>` and prints a canonical JSON report (`Products
[{Type, Index, Name, Handle, Key, File}]`, `SubAssets`, `Diagnostics`); without `--meta` it uses default settings and a
parent handle made of the source digest's first 8 bytes with the top bit set, and it never writes a `.meta`.
`--engine-environment --input <file.hdr> --output <file.oxenv>` cooks one engine environment. Exit codes: 0 success
(warnings allowed), 1 an error diagnostic, 2 usage (any unknown flag). **Build time:** `cmake/OnyxResources.cmake`
defines `ox_cook_environment(NAME SOURCE)`, a custom command depending on `OnyxCooker` and the source that writes
`<bin>/Resources/Environments/<Name>.oxenv`; `OnyxResources` also copies the fonts. License texts are copied only by
`cmake/OnyxPackaging.cmake` (Export.md §6.3), so no two rules generate one file.

## 9. `AssetRegistry.json` (inside a pak)

```json
{ "FormatVersion": 1, "Type": "AssetRegistry", "Assets": [
	{ "AssetType": "AudioClip", "Data": "Cooked/51e0…a7.oxclip", "Handle": "0c6a5e3f9b1d2e47", "Index": 0, "Name": "",
	  "Parent": null, "Path": "Assets/Audio/Theme.ogg", "Settings": { "Stream": true } },
	{ "AssetType": "Mesh", "Data": "Cooked/9d4f…c2.oxmesh", "Handle": "ae7b8d32da1f0fff", "Index": 0, "Name": "Hull",
	  "Parent": "8f3a6c1e2b4d5f70", "Path": "Assets/Models/Ship.glb", "Settings": {} } ] }
```
(Compacted.) One entry per packed asset or sub-asset, sorted by (Path, AssetType, Index); entries use `AssetType`, like
`.meta` files, so the root `Type` keeps one meaning. `Data` is the pak path of the runtime bytes (`Export.md` owns the
layout: cooked products are content-addressed as `Cooked/<SHA-256 of the bytes>.<ext>`, so identical products are stored
once); authored JSON, scripts and fonts point at their own files; an AudioClip's `Data` names its `.oxclip` clip info,
and its encoded file is packed at its `Path`; `Other` files are not packed. `Settings` is the
`.meta` `Importer` object (`{}` for sub-assets; only `Stream` matters at runtime). Strict reader; `VersionTooNew` is a
player startup error (exit 3, Arch §15).

## 10. Threading, errors, limits and security

**Threading.** Everything here runs on the main thread (Arch §6); `AssetManager` and `AssetRegistry` assert it outside
Dist. Importers keep no state, MikkTSpace has no globals (Assets §2.4) and stb's failure reason is thread-local, so a
v1.x import worker changes only `AssetCooker`. `Get` never re-enters: cooks read sources through the VFS, and listeners
run only in `DispatchChanges`.

| Failure | Result | Surfaces as |
|---|---|---|
| Malformed reference, wrong type; unknown handle or path | `InvalidArgument` for params and Lua, `ParseError` in documents (Arch D33); `NotFound` with "did you mean" (+ Pointer, Hint) | Command error, Lua error, scene load error |
| Not imported (player, or the cook failed) | `NotFound` "`<path>`: not imported: run asset.refresh" | One log line; fallback rendered |
| Corrupt cooked entry | Editor: deleted and re-cooked (warning); player: `ParseError` | Log, `PlayerReport.Errors` |
| `.meta`, `.oxmat` or `AssetRegistry.json` too new | `VersionTooNew` | Asset unavailable; player exits 3 |
| Import problems | `AssetDiagnostic`s; an error fails the cook (remembered, A12) | `asset.refresh`/`asset.import` results, console, log |
| I/O (sharing violation, permissions) | `IOError`; retried at the next poll or refresh | Log |

| Input | Limit or check |
|---|---|
| Any source or dependency file | ≤ 2 GiB − 1 (stb takes `int` sizes) |
| Images | ≤ 16384 per side, checked by `stbi_info_from_memory` before any decode |
| glTF | Counting allocator ≤ 4 GiB; checked ranges; sandboxed URIs; ≤ 2^20 nodes and ≤ 2^20 sub-assets |
| Meshes | ≤ 16,777,215 vertices (Vulkan's guaranteed `maxDrawIndexedIndexValue`, `features.adoc:224`) and ≤ 2^28 indices |
| Fonts | Engine and project fonts only ("NO SECURITY GUARANTEE", `stb_truetype.h:6`); ≤ 64 MiB; A13 checks |
| Scripts | ≤ 16 MiB, text chunks only |
| JSON (`.meta`, `.oxmat`, `.oxmodel`, `AssetRegistry.json`, dependency scan) | Core reader: depth pre-scan ≤ 64, non-throwing (Arch §7) |
| Cooked files | Header, size, CRC, counts, indices and floats validated before use |

ASan robustness corpora run in Phase 3; libFuzzer targets (glTF importer, cooked readers, `.meta`) follow in Phase 12.

## 11. Platform notes

| Topic | Rule |
|---|---|
| Paths | Project paths only; OS calls on paths only in Platform, which never builds a `std::filesystem::path` (Arch §8.1); collisions under `ProjectPathSet` folding (ASCII, Latin-1, Greek, Cyrillic), of directories too, rejected, the same rule as Platform (NTFS and APFS default to case-insensitive) |
| Unicode | macOS may return decomposed (NFD) names; the registry compares bytes, so `project.validate` warns on non-ASCII asset paths |
| Timestamps | FAT has 2 s, NTFS 100 ns, ext4 and APFS ns granularity; the racy-clean rule (§6) keeps refresh exact |
| Windows | A read can fail while another program writes the file (`IOError`, retried); existing cache entries are never replaced (§5), so an entry held open by a running player never blocks a cook |
| Line endings | Readers accept CRLF; keys use canonical re-serialization; a `.gltf` rewritten by `autocrlf` only re-cooks, and the project template's `.gitattributes` marks glTF, images, audio and fonts `binary` (Arch §12.2) |
| MoltenVK | Vertex stride and offsets are multiples of 4 (§4); RGBA16_UNORM sampling and filtering are supported (`MVKPixelFormats.mm:1152`) and part of the device floor (Arch D41) |
| Bytes | Little-endian only (x86-64, arm64; `static_assert(std::endian::native == std::endian::little)`); cooked bytes are identical only within one environment (Arch §14, D94; MikkTSpace calls `acos`, `mikktspace.c:1417`; Euler conversion uses `atan2`), and caches and paks are never shared across platforms |

## 12. Editor, Lua and automation

| Surface | Contract |
|---|---|
| Automation (Arch §12.1; parameters in `Automation.md`) | `asset.import` copies a file under `Assets/` (a `.gltf` with its §5 dependencies), writes the `.meta`, cooks and returns diagnostics; `asset.refresh` returns the `AssetRefreshReport`; `asset.list`/`get` expose `AssetMetadata`, sub-asset paths, settings and the last diagnostics; `asset.move` moves file and `.meta` (handles and cache stay; warns when glTF dependencies stay behind); `asset.delete`, `create_folder`, `find_references`; `asset.set_import_settings` validates against the settings `TypeInfo`, rewrites the `.meta`, re-cooks; `asset.clear_cache`; `material.create/get/set` go through the `MaterialAsset` `TypeInfo` |
| Editor GUI (Phase 11) | Content browser over the registry (sub-assets nested), import-settings inspector, material editor, hot-reload toasts; every edit is a command (Arch D11) |
| Lua (`Scripting.md`) | Asset arguments and `Asset` properties go through `ResolveAssetReference` with the expected type (Arch §11.3); scripts have no file access |
| CLI | `OnyxCooker` (§8) |

## 13. Tests

Unit tests follow Arch §16.1 (`TEST_SUITE("Asset")`/`("Tools")`, cases `"<Type>: <behaviour>"`, data copied to
`build/<preset>/TestOutput/`), label `unit`; the Phase 3 gate also runs them under ASan + UBSan. Synthetic glTF files
are written with `cgltf_write`; Khronos samples come from `Vendor/GltfSampleAssets`. "…" repeats the type prefix.

| File (WP) | Cases | Roadmap Phase 3 acceptance |
|---|---|---|
| `T/Unit/Asset/AssetReferenceTests.cpp` (3.1) | "AssetHandle: Parse accepts only ^[0-9a-f]{16}$"; "AssetHandle: Generate never returns a reserved value"; "AssetReference: resolves handles, Assets/ paths, Builtin/ paths and sub-asset name and #index paths"; "…: malformed input is InvalidArgument with the caller's pointer"; "…: a wrong type names both types and suggests sub-asset paths"; "…: an unknown path suggests the case-insensitive match" | — |
| `T/Unit/Asset/AssetMetaTests.cpp` | "AssetMeta: every type round-trips byte-identically"; "…: 'ColourSpace' fails at /Importer/ColourSpace with a suggestion"; "…: FormatVersion 2 is VersionTooNew" | Robustness (`.meta`) |
| `T/Unit/Asset/AssetRegistryTests.cpp` | "AssetRegistry: a scan writes missing .meta files"; "…: an orphan .meta warns and survives"; "…: a duplicate handle stays with the byte-smaller path and re-keys the other and its sub-assets"; "…: a corrupt .meta is never overwritten"; "…: an extension change keeps the handle"; "…: collisions under ProjectPathSet folding (Assets/A.lua vs assets/a.LUA, Château vs CHÂTEAU) are rejected"; "…: a read-only scan writes nothing" | Robustness (`.meta`) |
| `T/Unit/Asset/SubAssetMatchTests.cpp` | "SubAssets: reordered nodes keep every handle"; "…: a renamed mesh keeps its handle by index"; "…: reordered, uniquely named meshes keep their handles"; "…: duplicate names fall back to index"; "…: added and vanished entries are reported"; "…: first-import handles equal the §2.2 example values"; "…: the salt skips taken and reserved values" | Sub-asset handle stability |
| `T/Unit/Asset/CookKeyTests.cpp` | "CookKey: a fixed input matches the committed digest"; "CookKey: changes with source bytes, dependency bytes, a missing dependency, settings, importer version, format version, product type, product index and sub-asset table" (one subcase each); "CookKey: unchanged by path, .meta whitespace or CRLF" | Key sensitivity |
| `T/Unit/Asset/GltfDependenciesTests.cpp` | "GltfDependencies: buffers then images, de-duplicated"; "…: rejects '..', absolute and https URIs"; "…: ignores data: URIs"; "…: rejects bad .glb chunk bounds"; "…: percent-decoding equals cgltf_decode_uri on a corpus" | Robustness (glTF) |
| `T/Unit/Asset/CookedReaderTests.cpp` | "CookedReader: rejects bad magic, type, version, size and CRC"; "…: rejects truncation, an index ≥ VertexCount, an out-of-range submesh, a NaN position and an excess MipCount" | Robustness |
| `T/Unit/Asset/AssetManagerTests.cpp` | "AssetManager: Get caches and type-checks"; "…: GetOrFallback returns Checker, Default and the empty mesh and logs once"; "…: a failed load is attempted once until its file changes"; "…: listeners run only in DispatchChanges"; "…: ReleaseUnused drops only unheld entries"; "…: a source without a cook function reports 'not imported: run asset.refresh'"; "…: PakSource loads from AssetRegistry.json; a corrupt pak gives errors"; "…: polling sees a modified, a new and a deleted file and a racy-clean edit" | Robustness (pak), fallbacks |
| `T/Unit/Asset/BuiltinTests.cpp` | "BuiltinAssets: handles are unique and paths resolve"; "…: material colors and texture pixels equal the §8 table"; per primitive "BuiltinGeometry: counts, normals, UVs and bounds equal the analytic reference"; "…: every face normal agrees with its vertex normals (outward, counter-clockwise)"; "…: tangents are orthogonal, w = +1 and within 1e-4 of MikkTSpace"; "…: collider defaults match the primitive sizes" | Built-ins |
| `T/Unit/Asset/MaterialAssetTests.cpp` | "MaterialAsset: defaults equal §7.1"; "…: Roughness 1.5 fails with /Roughness"; "…: a texture path resolves and is written back as a handle"; "…: an sRGB texture in NormalTexture warns" | — |
| `T/Unit/Tools/Import/GltfImporterTests.cpp` (3.2) | "GltfImporter: an unsupported extensionsRequired entry is an error at /extensionsRequired/0"; "…: an accessor whose count × stride overflows is an error, not a crash"; "…: data: URIs and GLB BIN chunks load"; "…: '../x.bin', absolute and https URIs are rejected"; "…: a file shorter than byteLength is an error"; "…: strips and fans equal the spec formulas"; "…: points and lines are dropped with a warning"; "…: missing normals give flat normals and ignore TANGENT"; "…: sparse and quantized attributes unpack"; "…: sparse indices are an error"; "…: Scale is baked into positions, translations, ranges and clips"; "…: unlit and emissive strength map to ShadingModel and EmissiveStrength"; "…: a skinned mesh imports in bind pose with a warning" | glTF suite |
| `T/Unit/Tools/Import/GltfSampleTests.cpp` | "GltfSample: every TextureTransform slot's Offset, Rotation, Scale and TexCoord equal the file"; "GltfSample: NormalTangentMirror tangents generated with Always match the supplied ones (w per vertex, xyz within 1e-3)"; "GltfSample: LightsPunctual lights import with candela, cone angles and sRGB colors"; "GltfSample: EmissiveStrength values match" (each case reads its Khronos sample from `Vendor/GltfSampleAssets`); "GltfImporter: cameras map yfov, ymag, znear and an absent zfar as §3.2" (synthetic; `Primary = false` is tested by Scene's model instantiation, WP 3.4) | glTF suite |
| `T/Unit/Tools/Import/TangentTests.cpp` | "MikkTSpace: a unit quad gives tangent (1, 0, 0, +1)"; "…: re-welding restores the vertex count of a smooth sphere" | MikkTSpace quad |
| `T/Unit/Tools/Import/ImageImporterTests.cpp` | "ImageImporter: gray and RGB expand to 4 channels"; "…: a 16-bit PNG stays 16-bit only when Linear"; "…: 16385 px fails before decoding"; "Mips: 3×3 odd-size weights equal the golden values"; "Mips: sRGB data is filtered in linear space"; "SRGBTables: equal double-precision pow" | Robustness (PNG) |
| `T/Unit/Tools/Import/EnvironmentImporterTests.cpp` | "EnvironmentImporter: kloofendal cooks without Inf or NaN and clamps to 65,504"; "…: NaN becomes 0" (`stbi_write_hdr`); "HalfFloat: every half round-trips and floats round to nearest even" | Kloofendal clamp, HDR robustness |
| `T/Unit/Tools/Import/{AudioClip,Font,Script}ImporterTests.cpp` | Truncated WAV, OGG and FLAC are errors (fixtures from `Vendor/MiniaudioTestData/` and generated WAVs); the `.oxclip` length of `48000-stereo.ogg` equals a full decode in 48 kHz frames (Arch D59) and a zero-length clip is an error; an `.mp3` registers as `Other` with a warning; Roboto and Cousine pass; a truncated table directory is an error; BOM, binary chunk and invalid UTF-8 | — |
| `T/Unit/Tools/Cook/CookDeterminismTests.cpp` | "Cook: two cooks of every T/Data input are byte-identical"; "CookedWriters: each format round-trips through its reader"; "CookedWriters: a one-triangle mesh equals its golden bytes" | Cook determinism |
| `T/Unit/Tools/Cook/AssetCookerTests.cpp` | "AssetCooker: products are published once and existing entries kept"; "…: a failed import publishes nothing and leaves the .meta untouched"; "…: the sub-asset table is rewritten only when it changes"; "…: a corrupt entry is re-cooked" | — |
| `T/Unit/Tools/Cook/OnyxCookerTests.cpp` | "OnyxCooker: cooks a glTF and lists its sub-assets and handles"; "…: an unknown flag exits 2"; "…: an import error exits 1" | Verification command |
| `T/Unit/Tools/Import/CorpusTests.cpp` | "Corpus: every file in T/Data/{Gltf,Textures,HDR,Audio,Fonts}/Corrupt/ yields diagnostics, never a crash" | Robustness under ASan |
| `T/Unit/Tools/Cook/EngineResourceTests.cpp` | "EngineResources: two cooks of each HDRI equal each other and <bin>/Resources" | Engine resources |

Later: Phase 4 scenario `Tests/Scenarios/AssetImport.jsonl` (import, refresh, settings, sub-asset paths); Phase 6
goldens TextureTransformTest, NormalTangentMirrorTest, AlphaBlendModeTest, EmissiveStrengthTest, MetalRoughSpheres.

## 14. Risks and open items

| Risk or open item | Mitigation or resolution |
|---|---|
| RGBA16_UNORM sampling and linear filtering are not mandatory in Vulkan (`formats.adoc:3635`) | Resolved: part of the Arch §1 device floor (D41); lavapipe, RADV and MoltenVK support it, and an adapter without it is unsuitable (RHI.md §3.1) |
| The cache grows without bound | `asset.clear_cache` is always safe; a garbage collector is v1.x |
| Hashing every source at the first refresh of a large project | Memoized per session by (path, size, mtime); measured in the Phase 4 scenarios |
| Synchronous cooks freeze the GUI (Arch §18) | Progress overlay; pure importers make a worker a v1.x change behind `AssetCooker` |
| Malformed fonts crash stb_truetype | Trusted fonts only plus the A13 checks; no fuzzing promise for stb_truetype itself |
| glTF edge cases: a KHR_texture_transform rotation on a normal map is not compensated in tangents; Euler conversion near ±90° pitch; skewed matrices | Warnings; the spec ("texture coordinates associated with the normal texture") and the Khronos sample renderer do the same for the first |
| Box-filtered mips thin out cut-out edges | Alpha-to-coverage for Mask (Rendering §7); a coverage-preserving option is v1.x |
| Cooked bytes differ across environments | Promised identical only within one environment (Arch §14, D94); caches and paks are never shared across platforms |
