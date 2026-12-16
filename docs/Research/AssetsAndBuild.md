# Research: Assets & Build Pipeline

**Scope:** glslang, glTF/texture pipeline, Poly Haven HDRIs, vendoring, CMake, packaging. **Date:** 2026-12-01.

**Method:**
- **Sources:** pinned upstream code under `.cache/research/<name>/`; specs and docs under `.cache/research/{gltf-spec,vulkan-loader-docs,cmake-docs,polyhaven,moltenvk}/`.
- **Measured:** run on the dev box (12 cores, GCC 16.2, Clang 23.1, CMake 4.4.3, Ninja 1.13).
- **Prototypes:** `vendor-probe/` builds all 18 dependencies offline from allowlisted archives, plus a smoke test with strict warnings and `-Werror` that also passes under ASan+UBSan. `glslang-build/` and `depfile-probe/` cover the shader path.
- **Not run:** Windows and macOS items are by design and documentation only.

## 0. Decisions

| # | Decision | Rationale |
|---|---|---|
| D1 | Vendor the glslang **library only**: no standalone, HLSL or SPIRV-Tools; RTTI and exceptions ON | 125 files, 5.7 MiB; clean build 6 s (Clang) / 29 s (GCC); no Python; links under UBSan |
| D2 | One Onyx shader-compiler library drives a build-time CLI **and** editor hot reload; the Player ships SPIR-V only | Identical compile semantics everywhere; no compiler in shipped games |
| D3 | No SPIRV-Tools in v1 | Costs 43 s / 7.5 CPU-min per clean build and adds a Python build dependency; the validation layer already runs `spirv-val` |
| D4 | glTF v1 covers static meshes, metal-rough PBR, the hierarchy, cameras and 4 KHR extensions (§2.3); skins, morphs and animation are deferred | Covers the brief; everything else is rejected or logged explicitly |
| D5 | Textures are RGBA8 (`*_SRGB` for color), with CPU mips at import filtered in linear space; no block compression in v1 | Deterministic and golden-testable; no BC7 encoder is pinned |
| D6 | Ship 2 CC0 HDRIs at 2k `.hdr` (11.8 MB): `studio_small_09` and `kloofendal_48d_partly_cloudy_puresky` | Enough resolution for IBL; keeps the repo small |
| D7 | `Vendor/Vendor.json` plus a stdlib-only `Scripts/Vendor.py`: allowlist extraction, archive and tree SHA-256, sources committed | Offline, reproducible and worktree-safe; the prototype is 51.2 MiB raw / 7.5 MB gzip |
| D8 | Upstream CMake for GLFW, NVRHI, Vulkan-Headers, glslang, Jolt and spdlog; Onyx-written targets for the rest. All go through `add_subdirectory(... SYSTEM EXCLUDE_FROM_ALL)` with `-w`/`/w`; `COMPILE_WARNING_AS_ERROR` is set on Onyx targets only | **Measured:** the strict-flag `-Werror` smoke target compiles warning-free with GCC and Clang |
| D9 | Build types are Debug, Release and RelWithDebInfo. **Dist = Release + `OX_DIST=ON`**, not a custom configuration | Vendored CMake keys its behaviour on configuration *names* (§4.6) |
| D10 | MSVC static CRT (`/MT`, `/MTd`) for all targets | Every Onyx binary is fully static, so no VC++ redistributable is needed |
| D11 | An exported game is the Player binary, one `.oxpak` and `LICENSES/`; the editor reads loose files through the same VFS | Integrity checking, fewer files, deterministic exports |
| D12 | On macOS, bundle `libMoltenVK.dylib` (v1.4.2, universal) and dlopen it directly; prefer an installed loader when one exists | No new pin needed; Khronos "strongly discourages" bundling loaders on other platforms |

## 1. glslang 16.6.0

### 1.1 CMake options and cost (`glslang/CMakeLists.txt`)

| Option | Upstream default | Onyx | Note |
|---|---|---|---|
| `ENABLE_OPT` | ON (l.118) | **OFF** | ON without a `SPIRV-Tools-opt` target fails configure with `SEND_ERROR` (l.300-318) |
| `ALLOW_EXTERNAL_SPIRV_TOOLS` | OFF | OFF | Only meaningful together with `ENABLE_OPT` |
| `ENABLE_HLSL` | ON, **deprecated** (l.109-115) | **OFF** | Lets us strip `glslang/HLSL/` (796 KiB) |
| `ENABLE_GLSLANG_BINARIES` | ON | **OFF** | The standalone needs `find_package(Python3 REQUIRED)` (`StandAlone/CMakeLists.txt:34`) |
| `GLSLANG_TESTS`, `GLSLANG_ENABLE_INSTALL` | OFF when not top-level | OFF (set explicitly) | |
| `BUILD_EXTERNAL` | ON | **OFF** | `External/` is not vendored |
| `ENABLE_SPVREMAPPER` | — | — | Removed in 16.0.0 (`CHANGES.md:197-199`) |
| `ENABLE_RTTI`, `ENABLE_EXCEPTIONS` | OFF (`-fno-rtti -fno-exceptions`; MSVC `/GR-`, `_HAS_EXCEPTIONS=0` at l.197) | **ON, ON** | See pitfalls G1 and G2 |
| `ENABLE_PCH` | ON | ON, but OFF when ccache is active | |

- **Targets.** `glslang` compiles MachineIndependent, GenericCodeGen, OSDependent and SPIRV into one library (`glslang/glslang/CMakeLists.txt:170`). `glslang-default-resource-limits` provides `GetDefaultResources()`. `SPIRV`, `MachineIndependent` and `GenericCodeGen` are empty stub targets.
- **Includes.** Use `<glslang/Public/ShaderLang.h>`, `<glslang/Public/ResourceLimits.h>` and `<SPIRV/GlslangToSpv.h>`. The install-tree form `<glslang/SPIRV/...>` fails under `add_subdirectory` (**measured**).
- **Cost (measured, Release, 12 cores, pruned tree).** Trivial-shader compile per process: 0.05 s Release, 0.26 s Debug. Standalone binary: 3.9 MB, or 10.4 MB with SPIRV-Tools.

| Build | GCC 16 | Clang 23 |
|---|---|---|
| Library only | 28.9 s wall (1m55s CPU) | 6.3 s (35 s CPU); Debug 4.1 s |
| Library + standalone | 30.4 s (35.0 s without PCH) | 7.4 s |
| + SPIRV-Tools-opt | 74.3 s (9m27s CPU; 266 vs 57 steps) | — |

### 1.2 Runtime compile contract (verified by `glslang-build/probe-api/Probe.cpp` under ASan+UBSan)

