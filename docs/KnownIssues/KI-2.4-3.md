# KI-2.4-3: The Windows and macOS Platform code and test branches are unverified until a CI run passes them

- **Status:** Open
- **Area:** Platform
- **Plan:** The next CI run, when the Phase 2 gate pushes again after orchestrator amendment 2.amend-6 (Arch D108,
  D116, D117), builds every target and runs `unit` in the `windows` and `windows-min` (MSVC, `/W4 /permissive-` with
  warnings as errors) and `macos` (Apple Clang 16, deployment target 12.0) jobs; each failure is fixed at that gate (an
  orchestrator amendment of the files below) or recorded in a `KI-2-<n>` file that the user accepts (Design/Core.md
  §8). Two items stay unverified even after a run that passes those jobs, and no work package plans to verify them
  (Problem): the Windows test code that only a build without `_DEBUG` compiles, which no CI job builds, and
  `GetFullPathNameW` with a rootless path longer than `MAX_PATH`, which no `unit` case resolves. So once those jobs have
  passed, the orchestrator asks the user at that gate to accept both as `NotVerified` (Arch D46, D108): accepted, this
  file becomes `Accepted`, naming the `docs/Decisions.md` heading of the acceptance; otherwise it stays open until
  orchestrator amendments verify what the user did not accept, with a CI step that builds `windows-msvc-release` and
  runs `unit` or a `unit` case that resolves such a path, and a run has passed them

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

Reproduce at the Phase 2 gate, after its next push:

```
python3 Scripts/RunTests.py --fetch-ci
```

## Impact
MSVC and macOS compiled Platform and its tests in run 49466186827, and every `unit` case but one passed there, but no
run has passed their jobs yet, so the Windows items above stay unverified, two of them even after such a run: the test
code without `_DEBUG` and `GetFullPathNameW` with a rootless path beyond `MAX_PATH` (Plan). No local preset builds with
MSVC or Apple Clang, so only a CI run finds a change that breaks those builds or their `unit` cases. Linux is verified:
`linux-clang-debug`, `linux-gcc-debug`, `linux-gcc-release`, `linux-clang-asan` and `linux-clang-tsan` build
warning-free from clean directories and pass every `unit` case, the shared rules of `FileSystem.cpp`,
`Internal/ExtendedLengthPath.cpp` (the `\\?\` form) and `Internal/ProcessOutput.cpp` included.

## Workaround
None

## Resolution
None yet
