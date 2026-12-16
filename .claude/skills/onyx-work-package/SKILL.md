---
name: onyx-work-package
description: Procedure for an Onyx work-package agent (WP N.k) in its own worktree. Use before the first edit of an assigned work package and again before handing it off; covers owned paths, frozen headers, amendments, OX_TEST_PENDING markers, the wp gate and the handoff report.
---

# Onyx work package

You implement one work package `N.k` of `docs/Roadmap.md`. The orchestrator created your worktree; it reviews, commits
and merges your result. `AGENTS.md` applies in full, its hard rules first.

## Critical rules

1. Work only in your worktree, `.claude/worktrees/wp-N.k` on branch `wp/N.k-<slug>`, using absolute paths. Never edit
   the main checkout, another worktree or anything outside the repository.
2. Edit only your owned paths (below). A frozen header, a target `CMakeLists.txt` or a shared registration point is
   yours only where your Roadmap row grants it.
3. Never change git state: no `git add`, `commit`, `stash`, `checkout`, `switch`, `restore`, `reset`, `rebase`, `merge`,
   `cherry-pick`, `branch`, `tag`, `push`, `worktree` or `config`. Read-only commands (`status`, `diff`, `log`, `show`,
   `ls-files`, `rev-parse`) are fine.
4. If you need a change in a non-owned or frozen file, stop and ask the orchestrator, stating the exact change and why.
   It lands an amendment (`N.amend-<k>`) on `main` and rebases your branch; never work around the gap.
5. Implement the design as written. Where it is wrong or impossible, prove that with an experiment, do the right thing
   and report the deviation with its evidence; the orchestrator records it in `docs/Decisions.md`.
6. Scratch files go to `$TMP` inside the repository (`build/<preset>/TestOutput/Tmp/`; create it when it is missing, as
   tools that honour `TMPDIR` fall back to `/tmp` without it, and export `TMPDIR=$TMP` for tools that write temporary
   files), never `/tmp`; downloads only as hard rule 2 allows, and only into `.cache/`. Your own file commands in the
   shell (`rm`, `mv`, `cp`, `mkdir`, redirections) create, change or delete files only below the checkout's `build/` and
   `.cache/` directories, never through a variable that may be empty (Testing.md §3, S1). A binary fixture enters an
   owned path only as a generated fixture: its generator's case writes the candidate, and
   `python3 Scripts/PromoteFixtures.py --preset <preset> <path>` copies it into the tree, never `cp` (Testing.md §3,
   "Generated fixtures").
7. Report only checks that you ran, with their real results.

## Start

1. Read `AGENTS.md`, your row of `docs/Roadmap.md` (scope, owned paths, dependencies, acceptance), the phase's merge
   order and cross-WP tests, and every Arch and design section that your scope names.
2. Read the phase's `N.0` handoff: its frozen header list is your interface. Implement those declarations exactly as
   frozen, contract comments included.
3. Confirm the worktree: `git status` is clean and `git log -1` shows the base that the orchestrator named.

## Owned paths

- Your Roadmap globs, which `OnyxWorkPackage.json` records; `python3 Scripts/NewWorkPackage.py check` fails on any
  changed path outside them.
- `Internal/<Area>/**` under each source directory that you implement, `<Area>` being your scope's PascalCase name
  (`Onyx/Source/Onyx/Renderer/Internal/Shadows/**` for WP 7.1); a module implemented by one WP, like Physics 8.2 or
  Audio 8.3, owns all of its `Internal/**`. New headers under your globs are fine, one type per file.
