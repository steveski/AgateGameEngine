# KI-2.1-2: MoltenVK's license text lacks the notice of the cereal library compiled into its dylib

- **Status:** Open
- **Area:** Vendor
- **Plan:** The user approved the data addition at the Phase 2 gate (`docs/Decisions.md`, "2026-12-16 — Phase 2 gate",
  O-a): cereal's `LICENSE` from `github.com/USCiLab/cereal` at the revision that MoltenVK v1.4.2 builds with, as a
  macOS-only `Player` entry of `Kind` `File` (a `Binary` entry takes archive sources only) with `License.Files` that
  `LICENSE` and `Spdx` `BSD-3-Clause`, so that Design/Export.md §6.3 copies it. An orchestrator amendment lands it
  before WP 10.2, whose `cmake/OnyxPackaging.cmake` first copies license texts into exports, merges
  (`Vendor/Vendor.json`, `Vendor.py sync`, Dependencies §3 and §7.1, Export.md §6.3), through skill
  `onyx-vendor-update`, which only the user starts (a typed `/onyx-vendor-update`, CLAUDE.md); this file closes with
  that amendment

## Problem
The `MoltenVK` entry of `Vendor/Vendor.json` records `Apache-2.0` with `License.File` `MoltenVK/LICENSE`, the only
license file among the 92 members of the pinned `MoltenVK-macos.tar` (v1.4.2). The universal
`Vendor/MoltenVK/MoltenVK/MoltenVK/dynamic/dylib/macOS/libMoltenVK.dylib` that macOS players load and that exports copy
into `<Name>.app/Contents/Frameworks/` (Dependencies §5) also contains compiled code of cereal, the serialization
library of MoltenVK's pipeline cache (the tar's `MoltenVK/Docs/Whats_New.md:810`: "Add `MVK_USE_CEREAL` build setting
to avoid use of Cereal external library (for pipeline caching)"), which is BSD-3-Clause licensed: clause 2 of that
license requires a binary redistribution to reproduce cereal's copyright notice, conditions and disclaimer. The dylib's
other bundled libraries, SPIRV-Cross and SPIRV-Tools, are Apache-2.0, which `MoltenVK/LICENSE` covers. Reproduce:

```
strings -a Vendor/MoltenVK/MoltenVK/MoltenVK/dynamic/dylib/macOS/libMoltenVK.dylib | grep -c cereal
```

prints 174 (for example `N6cereal18BinaryInputArchiveE`, `N6cereal19BinaryOutputArchiveE`); with `grep -c
spirv_cross` and `grep -c spvtools` it counts 11,209 and 693 strings. The text needs a new download source, which only
the user can approve.

## Impact
A macOS export would ship cereal's code in `libMoltenVK.dylib` without cereal's notice in `LICENSES/` (Design/Export.md
§6.3 copies `Vendor/MoltenVK/LICENSE` only). No export exists before Phase 10 (WP 10.2 copies the license texts), so
nothing has shipped; development builds on macOS are unaffected.

## Workaround
None

## Resolution
None yet
