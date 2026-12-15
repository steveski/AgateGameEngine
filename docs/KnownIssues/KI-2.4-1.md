# KI-2.4-1: ProjectPathSet folds only ASCII, Latin-1, basic Greek and Cyrillic, and never normalizes

- **Status:** Open
- **Area:** Platform
- **Plan:** No fix planned for v1: Design/Core.md C11 fixes the folded ranges, and §8 extends them only with a tested
  table; a wider fold changes the contract comment of the frozen `Onyx/Source/Onyx/Platform/FileSystem.h`, so it needs
  an orchestrator amendment and a work package that brings the table with its tests.

## Problem

`ProjectPathSet` and the `ValidateProjectPath` overload that takes one (`Onyx/Source/Onyx/Platform/FileSystem.cpp`,
`FoldCodePoint`) treat two project paths as one when they are equal after folding upper case to lower case in ASCII,
the Latin-1 Supplement (U+00C0-U+00DE without U+00D7), Greek (U+0391-U+03A9 without the unassigned U+03A2) and
Cyrillic (U+0400-U+042F), as `FileSystem.h` and Design/Core.md C11 state. NTFS, which compares names through its
upper-case table, and APFS, whose case-insensitive volumes fold case and normalization, also treat as one name:

- Letters of other blocks: Latin Extended-A (`Ā` and `ā`, `Ÿ` and `ÿ`), Armenian, Georgian, Cherokee, fullwidth Latin
  (`Ａ` and `ａ`) and more.
- Letters inside the folded blocks whose upper cases agree while their lower cases differ: the final sigma `ς`
  (U+03C2) and `σ` (U+03C3), both `Σ`; the micro sign `µ` (U+00B5) and `μ` (U+03BC), both `Μ`.
- Canonically equivalent spellings, on APFS: `Château` with the precomposed `â` (U+00E2, NFC) and with `a` followed by
  the combining circumflex U+0302 (NFD). `ValidateProjectPath` accepts both, a `ProjectPathSet` keeps both, and APFS
  stores them as one file.

Reproduce with a `ProjectPathSet`: insert `Āb`, then `āb`; insert `σ`, then `ς`; insert `"Ch\xC3\xA2teau"`, then
`"Cha\xCC\x82teau"`. Each second `Insert` succeeds, where a `Conflict` would match NTFS or APFS.

## Impact

A project made on Linux can hold two paths that Windows or macOS store as one file: checking it out or copying it
there keeps only one of them. Every collision of ASCII names, accented Latin-1 letters and Greek and Cyrillic capitals
is reported (`FileSystem: ProjectPathSet reports Assets/A.lua vs assets/a.LUA and non-ASCII names that differ only in
case`). Lookups are unaffected: the VFS compares paths exactly on every OS (Design/Core.md C11).

## Workaround

Name project files in ASCII or in the folded scripts, in NFC (the form that keyboards and the editor produce), and
never give two files of one project names that differ only in the case of other letters.

## Resolution

None yet.
