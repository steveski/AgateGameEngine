# Onyx Dependencies

Status: final v1 dependency plan, Phase 1 (Design), 2026-12-02, with the user's Phase 1 gate answers (Arch §0).
Companion of `docs/Architecture.md` (Arch §3.5, D19, D20, D26, D27). Facts come from `docs/Research/AssetsAndBuild.md`
§4 (cited as `Assets`), `RHI.md` §2/§6/§8, `SimulationScripting.md` §1/§3/§4 (`Sim`) and `Automation.md` §5 (`Auto`).
Archive hashes were measured during research.

## 1. Policy

- **Pins are locked by the user.** Adding a dependency, data file with a new license, or changing a pin needs user
  approval at a phase gate and a `docs/Decisions.md` entry. At the Phase 1 gate (2026-12-02, Arch §0) the user
  approved asio (§4, U1), the release containers (§8, U3), the download hosts (U6, below) and the data additions
  `MiniaudioTestData`, `stb_vorbis.c`, `GltfSampleAssets` and `FontLicenses` (§3); at the Phase 2 gate (2026-12-16)
  the data addition `Cereal` (§3) and the `License` of `GLFW` that carries the Wayland notices (§2; `docs/Decisions.md`,
  O-a and O-b).
- **Download sources** (Arch D105). The user allows official documentation and specifications, the GitHub sources of
  the pinned dependencies and the Hazel repository (style only). Two pins live elsewhere, and the user approved their
  hosts at the Phase 1 gate (U6): `www.lua.org` (the Lua 5.4.9 release archive; the pin has no GitHub release archive)
  and `dl.polyhaven.org` (the two 2k HDRIs; the brief links polyhaven.com/hdris). They count as "download hosts the
  user approved at a gate" in hard rule 2 (Arch §17.1). The approval is data, not convention (Arch D115): `Vendor.json`
  `ApprovedHosts` lists GitHub's archive and release hosts plus these two, and `Vendor.py` refuses to download from any
  other host (redirects included). With U3 the user also approved the container sources of §8: the digest-pinned
  `docker.io/library/ubuntu:24.04` image and Ubuntu packages from `snapshot.ubuntu.com` (Arch D45). Every download
  lands under `.cache/` inside the repository.
- **Vendored, built from source, offline.** Every third-party file lives under `Vendor/<Name>/` exactly as extracted
  from the pinned archive (allowlist, no edits). Builds never download anything; `FetchContent`, `ExternalProject` and
  `file(DOWNLOAD)` are banned by a lint test. Sources are committed, so every worktree builds offline.
- **No patches.** v1 uses every dependency unmodified. Configuration and implementation glue that Onyx writes lives in
  `Vendor/Integration/` (§5), never inside an upstream tree.
