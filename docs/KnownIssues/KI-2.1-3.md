# KI-2.1-3: GLFW's license text lacks the MIT notices of the Wayland protocol files compiled into Linux runtimes

- **Status:** Closed (Work-Package 3.amend-8)
- **Area:** Vendor
- **Plan:** Done: orchestrator amendment 3.amend-8 (`docs/Decisions.md`, "2026-12-17 — License texts for cereal and
  the Wayland protocol files (3.amend-8)", W-b) landed the second form, which the user chose at the Phase 2 gate
  ("2026-12-16 — Phase 2 gate", O-b), through skill `onyx-vendor-update`, which the user started, before WP 10.2,
  whose `cmake/OnyxPackaging.cmake` first copies license texts into exports, merges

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
None needed since the fix.

## Resolution
Closed by orchestrator amendment 3.amend-8 (decision W-b). An item of a `License.Files` list may now be a range object
`{"File", "Begin", "End"}` that means what `License.Extract` means, by the same rule and refusals (Dependencies §7.1,
§7.2). The `GLFW` entry's `License` is `Files`: `"LICENSE.md"`, then for each of the nine protocol files, in path byte
order, the range `{"Begin": "<copyright>", "End": "</copyright>", "File": "deps/wayland/<name>.xml"}`, with `Spdx`
`Zlib AND MIT`. `Vendor.py sync GLFW` rewrote `Vendor/GLFW/LICENSE` (12,573 bytes: `LICENSE.md` under its header line,
then nine parts headed `----- deps/wayland/<name>.xml -----`, each holding that file's `<copyright>` block) and recorded
`TreeSHA256` `6552f578f84a503acd36352917b3365c026adb19a7e68e7d95f7811f285a4eb9`; no protocol file ships whole, and
Design/Export.md §6.3 lists GLFW's text with the Wayland notices. The reproduce commands now print 9 and 9.

`Vendor: verify` checks the tree and takes every range from its kept file again. These cases of
`Lint: Vendor self-test` (`Vendor.py --self-test`) cover the form and its refusals:
- `sync: License Files joining a whole file and Extract ranges of two files (GLFW's form); verify takes the ranges again and rejects one changed byte and another item order`
- `sync: License Files naming the kept LICENSE whole, then a range; verify checks the frame and the range`
- `License ranges (Extract or a Files item, one rule): an unknown key is refused`
- `License ranges: a missing File, Begin or End is refused`
- `License ranges: a File, Begin or End that is not a non-empty string is refused`
- `License ranges: a File that the entry does not keep fails sync and verify`
- `License ranges: a Begin that does not occur fails sync and verify`
- `License ranges: an End that does not follow Begin fails sync and verify`
- `License ranges: a File named LICENSE is refused`
- `License Files: an item that is neither a path nor a range object, a path that leaves the tree or an item that repeats another is refused`