1. **Process:** call `InitializeProcess()` once and `FinalizeProcess()` at shutdown. Initialization is refcounted under a mutex (`ShaderLang.cpp:82-86,1363-1424`) and the pool allocator is `thread_local`, so threads can compile concurrently with one `TShader`/`TProgram` each.
2. **Shader:** `TShader(stage)`; `setStringsWithLengthsAndNames(&src, nullptr, &virtualName, 1)`; `setPreamble("#extension GL_GOOGLE_include_directive : require\n" + defines)` (the preamble acts as if placed after `#version`, **measured**); `setEnvInput(EShSourceGlsl, stage, EShClientVulkan, 100)`; `setEnvClient(EShClientVulkan, EShTargetVulkan_1_3)`; `setEnvTarget(EShTargetSpv, EShTargetSpv_1_6)`. NVRHI targets Vulkan 1.3 (`nvrhi/README.md:7`).
3. **Parse and link:** `parse(GetDefaultResources(), 460, ENoProfile, false, false, EShMsgSpvRules | EShMsgVulkanRules, includer)`, then `TProgram::addShader` and `link(messages)`. Errors come from `getInfoLog()`.
4. **Emit SPIR-V:** `GlslangToSpv(*program.getIntermediate(stage), spirv, &logger, &options)`. In `SpvOptions` (`SPIRV/GlslangToSpv.h:47-63`), `generateDebugInfo` and `emitNonSemanticShaderDebugInfo/Source` enable RenderDoc source debugging in Debug builds. `disableOptimizer` already defaults to `true`, and `validate`/`optimize*` do nothing without SPIRV-Tools.
5. **Includes:** subclass `TShader::Includer` (`ShaderLang.h:605-671`). `includeLocal` runs first for `"..."`; `includeSystem` handles `<...>` and failed local lookups. Return `new IncludeResult(resolvedName, data, size, userData)`; the includer owns that memory until `releaseInclude()`. `#include` without the extension is an error (`Pp.cpp:1036-1041`).
6. **Reflection without SPIRV-Tools:** `TProgram::buildReflection()`, then `getUniformBlock(i)` / `getUniform(i)` → `getBinding()`. Tests use this to cross-check NVRHI binding layouts.

```cpp
// OnyxShaderTools/Source/Onyx/Shaders/ShaderCompiler.h (sketch). Linked by OnyxEditor, OnyxShaderCompiler and tests.
namespace Onyx {

	struct ShaderCompileRequest
	{
		std::filesystem::path SourcePath;
		ShaderStage Stage = ShaderStage::Vertex;
		std::vector<std::pair<std::string, std::string>> Defines;
		// Virtual root -> real directory; diagnostics and SPIR-V debug info contain virtual paths only
		std::vector<std::pair<std::string, std::filesystem::path>> IncludeRoots;
		bool GenerateDebugInfo = false;
	};

	struct ShaderCompileResult
	{
		bool Success = false;
		std::vector<uint32_t> SpirV;
		std::vector<std::filesystem::path> Dependencies; // Real paths of the source and every resolved include
		std::string Log;                                 // One "virtual/path:line: message" per diagnostic
	};

	// Thread-safe after Initialize(); bad shader source is reported in the result, never thrown.
	class ShaderCompiler
	{
	public:
		static void Initialize();
		static void Shutdown();
		static ShaderCompileResult Compile(const ShaderCompileRequest& request);
	};

}
```

### 1.3 Vendoring, license, SPIRV-Tools

- **Keep** (the pruned tree builds clean, **measured**): `CMakeLists.txt`, `parse_version.cmake`, `build_info.h.tmpl`, `LICENSE.txt`, `LICENSES/**`, `SPIRV/**`; `CHANGES.md`, which `parse_version.cmake` reads; `glslang/**` minus `HLSL/**`, `OSDependent/Web/**` and `ExtensionHeaders/**`; and **`StandAlone/DirStackFileIncluder.h`**. That last file is included by `glslang/CInterface/glslang_c_interface.cpp:35`, and the build fails without it.
- **Strip:** `Test/` (45 MiB), `gtests/`, `External/`, `kokoro/`, `ndk_test/`, `build_overrides/`, `gn_scripts/`, `BUILD.gn`, `Android.mk`, `DEPS`, `known_good*.json`, `*.py`, and the rest of `StandAlone/`.
- **Upstream standalone (not recommended).** Building it requires `ENABLE_GLSLANG_BINARIES=ON` plus `StandAlone/**`, `gen_extension_headers.py` and `glslang/ExtensionHeaders/**`, and makes Python3 a configure-time requirement.
  - It produces `glslang` and a `glslangValidator` symlink, and supports `-V --target-env vulkan1.3 -I -D --depfile` (verified).
  - Onyx uses its own CLI instead, so build-time and runtime share one includer and one set of options.
- **License:** BSD-3-Clause, BSD-2-Clause, MIT and Apache-2.0. The Bison-generated `glslang_tab.cpp(.h)` is GPL-3.0-or-later **with the Bison exception**, which permits distribution under any terms.
- **SPIRV-Tools stays out of v1.** It would cost +43 s and +7.5 CPU-min per clean build, ~15 MiB of extra source, and a hard Python dependency (`spirv-tools/CMakeLists.txt:247`). The benefit is small: drivers re-optimize anyway, and `VK_LAYER_KHRONOS_validation` already runs `spirv-val` at shader-module creation in Debug and test runs.

### 1.4 Pipeline: build-time compile + editor hot reload

- **Build time.** `Tools/OnyxShaderCompiler` is a host executable over the same library: `-S <stage> -o <x.spv> --depfile <x.d> -I <virtual>=<dir> -D NAME=VALUE`. `ox_add_shader()` (§5.6) emits `add_custom_command(... DEPFILE ...)` that `DEPENDS` on the tool. **Measured:** touching an included header rebuilds the shader with both Ninja and Makefiles (`depfile-probe/`). Output goes to `<bin>/Resources/Shaders/`; export packs it into `.oxpak`.
- **Editor hot reload:** (1) A watcher thread polls `last_write_time` on the shader roots about every 300 ms. (2) Programs whose `Dependencies` contain the changed file recompile on worker threads. On failure the old SPIR-V stays live and the log goes to the console. (3) On success, at a frame boundary, create new `nvrhi::ShaderHandle`s and drop the dependent pipelines. NVRHI refcounting plus `device->runGarbageCollection()` retires the old objects.
- **Cache:** none in v1. If user-authored shaders arrive, key the cache on a hash of sources, includes, defines, target and compiler version.

### 1.5 Pitfalls

- **G1:** with glslang's default `-fno-rtti`, consumers built with UBSan fail to link. GCC 16 `-fsanitize=undefined` reports `undefined reference to typeinfo for glslang::TShader/TProgram`; Jolt fails the same way (`JPH::Shape`, ...). Both link and run cleanly with RTTI ON (**measured**, `vendor-probe/nortti-src`).
- **G2:** with exceptions OFF, MSVC glslang compiles with `_HAS_EXCEPTIONS=0` while Onyx uses `/EHsc`. STL inline functions then differ within one binary (an ODR hazard), so turn exceptions ON.
- **G3:** `#pragma once` is not implemented: glslang warns and then redefines the function (**measured**). `.glslh` files need `#ifndef` guards.
- **G4:** debug info embeds source names. Pass virtual names, never absolute paths, or SPIR-V will differ between machines and worktrees. The includer keeps a virtual→real map for depfiles.
- **G5:** glslang's own depfile writer escapes `:` (`StandAlone.cpp:1324-1343`), which risks Windows drive letters. The Onyx CLI writes gcc-style depfiles instead (escape space, `#` and `$`; forward slashes). Verify on Windows CI.
- **G6:** glslang writes `build_info.h` into `${CMAKE_BINARY_DIR}/include` and exports that directory. Keep Onyx-generated headers somewhere else.

## 2. glTF import (cgltf v1.15), tangents, images, textures

### 2.1 Load sequence

