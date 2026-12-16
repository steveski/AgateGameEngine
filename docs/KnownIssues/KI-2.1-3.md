# KI-2.1-3: GLFW's license text lacks the MIT notices of the Wayland protocol files compiled into Linux runtimes

- **Status:** Open
- **Area:** Vendor
- **Plan:** The user chose the second form at the Phase 2 gate (`docs/Decisions.md`, "2026-12-16 — Phase 2 gate", O-b):
  `Vendor.py` learns a `License` that joins several `Extract` ranges, so that only the nine `<copyright>` blocks of the
  Wayland protocol files follow `LICENSE.md`, with `Spdx` `Zlib AND MIT`. An orchestrator amendment lands it before WP
  10.2, whose `cmake/OnyxPackaging.cmake` first copies license texts into exports, merges: `Scripts/Vendor.py` with its
  self-test, the `GLFW` entry of `Vendor/Vendor.json`, `python3 Scripts/Vendor.py sync GLFW`, Dependencies §2 (GLFW's
  License: Zlib; MIT for the Wayland protocol files `deps/wayland/*.xml` compiled in with `OX_GLFW_WAYLAND`), §7.1 and
  §7.2 and Design/Export.md §6.3, through skill `onyx-vendor-update`, which only the user starts (a typed
  `/onyx-vendor-update`, CLAUDE.md); this file closes with that amendment

## Problem
The `GLFW` entry of `Vendor/Vendor.json` records `Zlib` with `License.File` `LICENSE.md`. GLFW's kept
`deps/wayland/*.xml` (wayland, xdg-shell, viewporter, xdg-decoration-unstable-v1, xdg-activation-v1,
fractional-scale-v1, idle-inhibit-unstable-v1, pointer-constraints-unstable-v1, relative-pointer-unstable-v1) each carry
a `<copyright>` block with the MIT permission notice, which must be included in all copies or substantial portions
(`deps/wayland/wayland.xml:5-7` names Kristian Høgsberg, Intel Corporation and Collabora). When GLFW's Wayland backend
is built, `Vendor/GLFW/src/CMakeLists.txt:87` and `:92` run `wayland-scanner client-header` and `private-code` on
them, and the generated code is compiled into the Linux runtime; distributable Linux runtimes are built with
`OX_GLFW_WAYLAND=ON` (Design/Export.md §14, Arch §3.2). Reproduce:

```
grep -l "Permission is hereby granted" Vendor/GLFW/deps/wayland/*.xml | wc -l
grep -c "Permission is hereby granted" Vendor/GLFW/LICENSE
```

The first command prints 9, the second 0.

## Impact
A Linux export with the Wayland backend would ship the protocol code without its MIT notices in `LICENSES/GLFW.txt`
(Design/Export.md §6.3). No export exists before Phase 10, so nothing has shipped; builds without Wayland (the dev box,
Windows, macOS) compile none of these files.

## Workaround
None

## Resolution
None yet
