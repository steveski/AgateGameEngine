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

Only a `Model` file has sub-assets (§2.3). A `.meta` of another type that lists any is unreadable (§2.2), and the
registry and `AssetRegistry.json` refuse a sub-asset whose parent is no `Model` (§2.4, §9; docs/Decisions.md, WP 3.1,
T-q).

`GetImportExtensions()` (a read-only accessor that WP 10.0 adds by amendment) lists every source extension an importer
handles in this build (the `Texture`, `Environment`, `Model`, `Script`, `AudioClip` and `Font` rows): the
`Import:<extension>` universe of the Feature Test's `FeatureMatrix.json` (Arch D93, Testing.md §6.3).

### 2.2 The `.meta` document
Every file under `Assets/` has a sibling `<file>.meta`, except names starting with `.`, `*.meta`, `Thumbs.db`,
`desktop.ini` and Platform's atomic-write temporaries. Root keys: `AssetType`, `FormatVersion` (1), `Handle`, `Importer`
(the type's settings, `{}` when it has none), `SubAssets` (a Model's, else empty; sorted by Kind name, then Index, on
read and on write), `Type: "AssetMeta"`. C++: `AssetMeta {AssetType, Handle, Importer, SubAssets}` (the field is
declared `Onyx::AssetType AssetType`, as it shares the enum's name) with `ImportSettings` = a `std::variant` of the §2.1
setting structs, each reflected (D4). It is written canonically only when its content changes, read strictly (an
unknown setting is an error with a JSON Pointer and a suggestion; a type without settings takes exactly `{}`, failing
at its first key; a `SubAssets` row of a type other than `Model` fails at `/SubAssets/0`), and migrated by Arch §8.2
rules with fixtures in `Tests/Data/Migrations/AssetMeta/`. Arch D39's schema subset has no combinators, so the
generated `.meta` schema lists under `Importer` the union of the Texture, Model and AudioClip keys, each described with
its type, while the reader takes only its type's keys.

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
| Corrupt or too-new `.meta` (sub-assets of a type other than `Model` included, §2.1) | Error with pointer; the asset is unavailable; the file is never overwritten | Same |
| `AssetType` disagrees with the extension | Rewritten with the new type and default settings, handle kept (a type other than `Model` drops the sub-asset table, whose entries are reported `Removed`); warning | Error |
| Duplicate handle (a copied file + `.meta`) | The byte-smaller path keeps it, so every clone of a repository decides alike (file times never decide); every other path gets a new handle and regenerated sub-asset handles; warning naming both paths | Error for the byte-larger path |
| Handle `0` or `< 0x10000` | Re-keyed; warning | Error |
| Paths that collide under Platform's `ProjectPathSet` folding (ASCII, Latin-1 Supplement, Greek, Cyrillic), also through a directory (`textures/B.png` beside `Textures/A.png`; Core.md §3.1, C11, Arch §9.1), and, beyond `ProjectPathSet`, a file whose path in any spelling is another file's directory or lies below another file (`Assets/Data` beside `Assets/data/X.lua`), so a §2.3 sub-asset path names one file (docs/Decisions.md, WP 3.1, T-b) | The second one in byte order is rejected (error) | Same |
| A symbolic link, or a name that fails `ValidateProjectPath`, under `Assets/` | Neither followed nor registered, and no `.meta` written; warning naming the path | Same (the player's VFS refuses links) |

`DeserializeAssetMeta` reads a null or reserved handle as written and leaves it to the scan, which applies the "Handle
`0` or `< 0x10000`" row: the editor re-keys a file with `AssetHandle::Generate` and a sub-asset with its first-import
handle (§2.3), warns and rewrites the `.meta`; the player reports an Error, and the asset is unavailable. `OnyxCooker
--meta` with such a handle reports an Error and exits 1 (§8).

Every finding of this table, the `.mp3` warning (A16) and the player's files without `.meta` repeat in each report while
they persist, so `asset.refresh` lists the current problems, and `AssetManager` logs each once (§6); cook and `.oxmat`
diagnostics come only with the scan that produced them (docs/Decisions.md, 3.amend-5, Q-b).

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
  non-empty and unique in both sets; (2) match the rest by (Kind, Index); (3) new entries get first-import handles,
  every recorded handle that the match sees, kept or vanishing, counting as taken, so a vanished handle is never
  re-issued in the same match, which would silently retarget its references; (4) unmatched recorded entries vanish.
  Each entry is reported as `Kept`, `Renamed` (index match), `Reindexed` (name match), `Added` or `Vanished`;
  references to vanished handles fail with `NotFound` and render fallbacks (documents keep them with a warning, §2.4).
  Each `SubAssetChange` also carries `PreviousIndex` and `PreviousName`. `MatchSubAssets` asserts only on what readers
  already exclude: a kind other than `Mesh`, `Material` or `Texture`, and a found (Kind, Index) that repeats. A recorded
  entry whose handle is null, reserved or repeats an earlier recorded entry's counts as absent, so its found entry gets
  a first-import handle (`Added`).
- **Sub-asset paths** (accepted by §2.4, never written): `<file>/{Mesh,Material,Texture}/<Name>` or
  `<file>/{Mesh,Material,Texture}/#<Index>` (singular kinds), e.g. `Assets/Models/Ship.glb/Mesh/Hull`; unambiguous
  because no registered path lies below a file (§2.2); a duplicated name errs with `#` hints.
  `AssetRegistry::GetReferencePath`, which names a sub-asset in messages, gives the `<Name>` form only when that path
  passes `ValidateProjectPath` and resolves back to the same handle, else `#<Index>`. Built-ins use plural folders
  instead (`Builtin/{Meshes,Materials,Textures,Environments,Fonts}/<Name>`, §8); a failed lookup's hint suggests the
  other form (`Mesh` ↔ `Meshes`), because agents mix them up (Arch §9.1).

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
		Result<void> Add(AssetMetadata metadata);            // Rejects duplicates, §2.2 collisions, non-Model parents
		void Remove(AssetHandle handle);                     // With its sub-assets
		// Also Replace, GetSubAssets, GetCount, FindEquivalentPath and GetReferencePath, and beside the class the
		// functions that read and write the AssetRegistry.json document (§9): O/Asset/AssetRegistry.h holds them
	};

	// The reference rule, used by every JSON reader, command and Lua binding. "^[0-9a-f]{16}$" is a handle; anything
	// else must be an exact registered path: Assets/<file>, a §2.3 sub-asset path (singular kinds: <file>/Mesh/Hull),
	// or Builtin/{Meshes,Materials,Textures,Environments,Fonts}/<Name> (plural folders). expected = None accepts any
	// type. Errors carry `pointer` (the caller's JSON Pointer) and a Hint: `code` (the caller's, Arch D33:
	// InvalidArgument for params and Lua, ParseError for documents) for malformed text ("..", "\", empty segments,
	// uppercase hex, Engine/ or absolute paths) and for a registered asset of another type ("Assets/Ship.glb is a
	// Model; Mesh expected", hint: its Mesh sub-asset paths); NotFound for unknown handles and paths (hint: the
	// case-insensitive match, if any). Document readers (scenes, prefabs, project settings, materials) test the handle
	// form themselves: a well-formed handle that names no registered asset is kept with a warning, renders its fallback
	// and fails only project.validate (Export V5), so a deleted file never makes a document unreadable. They call this
	// function for path text and registered handles, so an unknown path is NotFound there too, as in params and Lua.
	// Writers store the returned handle, never the path.
	Result<AssetHandle> ResolveAssetReference(const AssetRegistry& registry, std::string_view reference,
		AssetType expected = AssetType::None, std::string_view pointer = {},
		ErrorCode code = ErrorCode::InvalidArgument);

}
```
A hint names the fix and lists at most 8 paths: a malformed handle's lower-case spelling, `Builtin/` for an `Engine/`
path, the `Assets/` prefix that a path lacks, the `#<Index>` paths of an ambiguous sub-asset name, the kind's sub-asset
paths for a missing sub-asset or another type, the five `Builtin/` folders for an unknown built-in, and the
case-insensitive match for an unknown path (docs/Decisions.md, WP 3.1, T-c); `FindEquivalentPath` of a path that fails
`ValidateProjectPath` is nullopt, as `ProjectPathSet::FindEquivalent`'s is. `Add` and `Replace` also refuse a
sub-asset of a kind other than `Mesh`, `Material` or `Texture` and one whose parent is no `Model`, and `Replace` keeps
a file that has sub-assets a `Model` (`InvalidArgument`, §2.1).

## 3. Import (OnyxTools; Arch D6, §9.2)

### 3.1 Importer contract
Importers are pure: equal source bytes, dependency bytes, settings and sub-asset table give equal diagnostics and
product bytes. They never throw (the libraries are C; `AssetCooker` catches `std::bad_alloc`) and never assert on data:
every problem is an `AssetDiagnostic {Severity (Info, Warning, Error), Path, Pointer, Message}`, with an RFC 6901
Pointer into the glTF JSON, `.meta` or `.oxmat` when there is one. `AssetDiagnostic`, `ImportResult`, `CookResult`,
`SubAssetChange` and `AssetRefreshReport` are declared in the Onyx header `O/Asset/AssetDiagnostics.h` (frozen by WP
3.0), which both `OnyxTools` and `AssetManager` include, because an Onyx header may never name an `OnyxTools` type
(layering rule L3). `ImportSource {Path, Bytes, Handle, Settings, Files}` reads siblings only through `Files`, which
serves only the §5 dependency list; `Path` names the source in diagnostics and is the base of a glTF's relative URIs
(cgltf's `gltf_path`), and products never depend on it; `ImportResult` is `{Succeeded, Diagnostics}`.
`AssetCooker::Cook(source, registry) → CookResult {Succeeded, Diagnostics, SubAssetChanges, SourceDigest}` runs
`ListSubAssets` → `MatchSubAssets` → `Import`, stages each product as an `AtomicFileWriter` temporary file, closed with
`AtomicFileWriter::Close` once written so that a cook holds at most one open product file however many it stages
(Core.md §3.1; docs/Decisions.md, 3.amend-5, Q-f), publishes all of them through `AtomicFileWriter::Commit` (§5) only if
the import raised no error, a staging failure such as a failed `Close` included (all-or-nothing), then rewrites the
`.meta` if the table changed. Publishing several files cannot be atomic, so it stops at its first error, discards the
products not yet published and keeps the entries already committed, each complete and named by its key (decision R-a of
`docs/Decisions.md`): `Succeeded` is false exactly when `Diagnostics` holds an Error, `SubAssetChanges` is then empty,
and the `.meta` keeps its table unless only making its rewrite durable failed. `SourceDigest` is the SHA-256 of the
source bytes that the cook read, whatever the outcome (all zero when it read none), so the font gate of §6 knows which
bytes a validation judged; for a Font or Script source the cook is that validation (§3.3, A13) and publishes nothing,
and its empty table leaves the `.meta` as it is. `Cook` has the signature of `CookFunction` (§6), so OnyxEditorLib
installs it directly as `ProjectDirectorySource`'s. The cook API is public for OnyxCooker and the tests:
`ReadImportSource` builds an `ImportSource` through Platform's file functions (cooks never read through `Get`, §10),
`CookSource` cooks one source into a `CookOutput` of `CookedProduct`s in an existing output directory (a missing one is
an Error, and nothing is published: `Cook` creates the project's cache directory first, and OnyxCooker its `--output`
directory, §8; docs/Decisions.md, WP 3.2, U-a), and `AssetCooker::GetProjectDirectory` and `GetCacheDirectory` give
the directories that OnyxCooker's report needs (§8). The writers of `OT/Cook/CookedWriters.h` return `Result<Buffer>`
and fail with `InvalidArgument` on data that their reader would refuse (§4); importers never pass them such data
(§3.2), so a writer error marks an importer defect and fails the cook with an Error. Importers and `AssetCooker` log
nothing (§6).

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
   `byteLength`) a shorter file is an error, because `cgltf_validate` trusts `byteLength`. The importer decodes
   `buffers[].uri` and `images[].uri` as `FindGltfDependencies` does, JSON escapes before `cgltf_decode_uri`
   (percent-decoding), and refuses what it refuses, `.` segments included (a `ParseError`, never normalised), so the
   files that it reads equal the dependency list and the cook key. Every glTF string that it reads (URIs, names,
   extension and attribute names) is unescaped by its own `DecodeJSONString`, as `ParseJSON` and so
   `FindGltfDependencies` decode it, never by `cgltf_decode_string`, which turns an escaped surrogate pair into CESU-8.
   A glTF that `ParseJSON` refuses (repeated keys, numbers outside the double range, ill-formed UTF-8) fails
   `FindGltfDependencies`, so its cook fails even where cgltf would load it (docs/Decisions.md, WP 3.1, T-s; WP 3.2,
   U-i).
