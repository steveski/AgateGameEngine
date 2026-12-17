# KI-2.1-1: The vendor integration is unverified on macOS until a CI run passes the macos job

- **Status:** Open
- **Area:** Vendor
- **Plan:** The Phase 3 gate's CI run (Arch D108, D116, D117), after the orchestrator amendment early in Phase 3 that
  fixes KI-2-2, builds `all`, `OnyxVendorSmoke` included, in the `macos` job (Apple Clang 16) and runs its `unit`
  step; a failure there is fixed at that gate (an orchestrator amendment) or recorded in a `KI-3-<n>` file that the
  user accepts, and this file is closed when that job has passed. The MSVC items hold since run 49745456007 passed
  `windows` and `windows-min` (Problem)

## Problem
WP 2.1 configured, built and tested its vendor integration only on the dev box (openSUSE Tumbleweed; GCC 16.2,
Clang 23.1 with lld, CMake 4.4.3; X11 headers, no Wayland packages, no Vulkan SDK). These branches of
`Vendor/CMakeLists.txt`, `Vendor/Integration/` and `Tests/Vendor/` were never compiled there:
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

GLFW's Wayland backend has never been built either, and no job of the first CI run installs its packages: `KI-2.1-5`
records it with its own plan.

The first CI run, 49412299157 for `main` 4f1c8e6, verified the minimum compilers of Dependencies §8 (Arch D104):
`linux-gcc13` (GCC 13) and `linux-clang` (Clang 17) passed, so both compile every vendored library and
`OnyxVendorSmoke` (the Onyx warning set with `-Werror`; GCC 13 with the `-Wnull-dereference` pragma around
`<asio.hpp>` in `Tests/Vendor/VendorSmoke.cpp`, which orchestrator amendment 3.amend-7 later removed, once the warning
set had dropped `-Wnull-dereference` for GCC: decision S-j of `docs/Decisions.md`, "2026-12-16 — WP 3.3 Scene core",
gives the flag to Clang only), and `linux-clang` also passed the `vendor` label. `macos`, `windows` and `windows-min`
failed in their build steps, which `docs/Decisions.md` ("2026-12-15 — First CI run fixes and diagnostics
(2.amend-5)", which renames the files `VERSION.txt`) traces to the vendored `VERSION` files: on their case-insensitive
file systems `#include <version>` opens `Vendor/GLM/VERSION` and the other tree roots that are include directories. No
job log was read, so none of the MSVC and macOS items above was verified; they stay open until the next run.

The second run, 49466186827 for `main` 8323778, built `all` in `macos`, `windows` (MSVC 14.4x) and `windows-min`
(MSVC 14.38): every item above configured and built, the universal macOS build and the IMPORTED `MoltenVK::MoltenVK`
included, and `OnyxVendorSmoke`, which the Windows jobs compile with `/W4` and warnings as errors (Testing.md §9.6),
built too, so the `_MSC_VER` branch of the generated Lua forwarding headers holds. Each job then failed one `unit` case
outside the vendor integration, `Reflection: ToJSON output passes ValidateJSON` in `macos` and
`TestMain: test processes disable core dumps and crash dialogs` in the Windows jobs, which `docs/Decisions.md`
("2026-12-15 — Second CI run fixes (2.amend-6)") fixes. Those jobs do not run the `vendor` label
(`Scripts/Ci/Jobs.json`).

The third run, 49745456007 for `main` ebc676d (`docs/Decisions.md`, "2026-12-16 — Phase 2 gate"), passed `windows`
and `windows-min` whole: both built `all` again, `OnyxVendorSmoke` with `/W4` and warnings as errors included, and
passed every `unit` case, so the MSVC items above hold. `macos` built `all` again, `OnyxVendorSmoke` included, and
failed one `unit` case outside the vendor integration, `Process: only the three pipes are inherited`, on the test's own
argument parser (KI-2-2), which the user accepted as `NotVerified` at the Phase 2 gate (O-d). Only the macOS items stay
open, until a run passes the `macos` job.

Reproduce at the Phase 3 gate, after its push:

```
python3 Scripts/RunTests.py --fetch-ci
```

## Impact
MSVC and macOS compiled and linked the vendor targets and the smoke target in runs 49466186827 and 49745456007, and the
latter passed both Windows jobs, so the MSVC items hold. On macOS every `unit` case but KI-2-2's passed in run
49745456007; what stays unverified is a whole passing run of the `macos` job, which does not run the `vendor` label. No
local preset builds with MSVC or Apple Clang, so only a CI run finds a change that breaks those builds. Linux is
verified without GLFW's Wayland backend (`KI-2.1-5`): with GCC 16.2 and Clang 23.1 every preset that a gate builds
(`linux-clang-debug`, `linux-gcc-debug`, `linux-gcc-release`, `linux-clang-asan`, `linux-clang-tsan`, `linux-gcc-dist`)
builds warning-free from a clean directory and the `vendor` label passes, and GCC 13 and Clang 17 passed in CI
(run 49412299157).

## Workaround
None

## Resolution
None yet