- **Isolation.** Each dependency is added with `add_subdirectory(<dir> <bin> SYSTEM EXCLUDE_FROM_ALL)` or an
  Onyx-written target with `SYSTEM` includes; vendor targets get `-w`/`/w` and never `COMPILE_WARNING_AS_ERROR`
  (`ox_vendor_silence`). The one non-SYSTEM vendor include directory is `OnyxLuaHeaders`' generated Lua forwarding
  headers (§5, Arch D99): `CPATH` directories precede `-isystem` ones, so only a plain `-I` keeps a host Lua out, and
  each forwarding header declares itself a system header (`#pragma GCC system_header` under `__GNUC__`, MSVC's `#pragma
  system_header` under `_MSC_VER`; an unguarded GCC pragma is MSVC warning C4068, an error under `/W4` with warnings as
  errors). Sanitizers instrument vendor code too; a third-party sanitizer report is exempted only by a
  known-issue-backed entry in `Tests/Sanitizers/` (ASan, LSan and TSan suppressions compiled into every executable, a
  preset-wide compile-time `-fsanitize-ignorelist` for UBSan and ASan instrumentation, Arch D98). Global settings (Arch
  §3.3), the sanitizer flags and the ignorelist included, precede `add_subdirectory(Vendor)`, and
  `CMAKE_POLICY_DEFAULT_CMP0077 NEW` lets plain variables override upstream options.
- **Licenses.** Every entry records its SPDX license; all are permissive. An export copies the licenses of every entry
  whose `Distribution` is `Player` into `LICENSES/`, which holds third-party texts only: the engine has no license of
  its own (U2: proprietary, all rights reserved; the repository has no `LICENSE` file).

## 2. Source dependencies (the locked pins)

`Distribution`: **Player** = linked into `Onyx` and shipped in exported games; **Editor** = editor and `OnyxTools` only;
**Build** = build-time host tools only; **Test** = test executables only.

| Name (`Vendor/<Name>`) | Pin → commit | Upstream archive | Archive SHA-256 | License (SPDX) | Purpose | Distribution |
|---|---|---|---|---|---|---|
| `GLFW` | `3.5.1` → `d9d6f0f1f967` | `github.com/glfw/glfw/archive/refs/tags/3.5.1.tar.gz` | `5234f4f29473e9a06bc7847d8371858dd135d38466eeeaa652fdc9f8f9ff0c20` | Zlib, with MIT for the Wayland protocol files `deps/wayland/*.xml` compiled in with `OX_GLFW_WAYLAND`, whose nine notices its `LICENSE` carries (`Spdx` `Zlib AND MIT`; `License.Files` joins `LICENSE.md` and the `<copyright>` range of each protocol file, §7.1) | Windows, input, Vulkan surfaces | Player |
| `NVRHI` | `648f745142a929a1a61c91799a3be1f6969bbcf8` | `github.com/NVIDIA-RTX/NVRHI/archive/<sha>.tar.gz` | `acde87c5a72199eae1335df8c2e421c3ca59cebbf240dd86282274d0e758a9ce` | MIT | Rendering abstraction (Vulkan backend only) | Player |
| `VulkanHeaders` | `vulkan-sdk-1.4.363.0` (= `v1.4.363`) → `6802bb4733b6` | `github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/vulkan-sdk-1.4.363.0.tar.gz` | `4a078be12bef21cfebc09d878b77a63cff9d68f899254a0b00d0e37ef73e7f7e` | Apache-2.0 OR MIT | Vulkan and vulkan.hpp headers | Player (headers) |
| `GLM` | `1.0.3` → `8d1fd52e5ab5` | `github.com/g-truc/glm/archive/refs/tags/1.0.3.tar.gz` | `6775e47231a446fd086d660ecc18bcd076531cfedd912fbd66e576b118607001` | MIT | Math | Player (headers) |
| `Miniaudio` | `0.11.26` → `877ea4a7c260` | `github.com/mackron/miniaudio/archive/refs/tags/0.11.26.tar.gz` | `838ba55a21c9142adf7b76bdc4351e5cd8b7ae128f46b25ec25f94ae9969c600` | Unlicense OR MIT-0 | Audio engine, decoders | Player |
| `Lua` | `5.4.9` | `www.lua.org/ftp/lua-5.4.9.tar.gz` | `2335b6c582a52654f94612bf10d2f4672805d05329aa6568b1d8cd9e5c6fb8e6` | MIT | Scripting VM | Player |
| `Sol2` | `v3.5.0` → `9190880c593d` | `github.com/ThePhD/sol2/archive/refs/tags/v3.5.0.tar.gz` | `86c0f6d2836b184a250fc2907091c076bf53c9603dd291eaebade36cc342e13c` | MIT | C++ ↔ Lua binding | Player (headers) |
| `JoltPhysics` | `v5.7.0` → `cf16769bb0ed` | `github.com/jrouwe/JoltPhysics/archive/refs/tags/v5.7.0.tar.gz` | `9a0a405f2375dc4bd9f72486c56e1cbc7794c6a62e42fc48fadea45dfc93dacc` | MIT | Physics | Player |
| `EnTT` | `v3.16.0` → `b4e58bdd364a` | `github.com/skypjack/entt/archive/refs/tags/v3.16.0.tar.gz` | `7d7b4037b737992342049ffab14f22fa10243e01664f8c3a0657aa247ac52f71` | MIT | ECS | Player (headers) |
| `ImGui` | `v1.93.1-docking` → `144727fad6de` | `github.com/ocornut/imgui/archive/refs/tags/v1.93.1-docking.tar.gz` | `055a0b9023905e7ad9c0852706a7b19ca4cc8a34e56f4b25732edb9d8efda961` | MIT (fonts: §3) | Editor UI with docking | Editor (fonts: Player) |
| `ImGuizmo` | `5b473bc30438dc128520b90b688745bca85c4a91` | `github.com/CedricGuillemet/ImGuizmo/archive/<sha>.tar.gz` | `a266af89749e7098a5c54c93da2ef03631963bf1f6bd5cb4433e39f5dd0fd17c` | MIT | Translate/rotate/scale gizmos | Editor |
| `Spdlog` | `v1.17.0` → `79524ddd08a4` | `github.com/gabime/spdlog/archive/refs/tags/v1.17.0.tar.gz` | `d8862955c6d74e5846b3f580b1605d2428b11d97a410d86e2fb13e857cd3a744` | MIT (bundled fmt 12.1.0: MIT with binary-redistribution exception; `License.Files` joins spdlog's `LICENSE` and fmt's `fmt.license.rst`, §7.1) | Logging; fmt is Onyx's formatter (`std::format` is banned) | Player |
| `NlohmannJson` | `v3.12.0` → `55f93686c015` | `github.com/nlohmann/json/archive/refs/tags/v3.12.0.tar.gz` | `4b92eb0c06d10683f7447ce9406cb97cd4b453be18d7279320f7b2f025c10187` | MIT | JSON data model | Player (headers) |
| `Doctest` | `v2.5.3` → `2d0a9359a60c` | `github.com/doctest/doctest/archive/refs/tags/v2.5.3.tar.gz` | `174ebc4e769928959614789c5b4e9c3d0a0f81a62bb608756b127bfebfb21331` | MIT | Unit-test framework | Test |
| `Cgltf` | `v1.15` → `360db1a95480` | `github.com/jkuhlmann/cgltf/archive/refs/tags/v1.15.tar.gz` | `84e352092e5cd6aab7f66de62ddb66beb5e6f18d412ca9d12950d7a55bfef25a` | MIT | glTF 2.0 import; `cgltf_write.h` is compiled and smoke-tested only (synthetic test files come from `GltfDocument`) | Editor, Test |
| `Stb` | `6b5799bae8a1fe3792691ef4b72ae26434c3e799` | `github.com/nothings/stb/archive/<sha>.tar.gz` | `87e9ecd2d2e0cb8fa35bf5a93ea6ca3999595ea4f0a4738ed1aac0a34cbd4da9` | MIT OR Unlicense | `stb_image` (import), `stb_image_write` (PNG), `stb_truetype` (SDF glyphs) as locked; `stb_vorbis.c` (OGG for miniaudio, 195 KiB, same commit) is a data addition the user accepted at the Phase 1 gate (Arch §0) | Player (write, truetype, vorbis); Editor (image) |
| `MikkTSpace` | `3e895b49d05ea07e4c2133156cfa94369e19e409` | `github.com/mmikk/MikkTSpace/archive/<sha>.tar.gz` | `aeba65ddee85a679133d510d71d00b108f603752f90b15b9ecf7777033f6e351` | Zlib (extracted from `mikktspace.h:5-21`) | Tangent generation at import | Editor |
| `Glslang` | `16.6.0` → `e1b562a8bed2` | `github.com/KhronosGroup/glslang/archive/refs/tags/16.6.0.tar.gz` | `9c09b901149c729df745057dafa815278aaa101b84d2b6e14f16a42de52f97f2` | BSD-3-Clause, BSD-2-Clause, MIT, Apache-2.0, AML-glslang (the preprocessor, `glslang/MachineIndependent/preprocessor/`), MIT-Khronos-old (`SPIRV/GLSL.*.h`, `SPIRV/NonSemanticShaderDebugInfo.h`); `glslang_tab.cpp` GPL-3.0-or-later with the Bison exception; `LICENSE.txt` holds every text | GLSL → SPIR-V at build time | Build |

The manifest stores full commit SHAs; the 12-character prefixes above are the measured tag commits (Assets §4.1).
Measured totals for the 18 source pins: 51.2 MiB raw, 7.5 MB gzipped; a clean build of all of them takes 25.8 s with
Clang 23 and 55.7 s with GCC 16 (Release, 12 cores).

## 3. Binaries and data files

| Name (`Vendor/<Name>`) | Kind | Source and pin | SHA-256 | License | Purpose | Distribution |
|---|---|---|---|---|---|---|
| `MoltenVK` | Binary (macOS only) | `github.com/KhronosGroup/MoltenVK/releases/download/v1.4.2/MoltenVK-macos.tar` | `f95765a6229cb7b915990a2890ce12ebe36a730b021545d3d52ae69ce4c4024e` | Apache-2.0 (the dylib also contains cereal, BSD-3-Clause, whose notice the tar lacks; the `Cereal` entry carries it) | Vulkan on Metal; universal `libMoltenVK.dylib` (10.4 MiB) loaded directly (Assets D12) | Player (macOS) |
| `Cereal` | File (macOS only), one download | cereal's `LICENSE` from `github.com/USCiLab/cereal` at commit `a56bad8bbb770ee266e930c95d37fff2a5be7fea` (`raw.githubusercontent.com/USCiLab/cereal/<commit>/LICENSE`, 1,542 bytes), the revision that MoltenVK v1.4.2 builds with: the whole content of its `ExternalRevisions/cereal_repo_revision`, the file that MoltenVK's `ExternalRevisions/README.md` names for cereal's commit (§7.1); a data addition the user approved at the Phase 2 gate (Arch §0; `docs/Decisions.md`, O-a, W-a) | `58604a126af6a671ea390ee3d5b3e42228aa59b2858fb7af1d5b20b31739ccbb` (`Vendor.py update Cereal --source 1`, 3.amend-8) | BSD-3-Clause; `License.Files` names the downloaded `LICENSE`, so `Vendor/Cereal/LICENSE` (1,563 bytes) carries the text under a `----- LICENSE -----` line | The notice of the cereal code compiled into `libMoltenVK.dylib` (the serialization library of MoltenVK's pipeline cache), which clause 2 of BSD-3-Clause requires in a binary redistribution and the MoltenVK tar lacks | Player (macOS) |
| `PolyHaven` | File, two `Sources` (§7.1) | `dl.polyhaven.org/file/ph-assets/HDRIs/hdr/2k/studio_small_09_2k.hdr` and `…/2k/kloofendal_48d_partly_cloudy_puresky_2k.hdr` | `36724313c0fc66dab126ff90f081b85a0b1ef47be65eda1417bd20b033f0573f`, `5244534e9cf5b606f2ff513aa00ddb161b0a4826ffd88a0d3bd03ac29247d198` | CC0-1.0 (the downloads carry no license file; the notice is inline `License.Text`, §7.1) | `Builtin/Environments/Studio` and `Outdoor` (11.8 MB), cooked at build time | Player |
| (`ImGui`) fonts | File, inside the ImGui pin | `misc/fonts/Roboto-Medium.ttf`, `misc/fonts/Cousine-Regular.ttf` | Covered by the ImGui `TreeSHA256` | Apache-2.0; OFL-1.1 (per ImGui `docs/FONTS.md`) | `Builtin/Fonts/Default` and `Mono`, also the editor UI fonts (D26) | Player |
| `FontLicenses` | File, two `Sources` (§7.1): a member of the Vulkan-Headers archive and one download; `License.Files` joins both texts into one `LICENSE` | The Apache-2.0 text is copied from the pinned Vulkan-Headers archive (`LICENSES/Apache-2.0.txt`, written as `Apache-2.0.txt`, byte-identical to `www.apache.org/licenses/LICENSE-2.0.txt`, SHA-256 `cfc7749b96f63bd31c3c42b5c471bf756814053e847c10f3eb003417bc523d30`, no new download); Cousine `OFL.txt` (with the copyright line) from `github.com/google/fonts` at commit `a3ce071dcb9e6fee84b92523b8064a9eee8742ad`, pinned by WP 2.1 (`raw.githubusercontent.com/google/fonts/<commit>/ofl/cousine/OFL.txt`, 4,387 bytes; a data addition the user accepted at the Phase 1 gate, Arch §0); its copyright line names the 2026 Cousine Project Authors, not the 2010 Google notice of the shipped `Cousine-Regular.ttf` (`docs/KnownIssues/KI-2.1-4.md`) | Apache: the member's own hash, as stated; OFL: `b81c4d4dc0a9f72c9155e78187316e016e2012a8102468804173dc61468b906d` (`Vendor.py update FontLicenses --source 2`, WP 2.1) | `Apache-2.0 AND OFL-1.1` | The full license texts the ImGui tree lacks; required to ship the fonts | Player |
| `GltfSampleAssets` | File, 53 `Sources` (§7.1): one `raw.githubusercontent.com` download per kept file, each with an `As` path `Models/<Model>/…` (a `Source` entry takes archive sources only, and the repository archive is several GB) | `github.com/KhronosGroup/glTF-Sample-Assets` at commit `e124e8d8d7330a5372bc2b4d00d39a4a9d7997ea`, pinned by WP 2.1 (not a pinned dependency: a data addition the user accepted at the Phase 1 gate, Arch §0) | One per source, in `Vendor.json`; 53 files, 22,001,930 bytes (21.0 MiB, under the 30 MiB limit) | `CC0-1.0 AND CC-BY-4.0`: CC0-1.0 for the model files of TextureTransformTest and NormalTangentTest, CC-BY-4.0 for the other five models and every model's `LICENSE.md` and `metadata.json`; `License.Files` joins the seven `Models/<Model>/LICENSE.md` | Import, golden and fidelity tests: TextureTransformTest, NormalTangentTest, NormalTangentMirrorTest, MetalRoughSpheres, AlphaBlendModeTest, EmissiveStrengthTest, LightsPunctualLamp | Test (never exported; attributions in `Tests/Data/Notice.md`) |
| `MiniaudioTestData` | Source subset | The pinned miniaudio `0.11.26` archive (same URL and archive SHA-256 as `Miniaudio`); keeps `data/48000-stereo.ogg` (483 KiB), `data/16-44100-stereo.flac` (1.7 MiB), `data/README` | Archive as `Miniaudio`; `TreeSHA256` `050d3d7c836020a60984148a92f59feab35e26fd8f6e0bb11539a4ebcfe990e8` (3 files, 2,292,704 bytes) | Public domain (`data/README`; no attribution required): `Spdx` `LicenseRef-PublicDomain` (SPDX has no identifier for a bare public-domain dedication), `License.File` `data/README` | OGG Vorbis and FLAC decoder and streaming tests (Design/Audio.md §14): Onyx cannot write either format, and the Feature Test uses Onyx-generated WAVs | Test |

Excluded on purpose: DamagedHelmet (contains a CC-BY-NC-4.0 component) and BoxTextured (carries a Cesium trademark);
`stb_rect_pack` and `stb_dxt` (no v1 use); SPIRV-Tools (Assets D3: +43 s per clean build, Python dependency; the
validation layer already runs `spirv-val`); an MP3 fixture (none with a redistributable license exists in the pins, so
v1 does not import MP3, Arch D42). `MiniaudioTestData` and `stb_vorbis.c` add no pin and `GltfSampleAssets` and the
Cousine `OFL.txt` add sources: the user accepted all four at the Phase 1 gate (Arch §0 lists each with its source,
license, size and purpose). `Cereal` adds a source too, which the user approved at the Phase 2 gate (O-a; Arch §0
lists it the same way).

## 4. Pin added at the Phase 1 gate (U1)

| Name | Pin | Upstream | License | Purpose | Distribution |
|---|---|---|---|---|---|
| `Asio` | `asio-1-39-0` → `190a8d8daf1cc62909b4e0c72ff491ba264ca98e` | `github.com/chriskohlhoff/asio/archive/<sha>.tar.gz` (archive SHA-256 `4360b3334e8aace1f07b0bec09704ccd44f854a09caaebcadc3ecc8dfb674447`, recorded with `Vendor.py update` in WP 2.1) | BSL-1.0 | Loopback TCP transport of the editor's automation endpoint (Auto D9) | Editor |

The user approved asio at the Phase 1 gate, so it is a locked pin like those of §2 (Arch D27); WP 2.1 vendors it. Keep
`include/asio.hpp`, `include/asio/**`, `LICENSE_1_0.txt`, `COPYING` (685 files, 6,009,467 bytes; 7.2 MB on disk).
Header-only INTERFACE target `OnyxAsio`, linked PRIVATE by `OnyxEditorLib` on every platform; defines `ASIO_STANDALONE`,
`ASIO_NO_DEPRECATED`, `ASIO_NO_DEFAULT_LINKED_LIBS` and links `Threads::Threads` (asio's POSIX implementation uses
pthreads); on Windows `_WIN32_WINNT=0x0A00` and explicit `ws2_32 mswsock`. Included only by
`OnyxEditor/…/Automation/TCPTransport.cpp` (measured: that TU compiles in 1.5 s at -O0) and the vendor smoke source
`Tests/Vendor/VendorSmoke.cpp` (Design/Testing.md §9.6).

## 5. Kept paths and CMake integration

| Name | Keep (allowlist; everything else is dropped) | Integration |
|---|---|---|
| GLFW | `CMakeLists.txt CMake/** include/** src/** deps/wayland/** LICENSE.md` | Upstream CMake → `glfw`. `GLFW_BUILD_EXAMPLES/TESTS/DOCS=OFF`, `GLFW_INSTALL=OFF`, `USE_MSVC_RUNTIME_LIBRARY_DLL=OFF` (D20). `GLFW_BUILD_WAYLAND` from `OX_GLFW_WAYLAND` detection (RHI §6; AUTO builds it when `wayland-scanner` and the pkg-config modules `wayland-client`, `wayland-cursor` and `wayland-egl` (each ≥ 0.2.7) and `xkbcommon` (≥ 0.5.0) are found; ON in release CI, configure fails if ON without packages or on a target other than Linux). X11 needs headers only (libraries are dlopened). `Vendor/CMakeLists.txt` gives `glfw` the INTERFACE definition `GLFW_INCLUDE_NONE`, so `glfw3.h` never includes an OpenGL header (`GL/gl.h` by default, `glfw3.h:215-241`), which Onyx does not use and a build host need not have. Onyx calls `glfwInitVulkanLoader` before `glfwInit`, includes `vulkan.h` before `glfw3.h`, and sets `GLFW_COCOA_CHDIR_RESOURCES = GLFW_FALSE` |
| NVRHI | `CMakeLists.txt cmake/** include/** src/**` minus `src/d3d12/** include/nvrhi/d3d12.h`; plus `tools/nvrhi.natvis` (an MSVC source, RHI §2), `LICENSE.txt ThirdPartyLicenses.txt` | Upstream CMake, added **after** Vulkan-Headers → `nvrhi`, `nvrhi_vk`. `nvrhi_vk` uses objects of `nvrhi` (`src/common/{state-tracking,utils,format-info}.cpp`) but upstream declares no link edge (`nvrhi/CMakeLists.txt:386-412`), so a consumer listing `nvrhi` first fails with GNU ld; `Vendor/CMakeLists.txt` adds `target_link_libraries(nvrhi_vk PUBLIC nvrhi)` (CMP0079, NEW since 3.13), and consumers may list them in any order (Arch D83). `NVRHI_WITH_VULKAN=ON`, `NVRHI_WITH_VALIDATION=ON`, `NVRHI_WITH_DX12/DX11/NVAPI/RTXMU/AFTERMATH=OFF`, `NVRHI_BUILD_SHARED=OFF` (broken with 1.4.363), `NVRHI_BUILD_TESTS=OFF`, `NVRHI_INSTALL=OFF`, `NVRHI_FETCH_VULKAN_HEADERS=OFF`. Override `CXX_STANDARD 20`. Consumers add `Vulkan::Headers` themselves; `VK_USE_PLATFORM_WIN32_KHR` is PUBLIC, hence global `NOMINMAX WIN32_LEAN_AND_MEAN` |
| VulkanHeaders | `include/vulkan/** include/vk_video/** LICENSE.md LICENSES/**` | Onyx INTERFACE target `Vulkan-Headers` + alias `Vulkan::Headers`, defined before NVRHI. Upstream CMake is not used: it can enable C++23 module targets (RHI §2; this supersedes Assets §4.2's "upstream"). vulkan.hpp stays out of the PCH and public headers; `VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1` only, never `VULKAN_HPP_NO_EXCEPTIONS` (ODR, RHI §1.3) |
| GLM | `glm/**` minus `glm/CMakeLists.txt`; `copying.txt` | Onyx INTERFACE `glm::glm`; PUBLIC `GLM_FORCE_DEPTH_ZERO_TO_ONE` and `GLM_ENABLE_EXPERIMENTAL` (quaternion/Euler helpers), so every TU agrees |
| Miniaudio | `miniaudio.h miniaudio.c LICENSE` | Onyx STATIC C target `OnyxMiniaudio` from `Vendor/Integration/MiniaudioImpl.c`, which compiles miniaudio with the pinned `stb_vorbis.c` (Sim §4); miniaudio's CMake is never used (it probes the host). PUBLIC `MA_NO_MP3` (Arch D42), so every TU sees one configuration. Linux: `Threads::Threads ${CMAKE_DL_LIBS} m` (backends dlopened); macOS: PUBLIC `MA_NO_RUNTIME_LINKING` (like `MA_NO_MP3`, so every TU that includes `miniaudio.h` sees the implementation's configuration) + CoreFoundation, CoreAudio, AudioToolbox; Windows: nothing |
| Lua | `src/*.c src/*.h src/lua.hpp` minus `src/lua.c src/luac.c`; license extracted from the `lua.h` footer | Onyx STATIC `OnyxLua`, sources compiled **as C++** (`LANGUAGE CXX`, Sim D10). PUBLIC `SOL_USING_CXX_LUA=1`; PRIVATE `LUA_USER_H="OnyxLuaUser.h"` (constant `luai_makeseed`, D16), `LUA_USE_POSIX` (Linux, macOS), `_CRT_SECURE_NO_WARNINGS` (MSVC). Never `LUA_USE_DLOPEN` or `LUA_COMPAT_5_3`. `OnyxLua`'s own include directory `Lua/src` is PRIVATE, so consumers reach Lua only as `<lua/…>` through the forwarding headers below and a stray `<lua.h>` finds no vendored header (`Vendor: a host lua/lua.h on CPATH or -isystem never reaches sol2` checks that the smoke target's compile command names no such directory). **Header pinning** (Arch D99): sol2 includes `<lua/lua.h>` whenever `__has_include` finds one (`sol/compatibility/lua_version.hpp:31-40`), which a host Lua (`/usr/local/include`, a Homebrew prefix, `CPATH`) would satisfy, so `OnyxLua` generates `<build>/Generated/LuaInclude/lua/{lua.h,lauxlib.h,lualib.h}`, each starting with `#if defined(__GNUC__)` `#pragma GCC system_header` `#elif defined(_MSC_VER)` `#pragma system_header` `#endif` (MSVC's own spelling, available since VS 2019 16.10, older than the 14.38 floor: it marks the rest of the header as external, as CMake's `-external:I` SYSTEM includes are; the `windows` and `windows-min` CI builds of `OnyxVendorSmoke` prove it) and including the vendored file by absolute path, and links PUBLIC the non-SYSTEM INTERFACE target `OnyxLuaHeaders` whose include directory that is: a plain `-I` precedes `CPATH` and every `-isystem` directory, and the pragma keeps `-Wold-style-cast -Werror` away from `LUAL_BUFFERSIZE`'s `(int)` cast (`luaconf.h:775`, used at `lauxlib.h:198`) |
| Sol2 | `include/** LICENSE.txt` (29 CRLF files: `/Vendor/** -text`) | Onyx INTERFACE `OnyxSol2`, which links `OnyxLua` (the Lua headers, `SOL_USING_CXX_LUA=1` and the library come with it); PUBLIC `SOL_ALL_SAFETIES_ON=1`, `SOL_PRINT_ERRORS=0`, `SOL_DEFAULT_AUTOMAGICAL_USERTYPES=0`; `SOL_EXCEPTIONS_SAFE_PROPAGATION` stays undefined (Sim D11). Maps are exposed with `sol::as_table` (issue #1700). `<sol/sol.hpp>` is included only by `Script/Internal/ScriptSol.h` (the only engine file) and the vendor smoke source `Tests/Vendor/VendorSmoke.cpp` (exempt from lint L4), both followed by `static_assert(LUA_VERSION_RELEASE_NUM == 50409)`, so a host Lua header that leaks in fails the build (Arch D99) |
| JoltPhysics | `Build/CMakeLists.txt Jolt/** LICENSE` (`Jolt/Shaders/*.h` are required) | Upstream `add_subdirectory(JoltPhysics/Build)` → `Jolt`. `CROSS_PLATFORM_DETERMINISTIC=ON`, `DOUBLE_PRECISION=OFF`, `INTERPROCEDURAL_OPTIMIZATION=OFF` (Jolt's own IPO check; its CMake then also sets `CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE` OFF in its directory, `Build/CMakeLists.txt:290-314`, so with `OX_DIST` `Vendor/CMakeLists.txt` sets `Jolt`'s `INTERPROCEDURAL_OPTIMIZATION_RELEASE` ON and Dist links Jolt with LTO like all other code, Arch §3.2), `USE_SSE4_1/4_2=ON`, every `USE_AVX*` plus `USE_LZCNT/TZCNT/F16C/FMADD=OFF` (x86-64-v2 baseline; ISA flags are PUBLIC), `CPP_RTTI_ENABLED=ON`, `CPP_EXCEPTIONS_ENABLED=ON`, `OBJECT_LAYER_BITS=16`, `ENABLE_ALL_WARNINGS=OFF`, `USE_STATIC_MSVC_RUNTIME_LIBRARY=ON`, `FLOATING_POINT_EXCEPTIONS_ENABLED=OFF`, and for MSVC x64 `target_compile_definitions(Jolt PUBLIC JPH_USE_SSE4_1 JPH_USE_SSE4_2)` (Jolt emits them only under Visual Studio generators, `Jolt.cmake:974-983`, and MSVC defines no `__SSE4_1__`, so Ninja builds would silently use SSE2; Design/Physics.md §10), `DEBUG_RENDERER_IN_DEBUG_AND_RELEASE=OFF`, `DEBUG_RENDERER_IN_DISTRIBUTION=NOT OX_DIST` (D21), `PROFILER_IN_DEBUG_AND_RELEASE=OFF`, `PROFILER_IN_DISTRIBUTION=OFF`, `ENABLE_OBJECT_STREAM=OFF`, `ENABLE_INSTALL=OFF`, `OVERRIDE_CXX_FLAGS=OFF`, `GENERATE_DEBUG_SYMBOLS=OFF`, `TARGET_*=OFF`, `JPH_USE_DX12/VK/MTL/CPU_COMPUTE=OFF` (no host SDK, no `dxc`). With `OX_SANITIZE` set, `Vendor/CMakeLists.txt` adds PUBLIC `JPH_DISABLE_TEMP_ALLOCATOR JPH_DISABLE_CUSTOM_ALLOCATOR`, which Jolt sets itself only for configurations named ReleaseASAN or ReleaseTSAN (`Jolt/Jolt.cmake:846`). `JPH_DISABLE_CUSTOM_ALLOCATOR` acts inside Jolt; `JPH_DISABLE_TEMP_ALLOCATOR` is only a version-ID bit there (`Jolt/Core/Core.h:53`, `RegisterTypes.cpp:88`) and a switch the client must honour: `PhysicsEngine` then uses `TempAllocatorMalloc` instead of `TempAllocatorImplWithMallocFallback` (Design/Physics.md §3, as Jolt's own `UnitTests/PhysicsTestContext.cpp:18-22` does), so ASan sees Jolt's temporary allocations |
| EnTT | `src/entt/** LICENSE` (v3.16.0 keeps its `.natvis` files in `src/entt/natvis/`) | Onyx INTERFACE `EnTT::EnTT`; included only through `Onyx/Scene/EnTT.h`, which defines `ENTT_USE_ATOMIC` and maps `ENTT_ASSERT` (lint-enforced, Arch §4): the only engine path; the vendor smoke source `Tests/Vendor/VendorSmoke.cpp`, a separate executable and lint L4's one exemption, includes `<entt/…>` directly |
| ImGui | `imgui*.cpp imgui*.h imconfig.h imstb_*.h backends/imgui_impl_glfw.* misc/cpp/imgui_stdlib.* misc/debuggers/imgui.natvis misc/fonts/Roboto-Medium.ttf misc/fonts/Cousine-Regular.ttf LICENSE.txt` | Onyx STATIC `OnyxImGui` (ImGui + ImGuizmo + `imgui_impl_glfw` + `imgui_stdlib`); `IMGUI_USER_CONFIG` = `Vendor/Integration/ImGuiConfig.h` (`IMGUI_DISABLE_OBSOLETE_FUNCTIONS`). The renderer backend is Onyx's own on NVRHI (RHI §8). Docking on, multi-viewport off. ImGui's internal stb copies are `static` and do not clash |
| ImGuizmo | `src/ImGuizmo.cpp src/ImGuizmo.h LICENSE` | Compiled into `OnyxImGui`, unpatched (verified against 1.93.1, RHI D14) |
| Spdlog | `CMakeLists.txt cmake/** include/** src/** LICENSE` | Upstream CMake → `spdlog::spdlog` (compiled). `SPDLOG_BUILD_EXAMPLE/TESTS=OFF`, `SPDLOG_INSTALL=OFF`, `SPDLOG_FMT_EXTERNAL=OFF` (bundled fmt), `SPDLOG_USE_STD_FORMAT=OFF`. MSVC `/utf-8` is PUBLIC (fmt requires it) |
| NlohmannJson | `single_include/nlohmann/json.hpp single_include/nlohmann/json_fwd.hpp nlohmann_json.natvis LICENSE.MIT` | Onyx INTERFACE `nlohmann_json::nlohmann_json`; PUBLIC `JSON_USE_IMPLICIT_CONVERSIONS=0`. Parse with `parse(s, nullptr, false)` after a depth pre-scan; never rely on its float printing (Arch §8.2); never order values with its relational operators `<`, `<=`, `>`, `>=` and `<=>` (Arch §1): their result depends on the standard library's `__cpp_lib_three_way_comparison`, and mixed number types compare through a lossy cast, so `Utils::CompareJSON` orders JSON values (`Core/JSONOrder.h`, a public Core API since 3.amend-5) |
| Doctest | `doctest/doctest.h scripts/cmake/doctest.cmake scripts/cmake/doctestAddTests.cmake LICENSE.txt` | Onyx INTERFACE `doctest::doctest`; `doctest_discover_tests` per executable, never `ADD_LABELS` (Assets §5.5) |
| Cgltf | `cgltf.h cgltf_write.h LICENSE` | Onyx STATIC `OnyxCgltf` from `Vendor/Integration/CgltfImpl.c` (implementation + writer); linked by `OnyxTools` and tests only. Callers install sandboxed file callbacks; never `setlocale` (`CGLTF_ATOF`, `strtod` since 3.amend-3, is locale-dependent) |
| Stb | `stb_image.h stb_image_write.h stb_truetype.h stb_vorbis.c LICENSE` | Two Onyx STATIC C targets: `OnyxStbRuntime` (`Vendor/Integration/StbRuntimeImpl.c`: image_write + truetype; linked by `Onyx`) and `OnyxStbImage` (`StbImageImpl.c`; `OnyxTools` and tests). Defines `STBI_NO_GIF STBI_NO_PSD STBI_NO_PIC STBI_NO_PNM STBI_NO_STDIO STBI_WRITE_NO_STDIO STBI_MAX_DIMENSIONS=16384`. Never call the process-global flip or gamma setters. `stb_vorbis.c` is compiled only inside `OnyxMiniaudio` |
| MikkTSpace | `mikktspace.c mikktspace.h` | Onyx STATIC C `OnyxMikkTSpace`; `OnyxTools` and the unit tests (`BuiltinGeometry`'s tangents are checked against MikkTSpace, Design/Assets.md §13). License text extracted from the header |
| Glslang | `CMakeLists.txt parse_version.cmake build_info.h.tmpl CHANGES.md LICENSE.txt LICENSES/** SPIRV/** glslang/**` minus `glslang/HLSL/** glslang/OSDependent/Web/** glslang/ExtensionHeaders/**`; plus `StandAlone/DirStackFileIncluder.h` (required) | Upstream CMake → `glslang`, `glslang-default-resource-limits`. `ENABLE_OPT=OFF`, `ALLOW_EXTERNAL_SPIRV_TOOLS=OFF`, `ENABLE_HLSL=OFF`, `ENABLE_GLSLANG_BINARIES=OFF`, `GLSLANG_TESTS=OFF`, `GLSLANG_ENABLE_INSTALL=OFF`, `BUILD_EXTERNAL=OFF`, `ENABLE_RTTI=ON`, `ENABLE_EXCEPTIONS=ON` (Assets G1/G2), `ENABLE_PCH=ON` unless ccache is active. Linked only by `OnyxShaderTools`. glslang writes `build_info.h` into `${CMAKE_BINARY_DIR}/include`; Onyx-generated headers go elsewhere |
| MoltenVK | `MoltenVK/MoltenVK/dynamic/dylib/macOS/libMoltenVK.dylib MoltenVK/MoltenVK/dynamic/dylib/macOS/MoltenVK_icd.json MoltenVK/LICENSE` | `SHARED IMPORTED GLOBAL` target `MoltenVK::MoltenVK` (macOS only; `IMPORTED_LOCATION` the dylib, `IMPORTED_SONAME` `@rpath/libMoltenVK.dylib`; loaded at run time and never linked, its `MoltenVK_icd.json` in `$<TARGET_FILE_DIR:MoltenVK::MoltenVK>`); `ox_copy_moltenvk(<target>)` (`cmake/OnyxMoltenVK.cmake`: a 5.0 stub, implemented by WP 5.2, called by `ox_configure_executable`) copies the dylib and `MoltenVK_icd.json` (`library_path` `./libMoltenVK.dylib`) next to every plain dev executable (`OnyxEditor`, `OnyxPlayer`, test executables; Arch D84, D100), and `ox_add_player_packaging` (10.2) reuses it. Exports copy the dylib unchanged into `<Name>.app/Contents/Frameworks/`: its install name is already `@rpath/libMoltenVK.dylib` in both slices (x86_64 and arm64, minos 12.0; verified by parsing the pinned archive's load commands), so no `install_name_tool` runs; the exporter signs it with `/usr/bin/codesign`, then the bundle, and `Package.py` checks `otool -D` (Design/Export.md §10) |
| Cereal | the file itself: the downloaded `LICENSE` (§3), which the joined `LICENSE` replaces | No target; only `cmake/OnyxPackaging.cmake` reads it, copying its `LICENSE` into `Resources/Licenses/Cereal.txt` of macOS builds (`Platforms` `["macOS"]`, Export.md §6.3) |
| PolyHaven, FontLicenses | the files themselves | `OnyxCooker` cooks the HDRIs into `<bin>/Resources/` at build time (Arch §9.2); `OnyxResources` copies the fonts; license texts, these included, are copied only by `cmake/OnyxPackaging.cmake` into `Resources/Licenses/<Name>.txt` from the `Player` entries (Export.md §6.3), so no two rules write one file |
| GltfSampleAssets | per model: every file of `Models/<Name>/glTF/`, `Models/<Name>/LICENSE.md` and `Models/<Name>/metadata.json`, each one `File` source (§3, §7.1) | Test data only; referenced from `Tests/` by path; `Tests/Data/Notice.md` lists the CC-BY-4.0 attributions (PascalCase per lint rule F6) |

`OnyxVendorSmoke` (`Tests/Vendor/`, Design/Testing.md §9.6) includes every vendored public header and links every
vendored library but MoltenVK, which nothing links, the one exception to the "linked only by" and "included only by"
notes of §4 and §5.

## 6. `Vendor/Integration/` (Onyx-owned glue)

| File | Content |
|---|---|
| `StbRuntimeImpl.c`, `StbImageImpl.c` | `STB_IMAGE_WRITE_IMPLEMENTATION` + `STB_TRUETYPE_IMPLEMENTATION`; `STB_IMAGE_IMPLEMENTATION` |
| `CgltfImpl.c` | `CGLTF_IMPLEMENTATION` + `CGLTF_WRITE_IMPLEMENTATION`, then one `#include <cgltf_write.h>`, which includes `cgltf.h`: `cgltf.h`'s implementation section has no include guard (`cgltf.h:924`), so including both headers would compile it twice. The writer is compiled for `OnyxVendorSmoke`, which exercises it; synthetic test files come from `GltfDocument` (Design/Assets.md §13). Before that include the file defines cgltf's number override points (`cgltf.h:999-1007`): `CGLTF_ATOI` as `strtoll` clamped to `[INT_MIN, INT_MAX]`, `CGLTF_ATOLL` as `strtoll` and `CGLTF_ATOF` as `strtod`. They give defined, saturating overflow where `atoi`, `atoll` and `atof` have undefined behaviour, and where glibc's `atoi` truncates an index of 4294967296 to 0; `OnyxVendorSmoke` checks all three |
| `MiniaudioImpl.c` | `STB_VORBIS_HEADER_ONLY` → `stb_vorbis.c`, `MINIAUDIO_IMPLEMENTATION` → `miniaudio.h`, then `stb_vorbis.c` again (Sim §4 pattern); `MA_NO_MP3` comes from the target |
| `DoctestImpl.cpp` | `DOCTEST_CONFIG_IMPLEMENT` + `doctest.h`, so no Onyx file defines a non-`OX_` macro; `Tests/Support/TestMain.cpp` supplies `main` (WP 2.0) |
| `ImGuiConfig.h` | `IMGUI_USER_CONFIG`: `IMGUI_DISABLE_OBSOLETE_FUNCTIONS`, `ImTextureID` stays `ImU64` |
| `SanitizerDefaults.cpp` | Linked into every executable of a sanitizer preset by `ox_configure_executable` (Arch D98): `__asan_default_options`, `__ubsan_default_options`, `__lsan_default_options`, `__tsan_default_options` (the Design/Testing.md §8.4 option sets, which name no `suppressions=` file; `HOST_TOOL` executables `detect_leaks=0`) and `__asan_default_suppressions`, `__lsan_default_suppressions`, `__tsan_default_suppressions` (the contents of `Tests/Sanitizers/{Asan,Lsan,Tsan}.supp`, generated into `<build>/Generated/SanitizerSuppressions.inc`; ASan's cover interceptor and allocator reports such as `alloc_dealloc_mismatch`, which an ignorelist cannot exempt); these are sanitizer-runtime callback names, so the file is here, exempt from naming checks; environment options still override them |
| `OnyxLuaUser.h` | `#define luai_makeseed(L) ((void)(L), 0x2E1F6B5Du)`: constant string-hash seed, so `pairs()` order is reproducible (lua.h:149, lstate.c:58); `#define l_randomizePivot() (0x2545F491u)`: constant sort pivot, so `table.sort` never reads `clock()` or `time()` (`ltablib.c:233-259, 394`; `ltablib.c` includes `lua.h`, and so this header, before its `#if !defined(l_randomizePivot)` guard; Arch D63) |

These files are formatted with Onyx's clang-format, exempt from naming checks (they define third-party macros), and
reviewed like engine code. `Vendor.py verify` ignores `Vendor/Integration/`, `Vendor/CMakeLists.txt` and
`Vendor/Vendor.json`.

## 7. Manifest and procedures

### 7.1 `Vendor/Vendor.json`

Written by `Vendor.py` in Arch §8.2's canonical layout through `Scripts/OnyxJSON.py` (`VendorManifest` is an ordinary
Onyx document: sorted keys, tabs, multi-line objects, one-line scalar arrays). The canonical writer never wraps a scalar
array, so the real `ApprovedHosts` is one 193-character line; the sketch below wraps it only to fit this page:

```json
{
	"ApprovedHosts": ["codeload.github.com", "dl.polyhaven.org", "github.com", "objects.githubusercontent.com",
		"raw.githubusercontent.com", "release-assets.githubusercontent.com", "www.lua.org"],
	"Dependencies": [
		{
			"Commit": null,
			"Distribution": "Player",
			"License": {
				"Extract": {
					"Begin": "* Copyright (C) 1994-",
					"End": "SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.",
					"File": "src/lua.h"
				},
				"Spdx": "MIT"
			},
			"Kind": "Source",
			"Name": "Lua",
			"Platforms": ["Linux", "Windows", "macOS"],
			"Sources": [
				{
					"Exclude": ["src/lua.c", "src/luac.c"],
					"Keep": ["src/*.c", "src/*.h", "src/lua.hpp"],
					"SHA256": "2335b6c582a52654f94612bf10d2f4672805d05329aa6568b1d8cd9e5c6fb8e6",
					"StripComponents": 1,
					"URL": "https://www.lua.org/ftp/lua-5.4.9.tar.gz"
				}
			],
			"TreeSHA256": "<written by Vendor.py sync, checked by verify>",
			"Version": "5.4.9"
		}
	],
	"FormatVersion": 1,
	"Type": "VendorManifest"
}
```
Each entry extracts one or more `Sources` into its one directory `Vendor/<Name>/`, checked by one `TreeSHA256`. A source
is either a `URL` or an `Archive`/`Member` pair: a member of an archive that another entry already pins (`Archive` =
that entry's name), read from that entry's cached download with no new one. Its `SHA256` is that of the download, or of
the member itself for an `Archive` source (`cfc7749b…` for `LICENSES/Apache-2.0.txt`). A `File` source (one downloaded
file, or one `Archive` member) has no `Keep` and is written under its last path segment unless `As` renames it; an
archive source takes `Keep`, `Exclude` and `StripComponents`; a `File` entry holds only `File` sources, and `Source` and
`Binary` entries only archive sources (`Vendor.py` refuses a mix). `PolyHaven` has two downloaded `File` sources,
`FontLicenses` has the Vulkan-Headers member `LICENSES/Apache-2.0.txt` (written as `Vendor/FontLicenses/Apache-2.0.txt`)
plus Cousine's `OFL.txt` from `github.com/google/fonts` at its pinned commit, `GltfSampleAssets` has 53
`raw.githubusercontent.com` downloads at its pinned commit, each written under its `As` path `Models/<Model>/…`, and
`Cereal` has one, cereal's `LICENSE` from `raw.githubusercontent.com` at the commit that the `MoltenVK` pin builds with.
`Cereal` follows `MoltenVK`: its `Commit` is the whole content of `ExternalRevisions/cereal_repo_revision` at MoltenVK's
pinned tag, the file that MoltenVK's `ExternalRevisions/README.md` names for cereal's commit, so a MoltenVK bump
re-pins `Cereal` to the new tag's revision in the same commit (§7.3).
`ApprovedHosts` (Arch D115) lists the hosts `Vendor.py` may download from, redirect targets included: GitHub's archive,
raw-file and release-asset hosts (WP 2.0 confirms the redirect hosts at its first download) plus `www.lua.org` and
`dl.polyhaven.org`, which the user approved at the Phase 1 gate (U6). `Kind` is `Source` (default), `Binary` or `File`;
`Distribution` is `Player`, `Editor`, `Build` or `Test`; `License` holds the `Spdx` expression and exactly one of `File`
(a kept file), `Extract` (a range of a kept file, the object `{"File", "Begin", "End"}`: from the first occurrence of
`Begin` through the next `End` after it, plus a line feed, so `Begin` must be unique in the file), `Text` (inline text
for downloads that carry no license file, which `Vendor.py` writes verbatim as `LICENSE`) or `Files` (an ordered list,
for entries whose license texts are several files or parts of files), which `Vendor.py` joins into one `LICENSE`, each
item preceded by the header line `----- <path in Vendor/<Name>/> -----` and followed by one blank line. A `Files` item
is the path of a whole kept file or a range object `{"File", "Begin", "End"}` that means what `Extract` means, by the
same rule and refusals (§7.2), under a header line that names its `File`; no item may repeat another. `Files` serves
`FontLicenses` (`Apache-2.0.txt`, `OFL.txt`; `Apache-2.0 AND OFL-1.1`), `VulkanHeaders` (`LICENSE.md`, which only links
to the texts, then `LICENSES/Apache-2.0.txt` and `LICENSES/MIT.txt`), `NVRHI` (`LICENSE.txt`, `ThirdPartyLicenses.txt`),
`Spdlog` (`LICENSE`, then the bundled fmt's `include/spdlog/fmt/bundled/fmt.license.rst`), `GLFW` (`LICENSE.md`, then
for each of the nine Wayland protocol files, in path byte order, the range
`{"Begin": "<copyright>", "End": "</copyright>", "File": "deps/wayland/<name>.xml"}` that holds its MIT notice;
`Zlib AND MIT`) and `Cereal` (the downloaded `LICENSE`; `BSD-3-Clause`), so the `LICENSES/` of an export carries every
text (Design/Export.md §6.3), and the test data `GltfSampleAssets` (the seven `Models/<Model>/LICENSE.md`; `CC0-1.0 AND
CC-BY-4.0`), which no export ships. A `Files` list may name a kept upstream `LICENSE` whole (Spdlog's, Cereal's):
`Vendor.py` reads its text before the joined `LICENSE` replaces it, so that text appears under the header line
`----- LICENSE -----`; a range of `LICENSE` is refused, since `verify` could never take it from the replaced file again.
PolyHaven's `Text` is: "The HDRIs studio_small_09 and kloofendal_48d_partly_cloudy_puresky are from Poly Haven
(https://polyhaven.com/hdris), released under CC0 1.0 Universal (https://creativecommons.org/publicdomain/zero/1.0/): no
rights reserved." plus the two download URLs. Each
`Vendor/<Name>/` also gets `LICENSE` and `VERSION.txt` (Name, Version, Commit, each source's URL or archive member and
its SHA256, TreeSHA256) written by the script. The metadata file is not named `VERSION`: on case-insensitive file
systems (APFS, NTFS) `#include <version>` opens a `VERSION` in any tree root that is an include directory, before the
toolchain's own header (`docs/Decisions.md`, 2026-12-15, 2.amend-5).

### 7.2 `Scripts/Vendor.py` (Python ≥ 3.12, stdlib only)

- **Download cache** (Arch D115): `.cache/vendor/downloads/` of the main checkout, found as the parent of `git
  rev-parse --git-common-dir` (or `ONYX_VENDOR_CACHE`), so every WP worktree reuses the files downloaded once and
  never downloads twice.
- **`sync [Name…]`:** for each source, use the cached file or download it (generic User-Agent; a host or redirect target
  outside `ApprovedHosts` is refused, a hard failure that names the host and the URL), verify `SHA256` (a mismatch is a
  hard failure), extract only `Keep` minus `Exclude` into staging (fail if any `Keep` pattern matches nothing or any
  `Exclude` pattern excludes no kept file: the upstream layout changed), write `LICENSE` and `VERSION.txt`, compute
  `TreeSHA256` over the directory, and swap into `Vendor/<Name>/` atomically. It also fails on a GitHub archive whose
  recorded commit (its pax header's `comment`) differs from the entry's `Commit`, a kept file named `VERSION.txt` in any
  letter case or `LICENSE` in another letter case (`License`; the script writes both, and macOS and Windows fold case),
  a kept `LICENSE` unless the license is that very file (`"File": "LICENSE"`) or a `Files` list names it, a `License`
  that names a file that no source keeps, a range whose `Begin` is not in its file or whose `End` does not follow
  `Begin` (`License` ranges, below), two files whose names differ only in letter case (they collide on Windows and
  macOS), a name that a Windows checkout cannot hold (Microsoft's naming rules: `< > : " | ? *` or a control character,
  a segment ending with a period or a space, a device name `CON`, `PRN`, `AUX`, `NUL`, `COM1`–`COM9` or `LPT1`–`LPT9` in
  any case and with any extension, such as `aux.c`), and a file or directory directly in `Vendor/<Name>/` whose
  case-folded name is a C or C++ standard library header's (`version`, `string`, `math.h`; the list is
  `Scripts/StandardHeaders.json`, which `CheckFiles.py include-directories` shares): a tree root is often an include
  directory, and macOS and Windows fold case. Only members selected by `Keep` minus `Exclude` are validated and
  extracted: unselected members, symlinks included, are skipped unread (the pinned `MoltenVK-macos.tar` holds four
  unselected symlinks, such as `MoltenVK/MoltenVK/dylib -> dynamic/dylib`); a selected member that is a symlink,
  hardlink or device, or whose path is absolute or contains `..`, fails the sync. Extraction uses `tarfile`
  `filter="data"` (present in every Python 3.12; `Vendor.py --self-test` covers an archive with an unselected symlink
  and one with a selected symlink). The self-test (WP 2.0, which owns the script while 2.1 vendors) also covers every
  manifest form that §2–§3 use: each `Kind`, a `.tar` `Binary` (MoltenVK), multi-source `File` entries, an `Archive`
  member (its own hash and its `As` name), `License` as a file, an `Extract` range, an inline `Text` and several `Files`
  (their order and header lines, a list that names the kept `LICENSE`, Cereal's form, in which a `File` entry's one
  download is the `LICENSE` that the list names and `sync` writes the expected bytes spelled out in the test, which
  `verify` then passes, GLFW's form, which joins a whole file and ranges of two files into expected bytes spelled out in
  the test, and a list that names the kept `LICENSE` whole, then a range), `Platforms`, `update --source` in a
  multi-source entry, and a refused host; and every refusal above: a
  case-only collision, a kept `version.TXT`, a kept `License`, a kept `LICENSE` that the `License` neither is nor lists,
  a Windows device name and the other Windows name rules, a root file and a root directory named like standard headers
  (`Version`, `String/`), a failed download (an HTTP 404, a body shorter than its `Content-Length`) and a damaged cache
  file that is downloaded again, plus `verify` on a non-canonical manifest, an edited `VERSION.txt`, a missing
  `LICENSE`, a root `Version` file and `Math.H` directory, and a `License` edited without a new `sync`; one case checks
  the header list itself (canonical, read strictly). Its scratch directory lies under `$TMPDIR` when that names a
  directory inside the repository (CTest sets `<build>/TestOutput/Tmp`, Design/Testing.md §2.3), else under
  `build/Tmp/`.
- **`License` ranges:** `License.Extract` and a range item of `License.Files` are read by one parser and taken by one
  rule (§7.1), so the two refuse and require the same. Every command that loads `Vendor.json` refuses a range with an
  unknown or a missing key, a `File`, `Begin` or `End` that is not a non-empty string, or a `File` that is not a
  relative path inside the tree or that is `LICENSE` (`sync` writes `LICENSE` in place of the kept one, so no range of
  it could be taken again), and a `Files` item that is neither a path inside the tree nor a range object or that repeats
  another item (two different ranges of one file are two items); each message names the JSON Pointer, the entry, the
  item's index and the field (`GLFW.License.Files[3] needs 'End'`). `sync` refuses a range whose `File` no source keeps,
  whose `Begin` does not occur in that file or whose `End` does not follow `Begin`, naming the entry and the field
  (`GLFW: License.Files[6].Begin '<copyright>' is not in deps/wayland/wayland.xml`), and `verify` reports the same for
  a synced tree. The self-test checks each of these refusals, the range ones for `Extract` and for a `Files` item
  alike; for GLFW's form it also checks that `verify` takes every range from its kept file again, rejecting a `LICENSE`
  with one byte changed inside a range and a manifest whose two ranges were swapped.
- **`verify [Name…]`** (offline; the CTest `vendor` test): fail unless `Vendor.json` is in the canonical layout;
  recompute the `TreeSHA256` of every entry, or of the named ones (SHA-256 over sorted `path\0sha256(bytes)\n` lines,
  excluding `VERSION.txt`), check that every `LICENSE` is what `sync` writes from the entry's `License` and the kept
  files, every range taken from its kept file again (for a `Files` list that names the kept `LICENSE`, every other part
  and the frame around the replaced text), so a `License` edited without a new `sync` fails, that every `VERSION.txt`
  equals what `sync` would write, that no unlisted file is present and that no file or directory directly in a tree
  takes a standard header's name, as `sync` refuses.
- **`--root DIR`** (before `sync`, `verify` or `update`; not with `--self-test`): work on `DIR/Vendor/` instead of the
  repository's own, so the tamper test verifies a modified copy of one tree (Design/Testing.md §9.6); messages then
  name that copy's `Vendor/` (relative to the working directory, else absolute).
- **`update <Name> [--source <n>] [--ref <tag|sha>]`:** works on the entry's source `<n>` (1-based in `Sources` order;
  required when the entry has more than one source): `--ref` resolves a git ref (`git ls-remote`, run without the
  system and user git configuration and the `GIT_CONFIG*` variables, so no `url.<base>.insteadOf` or proxy setting
  sends it to a host that `ApprovedHosts` did not check) for a source whose URL is a GitHub archive or raw-file URL,
  then `update` downloads and prints the new source and tree hashes for review. A
  source without a git ref (PolyHaven's `dl.polyhaven.org` files, an `Archive` member) takes no `--ref`: once its URL or
  its archive's pin is edited, `update` prints its hashes the same way. `update FontLicenses --source 2 --ref <commit>`
  recorded the Cousine `OFL.txt` hash in WP 2.1 (§3). It never edits `Vendor.json` by itself.
- **Recompression.** GitHub may recompress archives. A changed `SHA256` with an unchanged `TreeSHA256` means
  "recompressed"; a human checks and accepts it in a separate commit (`Work-Package: env-<YYYY-MM-DD>`, Arch D76).

### 7.3 Procedures

| Task | Steps |
|---|---|
| Bump a pin (skill `onyx-vendor-update`, manual invocation only) | 1. Get user approval for the bump. 2. `Vendor.py update <Name> --ref <new>` and review the upstream changelog. 3. Edit `Vendor.json`; a MoltenVK bump also re-pins `Cereal` to the new tag's `ExternalRevisions/cereal_repo_revision` (`Vendor.py update Cereal --ref <revision>`, then its `URL`, `SHA256`, `Commit` and `Version`; §7.1), a pin change of its own (another commit of cereal's source), so the approval of step 1 also names Cereal's new revision, and the entry's `License` is rechecked against the new files (a GLFW bump gives every kept `deps/wayland/*.xml` its `<copyright>` range). 4. `Vendor.py sync <Name>`. 5. Rerun the relevant research probes as tests (NVRHI/Vulkan: RHI §9; Jolt, sol2, miniaudio: Sim §6). 6. `RunTests.py --gate phase` on GCC and Clang. 7. Update this file (the pin, commit prefix, archive SHA-256, kept paths and license of §2–§5), the rows of Arch §0's data additions that name the moved pin or its size (`MiniaudioTestData` and `stb_vorbis.c` follow the Miniaudio and Stb pins and `Cereal` the MoltenVK pin; `GltfSampleAssets`, `FontLicenses`) and `Decisions.md`. 8. Reviewed commit `Vendor: Bump <Name> to <Version>`, separate from other changes |
| Add a dependency or data file | User approval at a gate; a manifest entry with `Distribution` and license; for code, integration in `Vendor/CMakeLists.txt` and smoke-target coverage (a data file such as `Cereal` needs neither); this file, for a `Player` entry Design/Export.md §6.3's set, for a data addition Arch §0's table, and `Decisions.md` updated |
| Change an entry's `License` record (skill `onyx-vendor-update`, manual invocation only) | 1. User approval at a gate, as for a bump (a text from another commit of the entry's source is a bump, one from a new source an addition). 2. Edit the entry's `License` (its `Spdx` and its one form) in `Vendor.json`; a form that `Vendor.py` lacks is first an amendment of `Vendor.py` with a self-test case (§7.1–§7.2). 3. `Vendor.py sync <Name>`, which rewrites `LICENSE`, `VERSION.txt` and the `TreeSHA256` (offline when the download is cached), then `Vendor.py verify`. 4. Update the license in §2–§3, the `Files` users or forms of §7.1, Design/Export.md §6.3 and `Decisions.md`; the known-issue file that the change resolves closes with it |
| Verify the tree | `python3 Scripts/Vendor.py verify` (also run by CTest `vendor` in every gate) |
| Restore after accidental edits | `python3 Scripts/Vendor.py sync <Name>` (uses the download cache; offline if cached) |

## 8. Tools and system requirements (not vendored)

| Item | Requirement | Notes |
|---|---|---|
| CMake / Ninja | ≥ 3.28 / ≥ 1.11 | Dev box: CMake 4.4.3, Ninja 1.13; Ubuntu 24.04 ships CMake 3.28.3 |
| Compilers | GCC ≥ 13, Clang ≥ 17, MSVC 2022 17.8+ (19.38), Apple Clang 16+ (Xcode 16.0+; U7) | Dev box: GCC 16.2, Clang 23.1. CI proves the minimums hosted runners offer (Arch D104): `linux-gcc13` (GCC 13, CMake 3.28), `linux-clang` (Clang 17), `windows-min` (the MSVC 14.38 toolset through `vcvarsall -vcvars_ver=14.38`) and `macos` (`macos-15` with Xcode 16.0, whose Apple Clang 16 is the floor the user approved at the Phase 1 gate, U7: GitHub retired the macOS 14 images on 2026-11-02); lint rule F15 rejects CMake features newer than 3.28 (Arch §1). **IDE:** Visual Studio uses its bundled CMake, and 17.8 bundles 3.27 (its release notes, cached in `.cache/research/ci-runners/`), so opening the presets needs a VS 2022 whose bundled CMake is ≥ 3.28 or a standalone CMake ≥ 3.28 set as `cmakeExecutable` in the uncommitted `CMakeUserPresets.json`; command-line builds need only the compiler floor. Linkers: GNU ld for GCC presets, lld for Clang presets when found (`OX_USE_LLD=AUTO`, Arch D83) |
| LTO archive tools (Dist presets) | The compiler's own archiver and ranlib, which CMake finds next to the compiler: `gcc-ar` and `gcc-ranlib` for GCC, `llvm-ar` and `llvm-ranlib` of the compiler's LLVM version for Clang (LLVM's binutils); MSVC, clang-cl and Apple Clang need none | Static libraries of LTO objects need them, so with `OX_DIST` configure stops with a message naming them when either is missing (Arch §3.2, Assets §5.4). Dev box: `gcc-ar-16` and `gcc-ranlib-16` come with GCC 16.2; `llvm-ar` and `llvm-ranlib` are not installed, so `linux-clang-dist` stops at configure there. No gate uses that preset (the release gate builds `linux-gcc-dist`, Arch §16.6); it stays unverified, which `docs/KnownIssues/KI-2.0-1.md` records |
| clang-format, clang-tidy | Major version pinned in `Scripts/ToolVersions.json` (23, the dev-box version); other majors are refused | CI installs the same major |
| Python | ≥ 3.12, stdlib only | Scripts only; builds never need Python. Ubuntu 24.04 ships 3.12.3; 3.12 is the first release whose every version has `tarfile` extraction filters (3.10 has them only from 3.10.12, 3.11 from 3.11.4), so `Vendor.py`'s `filter="data"` never raises `TypeError` |
| git | ≥ 2.41: `Tools.Git.Minimum` of `Scripts/ToolVersions.json`, the one place that names it | The commit gate's patch-ids need git's global option `git --attr-source=<tree>`, which git 2.41.0 added (its release notes; the 2.40.0 manual lacks it); `Scripts/OnyxGit.py` refuses an older git for `PreCommit.py` and `NewWorkPackage.py`, and `RunTests.py`'s tool checks do too (exit 4). Only git 2.56 has computed the patch-ids, whose pinned values `Lint: OnyxGit self-test` checks with every git that runs it (`docs/KnownIssues/KI-2.3-1.md`). Dev box: git 2.56; the hosted `macos-15` image has 2.56.1 (its cached readme), while the git of the `ubuntu-24.04` and `windows-2022` images and of the `release-linux` container (Ubuntu 24.04's package) is verified by the first CI run (`docs/KnownIssues/KI-2.3-3.md`) |
| Linux build headers | `libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev libxext-dev` (or `xorg-dev`); with `OX_GLFW_WAYLAND=ON` also `libwayland-dev libxkbcommon-dev pkg-config` | GLFW's X11 backend is always on for Linux and its configure stops with `FATAL_ERROR` without the RandR, Xinerama, Xkb, Xcursor, XInput and X Shape headers (`glfw/src/CMakeLists.txt:175-213`); `imgui_impl_glfw` includes `<X11/Xatom.h>`. Every Linux CI job installs them and `RunTests.py`'s environment check reports a missing one (exit 4) |
| Vulkan runtime for tests | Loader ≥ 1.3.234 (`VK_LOADER_DRIVERS_SELECT`), Khronos validation layer, Mesa lavapipe | Dev box: loader 1.4.363, Mesa 26.2.4; the lavapipe `driverInfo` is recorded in the golden manifest |
| Linux release runtimes | Rootless podman, every container byte under `.cache/containers/` (Arch D45, U3); `docker.io/library/ubuntu:24.04@sha256:<digest>` and Ubuntu packages from `snapshot.ubuntu.com` at a pinned timestamp, both recorded by WP 10.3 in `Scripts/ToolVersions.json` and reported by it for the orchestrator's entries here and in `Decisions.md` in the `10.gate` commit (Roadmap 10.3) | `Scripts/Package.py` (docker is refused: its daemon stores images in `/var/lib/docker`); GCC 13 inside the container also proves the minimum compiler. Dev box: podman is not installed yet (docker is); the user installs rootless podman before the Phase 10 gate, where the real container build first runs (WP 10.3's tests use a fake `podman`), and the report of the gate before Phase 10 reminds the user. A release gate at which the container path cannot run (podman unavailable, or the pinned image or snapshot unobtainable) still checks the native `linux-gcc-dist` runtime, records each container case as `NotVerified` with its reason in its `GateRecord` and passes when every other case passes; `--check-requirements` fails until the user has accepted those items, and Linux exports say `Distributable: false` meanwhile (Arch D46) |
| macOS developers | Optional Vulkan SDK or Homebrew loader + layers | Validation in development only; exported games load the bundled MoltenVK. CI's `macos` job installs the LunarG Vulkan SDK at `Tools.VulkanSDKMacOS.Version` (`Scripts/ToolVersions.json`, WP 12.3) |
| Agent runs | None: the user declined U5 at the Phase 1 gate, so no agent run executes and no API key or other per-token credential is provided (Arch D118). If the user grants U5 at a later gate (the grant removes Arch D118's `NotVerified` entry from `Scripts/ToolVersions.json` and records there the per-run cost caps the user sets with it), a run needs that grant, Claude Code ≥ 2.1.286 (`Tools.ClaudeCode.Minimum`) and the U5 credential (`ANTHROPIC_API_KEY` or `ONYX_AGENT_API_KEY_HELPER`); unless all three hold, `AgentRun.py` exits before anything runs, whatever credential the environment holds (Arch §12.2) | Not a dependency of any build or test label: only `Scripts/AgentRun.py` uses them (its self-tests run on fakes and need none), and the phase gates run it only after such a grant (Arch D68, D118). Everything it writes stays in the repository: the run directories `build/<preset>/AgentRuns/<Run>/<Attempt>/` (with the isolated `Config/`, `Tmp/` and `Cache/`, the local clone `Checkout/` of the `repository` workflow run, a repository of its own, and the detached worktree `Replay/` of the replay check, registered under the repository's own git directory), the records `Tests/AgentRuns/<Run>/Attempts/Attempt<n>/` and the replay `Tests/Scenarios/AgentRuns/<Run>.jsonl`; `setup` writes the untracked `.claude/settings.local.json` and installs runtimes into `build/<preset>/bin/Runtimes/` (Arch §12.2, §15). Workflow runs exclude every instruction file above their session root through `claudeMdExcludes` (Arch D110) |
| Default locations outside the repository | Redirected or disabled (Arch D110) | ccache: `OX_USE_CCACHE` is OFF by default and, when ON, runs ccache only (sccache is not supported) with `<repo>/.cache/ccache`, its `temporary_dir` `<repo>/.cache/ccache/tmp` and `<repo>/Scripts/Ccache.conf` as absolute paths, never `~/.cache/ccache`, `~/.config/ccache` or `$XDG_RUNTIME_DIR/ccache-tmp`, and with `CCACHE_REMOTE_STORAGE`, `CCACHE_SECONDARY_STORAGE`, `CCACHE_LOGFILE`, `CCACHE_STATSLOG` and `CCACHE_DEBUGDIR` unset, which configure checks; `/tmp`: every preset sets `TMPDIR` to `<repo>/build`, so GCC's intermediate assembly and LTO partitions stay inside the repository whatever the caller exported, and CTest sets `TMPDIR=<TestOutput>/Tmp` for every test (Design/Testing.md §2.3); the Mesa shader cache (`~/.cache/mesa_shader_cache*`) and any other `~/.cache/` user: `XDG_CACHE_HOME` (every CTest label) and `MESA_SHADER_CACHE_DIR` (every device-creating label) inside `TestOutput/` for CTest (Design/Testing.md §2.3), inside `<Dir>/Cache/` for every child process of an agent run and inside `$TMP/Cache/` for documented demos (Roadmap §0); the Vulkan loader's user manifest directories (`$XDG_CONFIG_HOME/vulkan/` and `$XDG_DATA_HOME/vulkan/`, defaulting to `~/.config/` and `~/.local/share/`, read and never written; the cached `LoaderLayerInterface.md`): `VK_LOADER_LAYERS_DISABLE=~implicit~` for every device-creating CTest label, agent runs and demos, so no user-installed implicit layer joins those processes; Claude Code's `~/.claude` and `/tmp`: `CLAUDE_CONFIG_DIR`, `CLAUDE_CODE_TMPDIR` and `TMPDIR` in agent runs; podman: `.cache/containers/` (D45); editor and player user settings: `ONYX_SETTINGS_DIR` for every CTest label (scripts that start a windowed player included) and GUI demos (headless runs read and write none, Arch §8.1); Python bytecode: `Scripts/__pycache__/`, gitignored, from manual runs only (CTest sets `PYTHONDONTWRITEBYTECODE`) |
| CI and its results (U4) | Nothing to install or pay for: `origin` is the user's public GitHub repository, and `ci.yml` uses only standard GitHub-hosted runners, free for public repositories, never larger or self-hosted runners or paid services (Arch D117). `ONYX_CI_TOKEN` (a GitHub token that can read the repository's Actions runs, in the environment only) is optional | Before each push the `pre-push` hook (`RunTests.py --check-origin`) checks through the GitHub REST API that `origin` is still public, else the push is refused and the orchestrator asks the user; the orchestrator pushes `main` with the user's own git credentials (Arch D117). `RunTests.py --fetch-ci` reads the workflow runs and jobs of the gate-tested `HEAD`, which the orchestrator pushes before the `N.gate` commit (Arch D116), through the GitHub REST API (stdlib `urllib`) without authentication into `build/linux-clang-debug/TestOutput/CI/<job>.json` (Type `CiJobResult`, Arch D108); it sends `ONYX_CI_TOKEN` only when that is set, never logs or writes it, and stops with a message that names `ONYX_CI_TOKEN` on a 401, 403 or 404 response or when the rate limit (60 unauthenticated requests per hour) is reached |
| Wayland smoke (CI) | `weston` from the pinned Ubuntu snapshot in the `release-linux` container | Headless compositor for Arch D80's Wayland check (WP 12.3) |