1. **Parse.** Read the file through the Onyx FileSystem and call `cgltf_parse(&options, data, size, &out)`; it handles both `.gltf` and `.glb`. Zero-initialize `options`. Set `file.read/release` to Onyx callbacks that resolve paths inside the asset folder and **reject absolute paths and `..`**; the default callbacks will `fopen` any relative path.
2. **Required extensions.** Reject any unsupported entry in `data->extensions_required`. cgltf parses this list (l.6525-6527) but never enforces it, and the spec requires such extensions to be listed there (`Specification.adoc:3682`).
3. **Buffers.** `cgltf_load_buffers(&options, data, path)` handles the GLB BIN chunk, `data:...;base64,` URIs and relative files. `://` URIs fail with `cgltf_result_unknown_format`.
4. **Validate.** Call `cgltf_validate(data)` **after** the buffers load, because its index-bound checks need the data. It stops at the first error, rejects node cycles, and only asserts when `CGLTF_VALIDATE_ENABLE_ASSERTS` is set (default 0, l.1586-1590).
5. **Errors.** Map every `cgltf_result` to an Onyx error that includes the file path. Always call `cgltf_free` (RAII).
6. **Images:** cgltf never loads them. `buffer_view` images: `cgltf_buffer_view_data()`. `data:` URIs: `cgltf_load_buffer_base64()`, freed with the options' free function. Relative URIs: `cgltf_decode_uri()` on a copy, then resolve inside the asset folder.

### 2.2 Mapping rules (`gltf-spec/Specification.adoc`)

- **Accessors:** `cgltf_accessor_unpack_floats()` applies sparse data and normalized integers, which covers KHR_mesh_quantization. `cgltf_accessor_unpack_indices(acc, out, 4, n)` returns 0 for sparse accessors; treat that as an error. Check `count * stride <= buffer_view->size` with overflow-safe math first, because `cgltf_validate` does unchecked `size_t` arithmetic.
- **Primitives** become submeshes `{ IndexOffset, IndexCount, Material }`. Convert strips and fans to lists; reject points and lines with a warning; generate indices when absent. No NORMAL: flat normals, and tangents are ignored (l.1801). No TANGENT with a normal map: run MikkTSpace on the **normal texture's** UV set (l.1809).
- **Materials:** baseColor and emissive are sRGB. metallicRoughness (G = roughness, B = metallic), normal, occlusion (R) and `COLOR_0` are linear (l.2698-2872). `alphaMode` is OPAQUE, MASK (alpha ≥ cutoff) or BLEND. `doubleSided` disables culling and negates back-face normals (l.2923-2948). Ignore ICC and gamma data in images (l.2430).
- **Scene:** Each node becomes an entity with TRS. A `matrix` is decomposed; the spec requires it to be decomposable (l.881). Use `data->scene`, falling back to `scenes[0]`. glTF is right-handed, +Y up, front facing +Z, in meters (l.730-737); no conversion is needed if Onyx is RH Y-up. The UV origin is upper-left (l.2363), so never flip.
- **Cameras:** perspective (`yfov`, optional `aspectRatio`, `znear`, optional `zfar` with absent meaning infinite) or orthographic (`xmag`, `ymag`).

### 2.3 Extensions in v1

| Extension | v1 | Notes |
|---|---|---|
| KHR_materials_emissive_strength | **Yes** | `material.emissive_strength`: a unitless multiplier, enabling HDR emissive |
| KHR_texture_transform | **Yes** | `offset`, `rotation` (radians, CCW) and `scale` form UV matrix T·R·S; also `texCoord` override. One 2×3 matrix per texture slot |
| KHR_mesh_quantization | **Yes** | Handled by `cgltf_accessor_unpack_floats`; always in `extensionsRequired` |
| KHR_lights_punctual | **Yes** | Imported as light components. Point/spot intensity is in candela, directional in lux; lights point down local −Z; `range` cutoff; spot inner/outer cone |
| KHR_materials_unlit | Optional | Cheap if the renderer has an unlit path |
| Other KHR_materials_* (clearcoat, transmission, volume, sheen, specular, ior, iridescence, anisotropy, dispersion, diffuse_transmission, variants, pbrSpecularGlossiness) | No | Ignored with one warning each; rejected when listed in `extensionsRequired` |
| KHR_draco_mesh_compression, EXT_meshopt_compression, KHR_texture_basisu, EXT_texture_webp, EXT_mesh_gpu_instancing | No | No decoder is pinned; use the fallback if present, otherwise fail |

**Out of v1 scope:** skins, morphs and animation. Skinned primitives are imported as bind-pose static meshes with a warning. Placement may be off, because skinned meshes ignore the node transform (l.2244).

### 2.4 MikkTSpace, stb, textures

- **MikkTSpace** (`mikktspace.h:63-114`): fill `SMikkTSpaceInterface` (`m_getNumFaces`, `m_getNumVerticesOfFace` = 3, `m_getPosition`, `m_getNormal`, `m_getTexCoord`, `m_setTSpaceBasic(tangent, sign, face, vert)`), wrap it in an `SMikkTSpaceContext`, and call `genTangSpaceDefault()`. It returns 0 if allocation fails. Output is per face corner: unweld, generate, store `TANGENT = (t.xyz, sign)`, then re-weld. `bitangent = sign * cross(N, T)` matches glTF. It has no global state, so per-primitive jobs can run in parallel. **Measured:** a unit quad gives tangent (1,0,0) with sign +1.
- **stb build** (stb_image 2.34, stb_image_write 1.19, stb_truetype 1.28): a single implementation TU with `STBI_NO_GIF/PSD/PIC/PNM`, `STBI_MAX_DIMENSIONS 16384` (default 2^24), and `STBI_NO_STDIO` + `STBI_WRITE_NO_STDIO`. Memory APIs only, which also avoids Windows UTF-8 `fopen` issues.
- **stb usage:** 8-bit images: `stbi_load_from_memory(..., 4)`. 16-bit PNG: `stbi_load_16_from_memory` → `R16G16B16A16_UNORM`, for linear data only (spec l.2453). HDR: `stbi_loadf_from_memory(..., 4)` returns linear floats with alpha 1. **Measured** on Poly Haven `.hdr`, which is 3-channel RLE RGBE. Never `stbi_loadf` LDR data; it uses gamma 2.2, not sRGB. Never call the process-global `stbi_set_flip_vertically_on_load` or the `*_hdr_*`/`*_ldr_*` setters. `stbi_write_png_to_func` writes screenshots and golden images. Compare decoded pixels, not PNG bytes.
- **stb_truetype** warns "NO SECURITY GUARANTEE -- DO NOT USE THIS ON UNTRUSTED FONT FILES" (l.6), so only engine and project fonts are loaded. Pack atlases with `stbtt_PackBegin`/`PackSetOversampling(2,1)`/`PackFontRanges`/`PackEnd` and `stb_rect_pack.h`. Use `stbtt_GetCodepointSDF` for SDF text.
- **Texture formats (v1):** `SRGBA8_UNORM` for baseColor, emissive and the KHR color textures; `RGBA8_UNORM` for normal, metallicRoughness and occlusion. Always expand to 4 channels: sampling optimal-tiled RGB8 is not a mandatory Vulkan format feature. Equirect HDR sources are RGBA32F; derived cubemaps are RGBA16F.
- **Mips** are generated on the CPU at import and stored cooked. sRGB textures are filtered in linear space (2×2 box, odd-size weights). The code is Onyx-written and unit-tested; `stb_image_resize2.h` is in `deprecated/` at this commit. Render-target mips use GPU compute, because NVRHI has no blit.
- **Compression: none in v1**, so a 2k texture with mips costs ~22 MB. v1.x can use the pinned `stb_dxt.h` (`stb_compress_bc4_block` and `stb_compress_bc5_block`) for BC5 normals and BC4 masks; its BC1/BC3 quality is poor. BC7 needs a new pin. ASTC is unsupported on desktop AMD/NVIDIA.

