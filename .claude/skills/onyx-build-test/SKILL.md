---
name: onyx-build-test
description: Configure, build and test Onyx with the CMake presets and Scripts/RunTests.py. Use when building a preset, running tests or one label, reading Summary.json after a failure, running the wp gate before a handoff, choosing a sanitizer preset, registering a test, or opening the presets in an IDE; lists the presets, labels, gates and CI jobs.
---

# Onyx build and test

`docs/Design/Testing.md` §2 and §10 hold the full rules; `python3 Scripts/RunTests.py --help` the exact behaviour.

## Critical rules

1. Test through `python3 Scripts/RunTests.py`: it checks the tools, builds, runs the pre-checks and writes
   `Summary.json`. A bare `ctest --preset P` is a quick look, never evidence.
2. Before every handoff, `python3 Scripts/RunTests.py --gate wp` passes (Arch §17.3). A gate takes no `--preset`,
   `--labels` or `--tests`, implies `--ci` and stops at the first failed step unless `--keep-going`.
3. Under `--ci` and in every gate a skipped or not-run test fails. Nothing is retried: a flaky test is a bug that is
   fixed or reverted, and `--repeat-until-fail N` only helps to find it.
4. Tests and manual runs write only below `build/<preset>/TestOutput/`. Scratch files go to `$TMP`, which is
   `build/<preset>/TestOutput/Tmp/`, never `/tmp`; export `TMPDIR=$TMP` for tools that write temporary files.
5. `ONYX_UPDATE_GOLDENS=1` rewrites goldens and still fails; `--ci` and the gates refuse it (exit 2).
6. Toolchain floors (`Scripts/ToolVersions.json`): CMake 3.28, Ninja 1.11, Python 3.12, git 2.41 (patch-ids need it),
   clang-format and clang-tidy at major 23. A missing tool, an older version, another major or a missing GLFW X11
   header is exit 4, never a skipped check.

## Presets (`CMakePresets.json`, Arch §3.4)

| Preset | Use |
|---|---|
| `linux-clang-debug` | The default developer preset and the wp gate's first step |
| `linux-gcc-debug`, `linux-gcc-release` | GCC with GNU ld (static-library order errors show here) |
| `linux-clang-asan`, `linux-clang-tsan` | ASan with UBSan, and TSan (RelWithDebInfo, vendor code instrumented) |
| `linux-clang-fuzz` | libFuzzer targets (release gate) |
| `linux-gcc-dist` | Dist: Release, `OX_DIST`, link-time optimization, no editor or tests; the release gate's runtime |
| `windows-msvc-debug`, `windows-msvc-dist`, `macos-debug`, `macos-dist` | Windows and macOS; on this Linux machine only CI builds them |
| `ci-linux-clang`, `ci-linux-gcc`, `ci-linux-asan` | Workflows: configure, build, test in one command |

- `cmake --preset linux-clang-debug`, then `cmake --build --preset linux-clang-debug`; binaries land in
  `build/<preset>/bin/`, next to `Resources/`, and every preset exports `compile_commands.json`.
- `cmake --workflow --preset ci-linux-clang` (also `ci-linux-gcc`) configures, builds and runs `unit lint vendor`.
- Only Ninja: configure refuses multi-configuration generators. `linux-clang-dist` needs `llvm-ar` and `llvm-ranlib`,
  which this machine lacks (`docs/KnownIssues/KI-2.0-1.md`); no gate uses it.
- Visual Studio opens the presets only with a bundled CMake 3.28 or newer: VS 2022 17.8 bundles 3.27, so use a newer
  VS 2022 or set a standalone CMake 3.28+ as `cmakeExecutable` in the uncommitted `CMakeUserPresets.json` (D104).
  Command-line builds need only MSVC 19.38 (VS 2022 17.8).

## Labels (Testing.md §2.1)

| Label | Runner | Device |
|---|---|---|
| `unit` | `OnyxUnitTests` (`Tests/Unit/**` and more) | none |
| `editor` | `OnyxEditorTests` (`Tests/Editor/**`) | none |
| `gpu`, `golden` | `OnyxGPUTests`, `OnyxGoldenTests` | lavapipe |
| `scenario` | `OnyxEditor run` per `Tests/Scenarios/**/*.jsonl` | lavapipe for screenshots |
| `feature`, `export` | `OnyxSystemTests` (`Tests/System/**`) | lavapipe |
| `coverage` | `CoverageReset`, `CoverageCheck` (fixture around the producers) | none |
| `lint`, `vendor` | Scripts and meta-tests; `Vendor.py verify` and the smoke target | none |
| `packaging`, `perf`, `fuzz` | Opt-in: run only when named, and in the release gate | varies |

- The default labels are all but the three opt-in ones. `Lint: tidy`, `Lint: Tidy self-test` and
  `Lint: NamingSamples` exist only in Clang presets (Testing.md §2.1).
- Empty labels (D106): a label without a registered test passes only until the work package that first registers
  one (`Scripts/TestLabels.json`) has merged or is the one under test; a step whose labels are all empty is `Empty`.

## Running tests

