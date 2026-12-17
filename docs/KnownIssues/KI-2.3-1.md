# KI-2.3-1: Patch-ids are verified only with git 2.56 and the git of the ubuntu-24.04 CI image

- **Status:** Open
- **Area:** Tools
- **Plan:** CI runs 49412299157, 49466186827 and 49745456007 of the Phase 2 gate checked the git of the hosted
  `ubuntu-24.04` image, which passed `Lint: OnyxGit self-test` in `linux-clang` and `linux-gcc13` (Problem); no work
  package is planned for the versions between `Tools.Git.Minimum` and the gits that have passed it, and the file is
  closed once a git at `Tools.Git.Minimum` passes `Lint: OnyxGit self-test`, or the minimum is raised to a version that
  has passed it

## Problem
Every review and audit compares patch-ids that `Scripts/OnyxGit.py` computes with `git patch-id --stable` over a diff
with fixed options (`docs/Decisions.md`, "2026-12-03 — WP 2.3 tooling (bootstrap commit)", Patch-ids). The scripts
accept every git from `Tools.Git.Minimum` of `Scripts/ToolVersions.json` (2.41, the release that added
`git --attr-source=<tree>`), but only git 2.56 has computed the recorded ones: an older git could hash a binary, mode or
rename change differently, and a review recorded with one git would then not match a commit audited with another.
`Lint: OnyxGit self-test` pins the patch-ids of a fixed change (a text edit, a binary change, a mode change, a rename
and an added file) as git 2.56 computes them. Reproduce with a git between 2.41 and 2.55 on `PATH`:

```
python3 Scripts/OnyxGit.py --self-test
```

The CI runs of the Phase 2 gate checked one more git. `linux-clang` and `linux-gcc13` run the `lint` label
(`Scripts/Ci/Jobs.json`) with the git of the hosted `ubuntu-24.04` image, and both passed `Lint: OnyxGit self-test` in
runs 49412299157, 49466186827 and 49745456007, as `linux-asan` did in the last two, so that git computes the pinned
patch-ids too; no document records its version. The `macos` and Windows jobs run only `unit`, so neither the git 2.56.1
of the hosted `macos-15` image nor the git of `windows-2022` has run the self-test.

## Impact
Patch-id identity is verified for git 2.56 and the `ubuntu-24.04` image's git only, and unverified for every other
version from `Tools.Git.Minimum` on. With one git version on every machine and CI runner, records and audits agree.

## Workaround
Record reviews, commit and audit with git 2.56 or newer.

## Resolution
None yet
