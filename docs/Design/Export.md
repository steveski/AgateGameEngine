# Onyx Design: Export and Packaging

Status: Phase 1 design (WP 1.4), 2026-12-01, revised in design revision round 1. Refines `docs/Architecture.md`
(authoritative, cited Arch §x) and `docs/Roadmap.md` Phase 10 and never contradicts them; changes they need go to the
orchestrator for a `docs/Decisions.md` entry (Arch §17.6). Built in Phase 10: 10.0 freezes `OT/Export/**/*.h` (and
writes `ShippedLicenses.cpp` plus a stub `cmake/OnyxPackaging.cmake`), 10.2 player completion and the real
`OnyxPackaging.cmake`, 10.1 the exporter, 10.3 the scripts, `player.run` and packaging tests, 10.4 parity,
determinism and the symbol scan, on the Phase 2 pak writer (Core.md §3.2). Research: `Assets` = AssetsAndBuild (§6),
`Auto` = Automation (§4.1, §5). Siblings: Runtime.md (discovery, flags, `PlayerReport`, exit codes), Automation.md
(jobs, command catalog §8), Assets.md (cooking, `AssetRegistry.json`).

## 0. Decisions

| # | Decision | Rationale |
|---|---|---|
| E1 | An export is a main-thread `Job` (Automation.md §6.1) of bounded units: one file, one product, 16 MiB hashed, one process poll | No threads (Arch D3, §6); the GUI stays live; progress and cancellation at every unit boundary |
| E2 | Everything is built in a staging sibling of `OutputDirectory` and published by rename after the smoke run passed | A failed or cancelled export never damages the previous one |
| E3 | Inputs are snapshotted after the refresh and re-checked after the pak is written; any change fails with `Conflict` | The project-files lock (Automation.md A20) stops editor commands; the re-check catches text editors, git and other tools |
| E4 | The runtime is resolved first; the pak's `Engine/` files come from the runtime's own `Resources/` | Fails fast; SPIR-V and HDRIs belong to the shipped binary; the pak does not depend on the editor's preset |
| E5 | Cooked products are packed as `Cooked/<SHA-256 of the bytes>.<ext>` | Content addressing stores identical products once and needs no cook-key API (refines an Assets.md §9 note) |
| E6 | `Scripts/Package.py` is the only producer of distributable runtimes: it runs the platform checks and writes `RuntimeManifest.json` with file hashes, which the exporter re-hashes | One implementation per check (Python + platform tools); the editor needs no ELF, Mach-O or PE parser |
| E7 | An explicit runtime (param or preference) or an existing bundled one never falls back; only an absent bundle falls back to the dev sibling | Exports are never silently non-Dist (Arch D24) |
| E8 | `ExportManifest.json` sits beside the distributable (`<Name>/` or `<Name>.app`), not inside it | It names the runtime's absolute path; shipped files carry no build-machine paths |
| E9 | `OutputDirectory` is written only if absent or empty, or replaced if it is a previous export and `Overwrite` is set | An `OutputDirectory` that names a home or data directory can never wipe user data |
| E10 | `player.run` reports what the game did as `Outcome` + `ExitCode`; command errors mean the run could not happen | Agents read a failed game's report instead of an opaque error |
| E11 | The smoke run renders one frame with the editor's `--gpu` (`none`: simulation only, warning) and never passes `--tests`; `player.run` passes `--tests` unless `RunTests` is false (Arch D90) | Proves packed SPIR-V and every prewarmed pipeline against the shipped binary; a project's cases that wait longer than 3 frames can never fail an export |
| E12 | The expected license set (the Vendor.json `Player` entries of the platform; no engine entry, since the proprietary engine has no license file, U2) is generated at configure time into OnyxTools by `cmake/OnyxPackaging.cmake`, which is also the only copier of license texts (`Resources/Licenses/`); `GetShippedLicenses()` is declared in `OT/Export/ShippedLicenses.h` (frozen by 10.0, whose `.cpp` only includes the generated `.inc`) | One list per build; a missing text is a non-distributable reason, never silent; no two build rules write one file |
| E13 | macOS bundles are assembled from parts and ad-hoc signed inside-out with `/usr/bin/codesign`; Developer ID signing and notarization stay manual | No Xcode tools at export time (Assets §6.4) |
| E14 | Host-platform export only | Arch §1; cooked bytes are identical only within one environment, and paks are never shared across platforms (Assets.md §11); release runtimes need native toolchains |
| E15 | `Package.py` builds Linux runtimes only with rootless podman whose storage, run directory and image-copy temporary directory lie under `.cache/containers/` and whose configuration comes from `Scripts/Containers/*.conf`; it refuses docker and any other storage; the base image is digest-pinned and apt reads the pinned Ubuntu snapshot (Arch D45, U3) | The hard rules: downloads only under `.cache/`; docker's daemon stores images outside the repository; pinned inputs reproduce |
| E16 | The release gate always checks Dist parity, the symbol scan and the license set against the native `linux-gcc-dist` runtime, and runs the container cases against the container runtime that its own `Package.py` step builds from the tested tree (E15, §17, Arch §16.6); only when that step exits 3 (the container path cannot run: podman unavailable, or the pinned image or snapshot unobtainable) is each container case that then skips recorded as `NotVerified`, with `Package.py`'s reason, in the release `GateRecord`, and `--check-requirements` fails unless the user accepted it; any other nonzero `Package.py` exit (1: a build or check failure), a container case that skips after a successful build and a Dist/Release `StateHash` mismatch always fail the release gate (Arch D46) | The export must behave like the editor; the gate tests the runtime of the tree it records; nothing is skipped silently, and a defect of the release runtime never becomes an item to accept; the user decides what is not verified, and only `--check-requirements` reads that acceptance, so the phase-end order holds (Arch D116) |

## 1. Scope

**Owns:** `project.validate` final rules, the `project.export` pipeline, pak contents, runtime resolution, layouts,
`LICENSES/`, `ExportManifest.json`, the smoke run, `player.run` execution, `Scripts/{Package,CheckGlibc}.py`, packaging
tests. **Uses:** pak format and `PakWriter` (Core.md §3.2), cooking and the registry document (Assets.md §5, §9), player
discovery, flags, report and exit codes (Runtime.md §11), jobs and command schemas (Automation.md §6, §8), the export
dialog (Editor.md `ExportGame`).

| Non-goal (v1) | Rationale |
|---|---|
| Cross-platform export | Arch §1 |
| Pruning assets by reachability | Scripts load by path (Arch §15) |
| Pak compression or encryption, patches, installers, zip or dmg archives | Pak v1 (Assets §6.1); the distributable is a folder or bundle |
| Custom icons, Windows version resources, Linux `.desktop` files | Need resource editors or new pins |
| Developer ID signing, notarization, Authenticode | Manual release steps (Assets §6.3–§6.4) described in `docs/Guides/` (WP 12.4) |

## 2. Pipeline (`project.export`)

Catalog (Automation.md §8): access Execute, mode Edit, long-running, not undoable. Params `OutputDirectory =
"Exports/<Name>"` (project path or absolute), `PlayerRuntime = ""`, `Overwrite = false`, `SaveFirst = false`, `WaitMs =
90000`. Result `{OutputDirectory, Executable, Pak, Manifest, Distributable, Reasons[], FileCount, Warnings[]}` (absolute
paths). `<Name>` is `ProjectSettings.Name` (Scene.md §9 already excludes separators and device names).

