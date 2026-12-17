# KI-2.4-3: Windows test code without _DEBUG and GetFullPathNameW beyond MAX_PATH are unverified: no CI job checks them

- **Status:** Accepted (`docs/Decisions.md`, "2026-12-16 — Phase 2 gate")
- **Area:** Platform
- **Plan:** None for the two items that the user accepted as `NotVerified` at the Phase 2 gate (`docs/Decisions.md`,
  "2026-12-16 — Phase 2 gate", O-e): the Windows test code that only a build without `_DEBUG` compiles, and
  `GetFullPathNameW` with a rootless path longer than `MAX_PATH`. CI runs 49466186827 and 49745456007 verified every
  other item (Problem); the macOS items rest on both, since `Process: only the three pipes are inherited`, which shows
  `POSIX_SPAWN_CLOEXEC_DEFAULT` at work, passed on macOS only in the former. A later orchestrator amendment that adds a
  CI step building `windows-msvc-release` and running `unit`, or a `unit` case that resolves such a path, verifies its
  item and removes that item from the Phase 2 gate's `NotVerified` entry in `Scripts/ToolVersions.json` (Testing.md
  §10.4), the entry going with its last item; this file closes once both are verified

## Problem
WP 2.4 built and tested Platform and the test support only on the dev box (openSUSE Tumbleweed with glibc; Clang 23.1
with lld, GCC 16.2). These files and branches were never compiled there, and WP 2.4 checked them by reading only:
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

The second run, 49466186827 for `main` 8323778 (`docs/Decisions.md`, "2026-12-15 — Second CI run fixes (2.amend-6)"),
compiled every file above with the branches that a debug build selects: the Windows ones with MSVC 14.4x (`windows`) and
14.38 (`windows-min`) under `/W4 /permissive-` with warnings as errors, `ProcessWindows.cpp` with the
`OX_WINDOWS_SDK_VERSION` that `Onyx/CMakeLists.txt` now defines, and the macOS ones with Apple Clang 16 for both slices
of the universal build. Both Windows jobs build only `windows-msvc-debug` and `macos` only `macos-debug`
(`Scripts/Ci/Jobs.json`), so the Windows test code that only a build without `_DEBUG` compiles was neither compiled nor
run: the `#elif defined(_WIN32)` branch of `GetExpectedCrashSettings` in `Tests/Unit/Support/TestMainTests.cpp`, which
returns a string literal, and the forms of `DescribeCrashSettings` there and of `DisableCrashDumpsAndDialogs` in
`Tests/Support/TestMain.cpp` without their `_DEBUG` blocks, which
`TestMain: test processes disable core dumps and crash dialogs` checks in such a build. A run that passes these jobs
will not compile or run that code either, and no planned job will: a Dist build, like the `windows-msvc-dist` build of
`Package.py` in the `windows` job from WP 10.3, has no tests (`OX_DIST` requires `OX_BUILD_TESTS` off). `unit` ran in
all three jobs and failed one case in each; under `--ci-job` a skipped case fails too, so every other case passed, and
the runner behaviour of the third item held wherever a `unit` case exercises it: in both Windows jobs
`AssertHandler: the default handler logs the failure at Critical and aborts` and
`TestWriteGuard: a tree change outside the write root ends the process before it happens` passed, so `abort()` ended
their helper children (`FailCoreAssertion`, `TestWriteGuardProbe`) with exit code 3 under TestMain's settings, without a
dialog. No `unit` case resolves a rootless path longer than `MAX_PATH`, so a passing run does not observe
`GetFullPathNameW` with one either. The one failure among these files was the Windows check of
`TestMain: test processes disable core dumps and crash dialogs` in both Windows jobs: it read `ReportDialogs on` in the
doctest parent and in the `TestMainAbort` child, which then returned 1 by design instead of aborting, while
`FaultDialogs off` and `AbortReports off` held in both. The check required
`_CrtSetReportFile(type, _CRTDBG_REPORT_FILE)` to give back `_CRTDBG_FILE_STDERR`; by elimination that term alone
failed, and the debug UCRT most likely gives back the standard-error handle that it keeps for that value. 2.amend-6
corrects the check, makes a failing Windows line end with the raw values and adds the helper child
`TestMainDebugReports`, which proves by behaviour that the CRT's error and assertion reports reach stderr without a
dialog (decision N-d). `macos` failed only `Reflection: ToJSON output passes ValidateJSON`, a Core case that 2.amend-6
fixes too (N-a). Still unverified until a run passes the jobs: that MSVC compiles the Windows code that 2.amend-6 adds
to `TestMainTests.cpp` (Clang 23 and GCC 16 have syntax-checked the file's Windows code, with and without `_DEBUG`, only
against stand-ins for the Windows declarations); that `TestMainAbort`'s own `abort()` ends the process with exit code 3;
and that the debug CRT's reports reach stderr without a dialog.

