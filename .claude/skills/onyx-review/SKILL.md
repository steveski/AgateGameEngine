---
name: onyx-review
description: Fresh-context review of an Onyx change before it is committed. Use when asked to review a work package, an orchestrator amendment, a gate commit or an environment refresh; gives the Arch 17.3 checklist with the D78 and D93 test rules, the verdict format and the PreCommit.py record-review step that records the verdict.
---

# Onyx review

Every commit needs a fresh-context review with the verdict `approve` (Arch §17.3, D47). You are that reviewer: you
did not write the change, and you judge the diff, not the author's summary.

## Critical rules

1. Review the whole patch: the worktree against its merge base with `main`, untracked new files included, plus the
   scope it claims (the Roadmap row of the work package, the amendment's request or the gate's records).
2. Do not edit files and do not change git state; the review record is the only thing you write. Report findings; the
   author fixes them, then you review the new patch again in full.
3. `approve` only when no blocking finding remains and the author's `python3 Scripts/RunTests.py --gate wp` passed
   for the tree under review.
4. Each finding names a file and line, the problem, the required fix and the Arch or design section that requires it.
5. End every review, `changes` included, by recording the verdict with `PreCommit.py record-review` (last section),
   except the bootstrap commits (below).
6. Never write a personal name or e-mail address into a record; the reviewer name identifies the reviewing agent.

## Collect the patch

- `git merge-base main HEAD` gives the base; `git diff <base>` shows tracked changes, and
  `git ls-files --others --exclude-standard` lists the new files, which count as they will in the commit.
- Read the scope (Roadmap row, frozen header list, handoff report) and every Arch and design section it cites.
- Read the author's gate result: the `GateRecord` `onyx/gates/<TreeHash>-wp.json` in the git common directory
  (`git rev-parse --git-common-dir`) and each step's `Summary.json` (`build/<preset>/TestOutput/Gate-wp-<n>/`).

## Checklist

Answer every item with OK, a finding number, or "n/a" and why.
1. **Scope and ownership.** Only owned paths changed (`python3 Scripts/NewWorkPackage.py check` inside a WP
   worktree); no frozen header, target `CMakeLists.txt` or shared registration point unless the change is the
   amendment or `N.0` that owns it; forced updates touch only golden images and sidecars or recorded `StateHash`
   `Expect` lines and `Environment` directives, each with its reason (D73, D75).
2. **Correctness.** Logic, edge cases, error paths, lifetimes, overflow, units; the code does what its scope and the
   design say, completely, without placeholders beyond the design's own stubs.
3. **Contracts.** Every public header API has a `//` comment stating ownership, threading, units and error
   behaviour; implementations honour the frozen declarations exactly.
4. **Threading.** Engine state only on the main thread; a thread-safe type says so and uses `std::scoped_lock`;
   callbacks on Jolt or miniaudio threads are `noexcept` and only append to guarded buffers (Arch §6).
5. **Data versus programmer errors.** Asserts only for programmer errors; bad files, scripts, RPC input or environment
   return `Result<T>` with one log line naming the file, field or JSON Pointer, with `InvalidArgument` for params and
   Lua arguments and `ParseError` for file content (D33); nothing aborts on bad data; exceptions are caught at the
   third-party boundary.
6. **Tests present.** Every new behaviour has a test, error paths included (`LogCapture`); a command has its success
   case, a case per listed error, idempotency and, when undoable, the undo law; a visual change has GPU or golden
   tests. Cases are named `"<Type>: <behaviour>"`, use fixed seeds and no wall clock, and write only under
   `TestOutput/`. Open every `.diff.png` of a changed golden and confirm that each changed `StateHash` is intended. A
   new or changed binary fixture under `Tests/` (not a golden or a robustness input) is a generated fixture: read its
   generator case (Onyx-authored data only, deterministic, every file that it writes checked; Testing.md §3,
   "Generated fixtures").
7. **Feature Test checks (D78).** Every binding call in a Feature Test case is followed by a check of its observable
   effect; a `Test.Case` without a passing check is a failure, never a pass.
8. **Behaviour proofs (D93).** A set-then-get round trip is never the only check of a field whose effect is
   observable; a new field, enumerator, format or render feature lands with its `FeatureMatrix` row naming a test
   that observes the effect, and every test that `docs/Requirements.md` names as a proof of this scope exists under
   exactly that name.
9. **Coverage.** New commands, Lua bindings and component fields are reached by the coverage producers;
   `OX_TEST_PENDING` markers name only WPs that have not merged.
10. **Naming semantics beyond tidy.** Names say what things are and do; acronyms as listed; `s_` or `g_` matches the
    linkage; no Win32 A/W macro name, no `near` or `far` (D62).