### 2.5 Pitfalls

- **A1:** `CGLTF_ATOF` defaults to `atof` (l.1002-1003), which is locale-dependent. Never call `setlocale`, and drop `os.setlocale` from the Lua sandbox.
- **A2:** most Khronos sample assets are CC-BY-4.0, e.g. BoxTextured and DamagedHelmet; TextureTransformTest is CC0
  (`gltf-samples/*.metadata.json`). Generate synthetic glTFs in unit tests with the vendored `cgltf_write.h`, and commit
  samples only for golden scenes, with a NOTICE file. **Superseded** by `GltfDocument` (Design/Assets.md §13;
  docs/Decisions.md, 3.amend-3, L-m): unit tests build synthetic glTFs with it, and `cgltf_write.h` is compiled only for
  `OnyxVendorSmoke`.
- **A3:** a single image can back textures with different color spaces; the spec says SHOULD NOT (l.2650). Key the texture cache by (image, color space).

## 3. Poly Haven HDRIs

- **API** (`polyhaven/swagger.yml`), base `https://api.polyhaven.com`: `GET /types`, `/assets?t=hdris[&categories=studio]`, `/categories/hdris`, `/info/{id}`. `/files/{id}` returns `hdri.<res>.hdr.{url,size,md5}` for 1k–16k. `/v2/*` mirrors these endpoints; `/v2/search` is limited to 150 requests/min per IP.
- **Download URL:** `https://dl.polyhaven.org/file/ph-assets/HDRIs/hdr/<res>/<id>_<res>.hdr`.
- **License and terms:** **CC0**, no attribution required (polyhaven.com/license). Live API use *inside a product* needs a unique User-Agent and visible credit (`polyhaven/ToS.md` §2.4-2.5). v1 calls the API only from the fetch script.

| HDRI (CC0) | Use | 1k | **2k (ship)** | 4k | 2k SHA-256 (**measured**; API MD5 matched) |
|---|---|---|---|---|---|
| `studio_small_09` | Default editor/preview environment (studio, medium contrast) | 1.62 MB | 6.31 MB | 24.7 MB | `36724313c0fc66dab126ff90f081b85a0b1ef47be65eda1417bd20b033f0573f` |
| `kloofendal_48d_partly_cloudy_puresky` | Default outdoor environment (midday, pure sky) | 1.44 MB | 5.45 MB | 20.7 MB | `5244534e9cf5b606f2ff513aa00ddb161b0a4826ffd88a0d3bd03ac29247d198` |
| `overcast_soil_puresky` | Optional neutral overcast, fetched on demand | 1.20 MB | 4.57 MB | 16.9 MB | pinned at fetch time |

- **Shipping:** commit the 2k files under `Onyx/Resources/Environments/` as `Kind: File` manifest entries (§4.3). 4k is fetch-only. Unit tests synthesize HDR data with `stbi_write_hdr_to_func`; golden scenes use the 2k files with a small IBL bake size.
- **Pitfall H1 (measured):** the kloofendal sun peaks at **73,472**, above the FP16 maximum of 65,504; the studio HDRI peaks at 550. RGBA16F conversion turns those pixels into +Inf, which becomes NaN in the convolution. Clamp to ≤ 65,504 before converting to half, and consider a firefly clamp or sun extraction in the prefilter.

## 4. Vendoring

### 4.1 Pins, archives, checksums

Archive URL patterns:
- tags: `https://github.com/<o>/<r>/archive/refs/tags/<tag>.tar.gz`
- commits: `.../archive/<sha>.tar.gz`

SHA-256 values were **measured** from the downloads in `.cache/research/vendor-archives/`.

| Dependency | Pin → commit | Archive | Archive SHA-256 |
|---|---|---|---|
| GLFW | `3.5.1` → `d9d6f0f1f967` | glfw/glfw tag | `5234f4f29473e9a06bc7847d8371858dd135d38466eeeaa652fdc9f8f9ff0c20` |
| NVRHI | `648f745142a929a1a61c91799a3be1f6969bbcf8` | NVIDIA-RTX/NVRHI commit | `acde87c5a72199eae1335df8c2e421c3ca59cebbf240dd86282274d0e758a9ce` |
| Vulkan-Headers | `vulkan-sdk-1.4.363.0` (= `v1.4.363`) → `6802bb4733b6` | KhronosGroup/Vulkan-Headers tag | `4a078be12bef21cfebc09d878b77a63cff9d68f899254a0b00d0e37ef73e7f7e` |
| glm | `1.0.3` → `8d1fd52e5ab5` | g-truc/glm tag | `6775e47231a446fd086d660ecc18bcd076531cfedd912fbd66e576b118607001` |
| miniaudio | `0.11.26` → `877ea4a7c260` | mackron/miniaudio tag | `838ba55a21c9142adf7b76bdc4351e5cd8b7ae128f46b25ec25f94ae9969c600` |
| Lua | `5.4.9` | `https://www.lua.org/ftp/lua-5.4.9.tar.gz` | `2335b6c582a52654f94612bf10d2f4672805d05329aa6568b1d8cd9e5c6fb8e6` (matches lua.org) |
| sol2 | `v3.5.0` → `9190880c593d` | ThePhD/sol2 tag | `86c0f6d2836b184a250fc2907091c076bf53c9603dd291eaebade36cc342e13c` |
| Jolt Physics | `v5.7.0` → `cf16769bb0ed` | jrouwe/JoltPhysics tag | `9a0a405f2375dc4bd9f72486c56e1cbc7794c6a62e42fc48fadea45dfc93dacc` |
| EnTT | `v3.16.0` → `b4e58bdd364a` | skypjack/entt tag | `7d7b4037b737992342049ffab14f22fa10243e01664f8c3a0657aa247ac52f71` |
| Dear ImGui | `v1.93.1-docking` → `144727fad6de` | ocornut/imgui tag | `055a0b9023905e7ad9c0852706a7b19ca4cc8a34e56f4b25732edb9d8efda961` |
| ImGuizmo | `5b473bc30438dc128520b90b688745bca85c4a91` | CedricGuillemet/ImGuizmo commit | `a266af89749e7098a5c54c93da2ef03631963bf1f6bd5cb4433e39f5dd0fd17c` |
| spdlog | `v1.17.0` → `79524ddd08a4` | gabime/spdlog tag | `d8862955c6d74e5846b3f580b1605d2428b11d97a410d86e2fb13e857cd3a744` |
| nlohmann/json | `v3.12.0` → `55f93686c015` | nlohmann/json tag | `4b92eb0c06d10683f7447ce9406cb97cd4b453be18d7279320f7b2f025c10187` |
| doctest | `v2.5.3` → `2d0a9359a60c` | doctest/doctest tag | `174ebc4e769928959614789c5b4e9c3d0a0f81a62bb608756b127bfebfb21331` |
| cgltf | `v1.15` → `360db1a95480` | jkuhlmann/cgltf tag | `84e352092e5cd6aab7f66de62ddb66beb5e6f18d412ca9d12950d7a55bfef25a` |
| stb | `6b5799bae8a1fe3792691ef4b72ae26434c3e799` | nothings/stb commit | `87e9ecd2d2e0cb8fa35bf5a93ea6ca3999595ea4f0a4738ed1aac0a34cbd4da9` |
| MikkTSpace | `3e895b49d05ea07e4c2133156cfa94369e19e409` | mmikk/MikkTSpace commit | `aeba65ddee85a679133d510d71d00b108f603752f90b15b9ecf7777033f6e351` |
| glslang | `16.6.0` → `e1b562a8bed2` | KhronosGroup/glslang tag | `9c09b901149c729df745057dafa815278aaa101b84d2b6e14f16a42de52f97f2` |
| MoltenVK (binary, macOS) | `v1.4.2` | `github.com/KhronosGroup/MoltenVK/releases/download/v1.4.2/MoltenVK-macos.tar` (59.5 MB) | `f95765a6229cb7b915990a2890ce12ebe36a730b021545d3d52ae69ce4c4024e` |