| # | Step | Work | Failure (staging removed; previous export untouched) |
|---|---|---|---|
| 1 | Prepare | Command layer: a dirty scene is refused, or saved through the `scene.save` path when `SaveFirst`. `Exporter::Create`: §2.1 rules, stale staging recovered; job started with `LocksProjectFiles()` | `Conflict` (unsaved scene, existing export without `Overwrite`, foreign directory), `InvalidArgument`, `IOError` |
| 2 | ResolveRuntime | §5 | `NotFound`, `InvalidArgument`, `Conflict` |
| 3 | Refresh | `AssetManager::Refresh()` (`asset.refresh` semantics), then the snapshot: size, mtime and digest of `Project.oxproj`, every registered file, its `.meta` and glTF dependencies | `IOError` |
| 4 | Validate | `ValidateProject` (§3), one file per unit; reported diagnostics are logged | First error's `Code`, message and pointer; hint "project.validate lists all N errors" |
| 5 | Collect | Per packable registry entry `AssetManager::ReadRuntimeData` (cooks misses, Arch §9.2); `Engine/` files of the runtime | First import error's code; `IOError` |
| 6 | WritePak | `PakBuilder::Write` → staged pak, reopened and `VerifyAll`ed; then the snapshot re-check (Assets.md §6 racy-clean rule) | `Conflict` "`Assets/X` changed during the export"; `IOError` |
| 7 | Layout | §6.1: copy and rename the executable; macOS bundle, Info.plist, codesign | `IOError` |
| 8 | Licenses | §6.3; a missing text adds a reason | `IOError` |
| 9 | Manifest | SHA-256 of every distributable file, then `ExportManifest.json` (§7) | `IOError` |
| 10 | SmokeRun | Three headless frames of the staged game (§8) | §8 mapping; the player's message verbatim |
| 11 | Publish | Existing `OutputDirectory` → backup, staging → `OutputDirectory`, backup removed; reversed on failure | `IOError` |

- **Job** (Auto §4.1: `WaitMs` 90 s stays under Claude Code's 2-minute backgrounding; progress every second).
  `ExportCommands.cpp` wraps `Exporter` in a `Job` whose `Step` runs one unit and calls `ReportProgress(Done, Total,
  "Collect: Assets/Models/Ship.glb (12/40)")`; `OnCancel` kills the smoke run and removes staging; `job.cancel` ends it
  with `Cancelled`. Units that cannot be split (Refresh with cache misses, one cook, the pak write) run long; transport
  heartbeats keep progress alive meanwhile (Automation.md A12). The command carries `WritesProjectFiles` (it refreshes
  and may save), so a second export gets `Busy` (Automation.md S5).
- **Reads.** Step 5 reads every packed project file through `AssetManager::ReadRuntimeData`, which serves a Font's bytes
  only while their SHA-256 equals the `SourceDigest` of a successful A13 validation in the editor's process (Assets.md
  §6), so an export packs no font that skipped or failed FontImporter's checks, not even one placed under `Assets/`
  outside `asset.import` (docs/Decisions.md, 3.amend-5, Q-c).
- **Writes.** Besides `OutputDirectory` and its two siblings below, an export writes only `.onyx/Export/`, cook-cache
  entries, what `asset.refresh` writes (new `.meta` files) and, with `SaveFirst`, the dirty scene.

### 2.1 Output directory
- Absolute, or a project path (exempt from the path sandbox: Auto §4.1, Automation.md §10.4). Never a symlink, the
  project root or an ancestor of it, inside `Assets/` or `.onyx/`, or overlapping the editor or runtime directory
  (`InvalidArgument`).
- Absent or empty: written. Holding an `ExportManifest.json` whose root `Type` is `ExportManifest`: replaced only with
  `Overwrite: true`, else `Conflict` (hint `Overwrite`). Anything else: `Conflict` "not an Onyx export".
- Staging `<parent>/.<leaf>.onyx-staging`, backup `<parent>/.<leaf>.onyx-old`: dot-prefixed, same volume, so renames are
  atomic. Prepare deletes a stale staging directory; a stale backup is renamed back when `OutputDirectory` is missing (a
  crash between the two renames), else deleted. Directory `Move`/`RemoveAll` use Core's Windows sharing-violation retry;
  a running game that holds files ends in `IOError` "close <Name> first".

## 3. Validation (`project.validate`, final rules)

`ValidateProject` is read-only: it never refreshes, cooks or writes, and the export runs the same code. Result
(Automation.md §8): `{Valid, ErrorCount, WarningCount, Errors[], Warnings[]}`, at most 200 entries each (the counts
count all), entries `{Code, Path, Pointer, Message, Hint}`. Order: V1, V2, V3, then files in path byte order and
document order within a file.

