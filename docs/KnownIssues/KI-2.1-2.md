# KI-2.1-2: MoltenVK's license text lacks the notice of the cereal library compiled into its dylib

- **Status:** Closed (Work-Package 3.amend-8)
- **Area:** Vendor
- **Plan:** Done: orchestrator amendment 3.amend-8 (`docs/Decisions.md`, "2026-12-17 — License texts for cereal and
  the Wayland protocol files (3.amend-8)", W-a) landed the data addition that the user approved at the Phase 2 gate
  ("2026-12-16 — Phase 2 gate", O-a), through skill `onyx-vendor-update`, which the user started, before WP 10.2,
  whose `cmake/OnyxPackaging.cmake` first copies license texts into exports, merges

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
None needed since the fix.

## Resolution
Closed by orchestrator amendment 3.amend-8 (decision W-a). `Vendor/Vendor.json` has the macOS-only `Player` entry
`Cereal` of `Kind` `File`: cereal's `LICENSE` from
`https://raw.githubusercontent.com/USCiLab/cereal/a56bad8bbb770ee266e930c95d37fff2a5be7fea/LICENSE` (1,542 bytes,
SHA-256 `58604a126af6a671ea390ee3d5b3e42228aa59b2858fb7af1d5b20b31739ccbb`, the BSD 3-clause text, "Copyright (c)
2013-2022, Randolph Voorhies, Shane Grant"), at the commit that MoltenVK v1.4.2 builds with: the whole content of its
`ExternalRevisions/cereal_repo_revision`. Its `License` is `{"Files": ["LICENSE"], "Spdx": "BSD-3-Clause"}`, and
`Vendor.py sync Cereal` wrote `Vendor/Cereal/LICENSE` (1,563 bytes: the text under a `----- LICENSE -----` line).
Design/Export.md §6.3 lists Cereal beside MoltenVK in the macOS set, so a macOS export's `LICENSES/Cereal.txt` carries
cereal's copyright notice, conditions and disclaimer, as clause 2 of BSD-3-Clause requires; `MoltenVK`'s own entry is
unchanged. A MoltenVK bump re-pins `Cereal` to the new tag's `cereal_repo_revision` in the same commit (Dependencies
§7.1, §7.3). `Vendor: verify` checks the new tree and its `LICENSE` offline, and the `Vendor.py --self-test` case
`sync: License Files naming the kept upstream LICENSE (Spdlog's form)` covers the form.
