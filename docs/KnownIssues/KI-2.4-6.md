# KI-2.4-6: A directory that another process swaps for a link can be followed by a mount lookup or a Windows listing

- **Status:** Open
- **Area:** Platform
- **Plan:** No fix planned in Phase 2: Design/Core.md §4 invariant 4 guards project data against links that are in the
  project, which every lookup and listing refuses. If the Phase 3 asset database or a later WP must also hold against
  a concurrent process, the directory mount walks its lookups through directory descriptors (`openat` with
  `O_NOFOLLOW`), as `NativeFileSystem::RemoveTree` and the POSIX listings already do, and Windows opens each directory
  relative to its parent's handle (`NtCreateFile` with a `RootDirectory`) or checks each opened directory's file ID
  against its parent's listing (`FileIdBothDirectoryInfo`).

## Problem
`DirectoryMount` (`Onyx/Source/Onyx/Platform/Internal/VFS/DirectoryMount.cpp`) resolves a virtual path segment by
segment in cached listings, so a link anywhere on the path fails with `PathOutsideProject`. It then opens the file by
its OS path. The file itself is opened without following a link (`O_NOFOLLOW`; `FILE_FLAG_OPEN_REPARSE_POINT`), so a
file replaced by a link after the lookup is refused
(`VirtualFileSystem: a directory mount refuses a file replaced by a link after its lookup`). A directory on the path
that another process replaces with a link between the lookup and the open is still followed by the OS, and so is the
directory that `List` lists, which `FileSystem::ListDirectory` opens by its OS path, so that read can leave the mount.

A recursive `FileSystem::ListDirectory` (`Onyx/Source/Onyx/Platform/FileSystem.cpp`) holds each directory open while
it lists the directories below it. On Linux and macOS it opens each of them relative to its open parent (`openat` with
`O_NOFOLLOW`), so no directory that another process swaps for a link is followed, before or after the listing entered
it. Win32 opens nothing relative to a handle, so on Windows `NativeFileSystem::OpenSubdirectory`
(`Onyx/Source/Onyx/Platform/Windows/FileSystemWindows.cpp`) opens each subdirectory by its path with
`FILE_FLAG_OPEN_REPARSE_POINT`, which guards the subdirectory's own name only: a directory above it that another
process swaps for a link after the listing entered that directory is followed, and the listing then reports what the
link holds under that directory's path.

To reproduce the mount's window on Linux: mount a directory that holds `Models/Ship.bin`; between
`VirtualFileSystem::ReadFile`'s lookup and its open, rename `Models` away and create `Models` as a symbolic link to a
directory outside the mount that holds `Ship.bin`. There is no deterministic hook between the two steps, so the window
shows only under a race. The listing's window has a hook: `FileSystem: a recursive listing never follows a directory
swapped for a link during the listing` (`Tests/Unit/Platform/FileSystemTests.cpp`) swaps a directory that the listing
has entered for a link and passes on Linux and macOS; it is compiled only there, because on Windows the same steps list
what the link holds.

## Impact
Only a process that changes the project directory while Onyx reads it, at the moment of a read, can redirect that read
outside the mount, or on Windows add entries from outside the tree to a recursive listing. Links that are in the
project when it is read are always refused, as are files swapped for links, and recursive listings on Linux and macOS
never leave the tree.

## Workaround
None needed: Onyx reads project directories that only the user, the editor and its tools change.

## Resolution
None yet.