| # | Rule (Error unless marked) | Code | Example pointer or hint |
|---|---|---|---|
| V1 | The live registry equals a read-only rescan (Assets.md §2.2): every file under `Assets/` has a readable, current `.meta`; no case collision or duplicate handle | `NotFound`, `ParseError`, `VersionTooNew`, `Conflict` | hint "run asset.refresh"; never fires in an export (step 3) |
| V2 | `Project.oxproj` reads strictly (Scene.md §9: `Name`, ranges, symmetric layers) | `ParseError`, `InvalidArgument`, `VersionTooNew` | `/Physics/Layers/1/CollidesWith/0` |
| V3 | `StartScene` is set and names a Scene asset | `NotFound`, `InvalidArgument` | `/StartScene`; hint `project.set_settings` |
| V4 | Every `.oxscene` and `.oxprefab` loads strictly with the project's layers and, from Phase 9, the script-field resolver (Scene.md §6.1); unknown `RigidBody.Layer` names fail | the reader's | `/Entities/3/Components/RigidBody/Layer` |
| V5 | Every reflected asset field (`AssetHandle`, `AssetHandle[]`) and, from Phase 9, every script `Asset` field names a registered asset or built-in of the expected type; the reader's unknown-handle warning becomes this error | `NotFound`, `InvalidArgument` | `/Entities/0/Components/MeshRenderer/Mesh` |
| V6 | Every script `Entity` field names an entity of its document; in a prefab, an outside entity is a Warning (Phase 9: needs the script's `Properties`) | `NotFound` | `/Entities/2/Components/Script/Fields/Target` |
| V7 | Every `.oxmat` reads strictly; its slots name Texture assets (wrong color space: Warning, Assets.md §7.1) | the reader's | `/NormalTexture/Texture` |
| V8 | Every `.lua` passes `ScriptEngine::InspectScript` without an Error diagnostic (syntax, top-level error, `Properties`) | `ScriptError` | `Assets/Scripts/Player.lua:12: '=' expected` |
| V9 | No remembered import failure: `AssetManager::GetCookDiagnostics` of a registered source holds no Error (Assets.md A12, §6) | `ParseError` | that diagnostic's pointer |
| V10 | Warnings: reader warnings (first-wins duplicates, undeclared script fields), orphan `.meta`, non-ASCII paths (Assets.md §11), `Other` files (never packed), a start scene without a `Primary` camera, an empty `Publishing.BundleIdentifier` or one starting with `com.example.` (Arch D66) | — | `/Publishing/BundleIdentifier` |

## 4. Pak contents

Format: Assets §6.1 and Core.md §3.2 (64-byte header, TOC last, 16-byte alignment, CRC-32 per entry, no timestamps).
`PakWriter` orders the TOC and the data by path bytes, so insertion order never matters; the rows are in that order.

| Pak path | Content | Source |
|---|---|---|
| `AssetRegistry.json` | Assets.md §9 document: one entry per packed asset and sub-asset (built-ins excluded: the player registers them); `Data` names the paths below | Registry after step 3 |
| `Assets/<path>` | Scene, Prefab, authored Material, Script, AudioClip and Font files, byte for byte | Project files |
| `Cooked/<sha256>.<ext>` | Products of Texture (`.oxtex`), Environment (`.oxenv`), Model (`.oxmodel`) and AudioClip (`.oxclip` clip info, Arch D59) sources and their Mesh (`.oxmesh`), Material (`.oxmat`) and Texture sub-assets; identical bytes share one entry | Cook cache via `ReadRuntimeData` |
| `Engine/Shaders/Onyx/**` | SPIR-V of the `Onyx` root only, never `OnyxEditor/` or `OnyxTest/` (RHI.md §13) | `<runtime>/Resources/Shaders/Onyx/` |
| `Engine/Environments/*.oxenv`, `Engine/Fonts/*.ttf` | Built-in environments (2 × 16 MiB) and fonts (Assets.md §8) | `<runtime>/Resources/` |
| `Project.oxproj` | `ProjectSettingsSerializer::Serialize` of the settings read in V2 at the current version: the whole `ProjectSettings`, of which the player reads the fields Runtime.md §11.3 lists | Step 4 |

Never packed: `.meta` files, import sources (`.gltf .glb .bin .png .jpg .hdr …`), `Other` files, anything outside
`Assets/` except `Project.oxproj`, license texts (they ship as `LICENSES/`), `Resources/{Licenses,Templates}/`. The
player mounts `Assets/` and `Engine/` from the pak and reads the rest through `PakSource` (Runtime.md §11.2).

## 5. Runtime resolution and distributability (Arch §15, D24)

| Order | Candidate | Invalid or incompatible |
|---|---|---|
| 1 | `PlayerRuntime` param: a runtime directory, or the `OnyxPlayer[.exe]` inside one | Error, no fallback |
| 2 | `EditorPreferences.PlayerRuntime` (GUI only; headless never reads user config, Arch §8.1) | Error, no fallback |
| 3 | `<editorDir>/Runtimes/<Platform>/` (`Linux`, `Windows`, `macOS`) when it exists | Error, hint "re-run Scripts/Package.py" |
| 4 | Dev sibling: `<editorDir>` itself (its player and `Resources/`) | Warning "development player: not distributable" |
| — | No candidate | `NotFound`, hint "build OnyxPlayer or run Scripts/Package.py" |

- `<editorDir>` holds the editor executable (a plain executable on every OS, also macOS, Arch §3.1). **Shape**
  (`InvalidArgument` otherwise): `OnyxPlayer` or `OnyxPlayer.exe`, a plain executable on every OS (Arch D84), with
  `libMoltenVK.dylib` beside it on macOS; `Resources/{Shaders/Onyx, Environments, Fonts, Licenses}/`; on macOS also
  `Resources/Templates/Info.plist.in`. Only the exporter and `Package.py` assemble `.app` bundles.
- **Compatibility:** `<player> --version --json` (Runtime.md §11.4; 10 s timeout, exit 0, strict read into
  `PlayerVersionInfo`, §9) must report the host `Platform` and the editor's `EngineVersion`, `BuildID` and whole
  `FormatVersions` map (both sides call Core's `GetBuildInfo()` and Runtime's `GetRuntimeFormatVersions()`, compiled
  once into `Onyx`). A difference refuses with `Conflict` naming the key; `BuildID` `unknown` on both sides passes with
  a warning. The probe reads `Environment {Architecture, Compiler, MathLibrary, Platform}` (Arch D94) and never compares
  it: a runtime of another toolchain, such as the container's GCC 13 Dist runtime, must stay resolvable, and the
  like-with-like question belongs to `player.run`'s `HashComparable`, which compares the report's `Environment` (§8,
  Arch D111).
- **Distributable** iff all hold; each failure appends one `Reasons[]` entry: (1) not the dev sibling; (2)
  `Configuration` is `Dist`; (3) `RuntimeManifest.json` reads strictly, its `Version` equals the probe's, every
  `Checks[].Passed`, and its `Files[]` list equals the runtime's files with matching SHA-256; (4) every expected license
  text (E12) exists and is non-empty in `Resources/Licenses/`.

```json
{ "BuildID": "6b1d2c0e9f3a", "Configuration": "Dist", "EngineVersion": "0.10.0",
  "Environment": { "Architecture": "x86-64", "Compiler": "GCC 13", "MathLibrary": "glibc 2.44", "Platform": "Linux" },
  "FormatVersions": { "AssetRegistry": 1, "InputScript": 1, "Material": 1, "Mesh": 1, "Model": 1, "Pak": 1, "…": 1 },
  "Platform": "Linux" }
```
`RuntimeManifest.json` (written by Package.py with sorted keys, read strictly): `{Checks[{Detail, Name, Passed}],
Compiler, Files[{Path, SHA256, Size}] (every runtime file but itself), FormatVersion: 1, Type: "RuntimeManifest",
Version: <the object above>}`; its `Version` is the `--version --json` output at packaging time, and "equals the
probe's" compares every key but `Environment.MathLibrary`, which on Linux and macOS names the machine the probe runs on
rather than the runtime (Arch §14), so a host libc or OS update never makes a packaged runtime look stale.

## 6. Layouts and licenses

### 6.1 Per platform (Assets §6.2–§6.4; discovery in Runtime.md §11.2)

| Platform | Under `OutputDirectory` (plus `ExportManifest.json`) | Exporter actions; guarantees of the build (`cmake/OnyxPackaging.cmake`, 10.2) |
|---|---|---|
| Linux | `<Name>/{<Name>, <Name>.oxpak, LICENSES/}` | Copy `OnyxPlayer` → `<Name>` with mode 0755. No RPATH; `NEEDED` only libc, libm, libstdc++, libgcc_s, ld-linux; Vulkan, X11/Wayland and audio libraries are dlopened (measured, Assets §6.2) |
| Windows | `<Name>/{<Name>.exe, <Name>.oxpak, LICENSES/}` | Copy only. Built with `WIN32_EXECUTABLE`, `/ENTRY:mainCRTStartup`, static CRT (Arch D20) and the embedded shared manifest `cmake/Windows/Onyx.manifest` (Arch §3.1; UTF-8 `activeCodePage`, `longPathAware`, Windows 10/11 `supportedOS`); `vulkan-1.dll` is never shipped (Assets §6.3) |
| macOS | `<Name>.app/Contents/{Info.plist, MacOS/<Name>, Frameworks/libMoltenVK.dylib, Resources/{Game.oxpak, LICENSES/}, _CodeSignature/}` | Assemble the bundle from the runtime's parts (Arch D84): the plain universal `OnyxPlayer` → `MacOS/<Name>` and the `libMoltenVK.dylib` beside it → `Frameworks/`, copied unchanged (its install name is already `@rpath/libMoltenVK.dylib` in both slices, verified in the pinned archive, and the player opens it by absolute path anyway, RHI.md §2; no `install_name_tool`, which a plain macOS lacks, E13, Arch D100); write Info.plist (§6.2); `codesign --force --sign -` on the dylib, then the bundle |

The macOS pak name is the literal `Game.oxpak` that Runtime.md §11.2 discovers; elsewhere `<exeDir>/<ExeStem>.oxpak`.

### 6.2 Info.plist
`OnyxPlayer/Platform/MacOS/Info.plist.in` (copied by `cmake/OnyxPackaging.cmake` to `Resources/Templates/`) serves
exports only, since no dev executable is a bundle (Arch D84); its only tokens are `@OX_BUNDLE_EXECUTABLE@`,
`@OX_BUNDLE_IDENTIFIER@`, `@OX_BUNDLE_NAME@`, `@OX_BUNDLE_VERSION@` and `@OX_BUNDLE_BUILD@`; fixed keys:
`CFBundlePackageType APPL`, `CFBundleInfoDictionaryVersion 6.0`,
`LSMinimumSystemVersion 12.0`, `NSHighResolutionCapable true`. The exporter substitutes the XML-escaped `<Name>` and,
from `ProjectSettings.Publishing` (Arch D66, Scene.md §9), `BundleIdentifier` (empty: `com.example.<Name>`, characters
outside `[A-Za-z0-9-]` → `-`, with the `project.validate` V10 warning to set the real identifier before signing for
distribution), `Version` (`CFBundleShortVersionString`) and `Build` (`CFBundleVersion`). It fails with `Internal` if
any `@OX_` token remains.

### 6.3 `LICENSES/`

| File | Source | Included when |
|---|---|---|
| `<Name>.txt` | `Vendor/<Name>/LICENSE`, written by Vendor.py from the entry's `License` (one kept file, an `Extract` range, an inline `Text`, or a `Files` list of whole kept files and `Extract` ranges joined in order under a header line each, as for FontLicenses, VulkanHeaders, NVRHI, Spdlog, GLFW and Cereal; Deps §7.1) | `Distribution` is `Player` and the platform is in `Platforms` |

`LICENSES/` holds third-party texts only: the engine is proprietary (all rights reserved) and has no license file (U2).
v1 set: GLFW (`LICENSE.md`, then the MIT notices of the nine Wayland protocol files `deps/wayland/*.xml`, whose
`wayland-scanner` code Linux runtimes built with `OX_GLFW_WAYLAND` compile in; the one text serves every platform),
NVRHI, VulkanHeaders, GLM, Miniaudio, Lua, Sol2, JoltPhysics, EnTT, Spdlog (with the bundled fmt's license, D-b),
NlohmannJson, Stb, FontLicenses (Roboto: the Apache-2.0 text from the pinned Vulkan-Headers `LICENSES/Apache-2.0.txt`;
Cousine: `OFL.txt` from `github.com/google/fonts`), PolyHaven (the CC0 notice for both HDRIs; the downloads carry no
license file, so `Vendor.json` holds the notice inline as `License.Text` and `Vendor.py` writes it to
`Vendor/PolyHaven/LICENSE`, Dependencies §7.1) and, on macOS, MoltenVK and Cereal (the BSD-3-Clause notice of the
cereal code in `libMoltenVK.dylib`, which MoltenVK's own `LICENSE` lacks).
`cmake/OnyxPackaging.cmake` (WP 10.2; a stub from 10.0 generates an empty list until then) is the only build rule that
copies license texts (`OnyxResources` copies SPIR-V, environments and fonts only, Assets.md §8): it reads `Vendor.json`
with `string(JSON)`, copies the texts of the platform's `Player` entries into `<bin>/Resources/Licenses/<Name>.txt` and
generates `<build>/Generated/ShippedLicenses.inc` (D25), which `OT/Export/ShippedLicenses.cpp` includes to define
`GetShippedLicenses()`. The exporter copies exactly that list from the runtime; a missing text is a reason, an extra
one a warning.

## 7. `ExportManifest.json`

Reflected document (`Type` `ExportManifest`, `FormatVersion` 1, `schema.get` format), canonical writer, strict reader
with migrations (Arch §8.2). `Files` lists every file of the distributable (manifest excluded) in path byte order,
relative to `OutputDirectory`; `Reasons` is empty iff `Distributable`; there are no timestamps. Compacted example:

```json
{ "BuildID": "6b1d2c0e9f3a", "Distributable": false, "EngineVersion": "0.10.0", "Executable": "Trifall/Trifall",
  "GameBuild": 1, "GameVersion": "1.0.0",
  "Files": [ { "Path": "Trifall/LICENSES/EnTT.txt", "SHA256": "5e2c…", "Size": 1083 },
    { "Path": "Trifall/Trifall", "SHA256": "a91f…", "Size": 14680064 },
    { "Path": "Trifall/Trifall.oxpak", "SHA256": "0c7d…", "Size": 41943296 } ],
  "FormatVersion": 1, "Name": "Trifall", "PakSHA256": "0c7d…", "Platform": "Linux",
  "Reasons": [ "development player /work/onyx/build/linux-clang-debug/bin (Configuration Debug)" ],
  "Runtime": { "Configuration": "Debug", "IsDist": false, "Path": "/work/onyx/build/linux-clang-debug/bin",
    "Source": "DevSibling" },
  "Type": "ExportManifest" }
```
`VerifyExport(outputDirectory)` re-hashes in 16 MiB units and fails with `Conflict` naming the first changed, missing or
unlisted file.

## 8. Smoke run and `player.run`

**Smoke run** (step 10): `<staged executable> --headless --frames 3 --seed 1 --checkpoint-interval 0 --report
.onyx/Export/Smoke/Report.json --gpu <editor's> [--screenshot 3:.onyx/Export/Smoke/Frame3.png]` (absolute paths; no
screenshot with `--gpu none`), plus `--validation` when the editor validates and the runtime is not Dist (Dist rejects
it, Runtime.md §11.4); never `--tests` (E11: the project's `Test.Case`s register nothing, so a case waiting more than
3 frames cannot fail it); timeout 120 s; it must end `Passed`.

**`player.run`** (Automation.md §8; long-running): params `Directory` (an export's `OutputDirectory`, project path or
absolute), `Frames` (required, 1–1,000,000), `Seed` (required), `FixedTimestep = 0`, `ViewportWidth = 0`,
`ViewportHeight = 0` (0 = the game's `ProjectSettings.Window`, Arch D50), `InputFile = ""` (project path),
`ScreenshotFrames[]` (≤ 16; `N` = after N frames, Arch D51), `CheckpointInterval = 60` (0–1,000,000), `RunTests = true`
(`--tests`), `GPU = "auto"`, `TimeoutMs = 600000`, `WaitMs = 90000`. It reads `ExportManifest.json` (`NotFound` without
one; another `Platform` → `Unsupported`), runs the manifest's `Executable` with `--headless --frames --seed [--fixed-dt]
[--width --height] [--input] [--screenshot N:<scratch>/Frame<N>.png]… --checkpoint-interval <CheckpointInterval>
--report <scratch>/Report.json --gpu [--tests]`, plus `--validation` by the smoke-run rule, and never `--project`, so
the shipped discovery path is exercised; scratch is `.onyx/PlayerRuns/<JobID>/`. Result `{Outcome, ExitCode, Report
(PlayerReport, Runtime.md §11.5, read strictly), HashComparable, StderrTail[≤ 50 lines]}`; `HashComparable` is true when
`Report.Environment` equals the editor's own environment (Arch D94, D111), so the report's hashes must equal
`play.step`'s for the same seed, input, viewport and frames; a runtime built by another toolchain (the container's GCC
13 Dist runtime against a Clang editor) gives false, and its equality is the release gate's Dist parity (Arch §14). The
report and exit code are authoritative; stderr is diagnostic only (Auto §5).

| Child process end | `Outcome` | `player.run` | Smoke run → export error |
|---|---|---|---|
| Exit 0 | `Passed` | Success | Continue |
| Exit 1, or a game's `Application.Quit(n)` code | `Failed` | Success | `ScriptError` (validation already passed, so runtime script faults remain) with the first report error |
| Exit 3 | `StartupFailed` | Success | `GPUError` (data was validated and the pak verified, so the device remains) |
| Exit 2 | — | `Internal` with the stderr tail | `Internal` |
| Signal or Windows exception status (≥ `0xC0000000`) | `Crashed` | Success, `ExitCode` = signal or status | `Internal` |
| `TimeoutMs` elapsed (process tree killed) | `TimedOut` | Success | `Internal` |
| No valid report after any exit but 2 (Runtime.md writes one) | — | `Internal` naming the report path | `Internal` |
| `job.cancel` / spawn failure | — | `Cancelled` / `IOError` | `Cancelled` / `IOError` |

## 9. Interfaces (`OnyxTools/Source/OnyxTools/Export/`, frozen by WP 10.0)

`ExportOptions`, `ExportResult`, `ExportValidationReport` (+ `ValidationDiagnostic`), `ExportManifest`,
`PlayerRunOptions` and `PlayerRunResult` are reflected structs with exactly the §2, §3, §7 and §8 fields (D4: one
`TypeInfo` gives schema, validation and JSON). `ValidateProject`, `ValidationContext`, `ExportValidationReport` and
`ValidationDiagnostic` live in `OT/Export/ProjectValidator.h`, frozen early by WP 4.0 because `project.validate` exists
from Phase 4: WP 4.4 implements V1–V3, V4 without script-field typing, V5 for reflected component fields and V7; WP 9.4
adds V8 and the script parts of V4–V6 (script-field typing, script `Asset` and `Entity` fields), which need a script's
`Properties`; WP 10.1 completes V9–V10 (Roadmap transfers of `OT/Export/ProjectValidator*.cpp`).
`ValidationContext::Scripts` is null before Phase 9 and is the project's `ScriptEngine` afterwards (Arch D55, wired by
WP 9.4, Arch D103). `GetShippedLicenses()` lives in `OT/Export/ShippedLicenses.h` (E12).

```cpp
namespace Onyx {

	enum class RunState : uint8_t { Running = 0, Succeeded, Failed, Cancelled };
	enum class RuntimeSource : uint8_t { Parameter = 0, Preference, Bundled, DevSibling };
	enum class PlayerOutcome : uint8_t { Passed = 0, Failed, StartupFailed, Crashed, TimedOut };

	// Lent by the editor for one job; non-owning, valid until the job ends (jobs end before a project closes, §15).
	struct ExportContext
	{
		std::string ProjectDirectory;    // Absolute
		std::string EditorDirectory;     // Absolute <editorDir> (§5)
		std::string PreferredRuntime;    // EditorPreferences::PlayerRuntime; empty when headless
		AssetManager* Assets = nullptr;  // The editor's: ProjectDirectorySource with the cook function
		ScriptEngine* Scripts = nullptr; // Metadata state for InspectScript
		std::string GPU = "auto";        // The editor's --gpu, forwarded to the smoke run
		bool Validation = false;         // Forwarded as --validation to non-Dist runtimes
	};

	// ProjectValidator.h: {ProjectDirectory (absolute), Assets, Scripts (null before Phase 9)}; ExportContext holds one.
	struct ValidationContext
	{
		std::string ProjectDirectory;
		AssetManager* Assets = nullptr;
		ScriptEngine* Scripts = nullptr;
	};

	// §3. Read-only (never refreshes, cooks or writes). Main thread.
	ExportValidationReport ValidateProject(const ValidationContext& context);

	// One export (§2). Main thread only; destruction cancels, kills the smoke run and removes staging.
	class Exporter
	{
	public:
		// Checks options and §2.1 synchronously: InvalidArgument, PathOutsideProject, Conflict, IOError.
		static Result<Scope<Exporter>> Create(const ExportContext& context, const ExportOptions& options);
		~Exporter();

		// Exactly one unit (E1); Running until finished. maxWait bounds only a smoke-run poll (PlayerRunner::Step).
		RunState Step(std::chrono::milliseconds maxWait = {});
		void Cancel();                 // Idempotent; the next Step cleans up and returns Cancelled
		uint64_t GetDone() const;      // Progress within the current step; GetTotal() is 0 when unknown
		uint64_t GetTotal() const;
		const std::string& GetProgressMessage() const;
		const Result<ExportResult>& GetResult() const; // Asserts that Step returned a final state
	};

	struct PlayerVersionInfo // `--version --json`, Runtime.md §11.4 plus FormatVersions; read strictly (Arch D14)
	{
		struct EnvironmentInfo // Arch D94: {Platform, Architecture, Compiler, MathLibrary}
		{
			std::string Architecture, Compiler, MathLibrary, Platform;
		};
		std::string BuildID;
		std::string Configuration; // Debug, Release, RelWithDebInfo or Dist
		std::string EngineVersion;
		EnvironmentInfo Environment; // Read, never compared: another toolchain's runtime stays resolvable (§5, D111)
		std::map<std::string, uint32_t> FormatVersions;
		std::string Platform;        // Linux, Windows or macOS
	};
	using VersionProbe = std::function<Result<PlayerVersionInfo>(const std::string& executable)>;

	struct ResolvedRuntime
	{
		RuntimeSource Source = RuntimeSource::DevSibling;
		std::string Directory;            // Absolute
		std::string Executable;           // Absolute
		PlayerVersionInfo Version;
		std::vector<std::string> Reasons; // Empty = distributable (§5)
		std::vector<std::string> Warnings;
	};

	// §5. Main thread. Never falls back past an explicit or an existing bundled runtime.
	class RuntimeResolver
	{
	public:
		explicit RuntimeResolver(VersionProbe probe = {}); // Empty: spawn `--version --json` with a 10 s timeout
		// NotFound (no candidate), InvalidArgument (an explicit choice is not a runtime), Conflict (incompatible).
		Result<ResolvedRuntime> Resolve(std::string_view parameter, const ExportContext& context) const;
	private:
		VersionProbe m_Probe;
	};

	// The pak's (path, bytes) set for PakWriter (Core.md §3.2); holds every byte until Write. Main thread.
	class PakBuilder
	{
	public:
		Result<void> SetProjectSettings(const ProjectSettings& settings);        // Project.oxproj, canonical
		Result<void> AddAsset(const AssetMetadata& metadata, Buffer runtimeData); // Assets/<path> or Cooked/<sha>.<ext>
		Result<void> AddEngineResources(std::string_view runtimeResources);       // Shaders/Onyx, Environments, Fonts
		Result<void> Write(std::string_view path) const; // Adds AssetRegistry.json; atomic; reopened and VerifyAll'd
	};

	struct ExportLayout // §6.1, relative to OutputDirectory
	{
		std::string Root, Executable, Pak, Licenses;
	};
	// Pure, so all three platforms are unit-tested on Linux; platform names as in Vendor.json.
	ExportLayout PlanExportLayout(std::string_view platform, std::string_view name);

	struct PlayerLaunch
	{
		std::string Executable;             // Absolute; no PATH search (Core.md §3.3)
		std::vector<std::string> Arguments; // §8
		std::string ScratchDirectory;       // Working directory; receives Report.json and screenshots
		uint32_t TimeoutMs = 0;             // 0 = none
	};

	// One player process (smoke run, player.run, the RuntimeResolver probe). Pumped from Step, no threads (Core.md
	// C18); main thread; destruction kills the process tree.
	class PlayerRunner
	{
	public:
		static Result<Scope<PlayerRunner>> Start(const PlayerLaunch& launch); // IOError if the spawn fails
		// One Process::Pump(maxWait): 0 in the GUI; up to 10 ms when a headless loop has nothing else to run.
		RunState Step(std::chrono::milliseconds maxWait);
		void Cancel();
		const Result<PlayerRunResult>& GetResult() const;  // §8 mapping; asserts a final state
	};

}
```

## 10. Scripts (Python ≥ 3.12, stdlib only, Arch §3.5)

| `Scripts/Package.py` | Contract |
|---|---|
| CLI | `python3 Scripts/Package.py [--platform linux\|windows\|macos] [--container auto\|podman\|none] [--install-to DIR]… [--no-install] [--jobs N] [--print-containerfile] [--check-storage]`; a platform other than the host exits 2 (E14), and so does `--no-install` with `--install-to`; there is no docker option (E15) |
| Linux build (podman, E15) | Rootless podman only, and only when `Scripts/ToolVersions.json` says `Containers.Status: Approved` (U3). Every invocation passes `--root <repo>/.cache/containers/storage --runroot <repo>/.cache/containers/run` and runs with `TMPDIR=<repo>/.cache/containers/tmp` and `CONTAINERS_CONF`, `CONTAINERS_STORAGE_CONF`, `CONTAINERS_REGISTRIES_CONF` set to `Scripts/Containers/{containers,storage,registries}.conf`, so no user or system configuration applies and the registries file allows only fully qualified `docker.io` names. Before anything else it runs `podman info --format json` with the same flags and environment and refuses unless the store is rootless (else exit 3) and `store.graphRoot`, `store.runRoot` and the image-copy temporary directory lie under `.cache/containers/` (else exit 1); `--check-storage` runs only this check. Image `onyx-runtime-build:<12 hex of SHA-256(Containerfile)>` from an inline Containerfile: `FROM docker.io/library/ubuntu:24.04@sha256:<Containers.BaseImage digest>`; apt sources point at `snapshot.ubuntu.com` at the `Containers.UbuntuSnapshot` timestamp (signatures checked by the image's own keyring), then `g++ cmake ninja-build pkg-config xorg-dev libwayland-dev libxkbcommon-dev` (GLFW `docs/compile.md:55-60`; miniaudio needs none, `miniaudio.h:505`); network only while that image builds. Then `cmake --preset linux-gcc-dist -B /build -DOX_BUILD_ID=<host git ID> -DOX_GLFW_WAYLAND=ON` and `cmake --build /build` under `--network=none`, repo read-only at `/src`, `build/package-linux` at `/build`, `--security-opt label=disable`, `--userns=keep-id`, `HOME=/tmp` (inside the container). GCC 13 there also proves the minimum compiler (Deps §8). WP 10.3 records the digest and the snapshot timestamp in `ToolVersions.json` and reports them for the orchestrator's Dependencies §8 and `Decisions.md` entries in the `10.gate` commit (Roadmap 10.3) |
| `--container none` | Builds natively; meant for CI's `ubuntu:24.04` container job (Arch §16.7). On a newer host the glibc check fails and nothing is installed: Arch D46's native Dist runtime is the `linux-gcc-dist` build itself, used as `PlayerRuntime` |
| Windows, macOS build | `windows-msvc-dist` (VS 2022 developer environment) or `macos-dist` natively into `build/package-<platform>`, with `-DOX_BUILD_ID` |
| Checks → `Checks[]` | Linux: `CheckGlibc.py`. Windows: `dumpbin /headers` (subsystem Windows GUI), `dumpbin /dependents` (no `VCRUNTIME*`, `MSVCP*`, `api-ms-win-crt-*`, `vulkan-1.dll`), `mt.exe` extracts the manifest (UTF-8 code page, `longPathAware`). macOS: `lipo -archs` (arm64 x86_64) on `OnyxPlayer` and `libMoltenVK.dylib`, `otool -l` (`minos 12.0`), `otool -D` equal to `@rpath/libMoltenVK.dylib` (so a future pin with another install name fails loudly instead of needing a tool at export time, Arch D100), `codesign --verify --strict` of a bundle assembled from the runtime as an export does. All: `--version --json` reports Dist, the host and the host's build ID |
| Output | `build/Runtimes/<Platform>/` (§5 shape + `RuntimeManifest.json`), staged and renamed into place, then installed the same way into each `--install-to` (default: every `build/*/bin/` holding `OnyxEditor[.exe]`, printed; none with `--no-install`, the release gate's form, so no editor directory keeps a runtime whose `BuildID` a later build refuses, §5, §17) |
| Exit | 0 installed; 1 build or check failed (nothing installed), including the repository's own container setup: `Containers.Status` not `Approved`, or container storage outside `.cache/containers/` (`Package.py`'s flags and `Scripts/Containers/*.conf` decide it); 2 usage; 3 environment, with a message naming the cause: no rootless podman, the pinned base image or Ubuntu snapshot unobtainable (a failed pull of the digest or a failed apt fetch from the snapshot, such as without network for the first image build), no MSVC environment or Xcode tools; on Linux, exit 3 thus means only that the container path cannot run (E16) |

| `Scripts/CheckGlibc.py` | Contract |
|---|---|
| CLI | `python3 Scripts/CheckGlibc.py [--max-glibc 2.39] [--allow-needed SONAME]… [--json] FILE…` |
| Reads | ELF64 little-endian x86-64 through what the dynamic loader reads: `PT_INTERP`, `PT_DYNAMIC`, `PT_LOAD` (address → offset) and the `DT_NEEDED`, `DT_STRTAB`, `DT_STRSZ`, `DT_VERNEED`, `DT_VERNEEDNUM`, `DT_RPATH`, `DT_RUNPATH` tags, so stripped section headers do not matter; every offset bounds-checked |
| Checks | `GlibcCeiling`: highest `GLIBC_x.y[.z]` version need ≤ max (Tumbleweed builds need 2.44, Assets §6.2) and no `GLIBC_PRIVATE`; `Needed` ⊆ {`libc.so.6`, `libm.so.6`, `libstdc++.so.6`, `libgcc_s.so.1`, `ld-linux-x86-64.so.2`} plus `--allow-needed`; `NoRpath`; `Interpreter` = `/lib64/ld-linux-x86-64.so.2` |
| Output, exit | One line per check, or `--json` `{Files[{Path, Passed, HighestGlibc, Needed[], Checks[{Name, Passed, Detail}]}]}`; exit 0 all pass, 1 a check failed or a file is unreadable or not ELF64 x86-64, 2 usage |
| Module | Its `ELFFile` (dynamic view, plus `.symtab`/`.dynsym` names) is the only Python ELF reader; the symbol scan imports it |

## 11. Determinism and parity

- **Byte-identical exports.** Same project bytes, cooked products (deterministic cooks, Arch §9.2), runtime files and
  params give identical output: the pak (sorted, content-addressed, no timestamps), copied binaries and licenses,
  Info.plist and `ExportManifest.json` (canonical; paths relative to `OutputDirectory`; the runtime path is per
  machine). Ad-hoc signatures carry no timestamp (macOS CI checks it, §14). File times never enter any byte.
- **Parity procedure** (`ExportParity`, Arch §14, §16.4; the one procedure that Testing.md §5.3 and Runtime.md §15
  reference): copy `Tests/FeatureTest/` into `TestOutput/`; headless editor `--gpu cpu`; `project.export`; `play.start
  {Seed: 1234, Paused: true, ViewportWidth: 640, ViewportHeight: 360}`; 30 × `play.step {Frames: 100}`, the first with
  `InputFile: "Inputs/FeatureTest.oxinput"` and no later one (Arch D52), the last with `ScreenshotFrames: [100]` (after
  frame 2,999, where the game's quit ends the call with `StopReason: Quit`), recording each `StateHash`; `player.run
  {Frames: 3000, Seed: 1234, ViewportWidth: 640, ViewportHeight: 360, InputFile, CheckpointInterval: 100,
  ScreenshotFrames: [3000], RunTests: true}` (the same frames, Arch D51; the editor run has `RunTests` on too). Every
  `Report.Checkpoints` hash (frames 100, 200, …, 3,000, the Feature Test's checkpoint convention, Testing.md §5.3) and
  the final `StateHash` must equal the editor's, with `Outcome` `Passed`, exit code 0 (the game's `Quit(0)`) and the
  screenshot equal to `System/Feature/Final` where Arch §16.3 and D94 (Testing.md T25) allow the comparison, else
  recorded as `GoldenNotCompared`. The dev runtime is the same build as the editor; the release gate repeats the
  procedure with the native `linux-gcc-dist` runtime and the container runtime against the gate's Release editor
  (Arch §14, E16), comparing checkpoints and the final hash only, never the screenshot: the image is already
  proven by the `feature` and `export` cases, and the `release-linux` CI job repeats this procedure in an `ubuntu:24.04`
  container whose Mesa is Ubuntu's, not the golden's (at the dev-box gate both Dist runtimes render with the host's
  Mesa); a hash mismatch blocks the gate.

## 12. Threading, errors, invariants

- **Threading.** Main thread only (Arch §6): validation, cooking, pak, copies, hashing, codesign and child processes,
  all advanced by `Step`; child pipes drain in `Process::Pump` (Core.md C12). No new thread. Commands from other clients
  run between units; the lock (Automation.md S5) and E3 keep them from corrupting an export.
- **Errors.** Data and environment problems return `Result` errors naming the step, file and pointer (Arch §7); nothing
  asserts on project data; a child's exit code is data (Core.md §3.3). Failures and cancellation leave the previous
  export byte-identical and log one error line.

1. A published `OutputDirectory` is complete, smoke-tested and verifies against its manifest.
2. The pak holds exactly the validated snapshot (E3) and only runtime formats: no import source, `.meta` or editor
   shader (Arch D6).
3. `Distributable` is true iff the four §5 conditions hold; otherwise `Reasons` says why.
4. Same inputs, same bytes (§11). Nothing is written outside the §2 list.
5. The distributable holds no absolute path or timestamp of the build machine (E8).
6. The exported player contains no editor or tool code (symbol scan, Arch D2).

## 13. Exposure

| Surface | Contract |
|---|---|
| Automation, MCP | `project.validate`, `project.export`, `player.run` (Automation.md §8; MCP `project_validate`, `project_export`, `player_run` with `job_wait`/`job_cancel`); the command-coverage gate counts them through §15's tests |
| CLI | `OnyxEditor call project.export '{"OutputDirectory":"Exports/Game"}'`; `run` scenarios wait for jobs; `python3 Scripts/Package.py`, `CheckGlibc.py` |
| GUI | File > Export Game (Editor.md `ExportGame`: `WaitMs 0`, progress modal, Cancel → `job.cancel`, the `PlayerRuntime` preference as the param); Project > Validate lists diagnostics with jump-to-file |
| Lua | None: scripts cannot export or start processes (Arch §11.1) |
| Agents | `docs.get Workflow` and skill `onyx-make-game` end with `project.export` → `job.wait` → `player.run` using the play-test input, comparing `StateHash` with `play.step` |

## 14. Platform notes and CI

| Platform | Notes |
|---|---|
| Linux | Mode 0755 through `FilePermissions::Executable` (Core.md §3.1); distributable runtimes only from the Ubuntu 24.04 build; Wayland compiled in (`OX_GLFW_WAYLAND=ON`, Arch §3.2) but used only without `DISPLAY`, X11 (XWayland) otherwise (Arch D80) |
| Windows | A running game or a scanner may hold files: Core's retry, then `IOError`; long output paths rely on the editor's long-path APIs and the player's `longPathAware` manifest |
| macOS | Exports run only on macOS; `/usr/bin/codesign` ships with every macOS (no Xcode); Gatekeeper blocks ad-hoc bundles on other Macs until Developer ID signing and notarization (manual, with the real `CFBundleIdentifier`) |
| CI (Arch §16.7, D117) | `release-linux` (GitHub's `ubuntu:24.04` container, not the dev box): Command steps that configure and build `linux-gcc-dist`, run its `OnyxPlayer --version --json` and `Package.py --platform linux --container none --no-install`, then export with `PlayerRuntime` and label `packaging` except `Packaging.Storage: *` (that case checks the dev box's rootless podman storage, and the container has no podman; the step's `Exclude`, Testing.md §10.1). `windows`, `macos`: build plus `unit editor`, which run the platform-independent layout, Info.plist, manifest, resolver and validator tests, then, as Command steps of the debug preset, `Package.py` natively and a `--gpu none` export smoke of a minimal project (`OnyxEditor run --gpu none --commands Tests/Packaging/ExportSmoke.jsonl`, the scenario WP 10.3 adds), proving bundle assembly, codesign, the manifest and the platform checks there; these steps join the jobs when WP 10.3 merges, through their `From` entries in `Scripts/Ci/Jobs.json` (Arch D108, Testing.md §12) |

## 15. Interfaces used from other designs (reconciled by the WP 1.5 review)

| Design | Provides |
|---|---|
| Runtime.md | `--version --json` with `FormatVersions` and `Environment` (§11.4); verification flags and `--gpu none`; a report on every exit but 2; never writes into its own directory |
| Automation.md | `Job` units (the pak write is one unit) and heartbeats; the project-files lock, with `project.export` flagged `WritesProjectFiles`; jobs cancelled before `project.open`/`create` replace the project and at exit; a child-process unit may block ≤ 10 ms when nothing else runs; catalog fields `SaveFirst`, `Reasons[]`, `Outcome`, `Code`; `/usr/bin/codesign` (§10.4 there) |
| Assets.md | `Refresh`, `ReadRuntimeData` cooking misses, read-only rescan, remembered import failures (`AssetManager::GetCookDiagnostics`), the §9 document (entries keyed `AssetType`, `Data` = `Cooked/<SHA-256>.<ext>`) |
| Core.md | `FilePermissions::Executable`; directory `Move` and `RemoveAll` with the Windows retry; `Process`; streaming `SHA256`; `GetBuildInfo()` (`Core/BuildInfo.h`) |
| Build (Arch D40; Roadmap 10.0, 10.2) | The build-time build ID with the `OX_BUILD_ID` override (`cmake/OnyxBuildId.cmake`, WP 2.0); `GetRuntimeFormatVersions()` (`O/Runtime/FormatVersions.h`, WP 10.0); `Resources/Licenses/`, `ShippedLicenses.inc` and `Resources/Templates/Info.plist.in` (`cmake/OnyxPackaging.cmake`'s `ox_add_player_packaging`, WP 10.2); `libMoltenVK.dylib` and `MoltenVK_icd.json` beside every macOS dev executable, the player included (`ox_copy_moltenvk`, WP 5.0 stub, 5.2; Arch D84, D100) |

## 16. Risks and open items

| Risk | Mitigation or resolution |
|---|---|
| Unsplittable units (Refresh with misses, one large cook, the pak write) freeze the GUI for seconds | As `asset.refresh` (Arch §6, §18); imports pre-cook; heartbeats; measured on the Feature Test in Phase 10, and on Trifall only when an agent run builds it (Arch D118); a chunked `PakWriter` is a Core.md amendment if needed |
| `PakWriter` holds the whole pak in memory | v1 games are small; a streaming source per entry fits behind `PakBuilder` (v1.x) |
| A configure-time `BuildID` would go stale after commits and could not be read inside the container | Resolved by Arch D40: the ID is computed at every build (`-dirty` for uncommitted changes) and `Package.py` passes the host's ID through `OX_BUILD_ID` |
| The container's GCC 13 Dist runtime versus the gate's Release editor lies outside Arch §14's per-environment promise (another compiler major); the native `linux-gcc-dist` runtime (the host compiler with LTO and `OX_DIST`) is inside it, matching the `linux-gcc-release` editor in compiler major and glibc, yet LTO and `OX_DIST` still change the code | Release-gate parity test against both Dist runtimes; a mismatch blocks the release gate (E16, Arch D46) and is bisected with checkpoints (skill `onyx-debug`); the only exits are a fix or a user-approved `Decisions.md` entry narrowing the contract, never a known-issue file alone |
| macOS codesign determinism, bundle loading and the Windows checks cannot run here | The `windows` and `macos` CI jobs run `Package.py` natively and the `--gpu none` export smoke from the Phase 10 gate, when WP 10.3's `Scripts/Ci/Jobs.json` steps join (§14, Arch D108); a failure is fixed at that gate or recorded in a `KI-10-<n>` file that the user accepts as `NotVerified`, whose cause WP 12.3 fixes |
| The container path cannot run at a release gate: rootless podman is missing on the dev box (the user installs it before the Phase 10 gate, where the real container build first runs; U3), or the pinned image or snapshot is unobtainable | E16, Arch D46: the native Dist cases still run and a Dist/Release `StateHash` mismatch still fails the gate; the gate's `Package.py` step exits 3, each container case that then skips is recorded as `NotVerified` with `Package.py`'s reason (§17), and `--check-requirements` passes only once the user has accepted them (`Scripts/ToolVersions.json` `NotVerified` entries citing the `docs/Decisions.md` heading of the acceptance, committed by the `N.gate` commit; `Containers.Status` stays `Approved`); Linux exports are `Distributable: false` meanwhile (no packaged runtime, §5) |
| Rootless podman with storage in the repository behaves differently from the defaults (subuid ranges, fuse-overlayfs or native overlay on the repository's file system) | `Package.py --check-storage` and `Packaging.Storage` assert the locations before any pull; the report of the gate before Phase 10 reminds the user of the one-time host setup (subuid and subgid entries; Roadmap §0), and WP 12.4's user guide documents it |
| Ubuntu packages float within 24.04 updates | apt reads a pinned `snapshot.ubuntu.com` timestamp and the base image is pinned by digest, so a rebuild sees the same packages; `RuntimeManifest.Compiler` records GCC |

## 17. Tests

Arch §16.1 conventions (`"<Type>: <behaviour>"`; fixtures copied to `TestOutput/`). (A) marks a Roadmap Phase 10
acceptance item. The unit tests use `OnyxFakePlayer` (`Tests/Tools/FakePlayer/`, 10.1: its own `Main.cpp` and
`Tests.cmake` under a root no test executable globs, so no second `main` reaches `OnyxUnitTests`; Arch §16.1, Testing.md
§20 R14), which answers `--version --json`, writes scripted reports, sleeps, crashes or exits with any code.

| Test case | Label (owner) | Proves |
|---|---|---|
| `ProjectValidator: a missing StartScene fails at /StartScene with a hint` · `a script syntax error fails with ScriptError, file and line` · `a dangling Mesh handle fails at /Entities/0/Components/MeshRenderer/Mesh` | unit (10.1) | (A) validation |
| `ProjectValidator: an unknown RigidBody layer, a wrong-type reference and an outside Entity field fail, while an outside prefab Entity warns` · `a file without .meta fails with hint asset.refresh` · `writes nothing` · `order and the 200 cap` | unit (10.1) | V1–V10 |
| `PakBuilder: exactly the section 4 entries` · `identical products share one Cooked entry, while sources, .meta and Other files are absent` · `Engine/ takes only Shaders/Onyx, Environments and Fonts` · `two builds are byte-identical and PakSource loads every entry` | unit (10.1) | §4, E5 |
| `Exporter: a file changed after Refresh fails WritePak with Conflict` · `OutputDirectory rules (symlink, Assets/, .onyx/, project ancestor, foreign directory, Overwrite)` · `a crash between the publish renames recovers` · `Cancel in every step keeps the previous export` | unit (10.1) | E2, E3, E9 |
| `RuntimeResolver: order, and an explicit or bundled failure never falls back` · `EngineVersion, BuildID and each FormatVersions key refuse with Conflict` · `a runtime reporting another Environment resolves, and an unknown --version --json key fails the strict read` · `each distributability condition adds exactly one reason, while a RuntimeManifest whose Version differs only in Environment.MathLibrary still matches` | unit (10.1) | §5, E7, Arch D111 |
| `ExportLayout: Linux, Windows and macOS plans equal section 6.1` · `InfoPlist: substitution, escaping, leftover token fails` · `LicenseSet: equals the Vendor.json Player entries of the platform, with no engine entry` · `ExportManifest: canonical round trip, sorted Files, FormatVersion 2 is VersionTooNew` · `VerifyExport: changed, missing and unlisted files fail` | unit (10.1) | §6, §7 |
| `PlayerRunner: exits 0, 1, 2, 3, 12, a signal and a timeout map to section 8` · `a missing report is Internal` · `Cancel kills the tree` | unit (10.1) | E10 |
| `Export: the Feature Test exports with the dev runtime: layout section 6.1, Distributable false with one reason` · `the manifest verifies before and after the smoke run` · `two exports to different directories are byte-identical, manifest included` | export (10.4) | (A) determinism, manifest, smoke |
| `Export: player.run runs the exported Feature Test with Outcome Passed and 0 errors` · `a flipped TOC byte, a flipped Project.oxproj byte and a 1-byte truncation each give StartupFailed, exit 3 and a message` | export (10.4) | (A) player.run, corrupt pak |
| `Export: a project whose Test.Case waits 100 frames exports, its smoke run passes and player.run with --tests reports the case Passed` · `Export: player.run with RunTests false reports empty Tests and the game's own exit code` | export (10.4) | (A) E11, Arch D90 |
| `Export: a dirty scene is refused, while SaveFirst saves and exports` · `a validation error keeps the previous export` · `a frame-1 script error fails the smoke run with ScriptError` · `--gpu none warns and smoke-runs without rendering` · `WaitMs 0 gives a JobID, job.wait returns the result and job.cancel gives Cancelled` · `WritesProjectFiles commands get Busy during the job` | export (10.4) | §2, §8 |
| `ExportParity: exported player matches editor checkpoints` (§11's procedure: every checkpoint and the final `StateHash` equal the editor's, seed 1234, recorded input) | export (10.4) | (A) parity |
| `PlayerSymbols: no editor, importer or socket symbols` (the dev `OnyxPlayer` has a `.symtab` and no symbol containing ImGui, `cgltf_`, `stbi_load`, glslang, `genTangSpace`, `CommandExecutor` or `EditorContext`, and no socket or connect import; `nm -P` when on `PATH`, else `ELFFile`; mangled names keep these substrings) · `PlayerSymbols: the scan finds ImGui and CommandExecutor in OnyxEditor, and nm and ELFFile agree` | lint (10.4) | (A) symbol scan |
| `CheckGlibc: synthetic ELF files: 2.39 passes, while 2.44, GLIBC_PRIVATE, extra NEEDED, RPATH, RUNPATH, wrong interpreter, truncated and non-ELF fail with exit 1` | lint (10.3) | §10 |
| `Package: refuses unless Containers.Status is Approved, refuses a storage location outside .cache/containers/, both with exit 1, and the Containerfile names the pinned digest and snapshot` · `Package: a missing podman and a failed pull of the pinned image exit 3, a failed build inside the container exits 1, and none installs anything` (`--print-containerfile`, `--check-storage` and builds against a fake `podman` on `PATH` in a temporary directory) | lint (10.3) | E15, §10 |
| Native Dist, always: `Packaging.DistParity: ExportParity with the linux-gcc-dist runtime against the gate's Release editor` · `Packaging.SymbolScan: the Dist player passes PlayerSymbols` · `Packaging.Licenses: LICENSES/ equals GetShippedLicenses()` | packaging (10.3) | (A) packaging, E16 |
| Container, against the runtime that the release gate's `Package.py` step builds (a case that skips after its exit 3 is recorded `NotVerified`, E16): `Packaging.Storage: podman info with Package.py's flags reports graphRoot, runRoot and the temporary directory under .cache/containers/` · `Packaging.Runtime: Runtimes/Linux passes CheckGlibc, its manifest hashes match, --version reports Dist` · `Packaging.Export: an export with it is Distributable true, and the layout, manifest and corrupt-pak cases repeat` · `Packaging.ContainerParity: ExportParity with it against the gate's Release editor` | packaging (10.3) | (A) packaging |

`packaging` is opt-in (Arch §16.1). Its container cases return 77 (SKIP) without `build/Runtimes/<Platform>/`, which
`--ci` turns into a failure. `--gate release` first removes `build/Runtimes/Linux/` and rebuilds it from the tested tree
with `Package.py --platform linux --container podman --no-install` (§10, Arch §16.6), so no runtime of an earlier tree
is tested and no editor directory receives one. Only when that step exits 3 (the container path cannot run: podman
unavailable, or the pinned image or snapshot unobtainable) does the gate record each container case that then skips as
`NotVerified`, with `Package.py`'s reason, in the release `GateRecord`, and pass when every other case passes; any other
nonzero exit, such as a build or check failure (exit 1), fails the gate, and so does a container case that skips after
a successful build. `--check-requirements` fails unless the user accepted each `NotVerified` item
(`Scripts/ToolVersions.json`, Arch D46, §17.4). The native Dist cases always run. The `windows` and `macos` CI jobs run
every `unit` case above.

The `export` cases export with the tested build's own player (§5 order 4), so every gate first removes `bin/Runtimes/`
from the build directory of each preset it runs (Arch §16.6): §5 would resolve a runtime that `Package.py`'s default
install or `AgentRun.py setup` left beside the editor first, and the export would then be distributable or, with
another `BuildID`, fail with `Conflict` (E7).