2. Reject any `extensions_required` entry other than KHR_texture_transform, KHR_mesh_quantization, KHR_materials_unlit,
   KHR_materials_emissive_strength and KHR_lights_punctual (cgltf parses the list but never enforces it, Assets §2.1).
3. Check each `data:` buffer's `byteLength` against its decodable base64 length (cgltf allocates `byteLength` first),
   then `cgltf_load_buffers`.
4. Range-check every buffer view, accessor (`offset + stride × (count − 1) + element size ≤ view size`) and sparse view
   with checked 64-bit arithmetic, then `cgltf_validate`, whose own arithmetic is unchecked (Assets §2.2). cgltf reads
   numbers through the saturating overrides of `Vendor/Integration/CgltfImpl.c` (Dependencies §6), so a count beyond
   `LLONG_MAX` arrives as `LLONG_MAX` and fails these checks. An accessor's start and stride must also be multiples of
   its component size, and a sparse accessor has 1 to `count` substitutions with `UNSIGNED_BYTE`, `UNSIGNED_SHORT` or
   `UNSIGNED_INT` indices and tightly packed, aligned index and value ranges inside their buffer views, since cgltf
   reads components through typed pointers. An accessor without a buffer view (zeros, which sparse values may
   override) has no view to check, so its `count` must fit the `u32` counts of the mesh product (`.oxmesh`, §4;
   `MeshData`, §7) before anything is allocated; a larger count is an error at `/accessors/<i>/count`, and an indices
   accessor without a buffer view is an error (docs/Decisions.md, WP 3.2, U-i). Between the range checks and
   `cgltf_validate`, whose walk up each node's parents costs time quadratic in the depth, one walk up the parent links
   that `cgltf_parse` sets checks the node tree, linear in the node count and without recursion: parent links that form
   a cycle (a closed chain of single parents that no root reaches, since `cgltf_parse` refuses a node with two parents
   and a scene root with a parent) are an error at `/nodes/<i>` naming a node of the cycle, and so is the first node in
   index order that lies deeper than `MaxGltfNodeDepth` (1024; a node's depth counts the nodes on its path from a root,
   the root included), naming its depth and the limit (§10; docs/Decisions.md, 3.amend-9, X-a, X-b).
5. Map as below; cook products in (Type, Index) order; `cgltf_free` always runs (RAII).