The third run, 49745456007 for `main` ebc676d (the Phase 2 gate), passed `windows` and `windows-min`, every `unit` case
included, and in `macos` every `unit` case but `Process: only the three pipes are inherited`, which failed on the test's
own argument parser (KI-2-2, closed by 3.amend-10). That case passed on macOS in the second run, which so showed
`POSIX_SPAWN_CLOEXEC_DEFAULT` at work; in the third its standard-output check proves nothing, since a refused argument
reads as 0 and the child then reports `not inherited` whatever it holds. The third run verified what the second left
open: MSVC compiled the Windows code that 2.amend-6 added to `TestMainTests.cpp`, `TestMainAbort`'s own `abort()` ended
the process with exit code 3, and the debug CRT's reports reached standard error without a dialog. Only the two items
that no job builds or runs remain.

Neither item can be observed with a CI job or a local preset. On Windows, a build of `windows-msvc-release` that runs
`unit` would compile and run the first, in `cmd` after `vcvarsall.bat x64`, as the Windows jobs run `RunTests.py`:

```
python Scripts\RunTests.py --preset windows-msvc-release --labels unit
```

No `unit` case resolves a rootless path longer than `MAX_PATH`, so only a new case would observe the second (Plan): one
that makes such a path absolute with `FileSystem::MakeAbsolute`, which on Windows calls `Utils::ToExtendedPath`
(`Onyx/Source/Onyx/Platform/Windows/UTF16.cpp`); that hands a rootless path to `GetFullPathNameW` with a buffer of
`MAX_PATH + 1` characters and grows the buffer until the result fits.

## Impact
Runs 49466186827 and 49745456007 verified every other item: the latter passed both Windows jobs and every macOS `unit`
case but KI-2-2's, and the former passed that case on macOS, where it showed `POSIX_SPAWN_CLOEXEC_DEFAULT` at work. So
only the two accepted items stay unverified: the test code without `_DEBUG` and `GetFullPathNameW` with a rootless path
beyond `MAX_PATH`. No local preset builds with MSVC or Apple Clang, so only a CI run finds a change that breaks those
builds or their `unit` cases. Linux is verified: `linux-clang-debug`, `linux-gcc-debug`, `linux-gcc-release`,
`linux-clang-asan` and `linux-clang-tsan` build warning-free from clean directories and pass every `unit` case, the
shared rules of `FileSystem.cpp`, `Internal/ExtendedLengthPath.cpp` (the `\\?\` form) and `Internal/ProcessOutput.cpp`
included.

## Workaround
None

## Resolution
The user accepted the two remaining items as `NotVerified` at the Phase 2 gate (`docs/Decisions.md`,
"2026-12-16 — Phase 2 gate", O-e), recorded with a `Scripts/ToolVersions.json` `NotVerified` entry in the `2.gate`
commit; CI runs 49466186827 and 49745456007 verified the other items, the macOS ones on both (Impact).
