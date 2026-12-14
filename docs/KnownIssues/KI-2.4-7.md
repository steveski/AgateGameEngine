# KI-2.4-7: On Windows RemoveAll fails on a directory while a reader holds a file below it

- **Status:** Open
- **Area:** Platform
- **Plan:** An orchestrator decision before the first work package that removes trees whose files a reader may hold
  open (asset re-imports and cache cleanup, Design/Assets.md; export staging, Export.md): either accept the limitation,
  or delete by handle with POSIX semantics, as decision H-a renames (`SetFileInformationByHandle` with
  `FileDispositionInfoEx`, `FILE_DISPOSITION_FLAG_DELETE | FILE_DISPOSITION_FLAG_POSIX_SEMANTICS`, falling back to
  `FileDispositionInfo` where a volume refuses it), an amendment of
  `Onyx/Source/Onyx/Platform/Windows/FileSystemWindows.cpp` with a cross-platform case "FileSystem: RemoveAll removes a
  tree while a reader holds one of its files"

## Problem
`FileSystem::RemoveAll` deletes each entry by handle with `FileDispositionInfo` (`DeleteByHandle` in
`Onyx/Source/Onyx/Platform/Windows/FileSystemWindows.cpp`). Microsoft's documentation of
`FILE_DISPOSITION_INFORMATION_EX` states that without `FILE_DISPOSITION_POSIX_SEMANTICS` "a file marked for deletion
is not actually deleted until all open handles for the file have been closed". A file that a reader holds open with
`FILE_SHARE_DELETE` (every Onyx reader: `File`, `VFSFile` and `PakFile`) therefore stays in its directory, pending
deletion, while the reader lives, and the removal of that directory fails with `ERROR_DIR_NOT_EMPTY`: it is retried 20
times 50 ms apart and then fails with `IOError`. POSIX `unlink` removes the name at once, so `rmdir` succeeds there.
This part of the former `KI-2.4-4` stays open after decision H-a, which covers renames only.

To reproduce on Windows: open `C:/x/Folder/a.txt` with `File::OpenRead`, then call
`FileSystem::RemoveAll("C:/x/Folder")` while the `File` lives. `FileSystem: a file that another handle holds is
replaced, moved and removed` (`Tests/Unit/Platform/FileSystemTests.cpp`) covers only a holder without
`FILE_SHARE_DELETE` that lets go within the retries.

## Impact
On Windows, removing a tree while a reader holds one of its files fails after about one second with `IOError` naming the
directory of that file. The removal stops there: the entries removed before stay removed, the held file goes when its
reader closes it, and the rest of the tree stays. `FileSystem::Remove` of a held file succeeds, but its name may stay
pending deletion until the reader closes it (unverified, `KI-2.4-3`). Linux and macOS are not affected.

## Workaround
Close every `File`, `VFSFile` and `PakFile` of the files below a directory before removing it.

## Resolution
None yet
