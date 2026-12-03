# Known issues

Each known issue is one file in this directory (Arch D67), so parallel work packages never edit the same file or
claim the same number. A known issue is a defect, limitation or unverified item that a merged change deliberately
leaves open; everything else is fixed before its commit. Code cites an issue instead of carrying a bare `TODO`, and
every phase report lists the issues that are open or accepted.

## File name and ID

- The path is `docs/KnownIssues/KI-<WP>-<n>.md`, and the ID `KI-<WP>-<n>` is the file name without `.md`.
- `<WP>` is the work package that creates the file, as its `N.k` (`KI-2.4-1`), or the phase number `N` for an issue
  the orchestrator records itself (`KI-4-1`), such as a CI job that failed at the phase-N gate.
- `<n>` counts from 1 for each `<WP>`; a new file takes the next unused number. An ID is never reused, so a closed
  issue keeps its file.
- The creating work package owns its files and creates only files with its own `<WP>`. Once it has merged, changes go
  through the orchestrator (an amendment or an `N.gate` commit), and WP 12.6 receives every file by transfer for the
  final triage (Roadmap §0).

## Content

Copy this template; every field and section is required.

```markdown
# KI-<WP>-<n>: <one-line summary>

- **Status:** Open
- **Area:** <a module name, or Editor, Automation, Player, Tools, Build, Vendor, Tests, Docs>
- **Plan:** <the phase or work package that fixes it, or why no fix is planned>

## Problem
What is wrong and where (paths, platforms, presets, CI jobs), and how to reproduce it with exact commands and inputs.

## Impact
What fails or stays unverified, and what still works.

## Workaround
What developers, agents and users do meanwhile, or "None".

## Resolution
"None yet" while the issue is open; then how it was accepted or closed, and in which commit.
```

`Status` is one of:
- `Open`: the issue exists and its plan stands.
- `Accepted`: the user accepted the item as `NotVerified` at a gate; the line names the `docs/Decisions.md` heading of
  that acceptance (Arch D46, D108).
- `Closed`: fixed or no longer applicable; the line names the `Work-Package:` value of the closing commit. No `TODO`,
  sanitizer suppression or filter entry may still cite a closed issue.

## When an issue gets a file

- A change leaves a defect, limitation or unverified item open on purpose; the Definition of Done requires the file
  (Arch §17.5).
- A CI job failed at a gate and the user accepts it as `NotVerified` (a `KI-N-<n>` file, Arch D108).
- An agent run shows a usability defect that is not fixed before its phase closes (Roadmap §0), or an Arch §18 risk is
  still open at the end of Phase 12.
- A third-party sanitizer report needs a suppression, or a validation message needs a filter entry.

## Citing an issue

- Code (C, C++, GLSL, CMake, Python, Lua): `TODO(<Area>): KI-<WP>-<n> <text>` is the only allowed form of `TODO`,
  `FIXME`, `XXX` or `HACK`; lint rule F4 fails on any other form and on an ID whose file does not exist (CodeStyle §5).
- Sanitizer suppressions and ignorelist entries in `Tests/Sanitizers/` follow a `# <reason>; KI-<WP>-<n>` line and
  name only third-party code (rule F11).
- Every entry of `ValidationSink`'s message filter table cites its file (Design/RHI.md §5.1).
- An accepted CI job: the `Reason` of its `Scripts/ToolVersions.json` `NotVerified` entry names the `KI-N-<n>` file,
  which the `N.gate` commit adds; the requirements check accepts the job only while that file exists (Design/Testing.md
  §10.1, §10.4).
- `git grep -n` with the issue's ID lists every citation; the fix removes them together with the code it changes.