- Your known-issue files, `docs/KnownIssues/KI-N.k-<n>.md` (the format is in that directory's `README.md`).
- Sources, tests and shaders are found by glob, and extra CTest registrations go into their directory's `Tests.cmake`,
  so a new file never needs an edit to a shared list.
- Not yours unless your Roadmap row grants them (an `N.0`'s named amendments, WP 2.1's target `CMakeLists.txt` files,
  WP 12.4's agent documents): headers frozen by this phase's `N.0` or an earlier phase, target `CMakeLists.txt` files,
  and the shared registration points `CommandDomains.cpp`, `BindAll.cpp`, the docs-topic registration, `AGENTS.md`,
  `CLAUDE.md`, `docs/Decisions.md` and `docs/Requirements.md` (Roadmap §0).
- Forced updates (D73, D75): golden images and sidecars that your change alters (`ONYX_UPDATE_GOLDENS=1`), and recorded
  `StateHash` `Expect` lines and `Environment` directives (`OnyxEditor run --update-expectations` in the reference
  preset `linux-clang-debug`) of suites you do not own. Change only those files and lines, and give the reason.
- A path can transfer to a later WP once its first owner has merged; your Roadmap row says what you receive.

## Frozen interfaces and `N.0` work packages

- A frozen header is the contract between parallel work packages. Never change a declaration, not even to fix it; ask
  for an amendment instead. Implementing WPs replace the `Unsupported` stubs behind frozen headers with real code.
- As an `N.0` you write the phase's headers with contract comments (ownership, threading, units, errors), compiling
  stubs that return `Unsupported`, test skeletons and registration functions that register nothing (D43). Never freeze
  an `Internal/` header (D28). Amend files of earlier phases only additively and only where the phase table says so.
- An `N.0` handoff lists every frozen header explicitly, one path per line and never a glob; the orchestrator passes
  that list to `NewWorkPackage.py` for every later WP.

## Tests and pending markers

- Every behaviour you add is tested in your WP: unit tests mirror the sources; a command gets its success case, a case
  per listed error, idempotency and, when undoable, the undo law, all in your in-process producer path; a visual
  change gets GPU or golden tests (`AGENTS.md`, Testing and coverage policy).
- A test that needs code of a WP that merges after yours is written now and marked
  `TEST_CASE("<Type>: <behaviour>" * OX_TEST_PENDING("N.k"))` (`Tests/Support/Testing.h`). It compiles, is not
  registered, is listed as `Pending`, and its file transfers to WP N.k, which removes the marker.
- A marker that names your own WP is yours: remove it and make the test pass; the wp gate fails on it in your
  worktree. A marker that names a merged WP fails the wp gate, and any marker fails the phase gate.
- Expected error logs are declared with `LogCapture`; tests write only under `build/<preset>/TestOutput/`.
- Test safety (Testing.md §3). S1: a test case changes the tree only inside its `Testing::TempDirectory`: a call that
  changes the tree (creates, writes, removes, moves or renames: `FileSystem::WriteFileAtomic`, `Copy`,
  `CreateDirectories`, `Remove`, `RemoveAll`, `Move`, `AtomicFileWriter`, a helper child's writes) gets only paths
  inside it, the `TempDirectory`s that its helper and doctest children create counting as its own once it `REQUIRE`s
  their exact paths, while the test support's own outputs stay in the directories of Testing.md §2.4 below
  `build/<preset>/TestOutput/`, from which only the cases of `CheckGeneratedFixture` itself remove candidates, of
  their own paths and after they `REQUIRE` them below `<TestOutput>/Fixtures/Tests/` (Testing.md §3, "Generated
  fixtures"); a refusal test names a path outside its `TempDirectory` only while the process's write
  root is narrowed to that `TempDirectory`, which it `REQUIRE`s first; your shell commands follow rule 6 above. S2: to
  prove that a regression test fails with the old behaviour, never disable, revert or weaken a safety check (the root
  refusal, the test write guard, the `O_NOFOLLOW` tree walk, the `.` and `..` refusal) unless the experiment is
  confined: it runs only `TempDirectory` tests, every other layer stays on, and it never disables two at once. S3: a
  test that creates or inspects an outside target (an entry outside its write root that a call under test could change)
  keeps the write root and that target in one `TempDirectory`, while a path named only for a refusal or for a call that
  changes nothing follows S1, and a test removes or moves a file-system root only where the test write guard is active
  and narrowed (`REQUIRE` it first) and a `NativeFileSystem::SetTreeWalkHook` hook that calls `std::abort()` is
  installed. S4: a helper that a `CHECK` calls never throws, so it holds no `REQUIRE` or `FAIL`.

## Before the handoff

Run these from the worktree root; fix every finding and rerun until all pass.
1. `python3 Scripts/Format.py`
2. `python3 Scripts/Tidy.py --preset linux-clang-debug --changed`
3. `python3 Scripts/CheckLayering.py`
4. `python3 Scripts/CheckFiles.py files --changed`
5. `python3 Scripts/CheckAgentDocs.py`, when you changed `AGENTS.md`, `CLAUDE.md` or a skill.
6. `python3 Scripts/NewWorkPackage.py check`
7. `python3 Scripts/RunTests.py --gate wp`, green. A label whose first-test WP has not merged and is not yours may be
   an `Empty` step (D106); a label that should have tests by now fails its step. If you are that first-test WP, a gate
   run before you register the label's first test fails by D106; that run's record lands beside `main`'s passed one
   as `<tree>-wp.failed.json` and never replaces it.
8. `git status --porcelain` lists only owned paths and forced updates: no stray, scratch or build-output files (a
   generated fixture that you promoted into an owned path is an owned file).

The bootstrap packages 2.0 and 2.3 (D74) predate these tools and the hooks. Their worktrees came from plain
`git worktree add`, and they test with `cmake --workflow --preset ci-linux-clang` and
`cmake --workflow --preset ci-linux-gcc` (2.3 also with its lint self-tests).

## Handoff report

Hand off this structure; the orchestrator builds the review, the commit and its message from it.

```text
WP N.k <slug>: handoff
Summary: what you built, in a few sentences.
Files: every created or changed path, each marked owned or forced update (with the reason).
Tests: each command you ran and its real result; the wp gate's steps with counts per label and Summary.json paths.
Frozen headers (N.0 only): one path per line.
Pending markers: each OX_TEST_PENDING you added or removed, with its test name and WP.
Deviations: what differs from Arch or a design document, why (the experiment and its output), the sections affected.
Known issues: each KI-N.k-<n> file you created, with its plan.
Amendments needed: the exact change wanted in each non-owned file, and why.
Goldens and expectations: the changed suites, the reason and the Mesa version; the reviewer opens every .diff.png.
Performance: the PerfReport, when your WP measures performance.
Risks and open questions: anything unfinished or uncertain.
Proposed commit: "<Area>: <imperative summary of at most 72 chars>", then the body (why and what).
```