### 4.2 Kept content, license, integration (**measured** with `_scripts/extract_probe.py`)

| Dependency | Keep (allowlist) | License (SPDX; file) | Kept | CMake |
|---|---|---|---|---|
| GLFW | `CMakeLists.txt CMake/** include/** src/** deps/wayland/** LICENSE.md` | Zlib; `LICENSE.md` | 84 files, 1.9 MiB | upstream |
| NVRHI | `CMakeLists.txt cmake/** include/** src/**` minus `src/d3d12/** include/nvrhi/d3d12.h`; plus `LICENSE.txt ThirdPartyLicenses.txt` | MIT (+ Vulkan-Headers notice) | 47, 1.0 MiB | upstream |
| Vulkan-Headers | `CMakeLists.txt include/** LICENSE.md LICENSES/**` (drops the 19 MiB `registry/`) | Apache-2.0 OR MIT; `LICENSE.md` | 54, 21.8 MiB | upstream |
| glm | `glm/**` minus `glm/CMakeLists.txt`; plus `copying.txt` | MIT (or Happy Bunny) | 433, 2.1 MiB | Onyx INTERFACE |
| miniaudio | `miniaudio.h miniaudio.c LICENSE` | Unlicense OR MIT-0 | 3, 4.0 MiB | Onyx STATIC |
| Lua | `src/*.c src/*.h src/lua.hpp` minus `src/lua.c src/luac.c` | MIT; extracted from `src/lua.h:500-519` (no license file) | ~60, 0.8 MiB | Onyx STATIC |
| sol2 | `include/** LICENSE.txt` | MIT | 118, 1.1 MiB | Onyx INTERFACE |
| Jolt Physics | `Build/CMakeLists.txt Jolt/** LICENSE`. `Jolt/Shaders/*.h` are **required**: hair sources include them and the build failed without them | MIT | 562, 4.4 MiB | upstream (`Build/`) |
| EnTT | `src/entt/** LICENSE` | MIT | 88, 0.9 MiB | Onyx INTERFACE |
| Dear ImGui | `imgui*.cpp/h imconfig.h imstb_*.h backends/imgui_impl_glfw.* misc/cpp/imgui_stdlib.* misc/debuggers/imgui.natvis LICENSE.txt` | MIT | 17, 4.3 MiB | Onyx STATIC (+ ImGuizmo) |
| ImGuizmo | `src/ImGuizmo.cpp src/ImGuizmo.h LICENSE` | MIT | 3, 0.15 MiB | compiled into the imgui target |
| spdlog | `CMakeLists.txt cmake/** include/** src/** LICENSE` | MIT; the bundled fmt 12.1.0 is MIT with a binary-redistribution exception (`include/spdlog/fmt/bundled/fmt.license.rst`) | 121, 0.9 MiB | upstream |
| nlohmann/json | `single_include/nlohmann/{json,json_fwd}.hpp nlohmann_json.natvis LICENSE.MIT` | MIT | 4, 0.9 MiB | Onyx INTERFACE |
| doctest | `doctest/doctest.h scripts/cmake/{doctest,doctestAddTests}.cmake LICENSE.txt` | MIT | 4, 0.4 MiB | Onyx INTERFACE |
| cgltf | `cgltf.h cgltf_write.h LICENSE` | MIT | 3, 0.25 MiB | Onyx STATIC (one implementation TU) |
| stb | `stb_image.h stb_image_write.h stb_truetype.h stb_rect_pack.h LICENSE`, plus `stb_dxt.h` and `stb_vorbis.c` if adopted | MIT OR Unlicense | 5, 0.6 MiB | same implementation TU |
| MikkTSpace | `mikktspace.c mikktspace.h` | Zlib; extracted from `mikktspace.h:5-21` | 2, 0.06 MiB | Onyx STATIC (C) |
| glslang | see §1.3 | see §1.3 | 125, 5.7 MiB | upstream |
| MoltenVK | `MoltenVK/MoltenVK/dynamic/dylib/macOS/{libMoltenVK.dylib,MoltenVK_icd.json} MoltenVK/LICENSE` | Apache-2.0 | 10.4 MiB (universal) | IMPORTED (macOS only) |

**Totals (measured):** 51.2 MiB raw, 7.5 MB gzipped. A clean build of all vendored code plus the smoke test takes 55.7 s wall (7m45s CPU) with GCC 16 Release, 25.8 s (3m37s CPU) with Clang 23 Release, and about 42 s with Clang ASan+UBSan.

### 4.3 Manifest `Vendor/Vendor.json`

Keys are PascalCase, like Onyx JSON assets. `Kind` is `Source` (the default), `Binary`, or `File` (a single asset).

```json
{
	"FormatVersion": 1,
	"Dependencies": [
		{
			"Name": "Lua", "Version": "5.4.9", "Kind": "Source", "Platforms": [ "Windows", "Linux", "macOS" ],
			"Url": "https://www.lua.org/ftp/lua-5.4.9.tar.gz", "Commit": null, "StripComponents": 1,
			"Sha256": "2335b6c582a52654f94612bf10d2f4672805d05329aa6568b1d8cd9e5c6fb8e6",
			"TreeSha256": "<written by Vendor.py sync, checked by verify>",
			"Keep": [ "src/*.c", "src/*.h", "src/lua.hpp" ], "Exclude": [ "src/lua.c", "src/luac.c" ],
			"License": { "Spdx": "MIT", "Extract": { "File": "src/lua.h",
				"Begin": "Copyright (C) 1994-", "End": "SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE." } }
		}
	]
}
```

### 4.4 `Scripts/Vendor.py` (Python ≥ 3.10, stdlib only; builds never need Python)

- **`sync [Name...]`**: (1) Download to `.cache/vendor/downloads/`. (2) Verify `Sha256`; a mismatch is a hard fail. (3) Extract the `Keep`/`Exclude` matches into staging. Fail if any `Keep` pattern matches nothing, because that means the upstream layout changed. (4) Write `LICENSE` and `VERSION.txt` (Name, Version, Commit, Url, Sha256, TreeSha256; never `VERSION`, which macOS and Windows open for `#include <version>`: `docs/Decisions.md`, 2.amend-5). (5) Swap into `Vendor/<Name>/` atomically.
- **`verify`** (offline; also the CTest `vendor` test): recompute `TreeSha256`, the SHA-256 over sorted `path\0sha256(bytes)\n` lines excluding `VERSION.txt`. Check that every `LICENSE` exists and that no unlisted files are present.
- **`update <Name> --ref <tag|sha>`**: resolve the ref with `git ls-remote`, download, and print the new hashes for review. It never edits pins silently.
- **Safety:** reject absolute paths, `..`, symlinks, hardlinks and devices; use `tarfile` `filter="data"`; send a unique User-Agent.
- **Why `TreeSha256`:** GitHub guarantees stable *contents* for commit archives, but may change compression after six months' notice (docs.github.com). A new archive hash with an unchanged tree hash means "recompressed", which a human then accepts.