- Everything by default: `python3 Scripts/RunTests.py` (`linux-clang-debug`, the default labels).
- Labels of another preset: `python3 Scripts/RunTests.py --preset linux-gcc-debug --labels unit,lint`.
- One area: `python3 Scripts/RunTests.py --labels unit --tests "^JSONWriter: "` (a CTest regular expression).
- Without rebuilding: `--no-build`; parallelism: `--jobs N`; CI behaviour: `--ci`.
- Sanitizers: `python3 Scripts/RunTests.py --preset linux-clang-asan --labels unit`; the phase gate runs `unit editor`
  with LeakSanitizer and `gpu scenario feature` with `detect_leaks=0` (D61), and TSan on `unit editor`.
- Manual and demo runs export `XDG_CACHE_HOME=$TMP/Cache`, `MESA_SHADER_CACHE_DIR=$TMP/Cache/Mesa` and
  `VK_LOADER_LAYERS_DISABLE=~implicit~`, plus `ONYX_SETTINGS_DIR=$TMP/Settings` for windowed runs (D110).

## Reading results

- `build/<preset>/TestOutput/Summary.json` (Type `TestSummary`) and `JUnit.xml` beside it; a gate writes them per step
  to `TestOutput/Gate-<gate>-<n>/`.
- Read `Result`, then each step's `Counts` and `Failures[]`: `Name`, `Label`, `Reason` (`Failed`, `Timeout`,
  `Skipped`, `NotRun`), `OutputTail` (last 40 lines) and `Artifacts[]` under `TestOutput/` (logs, `.actual.png`,
  `.diff.png`). `Pending[]` lists `OX_TEST_PENDING` cases, `Checks` the pre-checks, and `Warnings[]` the golden and
  scenario warnings that the test processes wrote to `TestOutput/Warnings/` (an invalid one fails its step).
- Exit codes: 0 passed; 1 a test or check failed; 2 usage; 3 configure or build failed; 4 environment.
- A failed pre-check (duplicate test name, wrong environment, a label still without tests after its first-test work
  package) fails its step before CTest runs, and a pending marker of a merged work package (or, under `--gate wp`, of
  the work package under test) stops a gate before its first step; fix the registration, not the check.

## Gates (Arch §16.6)

| Gate | Steps |
|---|---|
| `wp` | `linux-clang-debug`: default labels; `linux-gcc-debug`: `unit` |
| `phase` | `wp`; `linux-gcc-release`: default labels; `linux-clang-asan` and `linux-clang-tsan` from clean; the commit audit |
| `release` | `phase`; `linux-gcc-dist`; `Package.py` (container runtime); `packaging perf`; `fuzz` |

- Every gate needs `git config core.hooksPath` to print `.githooks` (else exit 4) and writes a `GateRecord` named by
  the tested tree to `$(git rev-parse --git-common-dir)/onyx/gates/`: `<tree>-<gate>.json` when it passed,
  `<tree>-<gate>.failed.json` beside it when it failed (a failed run never replaces a passed record). The `commit-msg`
  hook accepts a commit only for a passed `wp` record of its tree whose newest run did not fail. A working tree that
  changes during the gate gets no record.
- Every step runs `cmake --preset P` before it builds, also on a configured build, so a changed preset takes effect.
- `--gate phase` and `--gate release` are the orchestrator's (skill `onyx-phase-gate`).

## Registering tests

- Test files mirror their sources (`Tests/Unit/<Module>/<Type>Tests.cpp`, `TEST_SUITE("<Module>")`, cases
  `"<Type>: <behaviour>"`, unique, printable ASCII and free of `*`, `?` and `;`, Testing.md §2.4: write `->`, `...` and
  `section` for `→`, `…` and `§`, `x` for `×` only in a dimension (`5x5`) and `times` for a product
  (`Rz times Ry times Rx`), since Windows CMake can garble other characters); a case name is string literals only, and
  no project macro wraps a case macro, since `Lint: files` (rule F18) fails on a `;` in a name, on any other form and on
  a directive that names a case macro. The executables glob their directories, so a new file needs no edit.
- Other tests go into the directory's `Tests.cmake` (sorted glob): `ox_add_script_test`, `ox_add_helper_test`, or
  `add_test` followed by `ox_apply_test_label`, which gives the label's properties and environment (Testing.md §2.2).
  List-valued properties never pass through `doctest_discover_tests` (D82); `Lint: DoctestProperties` proves it.
- A test that needs a later work package carries `OX_TEST_PENDING("N.k")` (skill `onyx-work-package`).

## CI (Arch §16.7)

`.github/workflows/ci.yml` runs on pushes to `main` only, on standard GitHub-hosted runners, each job
`python3 Scripts/RunTests.py --ci-job <job>` over the merged steps of `Scripts/Ci/Jobs.json`: `linux-gcc13` (GCC 13,
CMake 3.28: `unit lint`), `linux-clang` (Clang 17) and `linux-asan` (Clang 18: every populated default label but
`golden`), `windows-min` (MSVC 14.38), `windows`, `macos` (Xcode 16.0) and, from WP 10.3, `release-linux`. Only the
orchestrator pushes; it reads the results at the gate with `python3 Scripts/RunTests.py --fetch-ci`. For each job that
did not succeed, `--fetch-ci` also prints the job's annotations, which hold the excerpts of what `--ci-job` saw fail,
and writes them to `CI/<job>.Annotations.json`; read them first when fixing the job or writing its known-issue file.
The jobs' whole step logs are in their uploaded artifacts, which only a signed-in user can download.
