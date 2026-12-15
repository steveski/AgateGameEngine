---
name: onyx-phase-gate
description: Phase-end procedure for the Onyx orchestrator, in the fixed order of Arch D116. Use when every work package of a phase has merged on main; covers the phase and release gates, the agent-run step, the push after the public-origin check, the CI fetch, the requirements check, the N.gate commit and tag, the user report and the pause.
---

# Onyx phase gate

The orchestrator closes phase N in the main checkout, on the gate-tested `HEAD` of `main`, in exactly the order below
(Arch §17.4, D116; Roadmap §0). Post-v1 batches (phase 13 and later) close the same way.

## Critical rules

1. Run the steps in order; steps 1 to 6 all use one gate-tested `HEAD`. When a step fails, fix the cause through the
   normal flow (a reviewed amendment or work package) and restart at step 1 on the new `HEAD`.
2. Push only `main`, only to `origin`, and only through the `pre-push` hook's check that `origin` is still public
   (D117): never `--no-verify`, never a force-push, never a WP branch. When the hook refuses, stop and ask the user.
3. No agent run executes (D118): never start `claude`, never ask for or set an API key, never incur any cost.
4. Never invent an acceptance. Every `NotVerified` item needs the user's own acceptance under a `docs/Decisions.md`
   heading: ask, and wait for the answer.
5. Report every `NotVerified` item and only results that you saw; never claim a step that you did not run.
6. After the report, stop. Nothing continues until the user says to continue.

## Before step 1

