# KI-2.4-4: Windows volumes without POSIX semantics cannot replace a held file, and a removed one keeps its name

- **Status:** Open
- **Area:** Platform
- **Plan:** No fix planned: where a volume refuses a rename with POSIX semantics, Windows offers no other rename that
  replaces a file while other handles hold it open, so Onyx falls back to `MoveFileExW` as decided on 2026-12-14
  (orchestrator decision H-a for WP 2.4); where it refuses a deletion with POSIX semantics, no other deletion takes the
  name of a file that other handles hold open, so Onyx falls back to `FileDispositionInfo` as decided on 2026-12-15
  (orchestrator decision K-a, amendment `3.amend-2`, which also gave both fallbacks one refusal set). Projects belong
  on NTFS. The `windows` and `windows-min` jobs of CI runs 49466186827 and 49745456007 passed the NTFS rename path
  (Impact); the NTFS deletion path of K-a is first run by the Phase 3 gate's CI run, the first push after `3.amend-2`
  (`KI-2.4-7`).

## Problem
Every replace step on Windows (`FileSystem::WriteFileAtomic`, `AtomicFileWriter::Commit`, `FileSystem::Copy` and
`FileSystem::Move` of a file over a file) renames by handle with `SetFileInformationByHandle(FileRenameInfoEx)` and
`FILE_RENAME_FLAG_REPLACE_IF_EXISTS | FILE_RENAME_FLAG_POSIX_SEMANTICS` (`NativeFileSystem::Rename` in
`Onyx/Source/Onyx/Platform/Windows/FileSystemWindows.cpp`). Microsoft's documentation of `FILE_RENAME_INFORMATION`
states that this flag allows "replacing a file even if there are existing handles to it", and that those handles
"continue to be valid", so a target that a reader holds open with `FILE_SHARE_DELETE` (every Onyx reader: `File`,
`VFSFile` and `PakFile`) is replaced while the reader keeps the old file, as POSIX `rename` does.

A volume without POSIX semantics (FAT32, for example), its file-system driver or the OS refuses such a rename with
`ERROR_INVALID_PARAMETER`, `ERROR_NOT_SUPPORTED` or `ERROR_INVALID_FUNCTION`, the last being the code with which a
driver that lacks the information class may refuse it (`STATUS_INVALID_DEVICE_REQUEST`, `STATUS_NOT_IMPLEMENTED`).
Onyx then renames with `MoveFileExW(MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)`, and the same documentation
states that without the POSIX-semantics flag "a file cannot be renamed if a file with the same name exists and has open
handles": the replace fails with `ERROR_ACCESS_DENIED`, is retried 20 times 50 ms apart and then fails with `IOError`.
A holder that does not share deletion (share mode 0, as indexers and antivirus scanners may open a file) blocks the
replace on every volume until it lets go, which the retries absorb.

Removals follow the same pattern since decision K-a: `FileSystem::Remove` and `RemoveAll` delete each entry by handle
with `SetFileInformationByHandle(FileDispositionInfoEx)` and `FILE_DISPOSITION_FLAG_DELETE |
FILE_DISPOSITION_FLAG_POSIX_SEMANTICS` (`DeleteByHandle` in the same file), which takes the name out of its directory at
once while readers keep the file. A volume that refuses it the same way gets `FileDispositionInfo`, and Microsoft's
documentation of `FILE_DISPOSITION_INFORMATION_EX` states that without `FILE_DISPOSITION_POSIX_SEMANTICS` "a file
marked for deletion is not actually deleted until all open handles for the file have been closed": a removed file that
a reader holds keeps its name until the reader closes it, and the removal of its directory fails with
`ERROR_DIR_NOT_EMPTY`, which `RemoveAll` retries 20 times 50 ms apart before it fails with `IOError` (on every volume
before K-a, `KI-2.4-7`).

Both fallbacks run only for the refusals that `IsPosixSemanticsRefusal` in the same file lists, one set for renames and
deletions since decision K-a, which added `ERROR_INVALID_FUNCTION` to H-a's two. Any other error of a POSIX-semantics
call is retried when it is a sharing, access or lock violation and then returned, so a volume that refused POSIX
semantics with yet another code would fail the replace or the removal with `IOError` instead of falling back; none is
known.

To reproduce on Windows with a FAT32 volume `F:`: open `F:/a.txt` with `File::OpenRead`, then call
`FileSystem::WriteFileAtomic("F:/a.txt", ...)` while the `File` lives; or open `F:/Folder/a.txt` and call
`FileSystem::RemoveAll("F:/Folder")`. `FileSystem: an atomic write replaces a file that a reader holds open`,
`FileSystem: RemoveAll removes a tree while a reader holds one of its files` and `FileSystem: Remove frees the name of a
file that a reader holds` (`Tests/Unit/Platform/FileSystemTests.cpp`) cover the NTFS paths of the `windows` and
`windows-min` CI jobs.

## Impact
On a volume without POSIX semantics, writing a file that a reader holds open fails after about one second with
`IOError` naming both paths, and the old file stays intact; a removed file that a reader holds keeps its name, so no
new file can take it, until the reader closes it, and removing a tree with such a file fails after about one second
with `IOError` naming the file's directory, while the entries removed before stay removed. A volume that refused POSIX
semantics with a code outside the refusal set would fail every replace and removal with `IOError`, held file or not,
instead of falling back. NTFS volumes replace at once: both Windows jobs passed `FileSystem: an atomic write replaces a
file that a reader holds open` in CI runs 49466186827 and 49745456007. Since `3.amend-2` they also remove at once,
unverified until the Windows jobs of the Phase 3 gate's CI run, the first push after it, pass the cases of `KI-2.4-7`.
The fallbacks run only on a volume that refuses POSIX semantics, which no CI runner's volume is known to do, so no CI
run has exercised them. Linux and macOS are not affected.

## Workaround
Keep projects and exported games on NTFS volumes, or close every `File`, `VFSFile` and `PakFile` of a path before
replacing or removing it or a directory above it.

## Resolution
None yet
