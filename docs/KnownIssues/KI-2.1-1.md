# KI-2.1-1: The vendor integration is unverified with MSVC, on macOS and with the CI minimum compilers

- **Status:** Open
- **Area:** Vendor
- **Plan:** The first CI run, at the Phase 2 gate push (Arch D108, D116, D117), builds `all`, `OnyxVendorSmoke`
  included, in the `windows` and `windows-min` (MSVC), `macos` (Apple Clang 16), `linux-gcc13` (GCC 13) and
  `linux-clang` (Clang 17) jobs; each failure is fixed at that gate (an orchestrator amendment of
  `Vendor/CMakeLists.txt`, `Vendor/Integration/` or `Tests/Vendor/`) or recorded in a `KI-2-<n>` file that the user
  accepts, and this file is closed when those jobs have passed

## Problem
WP 2.1 configured, built and tested its vendor integration only on the dev box (openSUSE Tumbleweed; GCC 16.2,
Clang 23.1 with lld, CMake 4.4.3; X11 headers, no Wayland packages, no Vulkan SDK). These branches of
`Vendor/CMakeLists.txt`, `Vendor/Integration/` and `Tests/Vendor/` have never been configured or compiled:
- MSVC (`windows-msvc-*` presets, Ninja): Jolt's PUBLIC `JPH_USE_SSE4_1 JPH_USE_SSE4_2` for x64 (the condition is
  `CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" AND CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64"`, Design/Physics.md
  §10), `OnyxLua`'s `_CRT_SECURE_NO_WARNINGS`, `OnyxAsio`'s `_WIN32_WINNT=0x0A00` with `ws2_32` and `mswsock`, GLFW,
  NVRHI and Jolt with the static runtime (Arch D20), and the `_MSC_VER` branch of the generated Lua forwarding headers
  (`#pragma system_header`) under `/W4` with warnings as errors, which Testing.md §9.6 assigns to the `windows` and
  `windows-min` builds of `OnyxVendorSmoke` (Arch D99). NVRHI appends `/W4` to `CMAKE_CXX_FLAGS` in its own directory,
  so its units are expected to print command-line warning D9025 (`/W4` overridden by `ox_vendor_silence`'s `/w`);
  vendor targets never treat warnings as errors, so it fails nothing.
- macOS (`macos-*` presets, universal `arm64;x86_64`): the IMPORTED GLOBAL target `MoltenVK::MoltenVK`,
  `OnyxMiniaudio`'s PUBLIC `MA_NO_RUNTIME_LINKING` with the CoreFoundation, CoreAudio and AudioToolbox frameworks, and
  GLFW's Cocoa backend.
- The minimum compilers of Dependencies §8 (Arch D104): GCC 13 and Clang 17 compile every vendored library and
  `OnyxVendorSmoke` (the Onyx warning set with `-Werror`) only in CI; the GCC `-Wnull-dereference` pragma around
  `<asio.hpp>` in `Tests/Vendor/VendorSmoke.cpp` was measured with GCC 16.2 alone.

GLFW's Wayland backend has never been built either, and no job of the first CI run installs its packages: `KI-2.1-5`
records it with its own plan. Reproduce at the Phase 2 gate, after the push:

```
python3 Scripts/RunTests.py --fetch-ci
```

## Impact
Builds with MSVC, on macOS or with GCC 13 and Clang 17 may fail to configure or compile the vendor targets or the smoke
target until the gate fixes them. Linux with GCC 16.2 and Clang 23.1 is verified without GLFW's Wayland backend
(`KI-2.1-5`): every preset that a gate builds (`linux-clang-debug`, `linux-gcc-debug`, `linux-gcc-release`,
`linux-clang-asan`, `linux-clang-tsan`, `linux-gcc-dist`) builds warning-free from a clean directory, and the `vendor`
label passes.

## Workaround
None

## Resolution
None yet