- Every work package of the phase has merged in the phase's merge order, each through the commit gate (at the Phase 2
  gate the D74 bootstrap commits of WP 2.0 and WP 2.3 excepted, which step 1's `PreCommit.py audit` checks); `git
  status` is clean and `HEAD` is `main`.
- `git config core.hooksPath` prints `.githooks`; every gate refuses to run otherwise.
- The phase's acceptance criteria in `docs/Roadmap.md` hold, its demo reproduces (Phase 12's final demo is the user's
  own check), and no `OX_TEST_PENDING` marker remains.
- The due set is the phases with a `phase-<k>` tag plus N. Phase 10 is in it when N is 10 or `git tag --list phase-10`
  prints the tag; a Phase 11 gate held before Phase 10 (the user may swap them) runs no release gate.

## Steps

1. **Phase gate.** `python3 Scripts/RunTests.py --gate phase` runs the wp steps, `linux-gcc-release` with all default
   labels, ASan with UBSan and TSan in fresh build directories, the commit audit and the scenario-environment check,
   and writes the `phase` `GateRecord` of the tree.
2. **Release gate**, whenever Phase 10 is in the due set: `python3 Scripts/RunTests.py --gate release`.
   When its `Package.py` step exits 3 (rootless podman unavailable, or the pinned image or snapshot unobtainable),
   the gate records each container case that then skips as `NotVerified` with the reason, and step 6 needs the
   user's acceptance of those cases at this gate (D46). Any other `Package.py` failure, a container case that skips
   after a successful build and a Dist/Release `StateHash` mismatch fail the gate.
3. **Agent run.** The Roadmap names one at the Phase 4, 8, 9 and 10 gates (D49), and WP 12.5 owns the Trifall and
   workflow runs. None executes: the user declined U5 (D118), and `Scripts/ToolVersions.json` holds the standing
   `NotVerified` entry that cites "2026-12-02 — Phase 1 gate", so `Scripts/AgentRun.py` refuses to start `claude`.
   Do not try. Report the phase's run as not executed and list that entry's items under `NotVerified`; the requirements
   check accepts its proofs through the entry. If the user grants U5 at a gate, that gate's `N.gate` commit removes the
   entry and records each run's cost cap (`AgentRunGrant`). From the next gate on, this step then runs each due run:
   `python3 Scripts/AgentRun.py run <Run>`
   Its numbered attempts follow D69: the first attempt after the last change counts, and a third failed attempt at one
   gate stops and asks the user.
4. **Push** the gate-tested `HEAD`: `git push origin main`. The `pre-push` hook runs `RunTests.py --check-origin` with
   the remote and its URL and refuses the push unless GitHub's REST API shows that the repository is public; when it
   refuses, stop and ask the user. The first push, at the Phase 2 gate, also brings the Phase 1 commit to `origin`.
5. **CI results**: `python3 Scripts/RunTests.py --fetch-ci`
   It waits for the `.github/workflows/ci.yml` run of `HEAD` and writes each job's result to
   `build/linux-clang-debug/TestOutput/CI/`; it exits 1 when a job did not succeed, after writing every result. For
   each such job it prints the annotations (the excerpts of what `--ci-job` saw fail) and writes
   `CI/<job>.Annotations.json`: read them first when fixing the job or writing its `KI-N-<n>` file.
   On a 401, 403 or 404 response or a reached rate limit it names `ONYX_CI_TOKEN`: ask the user, never invent a
   token. A failed job is either fixed at this gate (a reviewed commit, then restart at step 1, which pushes and
   fetches again) or, with the user's acceptance, recorded in a `KI-N-<n>` file and accepted as `NotVerified` (D108).
6. **Requirements check.** First write this gate's acceptances into the working tree: the `docs/Decisions.md` entry
   whose heading they cite, one `Scripts/ToolVersions.json` `NotVerified` entry per acceptance (`Decision`, `Items`,
   `Reason`; a CI job's `Reason` names its `KI-N-<n>` file) and those `KI-N-<n>` files. Then this must pass:
   `python3 Scripts/RunTests.py --check-requirements`
   It reads the `phase` `GateRecord` of `HEAD`'s tree (and the `release` one when Phase 10 is due), the CI results and
   the acceptances, and fails unless every due proof holds and every `NotVerified` item is accepted (D107). Keep its
   table for the report.
7. **The `N.gate` commit**, through the commit gate like every commit. It holds the gate's changes: agent-run attempts
   and replays (only when runs execute), `KI-N-<n>` files, `docs/Performance.md` rows from the phase's `PerfReport`s,
   the `NotVerified` acceptances and the phase report's decisions in `docs/Decisions.md`. Run
   `python3 Scripts/RunTests.py --gate wp`
   on the working tree and have a fresh-context reviewer apply skill `onyx-review` with the scope `N.gate`. Then stage
   everything and commit with a subject such as `Docs: Record the Phase N gate` and the trailers `Phase: N` and
   `Work-Package: N.gate`. It is not pushed now; it reaches `origin` with the next gate's push.
8. **Tag** the `N.gate` commit like `phase-1`: `git tag -a phase-N -m "Phase N: <outcome> (<YYYY-MM-DD>)"`.
9. **Report** to the user with the template below.
10. **Pause** until the user says to continue, now or later.

## Report template

```text
Phase N gate report (<YYYY-MM-DD>): phase-N tagged on <N.gate commit>; pushed HEAD <commit>.
1. Scope delivered: each work package with its commit, and how each acceptance criterion of the phase was met.
2. Tests: each gate step with its preset, labels and passed, failed and skipped counts (phase and release records).
3. Coverage gates: each gated kind with its covered and total counts, or "not gated yet".
4. Requirements check: the table that --check-requirements printed.
5. Demo: the commands to reproduce it (with the cache environment of Roadmap §0) and what they show.
6. Agent run: "<Run> not executed: U5 declined (Arch D118)", or "none in this phase".
7. Deviations: each docs/Decisions.md entry of this phase.
8. Known issues: every KI file that is open or accepted, and those closed in this phase.
9. NotVerified items, each with its acceptance (Decision heading, items, reason): the agent-run items of the
   "2026-12-02 — Phase 1 gate" entry (in every report), the container cases of a release gate, accepted CI jobs.
10. Platforms: Linux, Windows and macOS, each compiled, unit-tested, Feature Test --gpu none (from Phase 10),
    GPU-tested and minimum toolchains verified (yes or no); every CI job with its conclusion and URL.
11. Open user decisions.
12. Next phase: its goal and work packages.
13. Paused: say "continue" to start the next phase, now or later.
```

In the report of the gate before Phase 10 (Phase 9's, or Phase 11's when the user swapped Phases 10 and 11), item 12
also reminds the user to install rootless podman on the dev box before the Phase 10 gate, with its one-time host
setup, the user's subuid and subgid entries (Design/Export.md §16; U3, Arch D45). Without podman, the release gate
follows D46 and the container cases need the user's acceptance at that gate.
