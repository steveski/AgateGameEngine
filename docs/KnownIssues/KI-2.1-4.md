# KI-2.1-4: The pinned Cousine OFL.txt names other copyright holders than the shipped Cousine font

- **Status:** Open
- **Area:** Vendor
- **Plan:** The user decides at the Phase 2 gate (hard rule 3) between accepting the text as it is and an OFL text
  with the shipped font's own notice (from an earlier `google/fonts` commit, if one has it, or from another source that
  the user approves); the orchestrator lands that change as an amendment (`Vendor/Vendor.json`, `Vendor.py update` and
  `sync FontLicenses`, and the documents that record the pinned text: Dependencies §3 and §7.2 and Arch §0's data
  additions, for a source other than `google/fonts` also Dependencies §7.1 and Design/Export.md §6.3) before WP 10.2,
  whose `cmake/OnyxPackaging.cmake` first copies license texts into exports, merges, and this file closes with that
  amendment or with the user's acceptance

## Problem
`Vendor/FontLicenses/OFL.txt`, Cousine's `ofl/cousine/OFL.txt` from `github.com/google/fonts` at the commit that WP 2.1
pinned (`a3ce071dcb9e6fee84b92523b8064a9eee8742ad`), begins with the copyright line `Copyright 2026 The Cousine Project
Authors (https://github.com/googlefonts/cousine)`, and `Vendor/FontLicenses/LICENSE` carries it into the
`LICENSES/FontLicenses.txt` of every export (Design/Export.md §6.3). The Cousine that ships, `Builtin/Fonts/Mono` from
`Vendor/ImGui/misc/fonts/Cousine-Regular.ttf` of the ImGui pin (Arch D26), is `Version 1.00` by Ascender Corporation:
its name table gives the copyright notice `Digitized data copyright (c) 2010 Google Corporation.` and `Licensed under
the SIL Open Font License, Version 1.1`, as `docs/FONTS.md:597-599` of the pinned ImGui archive does. The license
terms agree (OFL-1.1); the copyright line names other holders and another year. Reproduce:

```
head -n 1 Vendor/FontLicenses/OFL.txt
strings -a Vendor/ImGui/misc/fonts/Cousine-Regular.ttf | grep -i copyright
```

The first command prints the 2026 line, the second `Digitized data copyright (c) 2010 Google Corporation.`.

A text with the shipped font's notice needs a source or a `Vendor.py` form that the user has not approved: a `License`
takes exactly one of `File`, `Extract`, `Text` and `Files` (Dependencies §7.1), and `FontLicenses` needs `Files` for
its two texts, so without a new `Vendor.py` form its `LICENSE` can neither put an inline notice before `OFL.txt` (an
inline `Text` beside `Files`) nor take `OFL.txt` from its second paragraph on (several joined `Extract` ranges, like the
second form of `KI-2.1-3`). Whether an earlier `google/fonts` commit holds an `ofl/cousine/OFL.txt` with the 2010
notice was not checked: the orchestrator's network rule for WP 2.1 allowed only `Vendor.py` downloads and
`git ls-remote`, and neither lists a file's history. The history of that path on GitHub answers it; such a commit would
move `FontLicenses` source 2 (`Vendor.py update FontLicenses --source 2 --ref <commit>`), a pin change that needs the
user's approval.

## Impact
An export would ship `Builtin/Fonts/Mono` with an OFL text whose copyright line names the 2026 Cousine Project Authors
instead of the shipped font's 2010 Google notice. The font itself carries its notice and its license name in its name
table, which the OFL's condition 2 allows ("in the appropriate machine-readable metadata fields within text or binary
files"). No export exists before Phase 10, so nothing has shipped; development builds are unaffected.

## Workaround
None

## Resolution
None yet
