# KI-2.3-1: Patch-ids are verified with git 2.56 only

- **Status:** Open
- **Area:** Tools
- **Plan:** The Phase 2 gate's first CI run checks the git of the hosted `ubuntu-24.04` image (`linux-gcc13` runs
  `lint`, so `Lint: OnyxGit self-test`); no work package is planned for the versions between `Tools.Git.Minimum` and
  that one, and the file is closed once a git at `Tools.Git.Minimum` passes `Lint: OnyxGit self-test`, or the minimum
  is raised to a version that has passed it

## Problem
Every review and audit compares patch-ids that `Scripts/OnyxGit.py` computes with `git patch-id --stable` over a diff
with fixed options (`docs/Decisions.md`, "2026-12-03 — WP 2.3 tooling (bootstrap commit)", Patch-ids). The scripts
accept every git from `Tools.Git.Minimum` of `Scripts/ToolVersions.json` (2.41, the release that added
`git --attr-source=<tree>`), but only git 2.56 has computed them: an older git could hash a binary, mode or rename
change differently, and a review recorded with one git would then not match a commit audited with another.
`Lint: OnyxGit self-test` pins the patch-ids of a fixed change (a text edit, a binary change, a mode change, a rename
and an added file) as git 2.56 computes them. Reproduce with a git between 2.41 and 2.55 on `PATH`:

```
python3 Scripts/OnyxGit.py --self-test
```

## Impact
Patch-id identity across the supported git versions is unverified. With one git version on every machine and CI
runner, records and audits agree.

## Workaround
Record reviews, commit and audit with git 2.56 or newer.

## Resolution
None yet
