# KI-2.3-3: The CI workflow and its runner facts are unverified until a CI run passes them

- **Status:** Open
- **Area:** Build
- **Plan:** The Phase 2 gate pushes `main` (Arch D116, D117) and `RunTests.py --fetch-ci` reads the run; each item
  that fails there is fixed at that gate or recorded in a `KI-2-<n>` file that the user accepts (Arch D108). The first
  run failed in four jobs, whose causes orchestrator amendment 2.amend-5 fixes, so the gate pushes again, and this file
  is closed when every job of one run has passed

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
`Lint: tidy` for want of clang-tidy's own sanitizer headers; 2.amend-5 fixes both. Still open: everything after those
builds in the three jobs, `linux-asan`'s labels, whether `linux-asan` needs `vm.mmap_rnd_bits=28`, and the Windows and
macOS paths of the `--ci-job` Command steps (from WP 10.3).

Reproduce at the Phase 2 gate, after its next push:

```
python3 Scripts/RunTests.py --fetch-ci
```

## Impact
The results of `macos`, `windows`, `windows-min` and `linux-asan` stay unknown until a run passes them; the local gates
are unaffected.

## Workaround
None

## Resolution
None yet