| glTF | Onyx |
|---|---|
| Scene | `data->scene`, else `scenes[0]`, else every root node; nodes in depth-first pre-order (a parent's index precedes its children's); nodes outside the scene are dropped; a root that the scene lists twice imports once (Warning) |
| Node | `Name` = node name, else mesh name, else `Node <i>`, `i` being the node's index in `ModelData` (the Scene row's pre-order); a candidate that `Scene::ValidateEntityName` rejects (empty, over 256 code points, a control character) is skipped with one Warning at its pointer (a mesh name once per mesh), so every `ModelData` name is a valid entity name; `matrix` decomposed (warning if recomposition differs by more than 1e-4 relative to each basis column's largest entry); quaternion → Euler degrees by the inverse of `glm::quat(glm::radians(Rotation))` (Arch §10.3); translation × `Scale`, a product beyond the float range clamped to the largest float (Warning) |
| Primitive | One submesh per triangle primitive; strips `{v_i, v_(i+1+i%2), v_(i+2−i%2)}` and fans `{v_(i+1), v_(i+2), v_0}` become lists (spec formulas); missing indices are generated; index-degenerate triangles are removed; points and lines are dropped (warning); no POSITION → skipped (warning) |
| Attributes | `cgltf_accessor_unpack_floats` (normalized and KHR_mesh_quantization data), with sparse substitutions applied by the importer, since cgltf v1.15 steps through the sparse values with the base accessor's stride (wrong bytes for an interleaved accessor); `TEXCOORD_0/1` and `COLOR_0` (VEC3 → alpha 1, clamped, linear) are kept, others dropped; sparse indices are an error (`cgltf_accessor_unpack_indices` returns 0), and so are indices without a buffer view; non-finite positions are an error |
| Normals | Absent, non-finite or zero-length → the primitive is unwelded, gets flat (counter-clockwise face) normals and its TANGENTs are ignored (spec) |
| Tangents | A valid TANGENT is kept under `IfMissing` (renormalized, `w` snapped to ±1). Otherwise `genTangSpaceDefault` per primitive on the UV set of its material's normal texture (the KHR_texture_transform `texCoord` wins; UV0 without a normal texture; the other set if that one is absent), fed `(u, 1 − v)` (Rendering §3), unwelded per corner, then re-welded by bit-exact equality of all attributes in first-occurrence order. No UVs → an orthonormal tangent (Duff et al. 2017), `w = +1` |
| Mesh | All primitives of a glTF mesh → one `.oxmesh`; ≤ 16,777,215 vertices and ≤ 2^28 indices, checked for each primitive before it is read and for the whole mesh, else error; skinned → bind pose + warning (placement may differ, Assets §2.3); morph targets ignored (warning) |
| Material | `baseColorFactor` RGB and `emissiveFactor` (linear) → sRGB-encoded floats (exact OETF in double, rounded once; the round trip is within 2e-6, not bit-exact); alpha, metallic, roughness, normal scale, occlusion strength, alpha mode and cutoff, double-sided copied (glTF defaults written explicitly); KHR_materials_unlit → `Unlit`; KHR_materials_emissive_strength → `EmissiveStrength` |
| Texture slot | `Texture` = the (image, color space) sub-asset: BaseColor and Emissive SRGB, the other three Linear; `TexCoord` = the transform's `texCoord`, else the slot's (≥ 2 → 0 + warning); KHR_texture_transform `offset`, `rotation` (rad → deg), `scale`; `wrapS`/`wrapT` 10497, 33071, 33648 → Repeat, ClampToEdge, MirroredRepeat; `magFilter` 9728 → Nearest, else Linear; no sampler → Repeat, Repeat, Linear (spec) |
| Image | `bufferView` (`cgltf_buffer_view_data`), `data:` (`cgltf_load_buffer_base64`) or a dependency file, decoded as §3.3; missing or undecodable → its slots stay null, with one warning for the image, and the model cooks without that image's Texture products, which a scan then leaves alone until a key input changes (§6; docs/Decisions.md, WP 3.2, U-n); only KHR_texture_basisu/EXT_texture_webp without a core `source` → the slot stays null + warning |
| KHR_lights_punctual (`ImportLights`) | Directional, Point, Spot; color clamped to [0, 1] per channel (one Warning when it clamps), then linear → sRGB (exact OETF, Core `ColorSpace.h`); intensity as-is (lux, cd), clamped to Arch §10.3 with a warning; `range × Scale` when positive and finite, else `max(√(intensity / 0.01 lx), 0.1)` m (where illuminance falls below 0.01 lx), with one Warning when a range was present, which the importer reads from the JSON, since cgltf stores an absent range as 0; cones rad → deg, outer clamped to [1, 89] and inner to [0, outer − 1], each clamp with a warning; a light of an unknown type is left out (Warning); lights and cameras are built at their first use, so an unused one never warns |
| Camera (`ImportCameras`) | `yfov` → `VerticalFieldOfView` (deg); `OrthographicSize = 2 × ymag × Scale`, a finite `ymag` whose product overflows clamped to `FLT_MAX` (Warning) and one that is not positive replaced by the Camera component's 10 m (Warning); `NearClip = max(znear × Scale, 0.001)`; `FarClip = zfar × Scale` when that product is finite and above `NearClip`, else (absent, that is infinite; not above `NearClip`; or a finite `zfar` whose product overflows; the latter two with one Warning) `max(1000, 1000 × NearClip)`, `NearClip` being first clamped to at most 1e30 m (Warning) so that the product stays finite (docs/Decisions.md, WP 3.1, T-t); `aspectRatio` and `xmag` ignored (aspect comes from the viewport, Arch §10.3); out-of-range values clamped with a warning, in the ranges of `Scene::InstantiateModel`, so a cooked model instantiates without clamp warnings (Scene.md §8; docs/Decisions.md, WP 3.2, U-r); a camera without a projection is left out (Warning) |
| Other extensions | One warning each; required → error (step 2); EXT_mesh_gpu_instancing → one instance + warning |

**Non-finite numbers.** Importers never pass the writers a value that they refuse (§3.1). Where the table gives no rule,
±Inf in a field that has a range becomes the range bound, and NaN, or ±Inf in a field without a range, becomes the
field's default; each case gets one Warning per field or accessor, at its JSON Pointer. Non-finite positions stay an
error, and normals and tangents keep their rows.

### 3.3 Other importers
| Type | Rules |
|---|---|
| Texture | One `stbi_info2_from_memory` header read first (this pin's API for what `stbi_info_from_memory` and `stbi_is_16_bit_from_memory` read): ≤ 16384 per side, also `STBI_MAX_DIMENSIONS`, which stb_image enforces for PNG and JPEG inside that read, so its error names the limit; a Radiance file (it imports as an Environment) and an iPhone CgBI PNG (BGR texels with premultiplied alpha) are errors, and an empty file is a `ParseError` before stb_image runs; then, still before anything is decoded, since stb_image reads zeros past the end of a memory source, a BMP or TGA whose data ends past the file is a `ParseError` naming the bytes needed and the bytes present: a BMP's headers and its pixel array, height rows (a top-down BMP's negative height counted as positive) of ((bits × width + 31) / 32) × 4 bytes from `bfOffBits`, bits being 32 for a depth above 16 other than 24, which stb_image reads as 32-bit pixels; a TGA's 18-byte header; the packets of run-length data (image types 9–11), walked to width × height pixels; and the pixels of color-mapped data (type 1) and of 15- and 16-bit RGB data, which stb_image reads without an end check too, while the other uncompressed TGAs keep stb_image's "premature EOF" (docs/Decisions.md, 3.amend-9, X-c, X-d); a top-down BMP, which stb_image refuses, decodes from a copy with a positive height and has its rows flipped back (X-e); always 4 channels (RGB8 is not a mandatory sampled format, Assets §2.4); a 16-bit PNG → RGBA16_UNORM only when Linear, else 8-bit, each sample rounded to nearest, (v + 128) / 257, where stb_image would truncate (info); ICC and gamma chunks ignored; never the global flip setters or `stbi_loadf` on LDR data (docs/Decisions.md, WP 3.2, U-g) |
| Mips | Full chain to 1×1, `size(i+1) = max(1, ⌊size(i)/2⌋)`; separable box: an even axis averages pairs; an odd axis n = 2m+1 gives texel j the sources 2j, 2j+1, 2j+2 with weights ((m−j)/n, m/n, (j+1)/n), the exact area weights; SRGB data decoded and re-encoded by table (round to nearest), filtered in float; alpha and Linear data filtered as-is; fixed loop order |
| Environment | `stbi_is_hdr_from_memory` required; the header and scanlines are walked as stb_image reads them before anything is decoded, since stb_image reads zeros past the end of a cut file: a missing `FORMAT=32-bit_rle_rgbe`, another orientation than `-Y <height> +X <width>`, a side outside 1–16384, pixel data that ends early and damaged run-length data are errors, and the decoded size must fit stb_image's `int` allocation of 4 floats per texel (§10); `stbi_loadf_from_memory(…, 4)`; per channel NaN → 0, negative → 0, > 65,504 or +Inf → 65,504 (Assets H1: the kloofendal sun peaks at 73,472), the clamp count reported (info) only when a value was clamped, −0 → +0 without counting; float → half, round to nearest even; width ≠ 2 × height → warning (docs/Decisions.md, WP 3.2, U-h) |
| AudioClip | `ProbeAudioClip(bytes)` (Audio.md; WP 3.0 freezes it, 3.2 implements it) decodes every frame from memory (pull mode, so Vorbis lengths are exact), so corrupt data is an error, and returns `CookedClipInfo` (`O/Asset/CookedFormats.h`), the `.oxclip` payload, which the importer writes unchanged as the product: the length in 48 kHz frames (§4, Arch D59), which Audio uses for every clip because push-mode Vorbis streams report none; channels, rate and length reported (info). Truncation is `ParseError`: a WAV whose data chunk declares more bytes than the file holds or that decodes to fewer frames than declared; a FLAC whose non-zero STREAMINFO total exceeds the decoded frames, or, with total 0, that fails to decode before its end, which the probe checks on the file's last frame, since miniaudio's FLAC decoder ends a stream at a cut or damaged frame without an error and skips a frame that fails its CRC (Audio.md §6.4): that frame's CRC-16 footer has to end the file and the decoded frames have to reach its last sample, so a total-0 stream with a skipped frame is `ParseError` too, and so is a complete one that trailing bytes follow (an appended ID3v1 tag); an Ogg Vorbis stream whose last page lacks the end-of-stream flag or that fails before it. A clip without frames (a length of 0) is `ParseError` too, and a non-stream clip over 300 s a warning (Audio refuses both, Audio.md); the containers that the probe reads whole are Audio.md §6.4's (a WAV only as little-endian RIFF/WAVE, an Ogg file only as one logical Vorbis stream, a FLAC stream also behind ID3v2 tags; docs/Decisions.md, WP 3.2, U-c, U-d); the file stays as-is |
| Font | ≤ 64 MiB; sfnt or `ttcf` 1.0/2.0 header and table directory in bounds, with `cmap head hhea hmtx` and `glyf`+`loca` or `CFF `; the fixed fields of `head`, `hhea`, `maxp` and `hmtx` that stb_truetype reads; the `cmap` subtable that stb_truetype selects (formats 0, 4, 6, 12 and 13) bounded by its table; `loca` ascending inside `glyf`; `stbtt_InitFont` on face 0 (a collection warns "the file is a font collection of N faces, and only face 0 is used"); SDF render of ASCII 32–126 (A13), each glyph's index below `numGlyphs` and its SDF within one 1024 × 1024 page; glyph outlines are not checked (§14); the file stays as-is (docs/Decisions.md, WP 3.2, U-f) |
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
  `O/Asset/CookedFormats.h` declares them: `ReadCookedPayload` is the common entry check (magic, type, version, size and
  CRC-32) that each reader runs first and that finds corrupt cache entries (§5); `ReadCookedMesh` and its siblings
  validate the rest, and `ReadCookedClipInfo` reads the `.oxclip` payload into `CookedClipInfo`, `ProbeAudioClip`'s
  result (§3.3); `GetImporterVersion`, `GetCookedFormatVersion` and `GetCookedExtension` give a type's §5 versions and
  cache extension; `DefaultMaterialIndex` is declared there too. A submesh's `IndexOffset` and `IndexCount` are
  multiples of 3 inside the index range, an empty submesh included. `ReadCookedClipInfo` computes `LengthFrames`
  without overflow, so a clip longer than 2^64 − 1 frames at 48 kHz is a `ParseError`. `ReadCookedModel` parses the
  payload with the `MaxSourceFileSize` bound, since 2^20 nodes outgrow `ParseJSON`'s default, then checks `Type`,
  `FormatVersion`, the fields strictly and, per node, `Parent`, light and camera (docs/Decisions.md, WP 3.1, T-g).
- **Writers** (`OT/Cook/CookedWriters.h`) refuse what their reader would refuse, each refusal an `InvalidArgument`
  "Cannot write the cooked <Type>: <rule>" (§3.1). The material writer checks the enumerators of `/ShadingModel`,
  `/AlphaMode` and each slot's `WrapU`, `WrapV` and `Filter` first, then writes the JSON and reads it back through
  `DeserializeMaterial`, so it refuses exactly what the reader refuses; the model writer refuses a node that names a
  null material handle (docs/Decisions.md, WP 3.2, U-e).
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
  Entries are immutable, and products are published through `AtomicFileWriter::Commit`. A corrupt entry is one that
  fails its reader's check: `ReadCookedPayload` (magic, type, version, size, CRC-32) for `.oxmesh`, `.oxtex`, `.oxenv`,
  `.oxmodel` and `.oxclip`, the strict `DeserializeMaterial` for `.oxmat`. Publishing keeps an existing entry that
  passes its check and discards the staged product, without comparing bytes (equal keys give equal bytes only within one
  environment, D94, and on Windows a reader may hold the file), so two editor processes on one project are safe; it
  replaces an entry that fails its check, with one Warning, while an entry that cannot be read is an Error and stays.
  Publishing stops at its first error (an unreadable entry, a failed commit): it discards the staged products not yet
  published and keeps the entries already committed, which are complete and named by their keys, so the next cook keeps
  them (§3.1, decision R-a). The `.meta` is rewritten only when its sub-asset table differs (docs/Decisions.md, WP 3.2,
  U-j). Deleting the directory (`asset.clear_cache`) is always safe.
- **Dependencies:** `FindGltfDependencies` (Onyx, A5) reads the container as cgltf does: a source under 12 bytes is a
  `ParseError`, and the `glTF` magic makes it a `.glb`, whose header length may be at most the file size, whose JSON
  chunk must lie inside the file, which needs a BIN chunk only when 8 bytes or more follow the JSON chunk, and whose
  trailing bytes are ignored. The JSON text ends at its first NUL byte, and `ParseJSON` reads it with depth 64 and its
  byte bound raised to `MaxSourceFileSize`, since a `.gltf` with `data:` buffers can be that large; a document that
  `ParseJSON` refuses (repeated keys, numbers outside the double range, ill-formed UTF-8) fails the cook, even where
  cgltf would load it. The scan takes `buffers[].uri` then `images[].uri` minus `data:` URIs (an element that is no
  object or a `uri` that is no string is a `ParseError`), decodes each URI as the importer does (§3.2: JSON escapes,
  then percent-decoding exactly like `cgltf_decode_uri`), checks the decoded text, resolves it against the source's
  folder and validates the result with `ValidateProjectPath`: a URL (`://`), an absolute path or a `..` segment is
  `PathOutsideProject`, and a resolved path that fails, a `.` segment included (never normalised), is a `ParseError`;
  messages quote the URI and its decoded form. The importer's file sandbox serves only this list, so the key covers
  every byte the importer reads (docs/Decisions.md, WP 3.1, T-f and T-s).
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
	// In every cook key; bump when an importer's output can change for the same input. Texture and Model are 2 since
	// 3.amend-9, whose BMP and TGA end checks, top-down BMPs and glTF node-depth limit change their products
	// (docs/Decisions.md, X-v)
	struct ImporterVersion
	{
		static constexpr uint32_t Texture = 2, Environment = 1, Model = 2, AudioClip = 1;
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
	// MakeCookKeyInputs (declared here too) builds the CookKeyInputs of one product
	// Project paths of a .gltf/.glb's external buffers and images, in buffers[] then images[] order, de-duplicated.
	Result<std::vector<std::string>> FindGltfDependencies(const Buffer& source, std::string_view sourcePath);

}
```

## 6. AssetManager and data sources (Arch §9.3)

```cpp
namespace Onyx {

	// Installed by OnyxEditorLib: AssetCooker::Cook has this signature. The registry gives the handles that the
	// first-import salt must skip (§2.3), also in a cook that a cache miss starts.
	using CookFunction = std::function<CookResult(const AssetMetadata& source, const AssetRegistry& registry)>;

	// Registry entries and runtime bytes; main thread; data problems become diagnostics, never log lines (§6).
	// ProjectDirectorySource(projectDirectory, fileSystem, access): Assets/, .meta files and the cook cache, and the
	// built-in engine files from fileSystem's Engine/ mount, so fileSystem must outlive the source; access is
	// ProjectAccess::ReadWrite (the editor, the only access that takes SetCookFunction) or ReadOnly (the player).
	// PakSource::Create: a .oxpak with AssetRegistry.json, whose Engine/ entries hold the built-in engine files.
	class IAssetDataSource
	{
	public:
		virtual ~IAssetDataSource() = default;
		virtual AssetRefreshReport Scan(AssetRegistry& registry) = 0; // §2.2 rules
		// Cooked entry, file bytes or built-in engine file (BuiltinAssets::GetEngineResourcePath); InvalidArgument for
		// built-ins made by code and for Other
		virtual Result<Buffer> ReadRuntimeData(const AssetMetadata& metadata, const AssetRegistry& registry) = 0;
		// Detects changes within the budget (racy-clean rule, §6) and reports whether it found one; never changes the
		// registry. A pak has nothing to detect.
		virtual bool PollForChanges(float budgetMilliseconds) = 0;
		// The last cook of a registered source file in this process; empty after a cache hit on key inputs that no
		// cook of this process used, in a pak, for sub-assets and built-ins
		virtual std::vector<AssetDiagnostic> GetCookDiagnostics(AssetHandle source) const = 0;
		virtual bool IsReadOnly() const = 0;
	};

	// Loads, caches and reloads assets. Main thread only, synchronous, no streaming; never throws or asserts on data.
	// Loaded assets are immutable: a reload replaces the cached object and holders keep the old one.
	class AssetManager
	{
	public:
		explicit AssetManager(Scope<IAssetDataSource> source); // Registers built-ins, then scans
		// T is a §7 CPU type (the LoadableAsset concept). NotFound, InvalidArgument (wrong type), ParseError,
		// VersionTooNew, IOError.
		template<typename T>
		Result<Ref<const T>> Get(AssetHandle handle);
		// FallbackAsset (Texture, Material, Mesh and Font only): Get, else Checker, Default, empty mesh or Default
		// font; logs once per handle until the asset changes (§6).
		template<typename T>
		Ref<const T> GetOrFallback(AssetHandle handle);
		Result<Buffer> ReadRuntimeData(AssetHandle handle); // Uncached bytes (prefabs, scenes)
		Result<AssetHandle> Resolve(std::string_view reference, AssetType expected = AssetType::None,
			std::string_view pointer = {}) const;           // §2.4 on this registry
		const AssetRegistry& GetRegistry() const;
		const AssetRefreshReport& GetInitialScanReport() const; // The constructor's scan (project.open)
		bool IsReadOnly() const;                            // The source's

		AssetRefreshReport Refresh();                       // Editor: rescan, re-hash, cook, reload; clears the latch
		void PollForChanges(float budgetMilliseconds);      // GUI editor, once per frame (1 ms); idle while latched
		bool HasDetectedChanges() const;                    // The latch: set by a detected change, cleared by Refresh
		void DispatchChanges();                             // Frame end; listeners in registration order
		void ReleaseUnused();                               // Drops entries nobody else holds
		size_t GetLoadedCount() const;                      // Load-cache entries, remembered failures excluded
		std::vector<AssetDiagnostic> GetCookDiagnostics(AssetHandle source) const; // The source's
		void AddListener(IAssetListener* listener);         // Non-owning; remove before destruction
		void RemoveListener(IAssetListener* listener);
	};

}
```

- **Get:** registry lookup, `T::StaticType` check, cache hit or remembered failure (A12), else the built-ins made by
  code (`BuiltinAssets::CreateMesh`, `CreateMaterial`, `CreateTexture`) or `ReadRuntimeData` → reader → cache; the
  source also serves the built-in engine files at `BuiltinAssets::GetEngineResourcePath` (the file system's `Engine/`
  mount for `ProjectDirectorySource`, the pak's `Engine/` entries for `PakSource`). Get never loads what an asset
  references (a material does not load its textures); for a mesh it fills `DefaultMaterials` via `FindSubAsset(parent,
  Material, MaterialIndex)`. Without a fallback the caller handles the error: Environment → constant ambient, AudioClip
  → silence, Script → faulted instance, Model, Prefab and Scene → a failed command or Lua error. Loads follow first use
  (Arch §14).
- **ProjectDirectorySource** computes the product key (§5), reads `<key>.<ext>`, and on a miss calls the cook function
  (once per source and key inputs, A12) and reads again. The editor treats a corrupt entry (§5) as a miss: one cook
  (A12), then a second read. In the player it writes nothing, has no cook function and returns `ParseError` for a
  corrupt entry. `ReadRuntimeData` cannot change the registry, a const parameter, so a cook that a read starts and that
  rewrites the sub-asset table rewrites the `.meta`, and the next scan adopts the table; until then that read returns
  `NotFound` "not imported", a new sub-asset's handle is unknown, a vanished one still resolves, and polling sees the
  rewritten `.meta` (docs/Decisions.md, WP 3.1, T-m).
- **Remembered cooks (A12):** a source's last cook or validation is remembered with its key inputs, and a scan forgets
  it once they change. A source file that cannot be read gets one Error and is not cooked. A `FindGltfDependencies`
  error is a failed cook of the model, at its pointer, retried when the model's bytes, settings or sub-asset table
  change (T-k). A successful cook is remembered with the products of the `.meta` table that it did not publish (a glTF
  image that is missing or undecodable cooks no texture, §3.2): the same key inputs cook the same products, so until
  one of them changes a scan counts those products as present and a read of one returns `NotFound` "not imported"
  without a cook; like every remembered cook, this lasts for the process (docs/Decisions.md, WP 3.2, U-n). A
  dependency that is removed during a cook and restored with the same bytes before the next scan leaves the remembered
  unpublished products in place until a key input changes, as a remembered failure does (docs/Decisions.md, 3.amend-9,
  X-j).
- **Refresh:** rescan (§2.2); re-hash files whose size or mtime changed, plus files whose mtime lies within 2 s of the
  previous scan (git's "racy clean" rule, for coarse timestamps: the reference is the scan's start on the wall clock,
  `std::chrono::system_clock` in nanoseconds since 1970 like `FileInfo`, read only to choose what to re-hash, and a
  modification time at or after start − 2 s, a future one included, is racily clean); cook every source with a missing
  product, a product that its last successful cook with the same key inputs did not publish not counting as missing
  (A12, U-n) (without a cook function, as in the player, a scan computes no cook keys and checks no glTF bytes, so a
  broken model surfaces when it is read); reload changed loaded assets; clear the latch; return
  `AssetRefreshReport {Changes, Diagnostics, SubAssetChanges}`. A report lists each handle at most once: a move or type
  change under one handle is one `Modified` with the new `Path` and `Type` (a type change also drops the cached copy),
  and `Removed` covers only handles that are no longer registered; changes are sorted by `Path` bytes, then by handle,
  and diagnostics and sub-asset changes by path. Every command that writes, moves or deletes files under `Assets/` ends
  with `Refresh` and returns the report entries of its own paths (Automation.md §8). In the editor a model is
  `Modified` when the digest of one of its glTF dependencies changes; the player's scan computes no keys and lists no
  dependencies, so an edited `.bin` changes no model there, while `ReadRuntimeData` keys each read with the current
  digests (T-l). `Refresh` is the one reload path: sources scan whole, and there is no `AssetManager::Reload` (L-d).
  It forgets the remembered failures of the handles that changed and every `IOError` failure, even when it finds no
  change (§10; polling never touches the cache), and, when it reports any change, the failures of Material assets,
  since another file can fix a material's texture path; the next `Get` tries them again, while a `ParseError` is tried
  again only after its file changes (T-n).
- **Font and Script validation:** where a cook function exists, a scan runs it for every new or changed Font and Script
  file; it validates (§3.3, A13) and publishes nothing, and the key inputs of that validation (A12) are the file's
  SHA-256 digest and the canonical `Importer` text of its `.meta`. `CookResult::SourceDigest` is the SHA-256 of the
  source bytes that a cook read. `ReadRuntimeData` serves a Font's bytes only when their digest equals the
  `SourceDigest` of a successful validation in this process; otherwise it runs one validation (A12) and reads again, and
  bytes that still match no validated digest give `NotFound` "`<path>`: not imported: run asset.refresh", so
  stb_truetype never sees bytes that skipped or failed the checks, even when the file changes between the check and the
  read. Scripts need no gate: Lua loads text only (Scripting.md, `luaL_loadbufferx` mode `t`). Without a cook function
  (the player running a project directory), fonts are served as read, bounded by `MaxFontFileSize` (§14). A Font or
  Script whose last validation had the same key inputs is not validated again (T-k). `Get<FontAsset>` refuses an empty
  file with `ParseError`, since only `GetOrFallback`'s placeholder is an empty `FontAsset` (T-o).
- **Hot reload (GUI editor only):** `AssetManager::PollForChanges` asks the source, which stats every registered file,
  `.meta` and directory under `Assets/` round-robin within the budget on a monotonic clock and applies the racy-clean
  rule as `Refresh` does: a file modified no earlier than 2 s before the scan that recorded it is re-hashed, resumably
  across calls; every directory that it visits is re-listed and its children (names and kinds) compared, since
  directory modification times are not trusted; an entry returns to stat-only checks once a hash taken at least 2 s
  after its modification time matches; an orphan or unreadable `.meta`, of which the scan read no bytes to digest, is
  watched by size and modification time (T-l). Polling only detects and never changes the registry.
  The first detected change sets the latch `HasDetectedChanges`, which stops polling until `Refresh` clears it; while it
  holds, no interaction is open and none is queued, the GUI queues one `asset.refresh` (origin `GUI`) through its
  command queue (Arch §9.3, D11; Editor.md §2.2), so every re-cook, reload and `SceneRevision` change runs inside a
  command. Headless editors and the player never poll; agents call `asset.refresh`.
- **Logging and diagnostics:** data sources, cook functions, importers, `AssetCooker` and `Get` never log, and commands
  return diagnostics without logging them again. `AssetManager` logs each diagnostic of each scan report (construction,
  `Refresh`) once, at its severity, naming its path, and skips one equal in Severity, Path, Pointer and Message to an
  earlier one of the same report or to one in its previous report, so a recurring finding logs once. A reader's error
  is prefixed with the asset's reference path (§2.3), which is also a material's `SourceName`. `GetOrFallback` logs
  once per handle until the asset changes: a warning for `NotFound` (missing, not imported), an error for any other
  failure (a corrupt or unreadable product, a too-new format, another type). The Default font is itself an engine file:
  when it cannot be loaded (`Engine/Fonts/Roboto-Medium.ttf` missing or unreadable, as with an empty file system or a
  broken install), `GetOrFallback<FontAsset>` returns one shared empty `FontAsset` after one error naming that path,
  also for `NotFound`, since the install rather than the project is broken, logged by whichever handle asks first, a
  null one included (Q-d). A missing Mono font or built-in environment file is an ordinary `NotFound` (L-f). A cook
  that a read starts (an editor cache miss or a corrupt entry) is remembered with its diagnostics (A12); the read logs
  nothing and, when the cook failed or did not publish the product (Remembered cooks above, U-n), returns `NotFound`
  "`<path>`: not imported: run asset.refresh", which `GetOrFallback` logs as its one line, and the next scan's report
  carries that cook's diagnostics and sub-asset changes once, before the scan's own diagnostics at the same path.
  Reports are events; for state, `GetCookDiagnostics(source)` returns the diagnostics of the last cook of a registered
  source file in this process: a failed cook's until a key input changes, a successful cook's until the next cook, and
  none after a cache hit on key inputs that no cook of this process used, in a pak, or for sub-assets and built-ins
  (`asset.get`, Export V9; T-k, T-o).
- **Notifications:** `IAssetListener::OnAssetsChanged(std::span<const AssetChange>)` with `AssetChange {Handle, Type,
  Kind: Added, Modified or Removed, Path}` (`Path` because a removed asset is no longer registered when listeners and
  `asset.refresh` need it), at frame end only (Application after `OnRender`; the headless editor after each command),
  never inside `Get`. Changes queued while listeners run wait for the next dispatch, and a listener that calls
  `DispatchChanges` asserts (T-o). `ReleaseUnused` runs after a scene switch and optionally after uploads
  (`Renderer.md`); reloads are deterministic, so `StateHash` is unaffected. **PakSource** reads `AssetRegistry.json`
  (§9), each entry's `Data` and the built-in engine files among its `Engine/` entries; the pak reader and the cooked
  readers each verify their CRC.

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

`ReadScriptAsset` reads a `ScriptAsset`, and its errors give the byte offset of the first ill-formed sequence and a
hint; the `TextureData` helpers `GetTexelSize` and `GetFullMipCount` give a format's bytes per texel and the mip count
of a full chain (§3.3), and `GetMipLevelSize` a mip's bytes, 1 × 1 texels from mip 32 on (T-g); the concepts
`LoadableAsset` (a type above) and `FallbackAsset` (texture, material, mesh and font data) constrain `AssetManager::Get`
and `GetOrFallback` (§6). The reflected type names are the C++ names, except `Material` for `MaterialAsset` and `Model`
for `ModelData`, their documents' `Type`s (docs/Decisions.md, WP 3.1, T-j).

### 7.1 `MaterialAsset` (`.oxmat`, `MaterialFormatVersion` 1; also the cooked form of glTF materials; Arch §9.4)
Reflected (D4); colors are sRGB-encoded (D15), alpha is linear. glTF materials and built-ins are read-only; copy one
into an `.oxmat` to edit it. Validation (`ValidateMaterialTextures`: load, `material.*`, `project.validate`) warns when
a slot's texture has the other color space (an sRGB normal map is a common mistake), is not registered or is no
`Texture`, where the renderer binds the slot's fallback (Renderer.md §7). A texture's color space is its `.meta`
`ColorSpace`, a glTF Texture sub-asset's `Index` bit (§2.3) or a built-in's §8 format; no texture is exempt, so the
built-in `White` and `Black`, which are Linear, warn in the SRGB slots. Given a registry, `DeserializeMaterial` also
re-checks a slot's registered handle through `ResolveAssetReference`, so a handle of another type is a `ParseError`
(T-j). `TextureSlot` declares its fields in Arch §9.4's order, the order of the second table.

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
| `Offset` | vec2 = (0, 0) (finite) | KHR_texture_transform: `uv' = T(Offset) · R(Rotation) · S(Scale) · uv` |
| `Rotation` | float = 0 (deg, counter-clockwise, finite) | As above |
| `Scale` | vec2 = (1, 1) (finite) | As above |
| `WrapU`, `WrapV` | {Repeat, ClampToEdge, MirroredRepeat} = Repeat | Sampler addressing |
| `Filter` | {Linear, Nearest} = Linear | Linear = trilinear + the quality preset's anisotropy; Nearest for pixel art |

## 8. Built-ins, OnyxCooker and build-time cooking

`BuiltinAssets` (`O/Asset/BuiltinAssets.h`) holds a `static constexpr AssetHandle` per row, named `<Name><Kind>`:
`CubeMesh` … `CylinderMesh` (`0x01`–`0x05`), `DefaultMaterial` … `PurpleMaterial` (`0x10`–`0x19`), `WhiteTexture`,
`BlackTexture`, `FlatNormalTexture`, `CheckerTexture` (`0x20`–`0x23`), `StudioEnvironment`, `OutdoorEnvironment`
(`0x30`, `0x31`), `DefaultFont`, `MonoFont` (`0x40`, `0x41`); plus `Register(AssetRegistry&)`, the makers of the
built-ins made by code (`CreateMesh(AssetHandle)`, `CreateMaterial` and `CreateTexture`) and `GetEngineResourcePath`,
which maps the engine-file built-ins (environments, fonts) to their `Engine/` paths for the data source (§6). Built-ins
are read-only and a released handle never changes meaning. Material colors are `#RRGGBB / 255` (sRGB), Metallic 0,
Roughness 0.5, Lit, Opaque. `Register` gives each built-in its type's default settings, except that a texture's
`ColorSpace` is its format's: SRGB for `Checker`, Linear for `White`, `Black` and `FlatNormal` (§7.1).

| Handle | `Builtin/` path | Content |
|---|---|---|
| `0x01`–`0x05` | `Meshes/Cube`, `Sphere`, `Plane`, `Capsule`, `Cylinder` | Analytic geometry below (`0x06`–`0x0f` reserved) |
| `0x10`–`0x19` | `Materials/Default`, `White`, `Black`, `Gray`, `Red`, `Green`, `Blue`, `Yellow`, `Orange`, `Purple` | `#CCCCCC`, `#FFFFFF`, `#000000`, `#808080`, `#E53935`, `#43A047`, `#1E88E5`, `#FDD835`, `#FB8C00`, `#8E24AA` (`0x1a`–`0x1f` reserved) |
| `0x20`–`0x23` | `Textures/White`, `Black`, `FlatNormal`, `Checker` | 1×1 RGBA8_UNORM (255,255,255,255), (0,0,0,255), (128,128,255,255); Checker 64×64 RGBA8_SRGB with 8-px squares `#FF00FF`/`#202020`, 7 mips: the error fallback. Its mips are computed when it is created, with §3.3's separable box filter in linear light through Core's `SRGBToLinear` and `LinearToSRGB`, rounded to the nearest code, since `Onyx` may not use OnyxTools' tables (A10 binds the cookers; no byte differs); mips 4–6 are (189, 20, 189, 255) throughout (T-i) |
| `0x30`, `0x31` | `Environments/Studio`, `Outdoor` | `Engine/Environments/{Studio,Outdoor}.oxenv`, cooked from `Vendor/PolyHaven/studio_small_09_2k.hdr` and `kloofendal_48d_partly_cloudy_puresky_2k.hdr` |
| `0x40`, `0x41` | `Fonts/Default`, `Mono` | `Engine/Fonts/{Roboto-Medium,Cousine-Regular}.ttf`, copied from `Vendor/ImGui/misc/fonts/` (D26) |
| `0x50`–`0xff` | — | Reserved |

| Mesh | Analytic construction: one submesh (`DefaultMaterialIndex`); counter-clockwise outward winding; `u` runs along the tangent and `v` against the bitangent, so every `w = +1` |
|---|---|
| Cube | 1 m edge, centered; 24 vertices, 12 triangles; each face UV 0–1, image up = +Y on the sides, −Z on top, +Z below |
| Sphere | r 0.5; θ = πj/16, φ = 2πi/32 (i ≤ 32, j ≤ 16); `p = r(−sinθ sinφ, cosθ, −sinθ cosφ)`, `u = i/32`, `v = j/16`, seam at −Z; 561 vertices, 960 triangles (zero-area pole triangles dropped) |
| Plane | 1 × 1 m in XZ at y = 0, normal +Y; `u = x + 0.5`, `v = z + 0.5`; 4 vertices, 2 triangles |
| Capsule | r 0.5, height 2 along Y (cylinder half-height 0.5); 32 segments, 8 rings per hemisphere plus the cylinder band; `v` proportional to arc length from the top; 594 vertices, 1,024 triangles (zero-area pole triangles dropped) |
| Cylinder | r 0.5, height 1 along Y; 32 segments; side `u = i/32`, `v` top to bottom; flat caps with planar UVs (top as Plane, bottom mirrored in v); 132 vertices, 128 triangles |

Collider defaults match: BoxCollider half-extents 0.5, SphereCollider radius 0.5, CapsuleCollider and CylinderCollider
radius 0.5 with half-height 0.5 (Arch §10.3). A grid quad (a, b above c, d) splits into (a, c, b) and (b, c, d), and
every −0 is written as +0, so equal coordinates have equal bytes.

Tangents are analytic because `Onyx` must not contain MikkTSpace (D2), and they equal, within 1e-4, what MikkTSpace
computes on each mesh's own triangles from (u, 1 − v), as the importer runs it (§3.2), so a normal map shades a
built-in as it shades an imported copy (docs/Decisions.md, WP 3.1, T-h). A planar face has the exact tangent of its UV
mapping. A grid vertex of a surface of revolution at azimuth φ has (−cos φ, 0, sin φ), the direction of increasing `u`.
MikkTSpace welds only vertices whose position, normal and UV are equal, so a seam vertex (`u` = 0 or 1) and a pole
vertex see one column's triangles only: such a vertex takes that column's ring chord at the column's mid-azimuth,
projected into the plane of the vertex normal and normalized. The pole vertex that no triangle uses takes
(−cos φ, 0, sin φ). Every `w` is +1.

**OnyxCooker** (host tool, `Tools/OnyxCooker/`): `--input <source> --output <dir> [--meta <file.meta>] [--report
<file.json>]` makes every path argument absolute and cooks every product of one source into `<dir>/<key>.<ext>`,
creating a missing output directory with its missing parents (an existing one may be a symbolic link to a directory;
`CookSource` itself refuses a missing one, §3.1), and prints a canonical JSON report (root `FormatVersion` 1 and `Type`
`CookReport`, Arch §8.2; `Products [{Type, Index, Name, Handle, Key, File}]`, `SubAssets` in the `.meta` order, Kind
name then Index, and `Diagnostics`) to stdout, always, also when `--report` writes it first, atomically, into an
existing directory: `Type`, `Kind` and `Severity` are enumerator names, handles have 16 and keys 64 hex digits, each
`File` is relative to `--output`, numbers in diagnostics are plain digits without grouping, and a clamped light's
warning points at the clamped field (for example `/extensions/KHR_lights_punctual/lights/<i>/intensity`). Without
`--meta` it uses default settings and a parent handle made of the source digest's first 8 bytes read big-endian (its
first 16 hex digits) with bit 63 set; `--meta` is read strictly, its `AssetType` must be the source's, and a null or
reserved parent or sub-asset handle in it, or a sub-asset handle equal to the parent's, is an Error at its pointer
(exit 1; OnyxCooker cannot re-key, §2.2); only the source's own handle counts as taken when sub-assets are matched.
It never writes a `.meta`. `--engine-environment --input <file.hdr> --output <file.oxenv>` cooks one engine
environment into an existing directory and prints nothing on stdout. Exit codes: 0 success (warnings allowed), 1 an
error diagnostic or a report or product that could not be written (a `--report` that cannot be written still goes to
stdout, and the products stay published), 2 usage (any unknown flag). Diagnostics go to stderr as "<file> at
<Pointer>: <Message>"; both forms turn `std::bad_alloc` into an Error, and `main` turns an exception that escapes into
one stderr line and exit 1 (docs/Decisions.md, WP 3.2, U-a, U-b, U-l, U-m). **Build time:**
`cmake/OnyxResources.cmake` defines `ox_cook_environment(NAME SOURCE)`, a custom command depending on `OnyxCooker` and
the source (absolute, or relative to the repository root) that writes `<bin>/Resources/Environments/<Name>.oxenv`;
called outside the directory of `OnyxResources`, it stops with `FATAL_ERROR`, since CMake attaches a custom command
only to the targets of its own directory (U-l). `OnyxResources` also copies the fonts. License texts are copied only
by `cmake/OnyxPackaging.cmake` (Export.md §6.3), so no two rules generate one file.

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
player startup error (exit 3, Arch §15). The reader also requires `Path` and `Data` to be project paths with `Path`
under `Assets/`, unique handles from `AssetHandle::FirstGenerated` on (built-ins are never packed), entries sorted by
(Path, `AssetType` name, Index), each once, file paths that `AssetRegistry::Add` accepts (§2.2), file entries with
Index 0 and no `Name`, and sub-assets of kind Mesh, Material or Texture whose `Parent` is a `Model` file entry with the
same `Path` (§2.1); each failure is a `ParseError` at its pointer, hinted "Export the project again with this build".
`PakSource::Create` refuses a document above `ParseJSON`'s 64 MiB bound and `Data` that the pak lacks ("Export the game
again"), and it registers files before sub-assets, so a parent may sort after its sub-assets. Both sources bound a file
that they serve as it is by its type: a Script by `MaxScriptFileSize`, a Font by `MaxFontFileSize`, a Material, Prefab
or Scene by the 64 MiB JSON bound; `ReadRuntimeData` gives `NotFound` for bytes that a pak lacks and `InvalidArgument`
for an asset without runtime bytes (docs/Decisions.md, WP 3.1, T-e and T-q).

## 10. Threading, errors, limits and security

**Threading.** Everything here runs on the main thread (Arch §6); `AssetManager` and `AssetRegistry` assert it outside
Dist. Importers keep no state, MikkTSpace has no globals (Assets §2.4) and stb's failure reason is thread-local, so a
v1.x import worker changes only `AssetCooker`. `Get` never re-enters: cooks read sources through Platform's file
functions (`ReadImportSource`, §3.1), never through `Get`, and listeners run only in `DispatchChanges`.

| Failure | Result | Surfaces as |
|---|---|---|
| A reference in a document (scene, prefab, project settings, material) | Unknown well-formed handle: kept with a warning, renders its fallback and fails only `project.validate` (Export V5); unknown path: `NotFound` with "did you mean"; malformed text or another type: `ParseError` (Arch D33; + Pointer, Hint) | Load warning, or a document load error |
| A reference in command params or a Lua argument | Unknown handle or path: `NotFound` with "did you mean"; malformed text or another type: `InvalidArgument` (Arch D33; + Pointer, Hint) | Command error, Lua error |
| Not imported (player, or the cook failed) | `NotFound` "`<path>`: not imported: run asset.refresh" | `GetOrFallback` logs it once as a warning; fallback rendered |
| Corrupt cooked entry (fails its reader's check, §5) | Editor: a miss, so one cook (A12), whose publishing replaces the entry with one Warning; player: `ParseError` | Editor: the next scan report; player: `GetOrFallback` logs it once as an error (`PlayerReport.Errors`) |
| `.meta`, `.oxmat` or `AssetRegistry.json` too new | `VersionTooNew` | Asset unavailable; player exits 3 |
| Import problems | `AssetDiagnostic`s; an error fails the cook (remembered, A12) | `asset.refresh`/`asset.import` results, console, log |
| I/O (sharing violation, permissions) | `IOError`; retried at every refresh, even one that finds no change (polling only detects, §6; T-n) | Log |

Who logs follows §6: `AssetManager` logs each scan-report diagnostic once and `GetOrFallback` one line per failing
handle; data sources, cook functions, importers, `AssetCooker` and `Get` never log, and commands return their
diagnostics without logging them.

| Input | Limit or check |
|---|---|
| Any source or dependency file | ≤ 2 GiB − 1 (stb takes `int` sizes) |
| Images | ≤ 16384 per side, checked by one `stbi_info2_from_memory` header read before any decode; stb_image holds the size of its decoded allocation in an `int`, so a 16-bit RGBA PNG of 16384 × 16384 (2^31 bytes) still fails, in the decode (docs/Decisions.md, WP 3.2, U-g, U-h); BMP and TGA data must end inside the file, checked before any decode (§3.3; docs/Decisions.md, 3.amend-9, X-c, X-d) |
| Environments | ≤ 16384 per side and fewer than 2^27 texels, since stb_image decodes into one allocation of 4 floats per texel whose size it holds in an `int` (16384 × 8192 fails); both checked from the header before any decode (§3.3, U-h) |
| glTF | Counting allocator ≤ 4 GiB; checked ranges; sandboxed URIs; ≤ 2^20 nodes, node depth ≤ 1024 and no parent cycle, so `cgltf_validate`'s walk up the parents of every node takes at most `MaxGltfNodes × MaxGltfNodeDepth` = 2^30 steps (§3.2; docs/Decisions.md, 3.amend-9, X-a, X-b); ≤ 2^20 sub-assets |
| Meshes | ≤ 16,777,215 vertices (Vulkan's guaranteed `maxDrawIndexedIndexValue`, `features.adoc:224`) and ≤ 2^28 indices |
| Fonts | Engine and project fonts only ("NO SECURITY GUARANTEE", `stb_truetype.h:6`); ≤ 64 MiB; A13 checks |
| Scripts | ≤ 16 MiB, text chunks only |
| JSON (`.meta`, `.oxmat`, `.oxmodel`, `AssetRegistry.json`, dependency scan) | Core reader: depth pre-scan ≤ 64, non-throwing (Arch §7); ≤ 64 MiB of text, except ≤ 2 GiB − 1 for a glTF's dependency scan and an `.oxmodel` payload (§4, §5) |
| Cooked files | Header, size, CRC, counts, indices and floats validated before use |

ASan robustness corpora run in Phase 3; libFuzzer targets (glTF importer, cooked readers, `.meta`) follow in Phase 12.

## 11. Platform notes

| Topic | Rule |
|---|---|
| Paths | Project paths only; OS calls on paths only in Platform, which never builds a `std::filesystem::path` (Arch §8.1); collisions under `ProjectPathSet` folding (ASCII, Latin-1, Greek, Cyrillic), of directories too, rejected, the same rule as Platform (NTFS and APFS default to case-insensitive) |
| Unicode | macOS may return decomposed (NFD) names; the registry compares bytes, so `project.validate` warns on non-ASCII asset paths |
| Timestamps | FAT has 2 s, NTFS 100 ns, ext4 and APFS ns granularity; the racy-clean rule (§6) keeps refresh exact while the wall clock does not lead the file system's clock: a lead of d > 0 (a network share's server clock) opens a window of width d in which an edit within one timestamp tick goes unseen until the file changes again |
| Windows | A read can fail while another program writes the file (`IOError`, retried); an entry that passes its check is never replaced (§5), so a reader holding it, such as a running player, never blocks publishing |
| Line endings | Readers accept CRLF; keys use canonical re-serialization; a `.gltf` rewritten by `autocrlf` only re-cooks, and the project template's `.gitattributes` marks glTF, images, audio and fonts `binary` (Arch §12.2) |
| MoltenVK | Vertex stride and offsets are multiples of 4 (§4); RGBA16_UNORM sampling and filtering are supported (`MVKPixelFormats.mm:1152`) and part of the device floor (Arch D41) |
| Bytes | Little-endian only (x86-64, arm64; `static_assert(std::endian::native == std::endian::little)`); cooked bytes are identical only within one environment (Arch §14, D94; MikkTSpace calls `acos`, `mikktspace.c:1417`; Euler conversion uses `atan2`), and caches and paks are never shared across platforms |

## 12. Editor, Lua and automation

| Surface | Contract |
|---|---|
| Automation (Arch §12.1; parameters in `Automation.md`) | `asset.import` copies a file under `Assets/` (a `.gltf` with its §5 dependencies), writes the `.meta`, cooks and returns diagnostics; `asset.refresh` returns the `AssetRefreshReport`; `asset.list`/`get` expose `AssetMetadata`, sub-asset paths and settings, and `asset.get` the last cook's diagnostics (`AssetManager::GetCookDiagnostics`: this process's last cook, empty after a cache hit); `asset.move` moves file and `.meta` (handles and cache stay; warns when glTF dependencies stay behind); `asset.delete`, `create_folder`, `find_references`; `asset.set_import_settings` validates against the settings `TypeInfo`, rewrites the `.meta` and refreshes, and restores the `.meta` and refreshes again when the report holds an Error for the source; `asset.clear_cache`; `material.create/get/set` go through the `MaterialAsset` `TypeInfo`; every command that writes, moves or deletes files under `Assets/` ends with a `Refresh` and returns the report entries of its own paths (§6) |
| Editor GUI (Phase 11) | Content browser over the registry (sub-assets nested), import-settings inspector, material editor, hot-reload toasts; every edit is a command (Arch D11) |
| Lua (`Scripting.md`) | Asset arguments and `Asset` properties go through `ResolveAssetReference` with the expected type (Arch §11.3); scripts have no file access |
| CLI | `OnyxCooker` (§8) |

## 13. Tests

Unit tests follow Arch §16.1 (`TEST_SUITE("Asset")`/`("Tools")`, cases `"<Type>: <behaviour>"`, data copied to
`build/<preset>/TestOutput/`), label `unit`; the Phase 3 gate also runs them under ASan + UBSan. Synthetic glTF files
come from the test-local `GltfDocument` builder (`T/Unit/Tools/Import/GltfDocument.h`), not from `cgltf_write`, which
writes `extensionsRequired` only for the extensions that it writes itself (`KHR_draco_mesh_compression`,
`EXT_mesh_gpu_instancing`; `cgltf_write.h:505-511, 1040-1044, 1526-1529`) and URIs and counts verbatim, but cannot write
raw JSON damage or a damaged GLB container, so one builder serves every case (docs/Decisions.md, 3.amend-5, Q-i);
Khronos samples come from `Vendor/GltfSampleAssets`. "…" repeats the type prefix. `TEST_SUITE("Asset")` holds 155
cases: 59 skeletons (WP 3.0's 56 and 3.amend-5's 3), the 91 that WP 3.1 added, the 4 of 3.amend-6 (docs/Decisions.md,
WP 3.1, T-q) and the 1 of 3.amend-7 (WP 3.2, U-n); 19 of them test the module-private helpers under
`O/Asset/Internal/`, which a module's own unit tests may include (Arch D28). WP 3.2's 17 files (the `T/Unit/Tools/`
and `T/Unit/Audio/` rows below) hold 176 cases: the 79 skeletons whose markers it removed, the 82 that it added, the 1
of 3.amend-7 and the 14 of 3.amend-9 (6 `GltfImporter:` and 8 `ImageImporter:` cases, docs/Decisions.md, 3.amend-9,
X-a to X-e); the `HalfFloat`, `Mips`, `SRGBTables`, `Tangents`, `CheckedMath`, `JSONStringDecoding` and `StbImage`
cases include their headers under `OT/Import/Internal/`.

Every committed fixture, text ones included, is written by a generator case of `CookDeterminismTests.cpp` or
`CorpusTests.cpp` (rows below) and promoted with `Scripts/PromoteFixtures.py` (3.amend-4); WP 3.2 added 30, 22 of
them damaged files under `T/Data/{Gltf,Textures,HDR,Audio,Fonts}/Corrupt/`. No valid font is committed, since fonts
are third-party data: the font cases build fonts in memory and read the vendored engine fonts in place
(docs/Decisions.md, WP 3.2, U-k). The corpus case matches message fragments of the vendored libraries (nlohmann's
parse messages, stb_image's "outofdata"), so a pin update may need new fragments; the `std::bad_alloc` catches of
`AssetCooker`, `CookSource` and `OnyxCooker`, `ox_cook_environment`'s `FATAL_ERROR` guard and `OnyxCooker`'s failure
to make a path absolute have no test, since none can be reached without failing an allocation or a configure step on
purpose (U-q).

| File (WP) | Cases | Roadmap Phase 3 acceptance |
|---|---|---|
| `T/Unit/Asset/AssetReferenceTests.cpp` (3.1) | "AssetHandle: Parse accepts only ^[0-9a-f]{16}$"; "AssetHandle: Generate never returns a reserved value" (both test Core, which has merged, so they run from WP 3.0); "AssetReference: resolves handles, Assets/ paths, Builtin/ paths and sub-asset name and #index paths"; "…: malformed input is InvalidArgument with the caller's pointer"; "…: a wrong type names both types and suggests sub-asset paths"; "…: an unknown path suggests the case-insensitive match" | — |
| `T/Unit/Asset/AssetMetaTests.cpp` | "AssetMeta: every type round-trips byte-identically"; "…: 'ColourSpace' fails at /Importer/ColourSpace with a suggestion"; "…: FormatVersion 2 is VersionTooNew"; "…: a null or reserved handle reads and is left to the scan"; "…: an unknown key, a wrong JSON type, a bad enumerator and Scale 0 fail at their pointers"; "…: a repeated sub-asset handle or (Kind, Index) pair is a ParseError"; "…: only a Model has sub-assets, so another type's SubAssets row is a ParseError at /SubAssets/0" (3.amend-6, T-q); "…: import settings read with the caller's code and pointer, and missing keys keep defaults"; "…: the schema requires every root key and restricts AssetType, Importer and Kind" | Robustness (`.meta`) |
| `T/Unit/Asset/AssetRegistryTests.cpp` | "AssetRegistry: a scan writes missing .meta files"; "…: an orphan .meta warns and survives"; "…: a duplicate handle stays with the byte-smaller path and re-keys the other and its sub-assets"; "…: a corrupt .meta is never overwritten" (a Texture `.meta` that lists a sub-asset included, T-q); "…: an extension change keeps the handle"; "…: collisions under ProjectPathSet folding (Assets/A.lua vs assets/a.LUA, accented names that differ only in case) are rejected" (with a scan-level subcase that checks what the file system allows, so it never skips: with both spellings present, the byte-larger path is rejected with an Error; on a folding file system, one file registers and nothing collides); "…: a read-only scan writes nothing"; "…: an .mp3 registers as Other with a warning"; "…: a link or an invalid name under Assets/ is skipped with a warning" (3.amend-5, Q-b); "…: Add rejects a null handle, None, a path outside Assets/ and Builtin/ and a registered handle"; "…: Replace re-checks against the other records, and a file's sub-assets follow it"; "…: Add and Replace refuse a sub-asset of a file that is no Model" (T-q); "…: GetAll lists files in path order, each followed by its sub-assets in .meta order"; "…: GetReferencePath uses #index for empty and shared names"; "…: the AssetRegistry document round-trips byte-identically and rejects unknown keys and FormatVersion 2"; "…: the AssetRegistry document refuses a sub-asset whose parent entry is no Model" (T-q) | Robustness (`.meta`) |
| `T/Unit/Asset/SubAssetMatchTests.cpp` | "SubAssets: reordered nodes keep every handle"; "…: a renamed mesh keeps its handle by index"; "…: reordered, uniquely named meshes keep their handles"; "…: duplicate names fall back to index"; "…: added and vanished entries are reported"; "…: first-import handles equal the section 2.2 example values"; "…: the salt skips taken values and every handle is at least FirstGenerated" (the reserved-value branch needs an FNV output below `0x10000`, about 2^-48, so no test reaches it and review covers it); "…: null, reserved and repeated recorded handles get first-import handles" | Sub-asset handle stability |
| `T/Unit/Asset/CookKeyTests.cpp` | "CookKey: a fixed input matches the committed digest"; "CookKey: changes with source bytes, dependency bytes, a missing dependency, settings, importer version, format version, product type, product index and sub-asset table" (one subcase each); "CookKey: unchanged by path, .meta whitespace or CRLF"; "CookKey: MakeCookKeyInputs takes the canonical Importer and SubAssets texts and the format versions" | Key sensitivity |
| `T/Unit/Asset/GltfDependenciesTests.cpp` | "GltfDependencies: buffers then images, de-duplicated"; "…: rejects '..', absolute and https URIs"; "…: ignores data: URIs"; "…: rejects bad .glb chunk bounds"; "…: percent-decoding equals cgltf_decode_uri on a corpus"; "…: a non-string uri and nesting deeper than 64 levels are ParseError at their pointer"; "…: .glb container acceptance equals cgltf_parse on a corpus" | Robustness (glTF) |
| `T/Unit/Asset/CookedReaderTests.cpp` | "CookedReader: rejects bad magic, type, version, size and CRC"; "…: rejects truncation, an index >= VertexCount, an out-of-range submesh, a NaN position and an excess MipCount"; "…: a valid texture, environment, model and clip info read back field by field"; "…: a non-finite environment texel, a model Parent that is not an earlier node and a wrong 48 kHz length are ParseError"; "…: a mesh reads back field by field with empty DefaultMaterials"; "…: a mesh with a non-zero Reserved field, a count above its limit, a misaligned submesh or a non-finite value is ParseError"; "…: a texture or environment with a bad side, Format, MipCount, Reserved field or size is ParseError"; "…: a model with an unknown key, a wrong envelope, an unknown enumerator, a malformed handle or too many nodes is ParseError at its pointer" (it parses 2^20 + 1 nodes, about 1.1–1.25 s in clang debug, T-p); "…: ReadCookedPayload asserts that the product type has the common header" | Robustness |
| `T/Unit/Asset/AssetManagerTests.cpp` | "AssetManager: Get caches and type-checks"; "…: GetOrFallback returns Checker, Default and the empty mesh and logs once" (a warning for a missing product, one error for a ParseError product); "…: a failed load is attempted once until its file changes"; "…: listeners run only in DispatchChanges"; "…: ReleaseUnused drops only unheld entries"; "…: a source without a cook function reports 'not imported: run asset.refresh'"; "…: PakSource loads from AssetRegistry.json, and a corrupt pak gives errors" (rule F18 forbids `;` in a name); "…: polling sees a modified, a new and a deleted file and a racy-clean edit" (and a new file in a racily clean directory); "…: a detected change latches HasDetectedChanges and pauses polling until Refresh"; "…: a file moved with its .meta keeps its handle and is one Modified with its new path"; "…: GetCookDiagnostics keeps a failed cook's diagnostics until its source changes"; "…: a font is served only while its bytes equal a validated digest" (3.amend-5, Q-c); "…: a missing Default font gives an empty font and one error" (Q-d); "…: each scan diagnostic is logged once at its severity, naming its path"; "…: GetOrFallback warns again after the asset changes"; "…: a mesh's DefaultMaterials come from its parent's Material sub-assets"; "…: an AudioClip combines its clip info with the Stream setting"; "…: Resolve reports InvalidArgument with the caller's pointer"; "…: PollForChanges only detects, and Refresh clears HasDetectedChanges"; "…: Refresh reloads a modified cached entry at once, and holders keep the old object" (the one reload path, since there is no `Reload`, T-n); "…: changes queued while listeners run wait for the next dispatch"; "…: ReadRuntimeData reads uncached, and built-ins made by code have no bytes"; "…: a font is its bytes, and an empty file or one above MaxFontFileSize is an error" (it briefly holds about 128 MiB, T-p); "…: an IOError is retried at the next Refresh, a ParseError only after a change"; "…: a material whose texture path failed loads again after any change" (both T-n) | Robustness (pak), fallbacks |
| `T/Unit/Asset/AssetDataSourceTests.cpp` (3.1) | "ProjectDirectorySource: an .mp3 registers as Other with a warning to convert to .ogg"; "…: a reserved handle or a wrong AssetType is repaired with a warning in the editor and refused in the player"; "…: a symbolic link under Assets/ is not followed and warns" (on Windows it needs developer mode, as Platform's link cases do, T-p); "…: a name that fails ValidateProjectPath is skipped with a warning"; "…: ReadRuntimeData reads <project>/.onyx/Cache/Cooked/<key><ext>"; "…: ReadRuntimeData serves authored files as they are and refuses the rest"; "…: a missing product is cooked once, and a failed cook is remembered until an input changes"; "…: a read cooks a missing or corrupt entry once, and the next scan reports that cook"; "…: a cook that rewrites the sub-asset table updates the registry and reports the changes"; "…: a glTF dependency error fails the model's cook at its pointer until the file changes"; "…: a rescan reports changed content, removed files and sub-assets, and nothing for a touch"; "…: a model renamed to another type keeps its handle, its rewritten .meta drops the sub-assets, and they are reported removed" (3.amend-6, T-q); "…: built-in environments and fonts are read from the Engine/ mount"; "…: a changed material reports its texture warning at its path"; "…: a font is served only while its bytes equal a validated digest"; "…: a scan validates each new or changed script once, and reads serve it as it is"; "…: polling sees an edited .meta, orphans included"; "…: polling resumes a racily clean hash across calls"; "…: a missing Assets/ scans as empty, and one that is no directory is an error"; "…: a model whose image is missing cooks once until an input changes" (3.amend-7, U-n; a fake cook function leaves out the texture of a missing image, as the importer does, and the AssetCooker case below runs the real one); "PakSource: built-ins come from the pak's Engine/ entries, and polling never reports a change"; "…: Create refuses a missing, malformed or too new registry and data that the pak lacks" | Robustness (pak) |
| `T/Unit/Asset/BuiltinTests.cpp` | "BuiltinAssets: handles are unique and paths resolve"; "…: material colors and texture pixels equal the section 8 table"; per primitive "BuiltinGeometry: counts, normals, UVs and bounds equal the analytic reference"; "…: every face normal agrees with its vertex normals (outward, counter-clockwise)"; "…: tangents are orthogonal, w = +1 and within 1e-4 of MikkTSpace" (MikkTSpace runs on the mesh's own triangles; every vertex gets the orthogonality, unit-length and w = +1 checks, and the corners of seam and pole vertices, which see one column's triangles, are compared by the seam and pole case); "…: collider defaults match the primitive sizes"; "…: seam and pole tangents equal MikkTSpace on their one-sided triangles" (§8's rule, T-h); "…: the capsule and cylinder follow the section 8 layout and UVs"; "…: u turns once around Y from the seam at -Z on every surface of revolution"; "…: the cube's images stand upright, up being +Y on the sides, -Z on top and +Z below"; "BuiltinAssets: the Checker mips average its squares in linear light" (T-i); "…: every factory returns identical bytes on every call"; "…: a handle of another kind and a second registration are programmer errors" | Built-ins |
| `T/Unit/Asset/MaterialAssetTests.cpp` | "MaterialAsset: defaults equal section 7.1"; "…: Roughness 1.5 fails with /Roughness"; "…: a texture path resolves and is written back as a handle"; "…: an sRGB texture in NormalTexture warns"; "…: unknown keys, a bad enumerator and FormatVersion 2 fail at their pointers"; "…: handles are taken unchecked without a registry and must name textures with one"; "…: every field survives a round trip through its canonical text"; "…: unregistered and non-texture handles warn, and every warning names the fix" (T-j); "…: a glTF texture's color space is the low bit of its sub-asset index" | — |
| `T/Unit/Asset/{AssetDiagnostics,AssetType,ScriptAsset,TextureData}Tests.cpp` (3.1) | "AssetDiagnostics: HasErrors is true exactly when an Error diagnostic is present"; "…: enumerators and records are written by name"; "AssetType: extensions map ASCII case-insensitively, and .mp3, unknown and missing extensions are Other"; "…: IsAssetFileName skips dot files, .meta files, Thumbs.db and desktop.ini"; "…: every name round-trips through ParseAssetType"; "ScriptAsset: a byte order mark is removed and the chunk name is @ plus the path"; "…: ill-formed UTF-8, a binary chunk and an oversized file are ParseError naming the path"; "TextureData: GetTexelSize, GetFullMipCount and GetMipLevelSize equal the section 4 formulas up to 16384" | — |
| `T/Unit/Asset/{AssetCache,AssetText,FoldedPathIndex,GlbContainer,LittleEndianReader,SubAssetPath,UriDecoding}Tests.cpp` (3.1; the helpers under `O/Asset/Internal/`) | "AssetCache: an entry is found as its own type only, and a failure and an entry replace each other"; "…: ReleaseUnused drops the entries that only the cache holds and keeps failures"; "…: DropFailures drops the failures that its predicate selects"; "…: MarkWarned is true once per handle until ClearWarned"; "AssetText: only ASCII letters compare without case"; "…: EndsWithIgnoringASCIICase compares the tail only"; "FoldedPathIndex: CheckInsert decides as ProjectPathSet, and no path is a directory of another" (T-b); "…: refusals name both spellings, and FindEquivalent answers only for another spelling"; "…: FoldProjectPath lowers the letters that ProjectPathSet folds and keeps every length"; "GlbContainer: GetGltfJSONText returns a .gltf's whole text and a .glb's JSON chunk data"; "…: each refusal is a ParseError naming the source and the failed rule"; "LittleEndianReader: reads little-endian fields and stops at the end"; "…: a reader at an offset starts there, and one beyond the end is overrun"; "SubAssetPath: an index is a number sign and canonical decimal from 0 to 4294967295"; "…: a path reads at every singular kind folder with a file before it and a name after it"; "…: kinds, .meta order and the paths it makes"; "UriDecoding: DecodeUri decodes only a percent sign with two hex digits and keeps NUL bytes"; "…: GetUriEscape finds URLs, absolute paths and parent segments in that order"; "…: QuoteUri escapes control characters and ill-formed UTF-8 and cuts long URIs" | Robustness (glTF) |
| `T/Unit/Tools/Import/GltfImporterTests.cpp` (3.2) | "GltfImporter: an unsupported extensionsRequired entry is an error at /extensionsRequired/0"; "…: an accessor whose count times stride overflows is an error, not a crash" (counts of 2^63 and more included, which cgltf's saturating parse reads as `LLONG_MAX`, Dependencies §6, and a count beyond `u32` on an accessor without a buffer view, §3.2); "…: data: URIs and GLB BIN chunks load"; "…: '../x.bin', absolute and https URIs are rejected"; "…: a file shorter than byteLength is an error"; "…: strips and fans equal the spec formulas"; "…: points and lines are dropped with a warning"; "…: missing normals give flat normals and ignore TANGENT"; "…: sparse and quantized attributes unpack"; "…: sparse indices are an error"; "…: Scale is baked into positions, translations, ranges and clips"; "…: unlit and emissive strength map to ShadingModel and EmissiveStrength"; "…: a skinned mesh imports in bind pose with a warning"; "…: a primitive without a material gets the default material at DefaultMaterialIndex"; "…: a slot's texCoord, the transform's texCoord override and texCoord 2 map as section 3.2"; "…: node names that fail ValidateEntityName fall back with a warning"; "…: light colors, ranges and camera clips outside the component rules are clamped with warnings" (the last two 3.amend-5, Q-g); WP 3.2 added (docs/Decisions.md, WP 3.2, U-i, U-r): "…: a range, zfar or ymag whose product with Scale leaves the float range is replaced"; "…: a light of an unknown type or a camera without a projection is left out with a warning"; "…: material factors are copied with the glTF defaults, and values out of range are clamped"; "…: an image in a buffer view, a data: URI or a file beside the model cooks one texture"; "…: a missing or undecodable image cooks no texture, and its slots stay empty with a warning"; "…: samplers map wrap modes and magFilter, and values that glTF does not define warn once"; "…: a texture transform turns radians into degrees, and values that are not finite warn"; "…: each extension that extensionsUsed lists and the importer ignores warns once"; "…: JSON escapes in URIs and names decode as FindGltfDependencies decodes them"; "…: ListSubAssets lists textures per color space, meshes and materials without a buffer"; "…: buffer views, accessors and sparse ranges are checked before cgltf_validate"; "…: a GLB whose BIN chunk is shorter than buffer 0 is an error at its byteLength"; "…: a data: URI that is not base64 is an error at its uri"; "…: positions that are not finite once Scale applies are an error"; "…: a primitive above MaxMeshVertices vertices is an error before it is read"; "…: index-degenerate triangles are removed and the bounds enclose every vertex"; "…: a triangle of zero area without NORMAL gets the normal (0, 1, 0)"; "…: the model holds the default scene, else scene 0, else every root node, in pre-order"; "…: a scene root listed twice imports once with a warning"; "…: a matrix node decomposes, and one that is no translation, rotation and scale warns"; "…: node TRS values are converted, and values that are not finite take their defaults"; "…: COLOR_0 and both UV sets are kept, a VEC3 color with alpha 1, clamped with a warning"; "…: normalized colors need no clamp, and UVs that are not finite become 0 with a warning"; "…: a valid TANGENT is kept under IfMissing, renormalized with w snapped to +1 or -1"; "…: MikkTSpace reads the UV set of the material's normal texture"; "…: without UVs, each tangent is Duff et al.'s orthonormal tangent with w = +1"; "…: sparse substitutions apply to accessors without a view and to interleaved ones"; "…: morph targets and EXT_mesh_gpu_instancing are ignored with a warning"; "…: a node's mesh and materials name the sub-assets, one material per kept primitive"; 3.amend-9 added (docs/Decisions.md, 3.amend-9, X-a, X-b): "…: a chain of MaxGltfNodeDepth nodes cooks"; "…: a chain of MaxGltfNodeDepth + 1 nodes is an error at node 1024 that names the limit"; "…: of several nodes deeper than MaxGltfNodeDepth, the error names the first in index order"; "…: a chain of 2^17 nodes is an error at node 1024, before cgltf_validate"; "…: a parent cycle that no root reaches is an error at one of its nodes" (a closed chain of 2^16 nodes, a node that is its own child and a chain that hangs from a cycle of three nodes); "…: a forest of chains that each reach MaxGltfNodeDepth cooks" | glTF suite |
| `T/Unit/Tools/Import/GltfSampleTests.cpp` | "GltfSample: every TextureTransform slot's Offset, Rotation, Scale and TexCoord equal the file"; "GltfSample: NormalTangentMirror tangents generated with Always match the supplied ones (w per vertex, xyz within 1e-3)"; "GltfSample: LightsPunctual lights import with candela, cone angles and sRGB colors" (the spot light and its cone angles come from a synthetic glTF, since `LightsPunctualLamp` has only point lights); "GltfSample: EmissiveStrength values match" (each case reads its Khronos sample from `Vendor/GltfSampleAssets`); "GltfImporter: cameras map yfov, ymag, znear and an absent zfar as section 3.2" (synthetic; `Primary = false` is tested by Scene's model instantiation, WP 3.4); "GltfSample: every material's factors, alpha mode, cutoff, sides and samplers equal the file" (it serves every image as a generated 1 × 1 PNG, since it checks no texel, docs/Decisions.md, WP 3.2, U-o); one case per sample (3.amend-5), each cooking the real images: "GltfSample: AlphaBlendModeTest imports without an error and every product reads back"; "GltfSample: EmissiveStrengthTest imports without an error and every product reads back"; "GltfSample: LightsPunctualLamp imports without an error and every product reads back"; "GltfSample: MetalRoughSpheres imports without an error and every product reads back"; "GltfSample: NormalTangentMirrorTest imports without an error and every product reads back"; "GltfSample: NormalTangentTest imports without an error and every product reads back"; "GltfSample: TextureTransformTest imports without an error and every product reads back" | glTF suite |
| `T/Unit/Tools/Import/TangentTests.cpp` | "MikkTSpace: a unit quad gives tangent (1, 0, 0, +1)"; "…: re-welding restores the vertex count of a smooth sphere"; "Tangents: the orthonormal tangent is a unit vector orthogonal to its normal, with w = +1"; "…: WeldCorners merges bit-equal corners in first-occurrence order"; "…: WeldCorners keeps every distinct vertex of a large primitive" | MikkTSpace quad |
| `T/Unit/Tools/Import/ImageImporterTests.cpp` | "ImageImporter: gray and RGB expand to 4 channels"; "…: a 16-bit PNG stays 16-bit only when Linear"; "…: a 16-bit PNG imported SRGB rounds each sample to the nearest 8-bit value"; "…: 16385 px fails before decoding"; "…: a PNG with a damaged chunk is an error, never a crash"; "…: TGA, BMP and JPEG files import with rows top first"; "…: gAMA, cHRM, sRGB and iCCP chunks are ignored"; "…: an empty file or one of another format is an error"; "…: Radiance HDR data and iPhone PNGs are errors" (U-g); 3.amend-9 added (docs/Decisions.md, 3.amend-9, X-c to X-e; every byte built in the case, no committed fixture): "…: a BMP or run-length TGA cut short is an error naming the bytes needed and present"; "…: a BMP must hold its pixel array, rows padded to 4 bytes from bfOffBits, at each depth that stb_image decodes"; "…: a top-down BMP cooks with rows top first, and one cut short is an error"; "…: a BMP whose headers end past the file is an error naming the bytes needed and present"; "…: a run-length TGA that mixes run and literal packets cooks, and one whose last literal packet is cut short is an error"; "…: a run-length TGA cut between packets names the fewest bytes that could complete it"; "…: a TGA shorter than its 18-byte header is an error naming the bytes needed and present"; "…: TGA data that stb_image reads without an end check must reach the last pixel, and other uncompressed TGAs keep stb_image's error"; "Mips: 3x3 odd-size weights equal the golden values"; "…: sRGB data is filtered in linear space"; "…: RGBA16UNORM levels are filtered as stored and kept little-endian"; "…: a solid texture keeps its texel at every level of every chain"; "SRGBTables: equal double-precision pow" | Robustness (PNG) |
| `T/Unit/Tools/Import/EnvironmentImporterTests.cpp` | "EnvironmentImporter: kloofendal cooks without Inf or NaN and clamps to 65,504"; "…: a zero exponent cooks to 0 and the largest RGBE value to 65,504" (the pinned stb_image decodes an RGBE component as (m + 0.5) × 2^(e − 136), and as 0 for e = 0, so no `.hdr` yields NaN, a negative value or Inf); "HalfFloat: every half round-trips and floats round to nearest even" (through the `Internal/` header, the NaN, negative and +Inf rules included); "HalfFloat: NaN and negative values become 0 and values above 65,504 or +Inf become 65,504" (through the `Internal/` header); "EnvironmentImporter: data that stbi_is_hdr_from_memory rejects is an error"; "…: a header without FORMAT or with another orientation is an error"; "…: header lines are read as stb_image reads them"; "…: a side outside 1-16384 fails before decoding"; "…: pixel data that ends early is an error"; "…: run-length rows decode like flat rows"; "…: damaged run-length data is an error" (U-h) | Kloofendal clamp, HDR robustness |
| `T/Unit/Tools/Import/{AudioClip,Font,Script}ImporterTests.cpp` | "AudioClipImporter: truncated WAV, Ogg Vorbis and FLAC files are errors" (fixtures from `Vendor/MiniaudioTestData/` and generated WAVs); "…: a total-0 FLAC with a frame that fails its CRC is an error" (a damaged first frame and a damaged last frame, §3.3; 3.amend-5, Q-h, Q-t); "…: a total-0 FLAC followed by other data is an error" (U-c); "…: a probe error is the import's one diagnostic and names the source"; "…: a product that cannot be staged is an error naming the source"; "…: the length of 48000-stereo.ogg equals a full decode in 48 kHz frames" (Arch D59); "…: a clip without frames is an error"; "…: the product is the probe's clip info and an info diagnostic reports it"; "…: a clip longer than 300 s warns unless it streams"; "FontImporter: Roboto and Cousine pass without a product"; "…: a truncated or inconsistent table directory is an error"; "…: a collection passes with a warning that only face 0 is used"; "…: a malformed collection header is an error"; "…: a file above MaxFontFileSize is an error"; "…: tables that stb_truetype reads past their end are errors"; "…: a cmap subtable that stb_truetype cannot read within the table is an error"; "…: an ASCII glyph that cannot be rendered as an SDF is an error" (U-f); "ScriptImporter: UTF-8 text passes with or without a byte order mark and cooks nothing"; "…: a binary chunk is an error"; "…: invalid UTF-8 is an error"; "…: a file above MaxScriptFileSize is an error" | — |
| `T/Unit/Audio/AudioClipProbeTests.cpp` (3.2, `TEST_SUITE("Audio")`; `ProbeAudioClip` lives in Audio) | "AudioClipProbe: WAV, FLAC and Ogg Vorbis report channels, rate and every frame" (a FLAC without a STREAMINFO total counts the same frames); "…: truncated and unrecognized data are ParseError"; "…: LengthFrames is ceil(SourceFrames times 48000 / SourceRate)"; "…: a clip without frames is ParseError"; "…: MP3 and other containers are ParseError"; "…: a WAV whose chunks or format no decoder can read is ParseError"; "…: a WAV that decodes to fewer frames than its fact chunk declares is ParseError" (a synthetic MS ADPCM WAV); "…: an Ogg stream that is damaged, incomplete or mixed is ParseError"; "…: a FLAC stream behind ID3v2 tags is read as dr_flac reads it"; "…: a FLAC stream whose metadata or frames fall short of what it declares is ParseError" (Audio.md §6.4; docs/Decisions.md, WP 3.2, U-c, U-d) | — |
| `T/Unit/Tools/Cook/CookDeterminismTests.cpp` | "Cook: two cooks of every T/Data input are byte-identical"; "…: T/Data/Gltf/ holds the generated TwoNodes.gltf, Triangle.glb and External.gltf with its buffer"; "…: T/Data/Textures/ holds the generated 8-bit and 16-bit PNG images"; "…: T/Data/HDR/ holds the generated ASCII-pixel Gradient.hdr"; "…: T/Data/Audio/ holds the generated Tone.wav" (the generators of the valid fixtures, U-k); "CookedWriters: each format round-trips through its reader"; "CookedWriters: a one-triangle mesh equals its golden bytes"; "CookedWriters: data that its reader would refuse is InvalidArgument" | Cook determinism |
| `T/Unit/Tools/Cook/AssetCookerTests.cpp` | "AssetCooker: products are published once and existing entries kept"; "…: a failed import publishes nothing and leaves the .meta untouched"; "…: the sub-asset table is rewritten only when it changes"; "…: a corrupt entry is re-cooked" (subcases: an entry that passes its check is kept without a byte comparison, one that fails it is replaced with one Warning, and an unreadable one is an Error and stays); "…: a failed commit or .meta write fails the cook and keeps the entries already committed"; "…: a source with 300 products cooks all-or-nothing below an open-file limit of 128" (both under decision R-a; its three cooks stage 300 products each, and `AtomicFileWriter` syncs every staged file and the directory at each publish, so it took 9.3 s alone and 11.0–12.8 s under the gate's load in clang debug, a time that depends on the disk rather than the build type, within the 60 s `unit` timeout, docs/Decisions.md, WP 3.2, U-o); "…: re-importing a glTF with reordered nodes and meshes keeps the recorded sub-asset handles" (every sub-asset reports `Reindexed` with its handle and name kept, and the new model's nodes keep the handles, U-j); "…: SourceDigest is the SHA-256 of the bytes that the cook read, zero when the read failed"; "…: a Font or Script cook validates the file, publishes nothing and leaves the .meta alone"; "…: CookSource keys each product by the matched table and the digests of the source and its dependencies"; "…: CookSource refuses a missing output directory with an Error and publishes nothing" (U-a); "…: as a ProjectDirectorySource's cook function it publishes what the source reads"; "…: as a ProjectDirectorySource's cook function a model whose image is missing cooks once until the image appears" (3.amend-7, U-n); "…: ReadImportSource reads a model's files beside it, and a missing one as nullopt" | Sub-asset handle stability |
| `T/Unit/Tools/Cook/OnyxCookerTests.cpp` | "OnyxCooker: cooks a glTF and lists its sub-assets and handles"; "…: a cook with a warning exits 0 and reports it" (WP 3.2); "…: an unknown flag exits 2"; "…: an import error exits 1" (11 subcases each, docs/Decisions.md, WP 3.2, U-m); "…: --meta applies its settings and recorded sub-asset handles"; "…: a missing output directory is created and the report is printed on stdout" (a `CookReport` document, 3.amend-5, Q-e) | Verification command |
| `T/Unit/Tools/Import/CorpusTests.cpp` | "Corpus: every file in T/Data/{Gltf,Textures,HDR,Audio,Fonts}/Corrupt/ yields diagnostics, never a crash" (it matches message fragments of the vendored libraries, U-q); "…: T/Data/Gltf/Corrupt/ holds the generated damaged models"; "…: T/Data/Textures/Corrupt/ holds the generated damaged images"; "…: T/Data/HDR/Corrupt/ holds the generated damaged Radiance files"; "…: T/Data/Audio/Corrupt/ holds the generated damaged clips"; "…: T/Data/Fonts/Corrupt/ holds the generated damaged fonts" (the generators of the 22 damaged fixtures, U-k) | Robustness under ASan |
| `T/Unit/Tools/Import/{CheckedMath,JSONStringDecoding,StbImage}Tests.cpp` (3.2; the helpers under `OT/Import/Internal/`) | "CheckedMath: results up to 2^64 - 1 are exact and larger ones are nullopt"; "JSONStringDecoding: every RFC 8259 escape decodes, and other bytes stay as they are"; "…: what ParseJSON refuses is nullopt"; "…: decodes as ParseJSON does where cgltf_decode_string writes CESU-8" (U-i); "StbImage: an empty source or one above MaxSourceFileSize is ParseError"; "…: the failure reason is stb_image's last one on this thread" | Robustness |
| `T/Unit/Tools/Cook/EngineResourceTests.cpp` | "EngineResources: two cooks of each HDRI equal each other and <bin>/Resources"; "…: the engine fonts are the pinned Dear ImGui fonts" | Engine resources |

Later: Phase 4 scenario `Tests/Scenarios/AssetImport.jsonl` (import, refresh, settings, sub-asset paths); Phase 6
goldens TextureTransformTest, NormalTangentMirrorTest, AlphaBlendModeTest, EmissiveStrengthTest, MetalRoughSpheres.

## 14. Risks and open items

| Risk or open item | Mitigation or resolution |
|---|---|
| RGBA16_UNORM sampling and linear filtering are not mandatory in Vulkan (`formats.adoc:3635`) | Resolved: part of the Arch §1 device floor (D41); lavapipe, RADV and MoltenVK support it, and an adapter without it is unsuitable (RHI.md §3.1) |
| The cache grows without bound | `asset.clear_cache` is always safe; a garbage collector is v1.x |
| Hashing every source at the first refresh of a large project | Memoized per session by (path, size, mtime); measured in the Phase 4 scenarios |
| Synchronous cooks freeze the GUI (Arch §18) | Progress overlay; pure importers make a worker a v1.x change behind `AssetCooker` |
| Malformed fonts crash stb_truetype | Trusted fonts only plus the A13 checks; the editor serves a font only while its bytes equal a validated digest (§6); the player running a project directory serves fonts unvalidated, bounded by `MaxFontFileSize`, relying on the editor's validation, and exports carry fonts validated at import; no fuzzing promise for stb_truetype itself. The checks end at glyph locations (§3.3), so on malformed outlines stb_truetype may still assert (`STBTT_assert(0)` on a point-matched composite glyph), recurse through a composite cycle or read a simple glyph's arrays out of bounds, and `FontImporter` refuses a glyph index at or above `numGlyphs` only for the ASCII 32–126 glyphs that it renders. WP 6.4, which builds the SDF glyph atlas with stb_truetype on the same fonts, must bound every glyph index that it reads from a font's cmap by the font's glyph count, and must either walk the outlines of the glyphs that it rasterizes with bounded, checked code before stb_truetype sees them or record why that is not needed (docs/Decisions.md, WP 3.2, U-p; 3.amend-9, X-h) |
| Decoded audio has no length cap: a small FLAC or Vorbis file can declare hours of audio, which the cook decodes whole | Accepted for v1 (docs/Decisions.md, 3.amend-9, X-f): `ProbeAudioClip` decodes in chunks of 4096 frames, so the cost is time proportional to the declared length, never memory; a non-stream clip over 300 s gets a warning at the cook and no voice (§3.3; Audio.md §11), and a stream clip decodes as it plays |
| Memory at the design limits: before re-welding, each triangle corner of a primitive is a 64-byte `CornerVertex`, so a primitive at the 2^28 corners of `MaxMeshIndices` takes 16 GiB | Accepted for v1 (docs/Decisions.md, 3.amend-9, X-g): such a source holds at least about 85 MiB of indices (a strip or fan of one-byte indices; a list holds 256 MiB of one-byte and 1 GiB of 32-bit indices); `AssetCooker` turns a failed allocation into an Error where the OS reports one, but Linux overcommit may end the process instead; a lower per-primitive corner bound or a streaming weld is a v1.x design change |
| glTF edge cases: a KHR_texture_transform rotation on a normal map is not compensated in tangents; Euler conversion near ±90° pitch; skewed matrices | Warnings; the spec ("texture coordinates associated with the normal texture") and the Khronos sample renderer do the same for the first |
| Box-filtered mips thin out cut-out edges | Alpha-to-coverage for Mask (Rendering §7); a coverage-preserving option is v1.x |
| Cooked bytes differ across environments | Promised identical only within one environment (Arch §14, D94); caches and paks are never shared across platforms |
| A full rescan after every command that writes under `Assets/` (§6) | Mitigated by the (path, size, mtime) memo; a rescan of named paths is an additive later change |
| Cook diagnostics live per process | `GetCookDiagnostics` is empty after a cache hit; persisting them is v1.x |