11. **Layering.** Include edges as in Arch §4; third-party headers only where allowed; `Internal/` headers only
    inside their module; platform `#if`s and `std::filesystem` only where Arch §4 allows them.
12. **Determinism.** No wall clock in simulation, seeded `Random` only, no iteration over unordered containers,
    stable sort keys; recorded hashes change only through `--update-expectations`, with the reason (Arch §14).
13. **Portability, by inspection for Windows and macOS.** No OS API outside `Platform/<OS>/` or `<Name><OS>.cpp`
    (D88); paths through Platform's file system (UTF-8, long paths); no feature of Arch §1's banned list; GCC 13,
    Clang 17, MSVC 19.38 and Apple Clang 16 compile it; `long` is 32-bit on Windows; MSVC `/W4` stays warning-free
    (a GCC-only pragma sits under `__GNUC__`).
14. **Docs.** Design documents, `docs/Decisions.md` entries for deviations, contract comments and known-issue files
    (D67) match the change; no `TODO` without its `KI-<WP>-<n>` file.
15. **Hard rules.** Nothing read or written outside the repository; no new dependency, pin or data file; `Vendor/`
    changed only through `Vendor.py`; no secrets, personal data or hacks.
16. **Test safety (Testing.md §3).** A test case changes the tree only inside its `TempDirectory`: a call that changes
    the tree (creates, writes, removes, moves or renames: `FileSystem::WriteFileAtomic`, `Copy`, `CreateDirectories`,
    `Remove`, `RemoveAll`, `Move`, `AtomicFileWriter`, a helper child's writes) gets only paths inside it, the
    `TempDirectory`s that its helper and doctest children create counting as its own once it `REQUIRE`s their exact
    paths, while the test support's own outputs stay in the directories of Testing.md §2.4 (only the cases of
    `CheckGeneratedFixture` itself remove candidates, of their own paths, after they `REQUIRE` them below
    `<TestOutput>/Fixtures/Tests/`; Testing.md §3, "Generated fixtures"), and a refusal test names a
    path outside its `TempDirectory` only while the write root is narrowed to it, which the case `REQUIRE`s first (S1);
    a test that creates or inspects an outside target (an entry outside its write root that a call under test could
    change) keeps the write root and that target in one `TempDirectory`, while a path named only for a refusal or for a
    call that changes nothing follows S1, and `Remove`, `RemoveAll` or `Move` of a file-system root runs only with the
    test write guard active and narrowed, which the case `REQUIRE`s first, and a tree-walk hook that calls
    `std::abort()` installed (S3); no helper that can throw (a `REQUIRE` or `FAIL` inside it) is called inside a `CHECK`
    (S4); a regression proof of the change was confined: it ran only `TempDirectory` tests, disabled one safety layer at
    most and kept every other layer on (S2). The author's shell commands created, changed or deleted files only below
    `build/` and `.cache/`, never through a variable that may be empty (S1).

## Verdict format

```text
Review of <Work-Package value> (<branch or checkout>), base <merge-base commit>
Verdict: approve | changes
Gate: wp gate passed for tree <TreeHash> (<Summary.json path>)
Blocking:
  B1. <path>:<line> [item <k>] <problem>. Fix: <required change> (<Arch or design section>).
Non-blocking:
  N1. <path>:<line> <suggestion>.
Checklist: 1 OK, 2 B1, 3 OK, ... 16 OK (every item; n/a items with their reason)
```

The verdict is `approve` exactly when the Blocking list is empty; with any blocking finding it is `changes`.

## Bootstrap commits (D74)

The Phase 1, WP 2.0 and WP 2.3 commits precede `Scripts/PreCommit.py`. Their reviewer applies the same checklist and
checks the results of `cmake --workflow --preset ci-linux-clang` and `ci-linux-gcc` (WP 2.3 also its own lint
self-tests) instead of the wp gate; the verdict goes into the commit body as "Bootstrap review: approve by
<reviewer>" and into `docs/Decisions.md`, and no record command runs.

## Record the verdict

Run the record command last, from the root of the checkout under review. The scope equals the commit's `Work-Package:`
trailer (`N.k`, `N.amend-<k>`, `N.gate` or `env-<YYYY-MM-DD>`), and `<name>` identifies the reviewing agent. The
command stages the checkout into a temporary index (the real index stays untouched) and writes a `ReviewRecord` with
the patch-id under the git common directory. The `commit-msg` hook accepts the commit only with an `approve` record
whose patch-id and scope match, so any later change to the patch needs a new review and a new record. The newest
verdict on a scope and patch counts: recording one removes the other verdict's records of that scope and patch.

`python3 Scripts/PreCommit.py record-review --verdict approve|changes --reviewer <name> --scope <Work-Package value>`
