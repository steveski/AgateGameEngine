# KI-2.4-7: On Windows RemoveAll fails on a directory while a reader holds a file below it

- **Status:** Open
- **Area:** Platform
- **Plan:** The fix of orchestrator decision K-a, amendment `3.amend-2` (docs/Decisions.md, "2026-12-15 —
  POSIX-semantics deletion on Windows (3.amend-2)"), awaits its first Windows run: on Windows `FileSystem::Remove` and
  `RemoveAll` delete every entry by handle with `SetFileInformationByHandle(FileDispositionInfoEx)` and
  `FILE_DISPOSITION_FLAG_DELETE | FILE_DISPOSITION_FLAG_POSIX_SEMANTICS`, as decision H-a renames, and fall back to
  `FileDispositionInfo` only where the volume, its driver or the OS refuses POSIX semantics (`KI-2.4-4`). No Windows
  build has compiled or run it yet: the latest CI runs, 49466186827 and 49745456007, tested the code before
  `3.amend-2`, and the `windows` and `windows-min` jobs of the Phase 3 gate's CI run, the first push after `3.amend-2`,
  are the first to do so. The issue closes when those jobs pass `FileSystem: RemoveAll removes a tree while a reader
  holds one of its files`, K-a's regression test on Windows, and `FileSystem: Remove frees the name of a file that a
  reader holds` (`Tests/Unit/Platform/FileSystemTests.cpp`); the closing commit writes the Resolution, and a failure
  there is fixed by an orchestrator amendment. Until then the issue stays `Open`, since docs/KnownIssues/README.md has
  no status for a fix that CI has not yet run; that docs/Decisions.md entry records this exception.

## Problem
`FileSystem::RemoveAll` deleted each entry by handle with `FileDispositionInfo` (`DeleteByHandle` in
`Onyx/Source/Onyx/Platform/Windows/FileSystemWindows.cpp`). Microsoft's documentation of
`FILE_DISPOSITION_INFORMATION_EX` states that without `FILE_DISPOSITION_POSIX_SEMANTICS` "a file marked for deletion
is not actually deleted until all open handles for the file have been closed". A file that a reader holds open with
`FILE_SHARE_DELETE` (every Onyx reader: `File`, `VFSFile` and `PakFile`) therefore stayed in its directory, pending
deletion, while the reader lived, and the removal of that directory failed with `ERROR_DIR_NOT_EMPTY`: it was retried
20 times 50 ms apart and then failed with `IOError`. POSIX `unlink` removes the name at once, so `rmdir` succeeds there.
This part of the former `KI-2.4-4` stayed open after decision H-a, which covers renames only.

To reproduce on Windows before `3.amend-2`: open `C:/x/Folder/a.txt` with `File::OpenRead`, then call
`FileSystem::RemoveAll("C:/x/Folder")` while the `File` lives. `FileSystem: a file that another handle holds is
replaced, moved and removed` (`Tests/Unit/Platform/FileSystemTests.cpp`) covers only a holder without
`FILE_SHARE_DELETE` that lets go within the retries; both Windows jobs passed it in CI runs 49466186827 and
49745456007. No case of those runs held a file below a removed directory with a reader that shares deletion, so they
neither showed this failure nor verify the fix.

## Impact
Before `3.amend-2`, removing a tree on Windows while a reader held one of its files failed after about one second with
`IOError` naming the directory of that file; the entries removed before stayed removed, the held file went when its
reader closed it, and the rest of the tree stayed. `FileSystem::Remove` of a held file succeeded, but its name could
stay pending deletion until the reader closed it (unverified: `DeleteFileW` on current Windows may itself delete with
POSIX semantics on NTFS). Since `3.amend-2` both take the name at once on NTFS, unverified until the Windows jobs of
the Phase 3 gate's CI run pass the cases of the Plan. A volume without POSIX semantics (FAT32) keeps the old behaviour,
which `KI-2.4-4` records. Linux and macOS are not affected.

## Workaround
None needed on NTFS once the Windows jobs of the Phase 3 gate's CI run pass the cases of the Plan; until then, and on
volumes without POSIX semantics (`KI-2.4-4`), close every `File`, `VFSFile` and `PakFile` of the files below a
directory before removing it.

## Resolution
None yet