### 4.5 CMake integration rules (prototype: `vendor-probe/CMakeLists.txt`)

- **Order:** global settings (§5.1), then `add_subdirectory(Vendor)`, then the Onyx targets.
- **Options:** with `set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)`, directory-scoped **normal** variables override upstream `option()`s. This includes NVRHI's, even though its `cmake_minimum_required(3.11)` predates CMP0077. **Measured:** no override reached the cache, and no install rules were generated.
- **Isolation:** `add_subdirectory(<dir> <bin> SYSTEM EXCLUDE_FROM_ALL)` (CMake 3.25) builds only the targets Onyx links and gives them system includes. MSVC `/external:I`: Ninja/NMake since CMake 3.22, VS generators since 3.24. Onyx-written targets use `target_include_directories(... SYSTEM ...)`.
- **Warnings:** `ox_vendor_silence(<t>)` adds `-w`/`/w`, `SYSTEM ON` and `FOLDER Vendor`. Set `COMPILE_WARNING_AS_ERROR` per Onyx target only, never the global `CMAKE_COMPILE_WARNING_AS_ERROR`.
- **Sanitizers:** vendor code is instrumented too (§5.4).

### 4.6 Per-dependency options (all **measured** on Linux)

- **Vulkan-Headers:** set `VULKAN_HEADERS_ENABLE_TESTS/INSTALL OFF` and add it **before** NVRHI. Otherwise NVRHI `FetchContent`s v1.4.352 from GitHub (`nvrhi/CMakeLists.txt:49-125`). NVRHI compiles fine against 1.4.363.
- **GLFW:** Set `GLFW_BUILD_EXAMPLES/TESTS/DOCS OFF`, `GLFW_INSTALL OFF` and `USE_MSVC_RUNTIME_LIBRARY_DLL OFF`. `GLFW_BUILD_WAYLAND` defaults ON and **hard-fails** without `wayland-scanner` and pkg-config `wayland-client/-cursor/-egl`, `xkbcommon>=0.5.0` (`glfw/src/CMakeLists.txt:67-107,154-161`). Auto-detect these first; the probe chose OFF on this box. X11 needs headers only, because the libraries are dlopened.
- **NVRHI:** `NVRHI_WITH_VULKAN ON`, `NVRHI_WITH_DX12 OFF`, `NVRHI_FETCH_VULKAN_HEADERS OFF`, `NVRHI_INSTALL OFF`, `NVRHI_BUILD_SHARED OFF`, `NVRHI_WITH_VALIDATION ON`. Link targets: `nvrhi` and `nvrhi_vk`.
- **Jolt:** Turn OFF: the `TARGET_*` options, `ENABLE_INSTALL`, `ENABLE_ALL_WARNINGS` (it would add `/WX`/`-Werror`), `OVERRIDE_CXX_FLAGS`, `INTERPROCEDURAL_OPTIMIZATION` and `GENERATE_DEBUG_SYMBOLS`. Keep `USE_STATIC_MSVC_RUNTIME_LIBRARY ON`. Set `CPP_RTTI_ENABLED ON` (G1) and `CPP_EXCEPTIONS_ENABLED ON`; Onyx callbacks invoked from Jolt must still be `noexcept`. Turn **`JPH_USE_DX12/VK/MTL/CPU_COMPUTE` OFF**. They default ON for hair compute, and `JPH_USE_VK` compiles HLSL with the host SDK's `dxc` (`Jolt.cmake:723-784`). The debug-renderer and profiler defines key on `Debug,Release` (`Jolt.cmake:843-934`). Set `DEBUG_RENDERER_IN_DEBUG_AND_RELEASE OFF` and `DEBUG_RENDERER_IN_DISTRIBUTION = NOT OX_DIST`, and do the same for `PROFILER_*`.
- **spdlog:** `SPDLOG_BUILD_EXAMPLE/TESTS OFF`, `SPDLOG_INSTALL OFF`, `SPDLOG_FMT_EXTERNAL OFF`, `SPDLOG_USE_STD_FORMAT OFF`. On MSVC, fmt `static_assert`s on `/utf-8` (`base.h:461-466`); spdlog adds that flag PUBLIC (l.302-305).
- **json:** `JSON_USE_IMPLICIT_CONVERSIONS=0`.
- **ImGui:** `IMGUI_DISABLE_OBSOLETE_FUNCTIONS`. Onyx writes its own NVRHI renderer backend.
- **Lua + sol2:** compile Lua's `.c` files **as C++** (`LANGUAGE CXX`) with PUBLIC `SOL_USING_CXX_LUA=1`. Lua errors then use exceptions instead of `longjmp`, which skips destructors and is unsupported by MSVC ASan. **Measured:** the error test passes. Never define `LUA_USE_DLOPEN`.
- **miniaudio:** Linux: link `${CMAKE_DL_LIBS} m pthread`. macOS: define `MA_NO_RUNTIME_LINKING` and link CoreFoundation, CoreAudio and AudioToolbox. Runtime linking "may not pass Apple's notarization" (`miniaudio.h:485-489`).

### 4.7 Pitfalls

