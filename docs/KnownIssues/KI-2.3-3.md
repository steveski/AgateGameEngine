# KI-2.3-3: The CI workflow and its runner facts are unverified until a CI run passes them

- **Status:** Open
- **Area:** Build
- **Plan:** Each phase gate pushes `main` (Arch D116, D117) and `RunTests.py --fetch-ci` reads the run; each item that
  fails there is fixed at that gate or recorded in a `KI-N-<n>` file that the user accepts (Arch D108). At the Phase 2
  gate the first run failed in four jobs, whose causes orchestrator amendment 2.amend-5 fixes, the second in three,
  whose causes 2.amend-6 fixes, and the third, 49745456007, only in `macos`, on a test's own argument parser (KI-2-2,
  which the user accepted there); an orchestrator amendment early in Phase 3 fixes that parser, and the Phase 3 gate's
  run then verifies `macos`. That leaves open only the Windows and macOS paths of the `--ci-job` Command steps
  (Problem), which join the `windows` and `macos` jobs only when WP 10.3 merges (`Scripts/Ci/Jobs.json`), so this file
  stays open after the Phase 3 gate's run and is closed when a run of the Phase 10 gate has passed those jobs with
  their Command steps

## Problem
`.github/workflows/ci.yml`, `Scripts/Ci/Jobs.json` and the CI-facing parts of `Scripts/RunTests.py` have never run on
GitHub's hosted runners, so these facts rest on documentation, cached readmes or stubs
(`docs/Decisions.md`, "2026-12-03 — WP 2.3 tooling (bootstrap commit)"):
- CMake 3.28's `ctest --show-only=json-v1` lists `ENVIRONMENT_MODIFICATION`; `RunTests.py`'s environment pre-check
  depends on it, so `linux-gcc13` fails if it does not;
- the hosted images' git and Python: only the cached `macos-15` readme (git 2.56.1, Python 3.15.2) backs the
  versions; the `ubuntu-24.04` git (at least `Tools.Git.Minimum`) and the `windows-2022` image's Python 3.12 as
  `python`, which the Windows jobs run, are unverified;
- the Visual Studio installer step for the MSVC 14.38 toolset, `macos-15`'s `python3` and the Xcode 16.0 path, the
  availability of apt.llvm.org, and whether `linux-asan` needs `vm.mmap_rnd_bits=28`;
- the Windows and macOS paths of the `--ci-job` Command steps (from WP 10.3), and the `safe.directory` step of the
  `release-linux` container job;
- the format of a workflow run's `path` field, which `--fetch-ci` has read only from stubs (it accepts
  `.github/workflows/ci.yml` with or without `@<ref>` and fails safe, exit 4 after 15 minutes).

The first run, 49412299157 for `main` 4f1c8e6, settled part of this (`docs/Decisions.md`, "2026-12-15 — First CI
run fixes and diagnostics (2.amend-5)"):
- `linux-gcc13` passed, so CMake 3.28's `ctest --show-only=json-v1` lists `ENVIRONMENT_MODIFICATION`;
- `ubuntu-24.04`'s git and Python, apt.llvm.org, the `safe.directory` step of `release-linux` (which passed, and
  `--ci-job` passes only in a repository that git accepts) and `--fetch-ci`'s reading of the run's `path` field (it
  found and read the run) all work;
- the Windows jobs' `python` (3.12 or newer, since `RunTests.py` ran), `windows-min`'s MSVC 14.38 installer step and
  `macos`'s `python3` and Xcode 16.0 path all reached the `RunTests.py` build.
`macos`, `windows` and `windows-min` then failed with exit 3 in their builds, on the vendored `VERSION` files that
case-insensitive file systems open as `<version>`, and `linux-asan` with exit 1 after 612 s, most likely in
`Lint: tidy` for want of clang-tidy's own sanitizer headers; 2.amend-5 fixes both.

The second run, 49466186827 for `main` 8323778 (`docs/Decisions.md`, "2026-12-15 — Second CI run fixes
(2.amend-6)"), settled more:
- `linux-asan` passed every label, so the `libclang-rt-23-dev` install of 2.amend-5 holds and its
  `vm.mmap_rnd_bits=28` step runs (whether the job would pass without that step was not tried);
- `macos`, `windows` and `windows-min` built every target and ran their one step, `unit`, so `macos`'s Xcode 16.0
  and `windows-min`'s MSVC 14.38 toolset carry a whole build and test step;
- the annotations of `--ci-job` named each failed case on the run page, and `--fetch-ci` read them into
  `CI/<job>.Annotations.json` (2.amend-5, J-e).
Each of the three jobs failed one `unit` case and nothing else: `Reflection: ToJSON output passes ValidateJSON` in
`macos` (Core's `Unique` check ordered JSON values with nlohmann's `<`, which with Xcode 16.0's libc++ compares the
members of objects by type alone) and `TestMain: test processes disable core dumps and crash dialogs` in both Windows
jobs (the case's own check of the debug CRT's report file); 2.amend-6 fixes both.

The third run, 49745456007 for `main` ebc676d (`docs/Decisions.md`, "2026-12-16 — Phase 2 gate"), settled `windows`
and `windows-min`: both passed their one step, `unit`, build included; `linux-asan`, `linux-clang`, `linux-gcc13` and
`release-linux` passed again. `macos` built every target again and failed one `unit` case and nothing else,
`Process: only the three pipes are inherited`, on the test's own argument parser (KI-2-2), which the user accepted as
`NotVerified` at the Phase 2 gate (O-d). Still open: whether `macos` passes a whole run, which the Phase 3 gate's run
decides after the orchestrator amendment that fixes KI-2-2, and the Windows and macOS paths of the `--ci-job` Command
steps (from WP 10.3).

Reproduce at the Phase 3 gate, after its push:

```
python3 Scripts/RunTests.py --fetch-ci
```

## Impact
`macos` stays unverified until a run passes it (the Phase 3 gate's, after the orchestrator amendment that fixes
KI-2-2), and the Windows and macOS paths of the Command steps until a run of the Phase 10 gate passes them; `windows`
and `windows-min` passed run 49745456007, and the local gates are unaffected.

## Workaround
None

## Resolution
None yet
