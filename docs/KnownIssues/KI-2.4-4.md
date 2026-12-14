# KI-2.4-4: On Windows volumes without POSIX rename semantics a replace cannot overwrite a file held open

- **Status:** Open
- **Area:** Platform
- **Plan:** No fix planned: where a volume refuses a rename with POSIX semantics, Windows offers no other rename that
  replaces a file while other handles hold it open, so Onyx falls back to `MoveFileExW` as decided on 2026-12-14
  (orchestrator decision H-a for WP 2.4); projects belong on NTFS. The `windows` and `windows-min` CI jobs verify the
  NTFS path from the Phase 2 gate on (`KI-2.4-3`).

## Problem
Every replace step on Windows (`FileSystem::WriteFileAtomic`, `AtomicFileWriter::Commit`, `FileSystem::Copy` and
`FileSystem::Move` of a file over a file) renames by handle with `SetFileInformationByHandle(FileRenameInfoEx)` and
`FILE_RENAME_FLAG_REPLACE_IF_EXISTS | FILE_RENAME_FLAG_POSIX_SEMANTICS` (`NativeFileSystem::Rename` in
`Onyx/Source/Onyx/Platform/Windows/FileSystemWindows.cpp`). Microsoft's documentation of `FILE_RENAME_INFORMATION`
states that this flag allows "replacing a file even if there are existing handles to it", and that those handles
"continue to be valid", so a target that a reader holds open with `FILE_SHARE_DELETE` (every Onyx reader: `File`,
`VFSFile` and `PakFile`) is replaced while the reader keeps the old file, as POSIX `rename` does.

A volume that has no rename with POSIX semantics refuses it with `ERROR_INVALID_PARAMETER` or `ERROR_NOT_SUPPORTED`
(FAT32, for example). Onyx then renames with `MoveFileExW(MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)`, and
the same documentation states that without that flag "a file cannot be renamed if a file with the same name exists and
has open handles": the replace fails with `ERROR_ACCESS_DENIED`, is retried 20 times 50 ms apart and then fails with
`IOError`. A holder that does not share deletion (share mode 0, as indexers and antivirus scanners may open a file)
blocks the replace on every volume until it lets go, which the retries absorb.

To reproduce on Windows with a FAT32 volume `F:`: open `F:/a.txt` with `File::OpenRead`, then call
`FileSystem::WriteFileAtomic("F:/a.txt", ...)` while the `File` lives. `FileSystem: an atomic write replaces a file
that a reader holds open` (`Tests/Unit/Platform/FileSystemTests.cpp`) covers the NTFS path of the `windows` and
`windows-min` CI jobs.

## Impact
On a volume without POSIX rename semantics, writing a file that a reader holds open fails after about one second with
`IOError` naming both paths, and the old file stays intact. NTFS volumes replace the file at once (unverified until the
Windows CI jobs run, `KI-2.4-3`); Linux and macOS are not affected.

## Workaround
Keep projects and exported games on NTFS volumes, or close every `File`, `VFSFile` and `PakFile` of a path before
replacing it.

## Resolution
None yet
