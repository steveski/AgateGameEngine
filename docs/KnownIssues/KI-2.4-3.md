# KI-2.4-3: The Windows and macOS Platform code and test branches are unverified until a CI run passes them

- **Status:** Open
- **Area:** Platform
- **Plan:** The next CI run, when the Phase 2 gate pushes again after orchestrator amendment 2.amend-5 (Arch D108,
  D116, D117), builds every target and runs `unit` in the `windows` and `windows-min` (MSVC, `/W4 /permissive-` with
  warnings as errors) and `macos` (Apple Clang 16, deployment target 12.0) jobs; each failure is fixed at that gate (an
  orchestrator amendment of the files below) or recorded in a `KI-2-<n>` file that the user accepts (Design/Core.md
  §8), and this file is closed when those jobs have passed

## Problem
WP 2.4 built and tested Platform and the test support only on the dev box (openSUSE Tumbleweed with glibc; Clang 23.1
with lld, GCC 16.2). No compiler has seen these files and branches, which were checked by reading only:
- Windows: every file of `Onyx/Source/Onyx/Platform/Windows/` (`UTF16.{h,cpp}`, `FileSystemWindows.cpp`,
  `PathsWindows.cpp`, `ProcessWindows.cpp`, `DynamicLibraryWindows.cpp`, `SecureRandomWindows.cpp`,
  `TerminationWindows.cpp`, `ConsoleWindows.cpp`, `ErrorDialogWindows.cpp`, `PlatformHooksWindows.cpp`), the `_WIN32`
  branch of `Tests/Support/TestMain.cpp` (the crash, abort and CRT-report settings of decision G-a in
  `docs/Decisions.md`, WP 2.4) and the `_WIN32` branches of `Tests/Unit/Platform/*Tests.cpp`,
  `Tests/Unit/Support/TestMainTests.cpp` and `Tests/Unit/Core/AssertHandlerTests.cpp`.
  `ProcessWindows.cpp` stops with an `#error` until `Onyx/CMakeLists.txt` defines `OX_WINDOWS_SDK_VERSION` from the
  developer environment's `UCRTVersion` (an orchestrator amendment that WP 2.4's handoff states exactly).
- macOS: every file of `Onyx/Source/Onyx/Platform/MacOS/`, the `__APPLE__` branches of
  `Onyx/Source/Onyx/Platform/Posix/FileSystemPosix.cpp` (`renamex_np` with `RENAME_EXCL`, `st_mtimespec`), the shared
  POSIX code under Apple Clang 16 and libc++ (`posix_spawn_file_actions_addchdir_np`, `POSIX_SPAWN_CLOEXEC_DEFAULT`,
  `F_SETNOSIGPIPE`), `Tests/Support/FixtureFile.cpp` reading a directory under libc++, and the `__APPLE__` branches of
  the tests.
- Behaviour that depends on the runners: the Windows `Console:` and `Termination:` cases need a console that the test
  process shares with its children; the cases that create symbolic links need `SeCreateSymbolicLinkPrivilege` or
  Developer Mode; the children that crash on purpose (`Crash`, `FailCoreAssertion`, `TestMainAbort`) rely on
  `SEM_NOGPFAULTERRORBOX` and on no just-in-time debugger being registered; GetFullPathNameW with a rootless path longer
  than `MAX_PATH` was never observed.

The first CI run, 49412299157 for `main` 4f1c8e6, verified none of these items: `macos`, `windows` and `windows-min`
failed in their build steps, which `docs/Decisions.md` ("2026-12-15 — First CI run fixes and diagnostics
(2.amend-5)", which renames the files `VERSION.txt`) traces to the vendored `VERSION` files, since on their
case-insensitive file systems `#include <version>` opens `Vendor/GLM/VERSION`. No job log was read, but none of these
files can have compiled there: each waits for its target's precompiled header, whose `Onyx/Core/JSON.h` includes
nlohmann's `<version>`. The items stay open until the next run.

Reproduce at the Phase 2 gate, after its next push:

```
python3 Scripts/RunTests.py --fetch-ci
```

## Impact
Builds with MSVC or on macOS may fail to compile Platform or its tests, and their `unit` cases may fail, until the
gate fixes them. Linux is verified: `linux-clang-debug`, `linux-gcc-debug`, `linux-gcc-release`, `linux-clang-asan`
and `linux-clang-tsan` build warning-free from clean directories and pass every `unit` case, the shared rules of
`FileSystem.cpp`, `Internal/ExtendedLengthPath.cpp` (the `\\?\` form) and `Internal/ProcessOutput.cpp` included.

## Workaround
None

## Resolution
None yet