- **V1:** 31 kept files use CRLF line endings (29 in sol2, plus `imgui.natvis` and spdlog's config template). The repo-wide `* text=auto eol=lf` would rewrite them and break `TreeSha256`. Add `/Vendor/** -text` to `.gitattributes`.
- **V2:** CMake ≥ 3.28 scans every C++20 source for modules (a `.ddi` step, CMP0155, observed). Set `CMAKE_CXX_SCAN_FOR_MODULES OFF`.
- **V3:** commit `libMoltenVK.dylib` (10.4 MiB) so macOS builds stay offline. Consider Git LFS only if version bumps become frequent.

## 5. CMake

### 5.1 Layout and global settings (proposal)

- **Layout:** Root: `CMakeLists.txt`, `CMakePresets.json` (v8), `cmake/{OnyxOptions,OnyxCompilerSettings,OnyxShaders,OnyxPackaging}.cmake`. Directories: `Vendor/`, `Onyx/` (engine STATIC, `Source/oxpch.h`, `Resources/`), `OnyxShaderTools/` (glslang wrapper), `Tools/OnyxShaderCompiler/`, `OnyxEditor/`, `OnyxPlayer/`, `Tests/`, `Scripts/`. All executables go to `${CMAKE_BINARY_DIR}/bin`, next to `Resources/`.
- **Global settings, in this order and before any target:** (1) `cmake_minimum_required(VERSION 3.28)`. Ubuntu 24.04 ships 3.28.3; all vendored minimums are ≤ 3.22.1. (2) C++20 with `CMAKE_CXX_EXTENSIONS OFF`, `CMAKE_CXX_SCAN_FOR_MODULES OFF` and `CMAKE_POLICY_DEFAULT_CMP0077 NEW`. (3) `CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"`, plus `CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>"`. Embedded means `/Z7` (CMake 3.25, CMP0141), which ccache needs.
- **Options:** `OX_DIST`: no editor, asserts or profiling; LTO on. `OX_SANITIZE`: `Address;Undefined` or `Thread`. `OX_USE_CCACHE` and `OX_USE_LLD`: auto-detected. `OX_BUILD_TESTS`: defaults to `NOT OX_DIST`. All are applied before `add_subdirectory(Vendor)`.

### 5.2 Presets (`CMakePresets.json` v8 = CMake 3.28; workflow presets need v6+)

| Configure preset | Generator | Key settings |
|---|---|---|
| `linux-{gcc,clang}-{debug,release,relwithdebinfo,dist}` | Ninja | Compiler; `CMAKE_BUILD_TYPE`; dist = Release + `OX_DIST=ON` |
| `linux-clang-asan`, `linux-clang-tsan` | Ninja | RelWithDebInfo + `OX_SANITIZE=Address;Undefined` / `Thread`; TSan runs tests with `-LE gpu` because driver threads are noisy |
| `windows-msvc-{debug,release,relwithdebinfo,dist}` | Ninja | `cl`; `architecture`/`toolset` with `strategy: external` (VS developer environment) |
| `vs2022` | Visual Studio 17 2022 | Multi-config, for IDE users |
| `macos-{debug,release,dist}` | Ninja | `CMAKE_OSX_ARCHITECTURES=arm64;x86_64`; `CMAKE_OSX_DEPLOYMENT_TARGET=12.0` (MoltenVK v1.4.2 minimum) |

- **Base preset (hidden):** `binaryDir ${sourceDir}/build/${presetName}`, `CMAKE_EXPORT_COMPILE_COMMANDS ON`, and a `condition` on `${hostSystemName}`.
- **Build/test/workflow presets:** build and test presets mirror the configure presets; workflow `ci-linux` runs configure → build → test.
- **Never committed:** `CMakeUserPresets.json`.

### 5.3 Warnings (Onyx targets only: INTERFACE target `OnyxWarnings` + `COMPILE_WARNING_AS_ERROR ON`)

- **GCC/Clang:** `-Wall -Wextra -Wpedantic -Wshadow -Wnon-virtual-dtor -Wold-style-cast -Wcast-align -Woverloaded-virtual -Wconversion -Wsign-conversion -Wformat=2 -Wimplicit-fallthrough`. Clang also gets `-Wnull-dereference`; GCC gets `-Wduplicated-cond -Wduplicated-branches -Wlogical-op`. GCC's `-Wnull-dereference` is flow-sensitive: it runs only at `-O2` and `-O3` and, once EnTT's const `registry::get` is inlined, reports false positives through it (**measured**, GCC 16 in WP 3.3: 6 of the 7 Scene objects and the WP 3.0 test skeleton failed `linux-gcc-release` on it alone, and nothing with `-Wno-null-dereference`), so GCC never gets it (`3.amend-6`, Decisions S-j). **Measured:** the smoke target is clean with this set + `-Werror` against every vendored header. Exclude `-Wdouble-promotion`: Clang fires it on every `float == doctest::Approx(...)` (**measured**).
- **MSVC:** `/W4 /permissive- /utf-8 /Zc:__cplusplus /Zc:preprocessor /Zc:inline /EHsc /w14265 /w14062 /w14242 /w14254 /w14287 /w14296 /w14826`.

### 5.4 Build speed and hardening

- **PCH:** `target_precompile_headers(Onyx PRIVATE Source/oxpch.h)`; give each executable its own PCH, because `REUSE_FROM` needs identical flags. ccache needs `sloppiness = pch_defines,time_macros,include_file_mtime,include_file_ctime`. Clang also needs `-Xclang -fno-pch-timestamp`, which CMake doesn't add (checked `build.ninja`).
- **ccache:** `find_program(ccache sccache)` → `CMAKE_{C,CXX}_COMPILER_LAUNCHER`, set before any target.
- **lld (Linux):** `check_linker_flag(CXX -fuse-ld=lld)` → `add_link_options`. `CMAKE_LINKER_TYPE` needs CMake 3.29.
- **LTO (Dist):** `check_ipo_supported()`, then `CMAKE_INTERPROCEDURAL_OPTIMIZATION ON` before Vendor. Clang LTO on Linux needs lld plus `llvm-ar` and `llvm-ranlib` (GCC LTO: `gcc-ar` and `gcc-ranlib`). `check_ipo_supported` ignores `add_link_options` (probed in WP 2.0), so its test project gets `-fuse-ld=lld` through `CMAKE_<LANG>_FLAGS` inside a `block()` exactly when the build links with lld.
- **LTO archivers:** static libraries of LTO objects need the compiler's own archiver and ranlib, which CMake looks up as `CMAKE_<LANG>_COMPILER_AR` and `_RANLIB` only for compilers that need such a wrapper (`gcc-ar`, `llvm-ar`); Apple's `ar` and `ranlib` read LTO objects through libLTO. Measured in WP 2.0: with only the archiver, the IPO archive rule failed (`CMAKE_C_COMPILER_RANLIB-NOTFOUND: command not found`), so configure requires both for GCC and non-MSVC Clang (MSVC, clang-cl and Apple Clang exempt). The dev box lacks `llvm-ar` and `llvm-ranlib`, so `linux-clang-dist` stops at configure there (Dependencies §8).
- **Sanitizers:** cover all targets. MSVC `/fsanitize=address` is incompatible with `/RTC`, incremental linking, Edit-and-Continue, coroutines and non-ASan PCHs (MS Learn), so strip `/RTC1` in that preset. MSVC ASan supports `/MT` from 17.7.
- **clangd:** point `.clangd` `CompilationDatabase` at `build/<preset>`.

### 5.5 Tests (CTest + doctest)

- **Executables:** one doctest executable per label: `OnyxUnitTests` (`unit`), `OnyxGpuTests` (`gpu`), `OnyxGoldenTests` (`golden`, image diff).
- **Registration:** `doctest_discover_tests(<t> PROPERTIES LABELS <label>)`. Avoid `ADD_LABELS 1`, which runs the binary once per test case at build time (`doctestAddTests.cmake:61-70`).
- **GPU tests:** `gpu` and `golden` set `ENVIRONMENT VK_LOADER_DRIVERS_SELECT=lvp*`. This forces lavapipe without machine-specific paths (loader 1.3.234+, `LoaderInterfaceArchitecture.md:820-845`).
- **Other labels:** `vendor` runs `Vendor.py verify`; `packaging` checks archive determinism and the Linux glibc ceiling (§6.2).

### 5.6 Shader custom command (pattern verified in `depfile-probe/`)

```cmake
# ox_add_shader(TARGET OnyxShaders SOURCE Lighting/Pbr.frag DEFINES ...) expands to:
add_custom_command(OUTPUT <bin>/Resources/Shaders/Pbr.frag.spv
	COMMAND $<TARGET_FILE:OnyxShaderCompiler> -S frag -o <out> --depfile <out>.d -I Onyx=<dir> ...
	MAIN_DEPENDENCY <src> DEPENDS OnyxShaderCompiler DEPFILE <out>.d VERBATIM)
```

- **DEPFILE support:** Ninja (always), Makefiles (CMake 3.20+), Visual Studio and Xcode (3.21+), per the `add_custom_command` docs.
- **Source lists:** use explicit lists or `file(GLOB ... CONFIGURE_DEPENDS)`.

## 6. Packaging and export

### 6.1 Common

- **`.oxpak` layout:** Header: magic `OXPAK`, version, TOC offset/size and TOC CRC-32. TOC: sorted, normalized UTF-8 `/` paths, each with `{ Offset, Size, Crc32 }`. Data: 16-byte aligned, little-endian, uncompressed in v1.
- **`.oxpak` rules:** Output is byte-identical per project, which makes a golden export test possible. Paths that
  collide case-insensitively, also through a directory (`textures/B.png` beside `Textures/A.png`, decision H-b of WP
  2.4), are rejected. CRC-32 covers corruption. The byte layout, its validation and the writer's choices where the
  format leaves room (the TOC at the next 16-byte boundary, contiguous paths in entry order, zero-size entries sharing
  an offset) are recorded in Design/Core.md §3.2. Any future content cache uses SHA-256 checked against NIST test
  vectors.
- **Player startup:** never rely on the CWD. On macOS, GLFW `chdir`s into `Contents/Resources` (`glfw/src/cocoa_init.m:69`), so set `GLFW_COCOA_CHDIR_RESOURCES = GLFW_FALSE`. Find the executable with `GetModuleFileNameW`, `/proc/self/exe` or `_NSGetExecutablePath`+`realpath`, then load the first match: (1) `--project <dir|.oxpak>`; (2) `<exeDir>/<ExeStem>.oxpak` (macOS: `<bundle>/Contents/Resources/Game.oxpak`); (3) otherwise report an error and exit with a non-zero code.
- **Export:** the editor copies the prebuilt `OnyxPlayer` from its `bin/` (renamed), writes the `.oxpak`, and collects every `Vendor/<Name>/LICENSE` into `LICENSES/`. v1 exports for the host platform only.

### 6.2 Linux

- **Layout:** `MyGame/{MyGame, MyGame.oxpak, LICENSES/}`.
- **No RPATH needed (measured):** `NEEDED` lists only `libc`, `libm`, `libstdc++`, `libgcc_s` and `ld-linux`. Everything else is dlopened: `libvulkan.so.1` (the loader docs prescribe the versioned name), X11/Wayland, and ALSA/Pulse/JACK. If a shared library is ever shipped, use `$ORIGIN/lib`.
- **glibc baseline (measured):** a binary built on Tumbleweed needs **GLIBC_2.44** (`cosh`/`sinh` need 2.44, `sqrtf`/`atan2f` 2.43), but Ubuntu 24.04 ships 2.39. Build releases in an Ubuntu 24.04 container; a `packaging` test asserts the highest required `GLIBC_` version is ≤ 2.39.

### 6.3 Windows

- **Layout:** `MyGame/{MyGame.exe, MyGame.oxpak, LICENSES/}`. No redistributable is needed (D10).
- **Vulkan loader:** GPU drivers install `vulkan-1.dll` into `System32`. Don't ship it; Khronos "strongly discourages" bundling the loader (`LoaderApplicationInterface.md:226-262`).
- **Executable:** `WIN32_EXECUTABLE` + `/ENTRY:mainCRTStartup`, keeping the standard `main`. Embed a manifest with UTF-8 `activeCodePage`, `supportedOS` for Windows 10/11, and `longPathAware`. GLFW sets per-monitor-v2 DPI awareness itself (`win32_init.c:666`).
- **Signing:** unsigned binaries trigger SmartScreen; Authenticode signing is a manual release step.

### 6.4 macOS (by design)

- **Bundle** (`MyGame.app/Contents/`): `Info.plist`: `CFBundleExecutable`, `CFBundleIdentifier`, `LSMinimumSystemVersion 12.0`, `NSHighResolutionCapable`. `MacOS/MyGame`: universal binary, `LC_RPATH @executable_path/../Frameworks`. `Frameworks/libMoltenVK.dylib`: install name `@rpath/libMoltenVK.dylib`. `Resources/`: `Game.oxpak` and `AppIcon.icns`.
- **Vulkan loading (D12):** dlopen in order `$OX_VULKAN_LIBRARY`, then `libvulkan.1.dylib` (SDK/Homebrew, for validation layers in development), then `@executable_path/../Frameworks/libMoltenVK.dylib`. Pass the resulting `vkGetInstanceProcAddr` to `glfwInitVulkanLoader()` and to the vulkan.hpp dispatcher. Onyx must do this itself, because: GLFW otherwise loads its own copy; static NVRHI loads nothing (`nvrhi/src/vulkan/vulkan-device.cpp:28-47`); vulkan.hpp never searches the bundle (`vulkan.hpp:23315-23345`).
- **Portability:** Enable `VK_KHR_portability_enumeration` + `VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR` only when the extension is listed. Behind a loader, MoltenVK (`is_portability_driver: true`) is otherwise hidden (`LoaderDriverInterface.md:1496-1505`). Always enable `VK_KHR_portability_subset` when it is reported. NVRHI has no Apple handling, so Onyx owns instance and device creation.
- **If a loader is ever bundled** (a new pin): add `Frameworks/libvulkan.1.dylib` and `Resources/vulkan/icd.d/MoltenVK_icd.json` with `"library_path": "../../../Frameworks/libMoltenVK.dylib"`. The path is relative to the JSON file, and the bundle is searched first (`LoaderDriverInterface.md:505-540,735-745`).
- **Signing:** (1) Sign inside-out (dylibs, then the app) with `codesign --force --options runtime --timestamp -s "Developer ID Application: …"`. (2) Notarize with `xcrun notarytool submit --wait`, then staple with `xcrun stapler staple`. Ad-hoc signing (`-s -`) suffices locally, and Apple Silicon requires at least that. Re-sign after `install_name_tool`.

## 7. Risks and open items

| Risk / item | Impact | Mitigation / resolution |
|---|---|---|
| NVRHI lists only Windows and Linux (`README.md:7`) | The macOS renderer may hit untested paths | Renderer design checks the needed Vulkan 1.3 features against MoltenVK 1.4.2; a macOS CI smoke test once hardware exists |
| Windows and macOS not executable here | Packaging, signing, MSVC flags and depfile escaping are unverified | Windows (MSVC Ninja + `vs2022`) and macOS CI before v1, plus the `packaging` tests |
| Tumbleweed-built Linux binaries need glibc 2.44 | Exports from the dev box fail on Ubuntu 24.04 | Build releases in an Ubuntu 24.04 container, enforced by the glibc-ceiling test |
| No texture compression | About 4× the VRAM of BC7 on texture-heavy scenes | v1.x: BC5/BC4 via the pinned `stb_dxt`; BC7 needs a new pin |
| HDR values above the FP16 maximum (H1) | Inf/NaN in IBL | Clamp before half conversion; a unit test with the kloofendal file |
| glslang's depfile escaping on Windows (G5) | Spurious rebuilds or Ninja parse errors | The Onyx CLI writes its own gcc-style depfile; covered by a Windows CI test |
| GitHub recompresses archives | `Sha256` mismatch when re-fetching | `TreeSha256` tells recompression apart from tampering (§4.4) |
| MoltenVK without a bundled loader (D12) | No validation layers in shipped macOS builds | Accepted for v1; revisit only if needed (requires pinning Vulkan-Loader) |
