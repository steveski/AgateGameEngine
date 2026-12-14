# KI-2.4-5: ProjectPathSet compares whole paths, so directories that differ only in case pass

- **Status:** Closed (Work-Package 2.4)
- **Area:** Platform
- **Plan:** Fixed in WP 2.4 by orchestrator decision H-b (2026-12-14): `ProjectPathSet` folds every directory of its
  paths too; orchestrator amendment 2.amend-3 brings Design/Core.md C11 and the contract comment of the frozen
  `Onyx/Source/Onyx/Platform/FileSystem.h` along

## Problem
`ProjectPathSet` (`Onyx/Source/Onyx/Platform/FileSystem.cpp`) refused only two paths whose whole texts fold equal, as
its frozen contract stated (`FileSystem.h`: "two paths collide when they are equal after folding"). Two paths whose
directories differ only in case were not equal after folding, so they passed: `Textures/A.png` beside
`textures/B.png`. `ValidateProjectPath(path, set)`, `PakFile::Open`, `PakWriter::AddFile` and
`VirtualFileSystem::MountMemory`, which check their paths with a `ProjectPathSet`, accepted such a set too.

To reproduce before the fix: insert `Textures/A.png`, then `textures/B.png` into a `ProjectPathSet`; the second
`Insert` succeeded.

## Impact
A project made on Linux could hold `Textures/` and `textures/` as two directories. A Windows or macOS checkout keeps
one directory with both files, whose name has only one of the two cases, so the VFS, whose lookups are exact-case on
every mount (Design/Core.md C11), would have found the files below the other spelling nowhere (`NotFound` with a case
hint).

## Workaround
None needed since the fix.

## Resolution
Closed by WP 2.4 (decision H-b). A `ProjectPathSet` treats every directory of its paths as part of the set for
equivalence: a path collides when it, or one of its directories, folds equal to another spelling of a path of the set
or of one of their directories, so `textures/B.png` beside `Textures/A.png` is a `Conflict` that names both spellings
of the directory, and `FindEquivalent` reports the colliding directory (`Textures`). `ValidateProjectPath(path, set)`,
`PakFile::Open` (a `ParseError` for the pak), `PakWriter::AddFile` and `VirtualFileSystem::MountMemory` decide alike.
Tests: `FileSystem: ProjectPathSet reports directories that differ only in case, nested ones included`, and the
directory cases of `PakFile: misaligned, out-of-range, unsorted, duplicate, invalid and colliding entries fail`,
`PakWriter: AddFile refuses invalid paths, duplicates, case collisions and files that are also directories`,
`VirtualFileSystem: MountMemory refuses invalid paths, case collisions and files that are also directories` and
`VirtualFileSystem: lookups are exact-case`.
