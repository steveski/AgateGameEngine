# Onyx Roadmap

Status: final v1 plan, Phase 1 (Design), 2026-12-01. Companion of `docs/Architecture.md` (cited as `Arch §x`), which
owns every technical decision; this document owns sequencing, work-package (WP) boundaries and acceptance.

## 0. How phases work

- **Pause rule (user request).** Every phase ends merged on `main`, fully tested, reviewed and committed, tagged
  `phase-N`, with a phase report to the user. Work then **stops until the user says to continue**, now or later.
- **Phase gate.** `python3 Scripts/RunTests.py --gate phase` green on `main` (Arch §16.6: Clang Debug and GCC Release
  with all default labels, ASan+UBSan, TSan; skips count as failures) and, whenever Phase 10 is in the due set (Phase
  10's gate and every later one, after v1 included), `--gate release` too (Dist build and parity, `packaging`, `perf`,
  fuzzing; Arch D116), every WP reviewed (Arch §17.3), the phase's acceptance criteria met, `docs/Decisions.md` updated
  for any deviation, demo reproduced (except Phase 12's final demo, the user's own check outside the gates, Arch D118).
- **Phase report** (skill `onyx-phase-gate`): scope delivered, test counts per label, coverage-gate status, the output
  of `RunTests.py --check-requirements` (every proof of `docs/Requirements.md` that is due holds: due when its own
  `(N)`, else its row's `Closes`, is among the phases already gated and this one, Arch §16.6, D93, D107; it runs after
  the agent run and `RunTests.py --fetch-ci`, before the `N.gate` commit, and must pass), demo commands, the agent run's
  attempts and result where the phase has one (Arch D69), deviations, known issues, every `NotVerified` item with its
  acceptance (Arch D46, D108; every report lists the agent-run items that the user accepted at the Phase 1 gate, D118),
  each platform's verification status (compiled, unit-tested, Feature Test `--gpu none` from Phase 10, GPU-tested,
  whether the minimum toolchains were verified; the CI results, Arch §1, D104, D108), open user decisions, a preview of
  the next phase (the report of the gate before Phase 10 reminds the user to install rootless podman on the dev box
  with its one-time host setup, the user's subuid and subgid entries, Design/Export.md §16; U3, Arch D45). The gate's
  own changes (agent-run records, `KI-N-<n>` files, `docs/Performance.md` rows, `NotVerified` acceptances) land in one
  `Work-Package: N.gate` commit after the requirements check, made through the commit gate like every commit and
  pushed with the next gate; the `phase-N` tag goes on it. No gate step needs an acceptance that only this commit
  records: `--gate release` records each container case that skips after its `Package.py` step exits 3 (the container
  path cannot run) as `NotVerified`, with its reason, in its `GateRecord` and passes when every other case passes (any
  other `Package.py` failure, a container case that skips after a successful build and a Dist/Release `StateHash`
  mismatch always fail it), and only `--check-requirements` checks acceptances, reading them from the working tree
  (`Scripts/ToolVersions.json` `NotVerified` entries, each citing the `docs/Decisions.md` heading of the user's
  acceptance) and failing unless every `NotVerified` item that the records report is accepted (Arch D46, §17.4). From
  the Phase 2 gate on, the orchestrator pushes the gate-tested `HEAD` of `main` to `origin` before that commit, with the
  user's own git credentials, after the `pre-push` hook's `RunTests.py --check-origin` has shown through GitHub's REST
  API that `origin` is still public (else the push is refused and the orchestrator asks the user), never with
  `--no-verify`, never force-pushing and never pushing WP branches, so `--fetch-ci` reads the CI results of exactly the
  tested tree (Arch D76, D116, D117).
- **Process scope** (Arch D113). The rules below (frozen sets, owned paths, transfers, pending markers, amendments)
  govern every work package, in v1 (Phases 2–12, which run work packages in parallel worktrees) and after it.
  `NewWorkPackage.py check` enforces the path rules inside the worktrees `NewWorkPackage.py` makes, and `RunTests.py`
  checks pending markers in any checkout. The commit gate (a green `--gate wp`, a fresh-context review, hook-written
  trailers that any clone can audit) is permanent. After Phase 12 the user opens phase N ≥ 13 for each batch of changes;
  each change is a WP `N.k` with its owned globs, committed through the same gate; an `N.0` exists only when WPs of that
  phase run in parallel (otherwise the frozen list of the earlier phases stays in force); a change to a frozen header, a
  target `CMakeLists.txt` or another shared registration point is an orchestrator amendment `N.amend-<k>` that lands
  before the WP; and `N.gate` closes the batch with `--gate phase`, `--gate release` and the requirements check (Arch
  §17.4, D116).
- **Work packages.** `N.0` (lead, serial) freezes the phase's interfaces: headers with contract comments, compiling
  stubs returning `Unsupported`, test skeletons, and registration functions that register nothing (a command enters the
  registry with its handler and tests, Arch D43). It never freezes `<Module>/Internal/` headers, which belong to the
  implementing WP (Arch D28). It merges first. `N.k` WPs then run in parallel worktrees on **disjoint owned paths**; a
  WP owns the tests, shaders, data and skills of its area. "Integration" WPs merge last. The **merge order** line of
  each phase is binding. Ownership of a path can move to a later WP once its first owner has merged ("transfer").
- **Frozen sets.** An `N.0`'s owned-path globs say where it may create headers; what it freezes is the explicit list of
  headers its handoff report records, which the orchestrator passes to `NewWorkPackage.py --frozen-list` for every later
  WP. An implementing WP may therefore add new headers under its own globs (one type per file, CodeStyle §3).
- **Private headers.** Every implementing WP owns `Internal/<Area>/**` under each source directory it implements
  (`O/Renderer/Internal/Shadows/**` for 7.1, `OT/Import/Internal/Gltf/**` for 3.2), `<Area>` being its scope's
  PascalCase name; a module implemented by one WP (Physics 8.2, Audio 8.3) owns its whole `Internal/**` (Arch D28).
- **`N.0` amendments.** An `N.0` may make additive amendments to files of earlier phases that its phase needs (new
  accessors, enumerators, fields, registration functions, `include()` lines and calls backed by a stub CMake module that
  the implementing WP completes, plus the minimal `.cpp` stubs that keep them compiling); each phase table names them.
  Anything else in a frozen or foreign file needs an orchestrator amendment.
- **Cross-WP tests.** A test that needs code from a WP merging later carries `OX_TEST_PENDING("N.k")`
  (`Tests/Support/Testing.h`): it compiles, is not registered with CTest, and is listed under `Pending` in
  `Summary.json`. When the marking WP merges, the test file transfers to WP N.k, which removes the marker. `--gate wp`
  fails on a marker that names an already merged WP (checked against `Work-Package:` trailers on `main`) or the WP
  under test (its worktree's `OnyxWorkPackage.json`, so WP N.k cannot merge with its own markers), and `--gate phase`
  fails on any marker. Each phase lists its known cross-WP tests.
- **CMake integration.** Target `CMakeLists.txt` files
  (`{Onyx,OnyxTools,OnyxShaderTools,OnyxEditor,OnyxPlayer,Tests}/CMakeLists.txt`, `Tools/*/CMakeLists.txt`) are created
  by 2.0 with the link edges between Onyx targets (`OnyxTools` → `Onyx`; `OnyxEditorLib` → `Onyx`, `OnyxTools`;
  `OnyxEditor` → `OnyxEditorLib`; `OnyxPlayer` → `Onyx`; `OnyxCooker` → `OnyxTools`; `OnyxShaderCompiler` →
  `OnyxShaderTools`; `OnyxTestSupport` → `Onyx`, `OnyxTools`, `OnyxEditorLib`), so the skeleton builds with its include
  roots and precompiled headers, and with the link edges of the dependencies 2.0 vendors (spdlog, nlohmann/json, glm,
  doctest, stb with the `OnyxStbRuntime` and `OnyxStbImage` targets), and transfer to 2.1, which adds every other
  (third-party) Arch §3.1 link edge at once; afterwards they are shared registration points. A later phase's
  `include()` lines and target calls are `N.0` amendments with stub modules or functions (`OnyxShaders.cmake` and
  `OnyxMoltenVK.cmake` 5.0, the docs-export post-build step 9.0, `OnyxPackaging.cmake` and its
  `ox_add_player_packaging()` call 10.0) that the implementing WP completes by transfer. **No owned-path glob of an
  implementing WP ever includes a target `CMakeLists.txt`** (`OP/**`, `Tools/OnyxCooker/**` and
  `Tools/OnyxShaderCompiler/**` below mean "except `CMakeLists.txt`"); `NewWorkPackage.py check` enforces it. The one
  exception is WP 2.1, which receives them by transfer to add every link edge at once: the orchestrator creates it with
  `NewWorkPackage.py create 2.1 … --target-cmake`, recorded in `OnyxWorkPackage.json`, and `create` refuses that flag
  for any other WP (Design/Testing.md §10.3).
- **Ownership rules.** An owned-path glob never includes headers frozen by the phase's `N.0` or by an earlier phase.
  Sources, tests and shaders are globbed and extra CTest registrations live in per-directory `Tests.cmake` files (Arch
  §2), so no WP edits a shared list. A WP owning a test directory that calls `CheckGolden` owns that suite's images and
  manifest sidecars (`T/Golden/Images/<Suite>/**`, Suite = the calling directory relative to `Tests/` without a leading
  `Golden/`, Testing.md §4.2). Every WP that implements a command owns an in-process producer test path for it
  (Testing.md §6.1). **Forced updates:** a WP whose change alters goldens or recorded `StateHash` expectations of suites
  it does not own updates exactly those files in its own commit (`ONYX_UPDATE_GOLDENS=1`, `OnyxEditor run
  --update-expectations`; Arch D73, D75); `NewWorkPackage.py check` admits such a diff only if every changed file
  outside the owned globs is an added or modified golden image or sidecar, or a modified scenario whose every changed
  line is a recorded `StateHash` `Expect` or its `Environment` directive (Arch D94), and the commit body states the
  reason. Shared registration points
  (target `CMakeLists.txt` files, `CommandDomains.cpp`, `BindAll.cpp`, docs-topic registration, `AGENTS.md`,
  `CLAUDE.md`, `docs/Decisions.md`, `docs/Requirements.md`) are edited only by `N.0` WPs, the orchestrator, WP 12.4
  (agent documents and guides, which merges before the counted runs of 12.5) or WP 12.6 (the records WP, which merges
  last in the last phase); Arch D103. `docs/Performance.md` is created by WP 7.4; afterwards only the orchestrator
  appends rows, in `N.gate` commits, from the `PerfReport`s the measuring WPs attach to their handoff. Known issues are
  one file each, `docs/KnownIssues/KI-<WP>-<n>.md` (Arch D67), owned by the WP that creates it (`<WP>` = `N.k`, or `N`
  for an issue the orchestrator records at the phase-N gate); WP 12.6 owns `docs/KnownIssues/README.md` and receives the
  files of merged WPs and the orchestrator's gate-recorded `KI-N-<n>` files by transfer for triage. If the user swaps
  Phases 10 and 11, WP 10.0 adds the `ExportGame` entry to `EditorActions.h` and the File menu as an amendment, because
  an action may map only to a registered command.
- **Agent runs** (Arch D49, D68–D69, D118, §12.2). U5 is declined (Arch D118), so no agent run executes: no phase run,
  no Phase 10 Trifall dry run and none of WP 12.5's runs, hence no attempt, replay, `Examples/Trifall/` or Trifall
  golden. The user's Phase 1 gate answer is the standing `NotVerified` acceptance of every agent-run criterion and of
  every proof that reads a run's output; WP 2.3 records it as one `Scripts/ToolVersions.json` `NotVerified` entry
  citing the `docs/Decisions.md` heading "2026-12-02 — Phase 1 gate", and every gate report lists the accepted items.
  The tests that read those outputs are registered only when their input exists, so no `OX_TEST_PENDING` marker waits
  for a run. The machinery that needs no model is still built and gated: `AgentRun.py` with its self-tests on fakes,
  the prompts, the agent-facing documents and their lints, the MCP server and its scripted-client tests. The rest of
  this bullet, like every agent run and agent-run criterion elsewhere in this roadmap, is the design used if the user
  grants U5 at a later gate (that gate's `N.gate` commit removes the entry and records the user's cost cap for each run,
  `AgentRunGrant`, Design/Testing.md §10.4, and every due run runs at the next gate). At the Phase 4, 8, 9 and 10 gates
  the orchestrator runs `Scripts/AgentRun.py` with that phase's prompt (`Tests/AgentRuns/<Run>/Prompt.md`, plus
  `Inputs/` where named) after `--gate phase` is green, with the user's U5 credential. A run passes when the
  harness checks hold (only `mcp__onyx__*` tools and `ToolSearch`, no permission denials, a successful result; Arch
  D97), its phase's criteria hold (a `player_run` hash compared like with like, Arch D111), and its recorded scenario
  (`T/Scenarios/AgentRuns/<Run>.jsonl`, label `scenario`, the project as `${ProjectDir}` and inputs through
  `${InputsDir}`, Arch D95) replays green from a clean tree: `AgentRun.py` runs it from a detached worktree of `HEAD`
  with the tested build before it writes the attempt's `Result` (Arch §12.2 step 8), and every later gate runs it in
  CTest. Every attempt's transcript and `AgentRunReport` is committed under
  `Tests/AgentRuns/<Run>/Attempts/Attempt<n>/` in the `N.gate` commit; the gate counts only the first attempt after the
  last change to the engine, the agent-facing documents (Arch §12.2 step 9) or the prompt, and a third failed attempt
  stops and asks the user (Arch D69). Ownership: the
  orchestrator owns `Tests/AgentRuns/**` and `Tests/Scenarios/AgentRuns/**`, except each run's `Prompt.md` and
  `Inputs/**` (the WP the phase names) and Trifall's and the workflow runs' records and Trifall's replay (WP 12.5).
  Recorded `StateHash` expectations are maintained with `--update-expectations` and compared only in their recorded
  environment, the reference preset `linux-clang-debug` that `AgentRun.py` uses by default (Arch D73, D94). Every
  usability defect a run
  shows (tool description, schema, error hint, result budget, docs topic, skill) is fixed before the phase closes or
  recorded as a known issue with the phase that fixes it.
- **Amendments.** A WP that needs a frozen or non-owned file stops and asks the orchestrator, who lands a reviewed
  amendment on `main`; dependent WPs rebase. Architecture changes also get a `docs/Decisions.md` entry.
- **Path shorthand.** `O/` = `Onyx/Source/Onyx/`, `OSh/` = `Onyx/Shaders/`, `OT/` = `OnyxTools/Source/OnyxTools/`, `OE/`
  = `OnyxEditor/Source/OnyxEditor/`, `OESh/` = `OnyxEditor/Shaders/`, `OP/` = `OnyxPlayer/`, `T/` = `Tests/`
  (`NewWorkPackage.py create --owned` expands them, and a leading `!` excludes what a glob matches). `{A,B}*`
  means files whose names start with A or B. Tests always copy fixture projects into `build/<preset>/TestOutput/` before
  running them. `$TMP` in any command of this roadmap or a design document is the in-repository scratch directory
  `build/<preset>/TestOutput/Tmp/` (created by `RunTests.py`), never `/tmp`, which lies outside the repository. Every
  demo and verification command runs with `XDG_CACHE_HOME=$TMP/Cache`, `MESA_SHADER_CACHE_DIR=$TMP/Cache/Mesa`,
  `VK_LOADER_LAYERS_DISABLE=~implicit~` and, for GUI and windowed runs, `ONYX_SETTINGS_DIR=$TMP/Settings` exported, so
  no Mesa cache or user setting lands in the user's home and no user-installed implicit Vulkan layer joins a demo (Arch
  D110).

| Phase | Goal | Proves outcomes |
|---|---|---|
| 1 | Design: architecture, roadmap, dependencies, subsystem designs (current; documents only) | M10 (process design) |
| 2 | Foundation: offline build of every pin, Core, OS services, tooling, agent docs | M1 (targets), M9 (runner), M10, M11 (presets) |
| 3 | Data model (CPU): assets and cooking, scenes, every component, every file format | M2 (data), M9 |
| 4 | Automation backbone and headless editor: commands, undo, stdio/TCP/MCP/CLI, scenarios | M2 (undo, projects, import), M3 |
| 5 | GPU foundation: window, input, app loop, RHI, shader toolchain, GPU/golden infrastructure, ImGui backend | M1, M5 (base), M9 (GPU tests) |
| 6 | Renderer core: forward+ PBR, glTF materials, IBL, HDR/tonemap, screen text and UI; screenshots | M3 (screenshots), M5 |
| 7 | Renderer quality: soft shadows, GTAO, bloom, auto exposure, presets, debug views, performance | M5 |
| 8 | Simulation runtime: play mode, deterministic stepping, input injection, Jolt physics, miniaudio | M2 (play), M3, M6, M8 |
| 9 | Lua scripting: sandboxed VM, complete API, Test API, generated API docs and stubs, Feature Test scripts | M6, M7, M8, M9 |
| 10 | Export and player completion; Feature Test and coverage gates at 100 % | M1, M4, M9, M11 |
| 11 | Editor GUI: panels, viewport, gizmos, overlays, picking, play controls | M2, M5 (editor overlays) |
| 12 | Agent end-to-end (Trifall via MCP only), hardening, CI, guides | M3, M9, M10, M11 |

Phases 10 and 11 do not depend on each other; the user may swap them at the Phase 9 gate. Their WPs then keep their
numbers and `Phase:` trailers, and the requirements check counts only phases already gated (`phase-N` tags) plus the one
being closed, so a Phase 11 gate held first never demands Phase 10 proofs and runs no `--gate release` (Arch D107,
D116). WP 12.1 depends on Phase 10 only, and a Trifall run first happens as a dry run at the Phase 10 gate; the counted
Trifall and workflow runs are WP 12.5's. `docs/Requirements.md` refines the outcome column row by row: each brief
sentence (B1–B34) and must-have outcome (M1–M11) names the phase that closes it and its proofs (Arch D93).

## Phase 1 — Design (current; documents only)

**Goal.** An approved architecture, roadmap, dependency plan and 13 subsystem designs, with no code.

| WP | Scope | Owned paths | Depends on | Parallel-safe with |
|---|---|---|---|---|
| 1.1 | Research (done) | `docs/Research/**` | — | — |
| 1.2 | Three competing proposals and three judge reviews (done; not committed) | `.cache/design/**` | 1.1 | — |
| 1.3 | Synthesis; CodeStyle reconciled with the official Hazel guide | `docs/{Architecture,Roadmap,Dependencies,CodeStyle}.md` | 1.2 | — |
| 1.4 | Subsystem designs, one writer per file (briefs in the 1.3 hand-off) | `docs/Design/<Name>.md`, one file each | 1.3 | each other |
| 1.5 | Consistency review and fixes (integration); starts `docs/Decisions.md` | `docs/**` | 1.4 | — |

**Acceptance.**
- The 13 design docs exist and each states that it refines `docs/Architecture.md`.
- Consistency checklist, verified by the 1.5 reviewer:
  - The component and field table in `Design/Scene.md` equals Arch §10.3 field for field.
  - The command names in `Design/Automation.md` equal Arch §12.1.
  - The Lua tables in `Design/Scripting.md` cover Arch §11.3.
  - File types and document `Type` names equal Arch §8.
  - The binding tables in `Design/Renderer.md` and `Design/RHI.md` equal Arch §13.3.
- Every `TBD` left in `docs/` (Research included; this criterion's own wording excepted) names how and in which phase
  it is resolved, checked with `grep -rn TBD docs/`.
- `docs/Requirements.md` quotes every sentence and bullet of `GameEngineDoc.md` (B1–B34) and every must-have outcome
  (M1–M11) verbatim, each with design sections, a closing phase and proofs; the reviewer checks it against the brief.
- `docs/Decisions.md` holds the "Pre-Phase-1 user decisions" entry (engine name and naming scheme, Lua 5.4 + sol2,
  the locked pins, the hard rules, the pause rule).
- The user approves the design and answers U1–U7 (Arch §0). The answers of 2026-12-02: U1 (asio), U3 (release
  containers in rootless podman), U6 (download hosts) and U7 (the Apple Clang 16 macOS floor) approved; no engine
  license (U2); a public GitHub repository as `origin` (U4, Arch D117); U5 declined, so no agent-run credential and no
  further cost (Arch D118); all four data additions accepted. The answer is the design approval, Arch §1's non-goals
  (the undo scope of Arch D65), WP 2.0's `.claude/settings.json` and WP 2.3's commit hooks included.

**Verification.** The user reads `docs/Architecture.md`, `docs/Requirements.md` and `docs/Roadmap.md`. The phase closes
with the first bootstrap commit, the Phase 1 docs (Arch D74): a fresh-context reviewer's verdict goes into the commit
body (`Phase: 1`, `Work-Package: 1.gate`) and into `docs/Decisions.md`, together with the user's answers in the entry
headed "2026-12-02 — Phase 1 gate"; the orchestrator then tags `phase-1` and pauses. The commit reaches `origin` with
the first push, at the Phase 2 gate (Arch D117).

## Phase 2 — Foundation

**Goal.** An offline, reproducible build of every pin; the Core module and OS services; format, tidy, layering and test
tooling; `AGENTS.md`, `CLAUDE.md` and the process skills. **Inputs from earlier phases:** documents only.

| WP | Scope | Owned paths | Depends on | Parallel-safe with |
|---|---|---|---|---|
| 2.0 | **Skeleton and frozen headers (lead; bootstrap commit, Arch D74).** Root CMake; every preset (Arch §3.4); `cmake/{OnyxOptions,OnyxCompilerSettings,OnyxWarnings,OnyxTesting,OnyxBuildId}.cmake` (with `ox_filter_platform_sources`, Arch D88; the target helpers with their generated placeholder sources, Arch D109, so the library and executable targets of Arch §3.1 (`OnyxWarnings`, `Onyx`, `OnyxTools`, `OnyxShaderTools`, `OnyxShaderCompiler`, `OnyxCooker`, `OnyxEditorLib`, `OnyxEditor`, `OnyxPlayer`, `OnyxTestSupport`; each test executable once it has a test source; the custom targets arrive with 3.0 and 5.0) configure and build from the first commit; `ox_configure_executable` with the manifest, the 8 MiB stack and, in sanitizer presets, `Vendor/Integration/SanitizerDefaults.cpp`; the sanitizer flags and the preset-wide `-fsanitize-ignorelist` set before `add_subdirectory(Vendor)`, Arch D98; `OX_USE_CCACHE` OFF by default and, when ON, ccache only (no sccache) with absolute in-repository paths, `Scripts/Ccache.conf` and, with Clang, `-Xclang -fno-pch-timestamp`, configure checking that `ccache -k cache_dir` reports `.cache/ccache` and `ccache -k sloppiness` the value `Ccache.conf` sets, Arch §3.2, D110; and the doctest property script of Arch D82) and `cmake/Windows/Onyx.manifest`; `Tests/Sanitizers/{Asan.supp,Lsan.supp,Tsan.supp,Ignorelist.txt}` (comment headers only, the ignorelist with its `[address]`, `[undefined]` and `[thread]` sections; later entries are orchestrator amendments citing a known-issue file, then WP 12.2's). `Vendor.py` (every manifest form of Dependencies §2–§3: `Sources` lists, `Archive` members, `License` as one file, an `Extract` range, an inline `Text` or several `Files` joined into one `LICENSE`, `update --source`, the `ApprovedHosts` check and the main checkout's download cache, Arch D115; its `--self-test` covers each `Kind` and `License` form), `Vendor.json`, `Vendor/CMakeLists.txt` with Spdlog, NlohmannJson, GLM, Doctest, Stb vendored and linked (the `OnyxStbRuntime` and `OnyxStbImage` targets with their `Vendor/Integration/Stb*Impl.c`, and the Onyx → spdlog, nlohmann_json, glm, OnyxStbRuntime, OnyxTools → OnyxStbImage, OnyxStbRuntime and test → doctest, OnyxStbImage edges, so WP 2.2 builds and tests without WP 2.1); `Scripts/OnyxJSON.py`; `Scripts/Acronyms.json` and its generated `Acronyms.inc` (Arch D87). The Core headers `O/Core/**/*.h` (including `PlatformHooks` with the log-rollover parameter of `OpenFileForAppend`, `Migrations`, `KeyCodes`, `RenderTypes`, `ColorSpace`, `CoverageDump`, `BuildInfo`), with reviewed declarations and contract comments, frozen except the template-bearing `Assert.h`, `Result.h`, `Reflection.h`, `Reflection/**` and `Events/Event.h`, which carry compiling stub bodies and transfer to 2.2 with their declarations fixed (Arch D109); the Platform OS-service headers; stub definitions of Core's platform hooks and of every Platform OS-service function (`Unsupported`), so test executables link before 2.4. `Tests/Support/TestMain.cpp` with the throwing assert handler and the `--onyx-helper` dispatch, `Testing.h` (with `OX_TEST_PENDING`), `LogCapture`, `TempDirectory`, `FixtureFile` (a standard-library fixture reader for tests that run before Platform exists); their headers stay frozen as 2.0 wrote them, and the four `.cpp` files transfer to 2.4, which tests them and implements the Platform functions they call. Target `CMakeLists.txt` files incl. `Tools/*/CMakeLists.txt` (transfer to 2.1), with the link edges between Onyx targets that §0 lists. `.gitignore` adds `__pycache__/`, `*.pyc`, `/CMakeUserPresets.json`, `/Games/`, `.onyx/` and `/CLAUDE.local.md` (a personal file that is never committed, Arch §17.1, and would otherwise enter the tree hashes and patch-ids of the gate and review records, Arch §17.3) to the build, cache and local-state entries, and `.gitattributes` adds `/Vendor/** -text`, then `text eol=lf` for the Onyx-owned `/Vendor/CMakeLists.txt`, `/Vendor/Vendor.json` and `/Vendor/Integration/**` (`Examples/Trifall/` keeps the project's own `.gitattributes`, Arch D114). `AGENTS.md` v1 (Arch §17.1 hard rules verbatim), `CLAUDE.md`, `.claude/settings.json`, `docs/KnownIssues/README.md` (the one-file-per-issue format, Arch D67), skills `onyx-work-package`, `onyx-review` (ends with `PreCommit.py record-review`, which exists from WP 2.3 on), `onyx-phase-gate` (including the agent-run, push, `--fetch-ci` and requirements steps in Arch D116's phase-end order, the push only after the public-origin check of Arch D117; `AgentRun.py` is a planned script until 4.6, Arch D112) | `CMakeLists.txt`, `CMakePresets.json`, `cmake/**`, `*/CMakeLists.txt`, `Tools/*/CMakeLists.txt`, `Tests/CMakeLists.txt`, `T/Support/{TestMain,Testing,TempDirectory,LogCapture,FixtureFile}*` (the `.cpp` files transfer to 2.4), `.clang-format`, `.clang-tidy` (initial), `.editorconfig`, `Scripts/{Vendor,OnyxJSON}.py`, `Scripts/Ccache.conf`, `Scripts/Acronyms.json`, `Vendor/{Vendor.json,CMakeLists.txt}`, `Vendor/{Spdlog,NlohmannJson,GLM,Doctest,Stb}/**`, `Vendor/Integration/{DoctestImpl.cpp,StbRuntimeImpl.c,StbImageImpl.c,SanitizerDefaults.cpp}`, `T/Sanitizers/{Asan.supp,Lsan.supp,Tsan.supp,Ignorelist.txt}` (to 12.2), `.gitattributes`, `.gitignore`, `Onyx/Source/oxpch.*`, `O/Core/**/*.h` (`{Assert,Result,Reflection}.h`, `Reflection/**` and `Events/Event.h` transfer to 2.2), `O/Platform/{FileSystem,Paths,VirtualFileSystem,PakFile,SecureRandom,DynamicLibrary,Process,Console,Termination,ErrorDialog}.{h,cpp}` (the `.cpp` stubs transfer to 2.4), `O/Platform/{Linux,Windows,MacOS}/PlatformHooks*.cpp` (stubs; transfer to 2.4), `AGENTS.md`, `CLAUDE.md`, `.claude/settings.json`, `.claude/skills/onyx-{work-package,review,phase-gate}/**`, `docs/KnownIssues/README.md` | Phase 1 | — |
| 2.3 | **Tooling (serial; bootstrap commit, Arch D74).** Final `.clang-tidy`, `.clangd`; `RunTests.py` (gates with the hooks-path precheck and `GateRecord`s, per-step output directories and the empty-selection rule over `Scripts/TestLabels.json`, Arch D106, the fresh sanitizer builds of `--gate phase`, `--ci`, `--ci-job` and `--fetch-ci` (unauthenticated against the public `origin`, `ONYX_CI_TOKEN` only when set), Arch D108, D117, `--check-origin` for the `pre-push` hook (Arch D117), `Summary.json`, `Pending` markers, D46's `NotVerified` rule, the environment pre-check of Arch D82 against the generated property files, the post-run checks of Arch §16.6: `FeatureMatrix` entries passed, scenario environments equal to the one `OnyxEditor --version --json` prints for the reference preset under `--gate phase`, and `--check-requirements` over `docs/Requirements.md` by Arch D107's due rule, with the `release` `GateRecord` whenever Phase 10 is in the due set, Arch D93, D94, D116), `Format.py`, `Tidy.py`, `CheckLayering.py` (with `LayeringRules.json`: module-private headers, call lints, Win32 macro names and `near`/`far`, the `std::filesystem` exceptions, L4 with its one exemption `Tests/Vendor/VendorSmoke.cpp`, L6 scoped as Arch §4 states), `CheckFiles.py` (incl. the `DescribeType` field-name rule F8, the GLSL function-name rule F12, acronyms F14, CMake 3.28 compatibility F15 with `CMakeCompat.json`, platform file names F16 as whole PascalCase words, F17 over path-typed scenario params and home-directory prefixes, F1–F4 skipping the content-locked `Examples/Trifall/`, Arch D114), `CheckAgentDocs.py` (with `AgentDocsRules.json`, Arch D48: structure, the template's own rules, cited `Scripts/*.py` paths and flags, `PlannedScripts` and `PlannedCommands`, Arch D112, and the `references` mode that WP 4.3 registers, Arch §17.1), `PreCommit.py` (`check`, `commit-msg` with generated trailers carrying the tree hash and patch-id and the `Work-Package:` grammar of Arch D76, `record-review` on a temporary index, `audit` with the clone-verifiable validity of Arch §17.3, Arch D47, D74, D113), `NewWorkPackage.py` (incl. the forced-update rule and `--target-cmake`, §0), `OnyxGit.py` (the git helpers that `RunTests.py`, `PreCommit.py` and `NewWorkPackage.py` share: temporary-index tree hashes, patch-ids over fixed diff options, the trailer parser, the git minimum), `ToolVersions.json` (with Arch D118's `NotVerified` entry, the user's standing acceptance of the agent-run proofs, citing "2026-12-02 — Phase 1 gate", and `Tools.Git.Minimum`, git 2.41, which patch-ids need); hooks; lint CTests incl. naming samples and every script's `--self-test`; `ci.yml` (every job of Arch §16.7 but `golden`, whose container 12.3 chooses, triggered only by pushes to `main` and on standard GitHub-hosted runners only, Arch D117, with `fetch-depth: 0`, each running `RunTests.py --ci-job`) and `Scripts/Ci/Jobs.json` with every step whose `From` WP is in Phases 2–11 (Arch D108); skills `onyx-build-test`, `onyx-code-style`. Its commit may also carry reviewed fixes to 2.0 files that its lints expose, listed in its body and in `docs/Decisions.md` (Arch D74) | `.clang-tidy` (transfer), `.clangd`, `.githooks/**`, `.github/**`, `Scripts/{RunTests,Format,Tidy,CheckLayering,CheckFiles,CheckAgentDocs,PreCommit,NewWorkPackage,OnyxGit}.py`, `Scripts/*.json` except `Acronyms.json` (`ToolVersions.json` transfers to 4.6), `Scripts/Ci/**` (to 12.3), `T/Lint/**`, `.claude/skills/onyx-{build-test,code-style}/**` | 2.0 | — |
| 2.1 | **Vendoring.** Every other pin, data file and license text from `docs/Dependencies.md` (asio 1.39.0, approved by U1, its archive SHA-256 recorded with `Vendor.py update`, Arch D27; the Arch §0 data additions `MiniaudioTestData`, `GltfSampleAssets` at a commit pinned here, stopping to ask the user if it exceeds 30 MiB, and `FontLicenses` with its `google/fonts` commit pinned here, while `stb_vorbis.c` comes with 2.0's Stb; `Vendor.json` `ApprovedHosts` listing GitHub's archive hosts, `www.lua.org` and `dl.polyhaven.org` (U6), the downloads kept in the main checkout's download cache, Arch D115); `Vendor/Integration/**` other than 2.0's files (`OnyxLuaUser.h` with the constant seed and sort pivot, Arch D63); option overrides (Jolt's MSVC SSE4 definitions, the `nvrhi_vk` → `nvrhi` edge, Arch D83); `OnyxLua`'s generated `lua/` forwarding headers, each starting with `#pragma GCC system_header` under `__GNUC__` and MSVC's `#pragma system_header` under `_MSC_VER`, on the non-SYSTEM INTERFACE target `OnyxLuaHeaders` (Arch D99); every other Arch §3.1 link edge in the target `CMakeLists.txt` files (2.0 made the edges between Onyx targets and those of its own pins, §0), so no later WP adds one (created with `NewWorkPackage.py create … --target-cmake`, §0); the smoke target `OnyxVendorSmoke` (`Tests/Vendor/VendorSmoke.cpp`, lint L4's one exemption) that includes every vendored public header with strict warnings and `-Werror` and asserts `LUA_VERSION_RELEASE_NUM == 50409` after `<sol/sol.hpp>`, and its fake-header test (GCC and Clang presets; the `windows` and `windows-min` CI builds of the smoke target prove the MSVC branch); `Tests/Data/Notice.md` (the CC-BY-4.0 attributions of `GltfSampleAssets`); skill `onyx-vendor-update` | `Vendor/**` except 2.0's entries (`Vendor.json` and `Vendor/CMakeLists.txt` transfer here), the target `CMakeLists.txt` files (transfer from 2.0; shared registration points after 2.1, §0), `T/Vendor/**`, `T/Data/Notice.md`, `.claude/skills/onyx-vendor-update/**` | 2.3 | 2.2 |
| 2.2 | **Core.** Asserts (valid in `constexpr` functions), logging + ring sink (logger filter; the 16 MiB rollover through the hook), `Result`, `UUID` and `AssetHandle`, FNV-1a/CRC-32/SHA-256, xoshiro256** `Random`, JSON helpers (depth and duplicate-key pre-scan, strict reader with JSON Pointers, suggestions and synonyms), `JSONWriter` (canonical, float32 rule, `-0`), `MigrateDocument` and the document envelope (`ToDocument`/`FromDocument`, and `GenerateDocumentSchema`, whose schemas require the `FormatVersion` and `Type` root keys), `TypeInfo` (with the list and optional operations of Design/Core.md §2.6) + JSON Schema generation and validation (the Arch D39 subset, optional fields, the acronym rule of Arch D87), events, key codes, render enums, exact sRGB conversion, timestep, profiler, `Buffer`, `Image` + PNG encode (on 2.0's `OnyxStbRuntime`), `DebugDrawList`, `CoverageDump` (reflected, with `Asserted`, Arch D101), `GetBuildInfo` (with `Architecture` and `Compiler`, Arch D94); it completes the template-bearing headers that transfer from 2.0, keeping their declarations (a declaration change is an orchestrator amendment, Arch D109). Its tests read fixtures through `FixtureFile`, never Platform's `FileSystem`, which stays a stub until 2.4 | `O/Core/**/*.cpp`, `O/Core/{Assert,Result,Reflection}.h`, `O/Core/Reflection/**`, `O/Core/Events/Event.h` (transfer from 2.0), `O/Core/Internal/**`, `T/Unit/Core/**`, `T/Data/Core/**`, `T/Data/Migrations/MigrationTest/**` | 2.3 | 2.1 |
| 2.4 | **Platform OS services and test support.** File system (path rules, `ProjectPathSet` folding, atomic writes, `Executable` mode, Windows retries for directory moves and removal, Windows `\\?\` extended-length paths), `ReadEnvironmentVariable` (Arch D62), `GetMathLibraryVersion` (Arch D94: glibc, the macOS version, or the UCRT's Windows SDK version), `Console::AttachToParent` touching only absent std handles, VFS mounts (thread-safe reads), pak reader, executable and user directories, CSPRNG, dynamic libraries, process spawning and liveness, console and termination signals, native error dialog, Core's platform hooks (incl. the log rollover of `OpenFileForAppend`); the deterministic pak writer; the TestMain, `LogCapture`, `TempDirectory` and `FixtureFile` cases and, by transfer from 2.0, their sources (with `WriteEnvironmentVariable` implemented, TestMain drops its tolerance of the stub's `Unsupported`, Design/Testing.md §2.3); the sanitizer self-tests with the `HOST_TOOL` probe `OnyxSanitizerProbe` (Design/Testing.md §8.4). Windows API calls whose names case an acronym differently from `Scripts/Acronyms.json` (`GetCurrentProcessId`, `GetCurrentThreadId`, `GetDpiForWindow`) are written with the global qualifier, `::GetCurrentProcessId()`, which rule F14 skips (Design/Testing.md §9.5). Created only after 2.2 merged: its pak and VFS code uses Core's CRC-32, `Buffer`, `Error` and `Log` | `O/Platform/{FileSystem,Paths,VirtualFileSystem,PakFile,SecureRandom,DynamicLibrary,Process,Console,Termination,ErrorDialog}*.cpp` (stubs transfer from 2.0), `O/Platform/{Linux,Windows,MacOS,Posix}/**` (hooks transfer from 2.0), `O/Platform/Internal/**`, `OT/Pak/**`, `T/Support/{TestMain,LogCapture,TempDirectory,FixtureFile}.cpp` (transfer from 2.0; their headers stay frozen), `T/Unit/Platform/**` (incl. `LogFile*`: Core's `Log::SetFile` through the real hook), `T/Unit/Support/**`, `T/Unit/Core/AssertHandlerTests.cpp` (transfer from 2.2: its `OX_TEST_PENDING("2.4")` case, cross-WP tests below), `T/Unit/Sanitizers/**`, `T/Tools/SanitizerProbe/**`, `T/Data/Platform/**`, `T/Unit/Tools/Pak/**` | 2.2 | — |

**Merge order:** 2.0 → 2.3 → 2.1 → 2.2 → 2.4. 2.0 and 2.3 are serial bootstrap commits (Arch D74): after 2.3 merges,
the orchestrator sets `core.hooksPath` to `.githooks`, runs `--gate wp` on `main` (its `unit` and `vendor` labels have
no tests until 2.2 and 2.1 merge, which Arch D106 allows, and the `linux-gcc-debug` `unit` step is `Empty`) and keeps
the `GateRecord`; only then are 2.1 and 2.2 created with
`NewWorkPackage.py` (2.1 with `--target-cmake`, §0), and 2.4 once 2.2 has merged, since its pak, VFS and file code
needs Core's CRC-32, `Buffer`, `Error` and `Log`. Every later merge is format-, tidy- and layering-checked and
committed through the hooks. **Cross-WP tests:** Core's `Log::SetFile` test needs 2.4's append-file hook, so it lives in
2.4's `T/Unit/Platform/LogFile*`; the TestMain, `LogCapture`, `TempDirectory` and `FixtureFile` cases need Core's log
and Platform's process and file system, so they are 2.4's `T/Unit/Support/**`; Core's
`AssertHandler: the default handler logs the failure at Critical and aborts` starts a helper child through 2.4's
`RunProcess` and `Paths::GetExecutablePath`, so 2.2 writes it with `OX_TEST_PENDING("2.4")` in
`T/Unit/Core/AssertHandlerTests.cpp`, which transfers to 2.4; 2.2's tests read fixtures through 2.0's `FixtureFile`,
never through Platform's `FileSystem` (a stub until 2.4).

**Acceptance.**
- `cmake --workflow --preset ci-linux-clang` and `cmake --workflow --preset ci-linux-gcc` pass (configure, build, `unit
  lint vendor`) with `-Werror` on Onyx targets.
- Offline proof: in a fresh worktree, `unshare -rn cmake --workflow --preset ci-linux-clang` passes, and the lint test
  finds no reachable `FetchContent`, `ExternalProject` or `file(DOWNLOAD)`.
- `python3 Scripts/RunTests.py --preset linux-clang-asan --labels unit` is clean (ASan + UBSan), the `Sanitizers: *`
  self-tests pass in their presets (WP 2.4), and the phase gate's `linux-clang-asan` and `linux-clang-tsan` steps build
  from clean (they remove their build directories first), POST_BUILD test discovery included, with the compiled-in
  sanitizer defaults (Arch D98).
- `python3 Scripts/Vendor.py verify` passes. The `vendor` meta-test fails on a modified copy of a vendored file.
- Lint meta-tests:
  - `T/Lint/NamingSamples/Bad.cpp` yields exactly the expected diagnostics, and `Good.cpp` yields none.
  - `CheckLayering.py` rejects seeded fixtures: a back-edge, a platform `#if` outside `Platform/` and `Tests/`, a
    third-party include in a public engine header, an `asio` include in an `OnyxEditor/Source/` header (while `imgui.h`
    there passes), an `Internal/` header included from another module, a throwing NVRHI call outside `O/RHI/`, an
    identifier named like a Win32 A/W macro (`GetEnvironmentVariable(`), a parameter named `near` or `far`, and
    `std::filesystem` outside its allowed paths, while `<sol/sol.hpp>` in `Tests/Vendor/VendorSmoke.cpp` (L4's one
    exemption) passes.
  - `CheckFiles.py` rejects CRLF, a missing final newline, a `TODO` without a known-issue file, a GLSL function that is
    not PascalCase (rule F12), a mis-cased acronym (`GpuError`, rule F14), a CMake command newer than 3.28 (rule F15), a
    misplaced platform file (`FileSystemWin.cpp`, rule F16, while `Window.h` and `WindowEvents.h` pass) and an absolute
    path in a scenario's path-typed request param (rule F17, while a `UIText` "R: Restart" passes); files under the
    content-locked `Examples/Trifall/` skip F1–F4 (a missing final newline, a CRLF line and a bare `TODO` there pass;
    Arch D114).
  - `Lint: AgentDocs`: `CheckAgentDocs.py` passes on the committed `AGENTS.md`, `CLAUDE.md` and the six Phase 2 skills
    (2.0, 2.1, 2.3), and its `--self-test` rejects seeded violations: a missing hard-rule sentence (the internet
    allow-list, the Hazel-style rule and the production-grade rule included, Arch §17.1 rules 2, 9 and 10), a 201-line
    `AGENTS.md`, a `CLAUDE.md` without `@AGENTS.md`, a 150-line skill, a frontmatter
    `name` that differs from its directory, an empty `description`, a §17.2 skill missing after its WP's trailer, a
    cited `Scripts/Missing.py`, a cited script flag its `--help` lacks, and, in `references` mode against a fixture
    `commands.json`, a renamed MCP tool; a template `AGENTS.md` without the engine's hard rules passes, and so does a
    planned script or command whose WP has not merged (`onyx-phase-gate` citing `AgentRun.py`, Arch D112).
  - The vendor smoke target asserts `LUA_VERSION_RELEASE_NUM == 50409`, also when a fake `lua/lua.h` of another version
    lies on `CPATH` or an `-isystem` directory (`Vendor: a host lua/lua.h on CPATH or -isystem never reaches sol2`, GCC
    and Clang presets, Arch D99); the `windows` and `windows-min` CI builds compile it warning-free through the
    forwarding headers' MSVC pragma.
  - `Lint: PreCommit self-test`: in a temporary repository `PreCommit.py` rejects a bad subject, a missing
    `Phase:`/`Work-Package:` trailer, a format, tidy or layering violation in a staged file, a commit without a passed
    `GateRecord` for the staged tree, and one without an `approve` `ReviewRecord` for its patch; it accepts one and
    rejects one commit of each `Work-Package:` form (`N.k`, `N.amend-<k>`, `N.gate`, `env-<date>`, Arch D76); a review
    recorded while the change is still an untracked new file matches the commit that adds it; a conflict-free rebase
    that leaves the three context lines of each hunk alone keeps the review valid, a rebase with a conflict resolution
    invalidates it (Arch §17.3); an accepted commit gets the generated `Tests:` and `Reviewed-by:` trailers (tree hash
    and patch-id); `audit` accepts the three bootstrap commits and rejects a fourth commit without generated trailers,
    a commit carrying trailers copied from another commit, and a commit whose tree differs from its `Tests:` tree hash,
    also in a fresh clone without gate and review records, in a clone that has run `--gate phase` and then
    `--gate release` and in a clone that committed its own WP, where valid trailers pass and only a present record
    that contradicts its commit fails (Arch §17.3, D113).
  - Every gate refuses to run when `core.hooksPath` is not `.githooks`.
  - Bootstrap (Arch D74): the Phase 1, 2.0 and 2.3 commits carry their reviewer's verdict in the body and in
    `docs/Decisions.md`; right after 2.3 merged, `--gate wp` passed on `main` with the hooks enabled and its
    `GateRecord` exists before 2.1, 2.2 and 2.4 were created.
  - `RunTests.py`'s environment pre-check finds every `gpu` test's full `ENVIRONMENT_MODIFICATION` list in `ctest
    --show-only=json-v1` and fails on a seeded test without it (Arch D82).
  - Gate steps (Arch D106): two steps of one preset keep separate JUnit files that the `GateRecord` lists, a label
    without tests passes before its first-test WP merged and fails its step after and in that WP's own worktree (a step
    of only such labels is `Empty`, listed with `"JUnit": null`), and running every script leaves `git status
    --porcelain` empty.
  - `RunTests.py --check-requirements` passes for every proof due at the Phase 2 gate (Arch D107: its own `(N)`, else
    its row's `Closes`, at a tagged phase or 2), and its self-test rejects a row whose CTest proof is unlisted, a glob
    matching a failed test, a test that passed in one step and failed in another, a golden result without `Compared` or
    written by a case that did not pass in the gate, a missing `Decision` heading, an `AgentRun` whose last attempt did
    not pass, a `NotVerified` item of a `GateRecord` that no `Scripts/ToolVersions.json` entry accepts, an accepted CI
    job without its `KI-N-<n>` file and a container case accepted only by an earlier gate's entry (its
    `docs/Decisions.md` heading already in `HEAD`; Arch D46); it reads only the JUnit files its `GateRecord`s list,
    accepts a proof found in one step's JUnit only (an ASan-only test), a record with an `Empty` step, an `AgentRun`
    proof without attempts under Arch D118's `NotVerified` entry and acceptances of a container case and of a failed CI
    job whose entries, headings and (for the job) `KI-N-<n>` file exist only in the working tree, reads the `release`
    record once Phase 10 is in the due set (a Phase 11 gate after Phase 10 reads `Packaging.DistParity: *` from it and
    fails without one, Arch D116), and does not demand a `(10)` proof at a Phase 11 gate held first (Arch D93).
- Core tests:
  - `JSONWriter` writes `0.1f` as `0.1` and round-trips 100,000 random float32 values exactly.
  - Strict reading of `{"Postion": …}` fails with pointer `/Postion` and a "did you mean" suggestion (through a
    suggestion-only synonym); a duplicate key fails with its pointer.
  - SHA-256 matches the NIST vectors; CRC-32 and xoshiro256** match reference outputs.
  - `MigrateDocument` migrates the test-only `MigrationTest` `V0` → `V1` → `V2` fixtures; a newer version is
    `VersionTooNew`.
  - A reflected name with a mis-cased acronym (`UuidSeed`) asserts, from the same `Scripts/Acronyms.json` list that
    rule F14 reads (Arch D87).
  - The JSON Schema generator output equals fixtures; the log ring's cursor and `Dropped` semantics hold.
- Platform tests:
  - `ValidateProjectPath` cases; an interrupted atomic write leaves the old file intact.
  - VFS directory and pak mounts behave alike; two pak writes of the same input are byte-identical.
  - The CSPRNG and process-spawn exit codes behave as specified.
- The smoke target compiles every vendored header warning-free with GCC and Clang and links under ASan.

**Verification.** In a new worktree the user runs `python3 Scripts/RunTests.py --gate wp` and reads `AGENTS.md`. The
orchestrator makes the first push: the gate-tested `HEAD` of `main`, which brings the Phase 1 commit and the Phase 2
WP commits to the public `origin` (Arch D116, D117); it runs `RunTests.py --fetch-ci`, and the phase report includes the
first `linux-gcc13`, `linux-clang`, `linux-asan`, `windows-min`, `windows` and `macos` CI results: build and `unit`
(also `lint` in `linux-gcc13`), the steps whose WPs have merged (Arch §16.7, D108); a failing job is fixed at the gate
or becomes a known-issue file that the user accepts as `NotVerified`.

## Phase 3 — Data model (CPU only)

**Goal.** Every component, asset type and file format exists, round-trips and is tested, without a GPU. That covers the
registry, importers, cooking with the content-addressed cache, built-ins, scenes, prefabs, models, project settings and
the Feature Test skeleton. **Inputs:** Core, OS services, pak writer, vendored cgltf/stb/MikkTSpace/EnTT (Phase 2).

| WP | Scope | Owned paths | Depends on | Parallel-safe with |
|---|---|---|---|---|
| 3.0 | **Frozen interfaces (lead).** Asset headers (asset types, `.meta`, registry, references, `AssetManager`, CPU asset types, cooked formats incl. the `.oxclip` clip info + importer/format version constants, `AudioClipAsset {DataPath, Stream, LengthFrames}`, cook key, data sources, built-ins, and `AssetDiagnostics.h` with the import, cook and refresh result types that `OnyxTools` and `AssetManager` share). Scene headers (`EnTT.h`, `Components.h` with **all** components of Arch §10.3, `Entity`, `Scene`, component registry, serializer, migration tables, prefab library, prefab and model instantiation). `ProjectSettings.h` (incl. `Publishing`, Arch D66) with `ScriptLimits.h`; `AudioClipProbe.h`; OnyxTools import/cook headers; `cmake/OnyxResources.cmake` skeleton; the compiling `.cpp` stubs and test skeletons of 3.1–3.5 (§0). **Amendment:** the `include(OnyxResources)` line of the root `CMakeLists.txt` over that stub module | `O/Asset/**/*.h`, `O/Scene/**/*.h`, `O/Runtime/ProjectSettings.h`, `O/Script/ScriptLimits.h`, `O/Audio/AudioClipProbe.h`, `OT/{Import,Cook}/**/*.h`, `cmake/OnyxResources.cmake` (stub; transfer to 3.2); the stubs (never under `Internal/`) `O/{Asset,Scene}/**/*.cpp`, `OT/{Import,Cook}/**/*.cpp`, `O/Runtime/ProjectSettings*.cpp`, `O/Script/ScriptLimits*.cpp` and `O/Audio/AudioClipProbe.cpp`; the test skeletons `T/Unit/{Asset,Scene,FeatureTest}/**`, `T/Unit/Tools/{Import,Cook}/**`, `T/Unit/Runtime/ProjectSettings*`, `T/Unit/Script/ScriptLimits*` and `T/Unit/Audio/AudioClipProbe*` (WP 3.0 puts each stub and skeleton under exactly one owned glob of 3.1–3.5, which receives it by transfer: Scene stubs only for the files that 3.3 and 3.4 name, Scene skeletons only under `T/Unit/Scene/{Core,Serialization}/`; no tool checks this, so WP 3.0's review does); the root `CMakeLists.txt` (the `include(OnyxResources)` line only, an `N.0` amendment) | Phase 2 | — |
| 3.1 | **Asset core.** Registry scan, `.meta` read/write and migrations, reference rule (incl. sub-asset paths), `AssetManager` (fallbacks, listeners, hot-reload polling hook), SHA-256 cook keys with the glTF dependency scan, cooked readers, `ProjectDirectorySource`, `PakSource`, procedural built-ins (primitives with tangents, materials, textures) | `O/Asset/**/*.cpp` (stubs transfer from 3.0), `O/Asset/Internal/**`, `T/Unit/Asset/**` (skeletons transfer from 3.0) | 3.0 | 3.3 |
| 3.2 | **Import and cooking (OnyxTools).** glTF (cgltf, sandboxed paths, required extensions, validation, the Arch §9.2 KHR set with per-slot texture transforms, lights and cameras converted at import, Arch D35), images and linear-space mips, HDR clamp, MikkTSpace on (u, 1−v) with re-weld, audio validation and the `.oxclip` clip-info product (`ProbeAudioClip`: WAV, OGG, FLAC, full decode, 48 kHz length, Arch D59), font validation, script size and UTF-8 checks, cooked writers, `OnyxCooker` CLI, build-time cooking of engine resources; the `GltfDocument` builder of synthetic glTF files (`T/Unit/Tools/Import/GltfDocument.h`) | `OT/{Import,Cook}/**/*.cpp` (stubs transfer from 3.0), `OT/{Import,Cook}/Internal/**`, `O/Audio/AudioClipProbe.cpp` (stub transfers from 3.0), `Tools/OnyxCooker/**` (except `CMakeLists.txt`), `cmake/OnyxResources.cmake` (transfer), `T/Unit/Tools/{Import,Cook}/**` (skeletons transfer from 3.0), `T/Unit/Audio/AudioClipProbe*` (skeleton transfers from 3.0), `T/Data/{Gltf,Textures,HDR,Audio,Fonts}/**` | 3.0, 3.3, 3.1 | 3.4 |
| 3.3 | **Scene core.** Entity/scene API, hierarchy and sibling order, scene order, world transforms, active state, deferred-destroy queue | `O/Scene/{Scene,Entity,Hierarchy,TransformSystem,TransformMath,ActiveState,DestroyQueue}*.cpp` (stubs transfer from 3.0) except `{SceneSerializer,SceneMigrations}*.cpp` (3.4), `O/Scene/Internal/Core/**`, `T/Unit/Scene/Core/**` (skeletons transfer from 3.0) | 3.0 | 3.1 |
| 3.4 | **Reflection and serialization.** `DescribeType` for every component (with synonyms), component registry, canonical writer and strict reader for scenes and prefabs, migration step tables (Core's runner), prefab library and instantiation with reference remapping, model instantiation, `ProjectSettings` (incl. `Publishing`) and `ScriptLimits` (TypeInfo, `.oxproj`); `NonDefaultValues.h` and the test-support JSON Schema validator (`JSONSchemaValidator`, Arch D39 subset) for the component law; skill `onyx-add-component` | `O/Scene/{ComponentTypes,ComponentRegistry,SceneSerializer,SceneMigrations,Prefab,PrefabLibrary,ModelInstantiation}*.cpp` (stubs transfer from 3.0), `O/Scene/Internal/Serialization/**`, `O/Runtime/ProjectSettings*.cpp` (stubs transfer from 3.0), `O/Script/ScriptLimits*.cpp` (stubs transfer from 3.0; to 9.1), `T/Unit/Scene/Serialization/**` (skeletons transfer from 3.0), `T/Unit/Runtime/ProjectSettings*` and `T/Unit/Script/ScriptLimits*` (skeletons transfer from 3.0; `ScriptLimits*` to 9.1), `T/Support/Scene/**`, `T/Support/JSONSchemaValidator*`, `T/Unit/Support/JSONSchemaValidator*` (transfer from 2.4), `T/Data/Migrations/**` except `MigrationTest/`, `.claude/skills/onyx-add-component/**` | 3.0, 3.3, 3.1 | 3.2 |
| 3.5 | **Feature Test skeleton (integration).** `T/FeatureTest/` project: `Project.oxproj` (`Window` 640×360), `FeatureTest.oxscene` meeting Arch §16.4's presence rule (per component and field, Arch D54) and laid out for its final frame, `Second.oxscene`, own CC0 assets (a two-node glTF with an embedded texture, PNG, HDR, two WAVs, one imported as a stream; these binary assets are generated fixtures, each written by its generator case and promoted with `Scripts/PromoteFixtures.py`, Testing.md §3), materials, a prefab; component-presence and round-trip tests | `T/FeatureTest/**`, `T/Unit/FeatureTest/**` (skeletons transfer from 3.0) | 3.1–3.4 | — |

**Merge order:** 3.0 → 3.3 → 3.1 → 3.2 → 3.4 → 3.5 (3.2's cooker uses 3.1's sub-asset matching, cook keys, glTF
dependency scan and cooked readers, and its importer 3.3's `DecomposeTransform` and `ComputeEulerAngles`; 3.4 builds on
3.3's `Scene` and on 3.1's registry and `AssetManager`; so 3.2 and 3.4 start once 3.3 and 3.1 have merged, and 3.4
rebases onto 3.2 before it merges). **Cross-WP tests:** writer-to-reader round trips of cooked formats live in 3.2.

**Acceptance** (`ctest -L "unit|lint|vendor"`, ASan included):
- **Component law, JSON part.** Every field set to a non-default value survives JSON and validates against the
  generated schema. A completeness test asserts that every data member is described exactly once.
- **Serializer.**
  - Save → load → save of `FeatureTest.oxscene` is byte-identical.
  - `"Postion"` fails with pointer `/Entities/0/Components/Transform/Postion` and a suggestion.
  - The scene reader applies an injected Scene v0 → v1 step (Core's runner passed the `MigrationTest` fixtures in
    Phase 2; every production document starts at version 1).
  - Prefab instantiation remaps internal entity references, including script `Fields`, and keeps external ones.
- **glTF suite** (each Khronos sample model of `Vendor/GltfSampleAssets`, Arch §0).
  - Synthetic glTF files (`GltfDocument`) cover required-extension rejection, out-of-bounds accessors (counts of 2^63
    and more included), data URIs and `..` paths.
  - Per-slot `KHR_texture_transform` and texCoord, verified with TextureTransformTest.
  - Punctual lights, cameras, unlit and emissive strength import as specified.
  - `NormalTangentMirrorTest` handedness is correct; a MikkTSpace unit quad gives tangent `(1,0,0,+1)`.
- **Cooking.**
  - Cooking the same inputs twice is byte-identical.
  - The cook key changes when any input changes (bytes, settings, importer version, format version).
  - Kloofendal cooks without Inf or NaN.
  - Re-importing a glTF with reordered nodes keeps the recorded sub-asset handles.
- **Built-ins.** Primitive normals, UVs, bounds and winding match analytic references, and collider defaults match the
  primitive sizes.
- **Robustness.** Corrupt JSON, glTF, PNG, HDR, pak and `.meta` inputs return errors under ASan and never crash.
  `AssetManager` substitutes fallbacks.
- **Feature Test skeleton.** Every registered component appears on at least one entity active in the hierarchy; every
  field holds a non-default value on at least one instance and every enumerator appears on some instance (Arch D54);
  the primary camera and the first `Environment`, `PostProcess` and `AudioListener` keep their features on.
- **Audio clip info.** Importing `Vendor/MiniaudioTestData/data/48000-stereo.ogg` records its exact length in 48 kHz
  frames in the `.oxclip` product, equal to a full decode.
- **Engine resources.** They are cooked at build time into `<bin>/Resources/`, and two builds produce identical bytes;
  the `linux-clang-asan` and `linux-clang-tsan` presets build from clean, the build-time `OnyxCooker` runs included
  (Arch D98).

**Verification.** `build/linux-clang-debug/bin/OnyxCooker --input T/Data/Gltf/<file> --output $TMP/c` lists the cooked
sub-assets and their handles; the unit summary shows the Feature Test round trip.

## Phase 4 — Automation backbone and headless editor

**Goal.** Every editor operation implemented so far is a registered, schema-described, undoable command. Agents reach
it headless over stdio, TCP, MCP and the CLI; scenario tests and the command-coverage gate start here.
**Inputs:** the data model, importers, `TypeInfo` and the JSON Schema generator (Phases 2–3).

| WP | Scope | Owned paths | Depends on | Parallel-safe with |
|---|---|---|---|---|
| 4.0 | **Frozen interfaces (lead).** `CommandSpec`, registry, context, executor, `CommandDomains.cpp` with empty registration functions for the Phase 4 domains (Arch D43); `EditorContext` (incl. `ViewportCamera`), selection, jobs, journal; `UndoStack`/transaction API; `AutomationServer`, JSON-RPC types, transport interface, session file; CLI mode parsing in `Main.cpp`; scenario-file format with `Expect` ops and the `Fixture`, `Inputs` and `Environment` directives (Arch D94, D95); `ProjectValidator.h` (the `project.validate` contract); `T/Support/{EditorFixture,ProcessRunner,CoverageRecorder}.h`; the shared command fixtures `Tests/Data/Projects/{Empty,Scene,Play}` (frozen with the headers, since 4.1–4.6 use them in parallel; `Empty` is `Project.oxproj` with an entity-less start scene and its `.meta` files, so nothing needs cooking and players run it as copied). **Amendment:** the `ox_add_project_template(OnyxEditor)` call in `OnyxEditor/CMakeLists.txt` over a stub `cmake/OnyxProjectTemplate.cmake` (copies the template into `<bin>/Resources/ProjectTemplate/`) | `OE/{Commands,Core,Undo,Automation,CLI}/**/*.h`, `OE/Commands/CommandDomains.cpp`, `OnyxEditor/Source/Main.cpp`, `OT/Export/ProjectValidator.h`, `T/Support/{Editor,ProcessRunner,CoverageRecorder}*.h`, `T/Data/Projects/{Empty,Scene,Play}/**`, `cmake/OnyxProjectTemplate.cmake` (stub; transfer to 4.4) | Phase 3 | — |
| 4.1 | **Command core and undo.** Registry (TypeInfo → JSON Schema 2020-12 subset), param validation with JSON Pointers, executor, lazy-snapshot transactions, undo/redo, revisions, merge-patch, batch atomicity with `$` refs, interactions, jobs, journal, coverage dump; skill `onyx-add-command` | `OE/Commands/{CommandRegistry,CommandExecutor,SchemaGenerator,Validation,Batch}*.cpp`, `OE/Undo/**/*.cpp`, `OE/Core/**/*.cpp`, `T/Support/{Editor,ProcessRunner,CoverageRecorder}*.cpp`, `T/Editor/Core/**`, `.claude/skills/onyx-add-command/**` | 4.0 | 4.2, 4.3, 4.4, 4.5 |
| 4.2 | **Transports.** NDJSON JSON-RPC codec (limits, depth pre-scan), stdio transport with fd hygiene, TCP transport (asio, Arch D27), session file (0600 / owner-only DACL), token, `rpc.hello/discover/cancel`, connection limits | `OE/Automation/Transport/**/*.cpp` (the Arch §4 platform-`#if` exception), `OE/Automation/{AutomationServer,JSONRPC,EditorSessionFile}*.cpp`, `T/Editor/Transport/**` | 4.0 | 4.1, 4.3, 4.4, 4.5 |
| 4.3 | **MCP and CLI.** Dual-era MCP adapter (incl. attach-on-open, Arch D70, the result-budget guard, Arch D79, and the `tools/list` size bound, Arch D97), modes `--headless --rpc-stdio`, `serve`, `run` (incl. the scenario directives, the environment comparison and `--update-expectations`, Arch D73, D94, D95), `call`, `mcp`, `docs export` (incl. `commands.json`), exit codes, `.mcp.json`; the MCP instructions as registry-gated sentence units (Design/Automation.md §11.3, Arch D112); `ScenarioRunner` with `ScenarioRunOptions` and `ScenarioReport`; the recorder's `${ProjectDir}` prefix rule (Arch D95); `--version --json` with `Environment` (Arch D94); the `Lint: AgentDocs references` registration (Arch §17.1); skill `onyx-make-game` (first version, describing the whole MCP workflow; tools that later WPs add are `PlannedCommands`; the only copy, which the build copies into scaffolded projects by the skill rule it adds to `cmake/OnyxProjectTemplate.cmake`) | `OE/Automation/MCP*.cpp`, `OE/CLI/**/*.cpp`, `OnyxEditor/Source/Main.cpp` (transfer), `.mcp.json`, `.claude/skills/onyx-make-game/**`, `cmake/OnyxProjectTemplate.cmake` (transfer from 4.4), `T/Editor/{MCP,CLI}/**`, `T/Lint/AgentDocsReferences/**` | 4.0 | 4.1, 4.2, 4.4, 4.5 |
| 4.4 | **Domains A.** `editor.*`, `project.*` (except `export`; `project.create/open` with absolute or launch-relative paths, Arch §12.2; `project.validate` with rules V1–V3, V4 without script-field typing, V5 for reflected component asset fields and V7 of Export.md §3; the script parts of V4–V6 and V8 are 9.4's), `docs.*` with the topics `Workflow`, `Components`, `Commands`, `FileFormats`, `ProjectLayout`, `schema.get`, `log.read`, `job.*`, `component.list_types`; project scaffolding templates (`Project.oxproj`, `Assets/Scenes/Main.oxscene`, `AGENTS.md`, `CLAUDE.md`, `.mcp.json`, `.luarc.json`, `.claude/settings.json`, the generated `.claude/settings.local.json`, `.gitignore`, `.gitattributes`; the skill comes from the repository, 4.3) and their copy rule in `cmake/OnyxProjectTemplate.cmake` | `OE/Commands/{Editor,Project,Docs,Schema,Log,Job,Component}Commands.cpp`, `OE/{Project,Docs}/**`, `OT/Export/ProjectValidator*.cpp` (transfer to 9.4), `OnyxEditor/Resources/ProjectTemplate/**` (its `AGENTS.md` and `CLAUDE.md` transfer to 12.4, Arch D112), `cmake/OnyxProjectTemplate.cmake` (transfer from 4.0; to 4.3), `T/Editor/Commands/{Editor,Project,Docs,Schema,Log,Job,Component}/**` | 4.0 | 4.1, 4.2, 4.3, 4.5 |
| 4.5 | **Domains B.** `scene.*`, `prefab.create`, `material.*`, `asset.*` (`asset.set_import_settings` undoable through a `.meta` file snapshot, Arch D65) | `OE/Commands/{Scene,Prefab,Material,Asset}Commands.cpp`, `T/Editor/Commands/{Scene,Prefab,Material,Asset}/**` | 4.0 | 4.1, 4.2, 4.3, 4.4 |
| 4.6 | **Scenarios and gates (integration).** Scenario runner registration (with the way the `scenario` label's process finds its preset's `TestOutput/Warnings/` for its `ExpectationNotCompared` warnings, Design/Testing.md §3: an orchestrator amendment of `cmake/OnyxTesting.cmake`), `T/Scenarios/**` (project creation, asset import, scene authoring, batch refs, undo/redo, errors), command-coverage gate, undo-law, undo-property and budget-law tests (Arch D79, on a generated large fixture project); `Scripts/AgentRun.py` (Arch D49, D68, D69: `setup`, `run`, the U5-grant, credential and version preconditions with exit 3 and 4 (no `claude` process starts without a recorded U5 grant, whatever credential the environment holds; Arch §12.2 step 1, D118), isolation with `ENABLE_TOOL_SEARCH=true`, the caches in the run directory and implicit Vulkan layers disabled for every child process, Arch D110, the run's recorded budget cap, precheck, deny list from `system/init` sparing `ToolSearch`, transcript sanitizing, the replay with `${InputsDir}` (its directive only when the run has inputs) and `${TempDir}`, checked from a detached worktree of `HEAD` before `Result` is written, the trackable `ProjectFiles`, the reference preset by default, attempts, `AgentRunReport`; Arch D94–D97) with a `--self-test` over recorded `system/init` and transcript fixtures, the minimum Claude Code version in `Scripts/ToolVersions.json`, and the Phase 4 agent-run prompt | `T/Scenarios/**` except `AgentRuns/`, `T/Editor/Laws/**`, `T/Support/LargeProject*`, `Scripts/{CheckCoverage,AgentRun}.py` (`AgentRun.py` to 10.4), `Scripts/ToolVersions.json` (transfer from 2.3; to 10.3), `T/Coverage/**`, `T/Lint/AgentRun/**` (to 10.4), `T/AgentRuns/Phase4/Prompt.md` | 4.1–4.5 | — |

**Merge order:** 4.0 → 4.1 → 4.2 → 4.4 → 4.5 → 4.3 → 4.6. **Cross-WP tests:** 4.4's "ProjectTemplate: ... AgentFiles
false omits exactly the six agent files" needs the `onyx-make-game` copy rule that 4.3 adds and carries
`OX_TEST_PENDING("4.3")`.

**Acceptance.**
- `ctest -L "editor|scenario|coverage"` is green. The command-coverage gate reports 100 % of registered commands.
- Law tests:
  - Undo law: for every undoable command, undo restores the before-JSON and redo restores the after-JSON.
  - Undo property test: 1,000 seeded random command sequences; undo-all equals the initial JSON and redo-all equals the
    final JSON.
  - Budget law (Arch D79): every registered command's examples, run on a generated project with 10,000 entities, 2,000
    assets and 10,000 log entries, return a compact result within its `ResultBudgetChars`, and the MCP adapter's
    overflow guard never fires; a paging command's cursor walks the whole set.
- Transport tests:
  - `-32700` on garbage, `-32600` on a non-request, `-32601` on an unknown method (the process stays alive).
  - Lines over 16 MiB and nesting deeper than 64 are rejected.
  - An HTTP first line closes the connection; a missing token gives 1009; the 9th connection is refused.
  - `rpc.cancel` works, and batches execute in order.
  - A deliberate stdout write during a command does not corrupt the stdio stream.
- MCP transcript goldens for both eras:
  - `server/discover`, `initialize`, and `tools/list` (stable order, `ttlMs`, `alwaysLoad` on `editor_get_status`).
  - `tools/call` success, and `isError` mapping for `-32602` and 1xxx errors.
  - `-32022` for an unsupported protocol version.
  - `tools/list` answers in under 1 s without engine init; its total compact size stays within the bound that WP 4.3
    measures and records in Design/Automation.md §11.2 (Arch D97).
  - Attach on open (Arch D70): an `OnyxEditor mcp` client started in another directory opens a project that a `serve`
    editor of the same build holds, ends up attached to it, and its `scene_set_components` edit is visible through the
    `serve` editor; a `serve` editor of another `CommandsHash` gives `Conflict`.
- `OnyxEditor run --project $TMP/p4 --commands Tests/Scenarios/SceneAuthoring.jsonl` exits 0 and the saved scene equals
  `Tests/Scenarios/Expected/SceneAuthoring.oxscene` byte for byte.
- Expectation updates (Arch D73, D94), in-process: `ScenarioRunner::Run` with `ScenarioRunOptions {UpdateExpectations:
  true}` over a test-only registry whose command returns a `StateHash` (`T/Editor/CLI/`, never the production registry
  and never a `Commands` coverage dump, Arch D43) rewrites only the recorded `StateHash` `Expect` values and the
  `Environment` directive of a seeded scenario, and its `ScenarioReport` lists each rewrite with `ExitCode` 1; with
  another recorded environment it compares only self-consistency and lists the others as `NotCompared`. (The
  end-to-end `OnyxEditor run --update-expectations` acceptance is Phase 8's, when `play.step` returns hashes.)
- A scenario's `{"Inputs": …}` directive resolves `${InputsDir}` relative to the file, and rule F17 rejects an
  absolute path in a committed scenario (Arch D95).
- CLI exit codes 0–4 are each covered by a test; an unknown flag exits 2.
- `Lint: AgentDocs references` passes: every MCP tool, command name and `OnyxEditor` flag cited in `AGENTS.md`, the
  template's agent files, `onyx-make-game` and the MCP instructions exists, or is a `PlannedCommands` entry whose WP
  has not merged (Arch §17.1, D112); the instructions the Phase 4 build serves name no play, screenshot, export or
  player tool.
- `Lint: AgentRun self-test` also covers the U5 grant (Arch §12.2 step 1, D118): `AgentRun.py run` exits 3 and starts no
  `claude`, even with `ANTHROPIC_API_KEY` set, while the `ToolVersions.json` it reads holds Arch D118's `NotVerified`
  entry or no `AgentRunGrant` cost cap for the run (Design/Testing.md §10.4). Every other case runs against a fixture
  `ToolVersions.json` whose `AgentRunGrant` holds the run's cap: a missing credential (exit 3, no `claude` started), a
  credential that never reaches the transcript, report or any written file, a Claude Code version below the minimum
  (exit 4), the isolation environment (`CLAUDE_CONFIG_DIR`, `CLAUDE_CODE_TMPDIR`, `TMPDIR`, `XDG_CACHE_HOME` and
  `MESA_SHADER_CACHE_DIR` inside the run directory, `VK_LOADER_LAYERS_DISABLE=~implicit~`, `ENABLE_TOOL_SEARCH=true`,
  `--no-session-persistence`, `--max-budget-usd` with that cap), a deny list that spares `ToolSearch`, the rewrite of
  `<Dir>/Inputs/` paths to `${InputsDir}` (and no `Inputs` directive for a run without inputs), a recorded
  `player.run {Directory: <abs project>/Exports/X}` that replays as `${ProjectDir}/Exports/X`, the replay check from a
  detached worktree of `HEAD` before `Result` is written (with the cache, loader and `scenario` environment of
  Arch §12.2 step 3), `ProjectFiles` without the files the project's `.gitignore` ignores and hashed as a commit stores
  them (a CRLF `.lua` under the project's `* text=auto eol=lf` as LF, Arch D114), and attempt numbering under
  `Attempts/Attempt<n>/` (Arch D68, D69, D95–D97, D110); its pak-rerun part is WP 10.4's and its workflow-run part
  WP 12.1's.
- **Agent run `Phase4`** (§0): from an empty run directory the agent creates a project, authors a scene with
  `scene_batch` (a camera, a light and three meshes with two materials it created), saves it, and `project_validate`
  returns `Valid: true`; the saved scene loads in `scene_open`; its recorded scenario replays green from a fresh
  worktree.

**Verification.** `OnyxEditor serve --project $TMP/demo &`, then
`OnyxEditor call scene.create_entity '{"Name":"Cube","Components":{"MeshRenderer":{"Mesh":"Builtin/Meshes/Cube"}}}'`
and `OnyxEditor call scene.query '{}'`. `claude mcp get onyx` shows the `onyx` server, which resolves the
`${ONYX_EDITOR}` open item (Arch §18); otherwise the `PATH` fallback is documented in a known-issue file (`KI-4-1`).

## Phase 5 — GPU foundation

**Goal.** A validation-clean Vulkan device (windowed and headless), build-time SPIR-V, the GPU and golden test
infrastructure, window/input/main loop, the ImGui renderer backend, and player and editor shells.
**Inputs:** Core, Platform OS services, vendored GLFW/NVRHI/Vulkan-Headers/glslang/ImGui (Phase 2); the headless editor
(Phase 4).

| WP | Scope | Owned paths | Depends on | Parallel-safe with |
|---|---|---|---|---|
| 5.0 | **Frozen interfaces (lead).** `Window` (incl. the RHI glue, the opaque `VulkanGetInstanceProcAddr` alias that RHI reuses, the vetoable close and the `Platform = Auto` rule of Arch D80), `InputState` (+ the immediate `ApplyInjected` and `InputEvent`; the frame-stamped queue is Runtime's, Arch D86), window/input events, `Application` (complete: `ApplicationSpecification` with `VSync`; forward declarations of the asset manager, renderer, audio engine and Jolt runtime), public RHI headers (`GraphicsDevice` with the device-wide `GPUTimerPool` of Arch D60, `Swapchain`, `ShaderLibrary`, `PipelineCache`, `PipelineRegistry` with the `OX_REGISTER_PIPELINES` self-registration hook that the `ShaderBindings` test collects, readback, validation sink, binding conventions), `ShaderCompiler.h`, `O/Runtime/PlayerReport.h` (every Arch §15 field except the script-dependent `Tests` and `ScriptErrors`, which 8.0 adds), `O/Runtime/PlayerOptions.h` (complete: one field per Runtime.md §11.4 flag, and `ParsePlayerCommandLine`), GPU fixture and image-compare headers, ImGui renderer header. **Amendments (§0):** `EditorContext::GetGPU()` with `OE/Core/EditorGPUService.h` (lazy device, injected device, `GPU.State`) and the `editor.get_status` stub that reads it; `include(OnyxShaders)` and the `ox_add_shader_directory` calls in the target `CMakeLists.txt` files over a stub `cmake/OnyxShaders.cmake`; `include(OnyxMoltenVK)` and the `ox_copy_moltenvk` call in `ox_configure_executable` over a stub `cmake/OnyxMoltenVK.cmake` (Arch D100); the `PlayerReport` format of `schema.get` (its case carries `OX_TEST_PENDING("5.6")`) | `O/Platform/{Window,InputState}.h`, `O/Core/Events/**/*.h` (additions), `O/Runtime/{Application,PlayerReport,PlayerOptions}.h`, `O/RHI/*.h` (never `Internal/`, Arch D28), `OnyxShaderTools/**/*.h`, `T/Support/{GPU,Image,Golden}/**/*.h`, `OE/ImGui/**/*.h`, `OE/Core/EditorGPUService.h`, `cmake/OnyxShaders.cmake` (stub; transfer to 5.3), `cmake/OnyxMoltenVK.cmake` (stub; transfer to 5.2) | Phase 4 | — |
| 5.1 | **Window, input, main loop.** GLFW (X11 + Null; Wayland when built and `DISPLAY` is unset, Arch D80) with the key mapping onto Core's `KeyCode`, DPI, content scale and the pixel ratio (Arch D89), cursor modes, GLFW errors (`FEATURE_UNAVAILABLE` and `FEATURE_UNIMPLEMENTED` as warnings; no position or icon calls on Wayland), input edges and immediately applied injected events, `Application::Run` (windowed and headless) | `O/Platform/{Window,InputState,Glfw}*.cpp`, `O/Platform/Internal/Window/**`, `O/Core/Events/**/*.cpp`, `O/Runtime/Application*.cpp` (transfer to 6.5), `T/Unit/Platform/{Input,Window}/**` (GLFW Null, no Vulkan), `T/Unit/Runtime/Application*` | 5.0 | 5.2, 5.3, 5.4, 5.5 |
| 5.2 | **RHI and GPU fixture.** Loader (per-OS, portability), device (features incl. the RGBA16_UNORM floor, adapter selection, `--gpu`), swapchain protocol (RHI §3.3), validation sink (with the loader-notice table of Arch D81), readback, the device-wide timer pool, pipeline cache, the throwing-call wrappers (Arch D34), debug names and markers; the lavapipe GPU fixture with validation-as-failure and the negative meta-tests; the GPU tests of 5.1's window surface and 5.3's shaders (they merge first), including the `ShaderBindings` reflection test against the pipelines registered through `OX_REGISTER_PIPELINES` (RHI.md §15's subset rule); `ox_copy_moltenvk` (the pinned dylib and `MoltenVK_icd.json` beside every dev executable on macOS, Arch D100) | `O/RHI/**/*.cpp` except `ShaderLibrary*`, `O/RHI/Internal/**`, `T/Support/GPU/**/*.cpp`, `T/Unit/RHI/**`, `T/GPU/{RHI,Framework,Shaders}/**`, `cmake/OnyxMoltenVK.cmake` (transfer from 5.0) | 5.0 | 5.1, 5.3, 5.4, 5.5 |
| 5.3 | **Shader toolchain.** `OnyxShaderTools` (includer, virtual roots, depfiles, reflection and its compiler-side unit tests), `OnyxShaderCompiler`, `ox_add_shader_directory` with variants, `EXCLUDE`, sidecar configure dependencies and stale-output pruning (RHI.md §8.3), the `OnyxTestShaders` target, `ShaderLibrary`, shader includes; the `ShaderBindings` reflection test against `PipelineRegistry` is 5.2's | `OnyxShaderTools/**/*.cpp`, `Tools/OnyxShaderCompiler/**` (except `CMakeLists.txt`), `cmake/OnyxShaders.cmake` (transfer from 5.0), `O/RHI/ShaderLibrary*.cpp`, `OSh/{Include,Test}/**`, `T/Unit/Shaders/**` | 5.0 | 5.1, 5.2, 5.4, 5.5 |
| 5.4 | **Image compare and goldens.** `CompareImages` (Rendering §12 metric), diff heat maps, golden I/O, `ONYX_UPDATE_GOLDENS` workflow, suite manifest with `driverInfo`, triangle golden; skill `onyx-gpu-testing` | `T/Support/{Image,Golden}/**/*.cpp`, `T/Golden/{Framework,Triangle}/**`, `.claude/skills/onyx-gpu-testing/**` | 5.0 | 5.1, 5.2, 5.3, 5.5 |
| 5.5 | **ImGui renderer backend** on NVRHI (RHI §8: texture protocol, Y-up projection, clip clamping, sampler callbacks) + `imgui_impl_glfw` wiring | `OE/ImGui/**/*.cpp`, `OESh/ImGui/**`, `T/GPU/ImGui/**`, `T/Golden/ImGui/**` | 5.0 | 5.1, 5.2, 5.3, 5.4 |
| 5.6 | **Shells (integration).** `OnyxPlayer` shell (a plain executable on every OS, Arch D84; window, clear, present, `--headless --frames N --report`, `--width/--height`; `--project` is validated as an existing project directory or `.oxpak` and mounted only from 6.5, so the shell test's command line stays valid when discovery lands); `ParsePlayerCommandLine` for every §11.4 flag; `PlayerReport` (canonical writer and strict reader; `Performance` filled generically from the renderer's named pass timers, empty before Phase 6); editor GPU init (`EditorGPUService`), lazy headless device, `--gpu`; windowed `Application` loop tests | `OP/**` (except `CMakeLists.txt`), `OE/App/**`, `OE/Core/EditorGPUService*.cpp`, `O/Runtime/{PlayerReport,PlayerOptions}*.cpp` (transfer to 8.4), `T/Unit/Runtime/{PlayerReport,PlayerCommandLine}*` (`PlayerReport*` transfers to 8.4, `PlayerCommandLine*` to 10.2), `T/GPU/Application/**`, `T/System/Shell/**` | 5.1–5.5 | — |

**Merge order:** 5.0 → 5.1 → 5.3 → 5.2 → 5.4 → 5.5 → 5.6. **Cross-WP tests:** the windowed swapchain and surface
tests and the GPU shader tests live in 5.2 (5.1 and 5.3 merge first); windowed `Application` tests live in 5.6.

**Acceptance** (`ctest -L "gpu|golden"` on lavapipe with zero validation messages).
- Device and swapchain:
  - The device is created and destroyed windowed (GLFW Null) and headless.
  - Clear and buffer readback match exactly; timer queries return values.
  - Four users of the device-wide `GPUTimerPool` time scopes in the same frames with zero NVRHI messages, and an
    exhausted frame slice leaves scopes untimed and counted (Arch D60).
  - 150 swapchain frames with 2 live resizes on GLFW Null run validation-clean.
- Negative meta-tests:
  - An invalid `pNext`, a missing barrier and a write-after-write hazard (sync validation) each fail the fixture.
  - A missing validation layer (`VK_LOADER_LAYERS_DISABLE=*validation*`) fails the fixture.
  - A missing lavapipe returns 77.
  - Loader notices (Arch D81), on this box with RADV and the Mesa implicit layers installed: a clean probe under the
    CTest environment passes with the driver-filter and layer-filter notices logged at Info, and a seeded other loader
    warning still fails the fixture.
- Linux windowing (Arch D80): with `DISPLAY` set, `Window` selects X11 even when `XDG_SESSION_TYPE=wayland` and
  `WAYLAND_DISPLAY` are set; Platform's GLFW error callback, called with `GLFW_FEATURE_UNAVAILABLE` twice, logs one
  warning and no error.
- Goldens: the triangle golden, and the ImGui demo-window golden.
- ImGui backend: textures are created, sub-rect updated and destroyed correctly.
- Shader toolchain:
  - Binding reflection passes for every test shader.
  - Shader errors report virtual paths.
  - Touching an included `.glslh` rebuilds only the dependent SPIR-V (a CTest script inspects `ninja -n`); adding a
    sidecar variant produces its `.spv` without a manual reconfigure, and removing a shader removes its `.spv`.
- `OnyxPlayer --project $TMP/empty --headless --frames 10 --report $TMP/r.json` (a copy of `Tests/Data/Projects/Empty`)
  exits 0 with a valid `PlayerReport`; the same command keeps passing after WP 6.5 adds data discovery.
- Sanitizers (Arch D61, D98): `RunTests.py --preset linux-clang-asan --labels gpu` is clean with LeakSanitizer off
  (ASan and UBSan errors still fail) and `--labels unit,editor` with LeakSanitizer on; the asan and tsan presets build
  from clean with every build-time `OnyxShaderCompiler` run.
- `ShaderBindings` covers every module registered through `OX_REGISTER_PIPELINES`, so a later WP's shaders join the
  test without editing it (RHI.md §15).
- `OnyxEditor --headless --rpc-stdio --gpu cpu` reports `GPU.State: Lazy` in `editor.get_status` and creates no device
  before a rendering request (the adapter check is a Phase 6 acceptance item); `--gpu none` reports `Disabled` and
  creates no device.
- The first CI run of `gpu` (the `linux-clang` and `linux-asan` jobs) settles whether Ubuntu 24.04's validation layer
  offers `VK_EXT_layer_settings`: the jobs pass, or the orchestrator lands a CI amendment that installs the LunarG
  layers at a version the user approves at this gate (pinned in `Scripts/ToolVersions.json`), or the user accepts the
  failing jobs as a `NotVerified` known issue whose cause WP 12.3 fixes (Arch §18, D108).

**Verification.** `OnyxPlayer --validation` opens and resizes a window on X11/RADV with no validation messages.
`ONYX_GPU=discrete build/linux-clang-debug/bin/OnyxGPUTests` passes on the RX 9070 XT (outside CTest, which forces
lavapipe).

## Phase 6 — Renderer core

**Goal.** Correct PBR forward+ rendering of glTF content with IBL, HDR and tonemapping, screen text and UI, and debug
lines. The player renders scenes, and the headless editor takes screenshots.
**Inputs:** RHI, shader toolchain, GPU and golden infrastructure (Phase 5); cooked assets and scenes (Phase 3); the
command layer (Phase 4; no `viewport.*` command exists before 6.5, Arch D43).

| WP | Scope | Owned paths | Depends on | Parallel-safe with |
|---|---|---|---|---|
| 6.0 | **Frozen interfaces (lead).** `RenderScene`, `RenderView`, `SceneRenderer`, `RenderSettings`, `IOverlayPass`, `DebugRenderer`, stats; the complete binding-layout tables (Arch §13.3), with 1×1 placeholders for set-2 resources that later WPs fill; shader include skeletons with neutral `IBL`, `Shadows` and `AmbientOcclusion` stubs; `RenderSceneBuilder.h`, `GameBootstrap.h` (`GameData {Assets, Project, StartScene}` and `PrepareGameData(const PlayerOptions&, VirtualFileSystem&)`; 10.0 adds `User` and `UserConfigDirectory`); UI element data; a working **frame skeleton** (`Renderer` and `SceneRenderer::Render` run Renderer.md §5's pass list over frozen pass classes whose stubs record nothing, so 6.1–6.4 run their numeric GPU tests in their own WPs); the binding-layout probes (one test shader per shared set include, `Scene.glslh`, `Material.glslh` and `Lighting.glslh`, statically using every binding, compared for equality with the layout tables, RHI.md §15); skill `onyx-render-feature`. **Amendments:** `RegisterViewportCommands` and `RegisterRendererCommands` (empty) in `CommandDomains.cpp`; the `Renderer` field of `editor.get_stats` (its case carries `OX_TEST_PENDING("6.5")`) | `O/Renderer/**/*.h`, `O/Renderer/{SceneRenderer,Renderer}*.cpp` (skeleton; transfer to 6.5), `OSh/Include/**`, `OSh/Test/BindingProbes/**`, `T/GPU/Shaders/BindingProbes*`, `O/Runtime/{RenderSceneBuilder,GameBootstrap}.h`, `.claude/skills/onyx-render-feature/**` | Phase 5 | — |
| 6.1 | **GPU assets and materials.** Meshes, textures with mips, per-material binding sets and constants (per-slot UV transform, texCoord, sampler), sampler cache, upload list, reload handling | `O/Renderer/{Assets,Materials}/**/*.cpp`, `O/Renderer/Internal/{Assets,Materials}/**`, `OSh/Material/**`, `T/{Unit,GPU}/Renderer/{Assets,Materials}/**` | 6.0 | 6.2, 6.3, 6.4 |
| 6.2 | **Forward+.** Culling, sort keys, instancing, `ObjectData` (incl. tint), clusters, depth prepass, depth resolve, opaque lit (Lit and Unlit, Opaque/Mask/Blend variants, alpha-to-coverage, specular AA), sky and background, transparent, MSAA color resolve | `O/Renderer/{Submission,Passes/{LightClusters,DepthPrepass,DepthResolve,OpaqueLit,Sky,Transparent,ColorResolve}}*` (new files only; 6.0's headers are frozen), `O/Renderer/Internal/Lighting/**`, `OSh/{Scene,Lighting,Clusters}/**`, `T/{Unit,GPU,Golden}/Renderer/Lighting/**` | 6.0 | 6.1, 6.3, 6.4 |
| 6.3 | **IBL.** Source cube, GGX prefilter (filtered importance sampling), irradiance cube, DFG LUT, constant-ambient path, rotation, FP16 clamp | `O/Renderer/Environment/**` except 6.0's headers, `O/Renderer/Internal/Environment/**`, `OSh/Environment/**`, `OSh/Include/IBL.glslh` (transfer), `T/{Unit,GPU,Golden}/Renderer/Environment/**` | 6.0 | 6.1, 6.2, 6.4 |
| 6.4 | **Post, text, UI, debug lines.** Manual exposure, PBR Neutral/AgX/None, exact OETF and TPDF dither, SDF glyph atlas (stb_truetype, shelf packer), UI batcher and layout, `DebugRenderer` AA lines with x-ray | `O/Renderer/{Passes/{Tonemap,ScreenUI,DebugLines},Text,UI,DebugRenderer}*` (new files only), `O/Renderer/Internal/{Post,Text,UI,Debug}/**`, `OSh/{Post,UI,Debug}/**`, `T/{Unit,GPU,Golden}/Renderer/{Post,Text,UI,Debug}/**` | 6.0 | 6.1, 6.2, 6.3 |
| 6.5 | **Integration.** `SceneRenderer` frame orchestration completed on 6.0's skeleton and the device-wide `Renderer`, `RenderSceneBuilder` (edit scenes, UI layout), `GameBootstrap` (data discovery, VFS mounts), the asset manager and renderer in `Application`, player renders its start scene with `--screenshot`, headless `viewport.screenshot` (Editor source with `Overlays {Grid}` only, Arch D85, through the editor's `GridOverlayPass`, which 6.5 writes and 11.2 receives) `/set_camera/get_camera/focus`, `renderer.get_stats`; enables 6.1–6.4's golden tests (`OX_TEST_PENDING("6.5")`, §0) and generates and reviews their images; the scene goldens use a dedicated static project, so later phases never change them | `O/Renderer/{SceneRenderer,Renderer}*.cpp` (transfer from 6.0; to 7.4), `O/Runtime/{RenderSceneBuilder,GameBootstrap}*.cpp`, `O/Runtime/Internal/RenderSceneBuilder/**`, `O/Runtime/Application*.cpp` (transfer from 5.1; to 8.4), `OP/**` (transfer; except `CMakeLists.txt`), `OE/Viewport/Headless*` and `OE/Commands/ViewportCommands.cpp` (both to 8.4, then 11.2), `OE/Overlays/Grid*` and `OESh/Overlays/Grid*` (to 11.2), `OE/Commands/RendererCommands.cpp`, the pending golden tests of 6.1–6.4 (transfer), `T/Unit/Runtime/{RenderSceneBuilder,GameBootstrap}*`, `T/GPU/Commands/{Viewport,Renderer}/**` except `Renderer/DebugView*` (7.4), `T/Data/Projects/PlayerStatic/**`, `T/Golden/Scenes/**`, `T/Scenarios/Rendering/**` | 6.1–6.4 | — |

**Merge order:** 6.0 → 6.1 → 6.2 → 6.3 → 6.4 → 6.5 (6.3's white furnace reads through 6.2's lit pass). **Cross-WP
tests:** every golden of 6.1–6.4 (images need the whole pass chain, tonemapping included) carries
`OX_TEST_PENDING("6.5")`; numeric GPU tests run in their own WP on 6.0's skeleton.

**Acceptance** (lavapipe, zero validation messages).
- Goldens:
  - Roughness × metallic sphere grid, NormalTangentMirrorTest, AlphaBlendModeTest, TextureTransformTest,
    EmissiveStrengthTest (the Khronos sample models of `Vendor/GltfSampleAssets`, Arch §0).
  - IBL plus sky for both built-in HDRIs; constant ambient with a null map; background color with the skybox hidden.
  - Each tonemapper; MSAA edges; transparency order; tinted instances sharing one material.
  - SDF text at three sizes with outline; UI anchors and pivots; debug lines with x-ray.
- Numeric tests:
  - White furnace within ±2 %, and the DFG LUT within 1e-3 of a CPU reference.
  - Exact cube-face round trip; constant-environment irradiance within 0.5 %; cluster masks equal a CPU reference.
- Binding reflection passes for every scene shader, and each set probe equals its layout table (RHI.md §15).
- Player: in a copy of the static project `Tests/Data/Projects/PlayerStatic` after `asset.refresh`,
  `OnyxPlayer --project $TMP/ps --headless --gpu cpu --frames 3 --screenshot 3:$TMP/s.png` matches its golden
  (`Scenes/PlayerStatic`).
- `Tests/Scenarios/Rendering/Screenshot.jsonl` passes (Game and Editor sources, the Editor grid on and off, three
  sizes, inline image); after its first `viewport.screenshot` under `--gpu cpu`, `editor.get_status` reports the
  llvmpipe adapter (`GPU.State: Ready`).
- `renderer.get_stats` reports per-pass timers; four `SceneRenderer`s render on one device in one frame with zero NVRHI
  messages (Arch D60).

**Verification.** `OnyxPlayer --project $TMP/ps` shows the lit static scene on RADV;
`OnyxEditor call viewport.screenshot '{"Source":"Game"}'` writes a PNG.

## Phase 7 — Renderer quality

**Goal.** Soft, stable shadows, GTAO, bloom, auto exposure, quality presets gated by device caps, debug views, and
measured performance. **Inputs:** the renderer core (Phase 6).

| WP | Scope | Owned paths | Depends on | Parallel-safe with |
|---|---|---|---|---|
| 7.0 | **Frozen interfaces (lead).** Shadow, GTAO, bloom and exposure pass interfaces; preset table and caps gating in `RenderSettings`; debug-view enum; shadow-atlas allocator. **Amendment:** the four passes join the frame skeleton in `SceneRenderer.cpp` as neutral stubs (no shadow, AO 1, no bloom, manual exposure), so 7.1–7.3 run their numeric GPU tests in their own WPs | `O/Renderer/{Shadows,AmbientOcclusion}/**/*.h`, `O/Renderer/Passes/{Bloom,AutoExposure}.h`, `O/Renderer/{RenderSettings,DebugViews}.h` | Phase 6 | — |
| 7.1 | **Shadows.** Stable PSSM cascades (sphere fit, texel snapping, caster-fitted near plane), cascade blend band, spot atlas, gather-based tent PCF, slope + normal bias; the numeric shadow tests of Renderer.md §10 (acne, peter-panning, penumbra widths) | `O/Renderer/Shadows/**/*.cpp`, `O/Renderer/Internal/Shadows/**`, `OSh/Shadow/**`, `OSh/Include/Shadows.glslh` (transfer), `T/{Unit,GPU,Golden}/Renderer/Shadows/**` | 7.0 | 7.2, 7.3 |
| 7.2 | **GTAO** (XeGTAO algorithm, fixed noise, 2 denoise passes, indirect light only); the numeric AO tests of Renderer.md §11 (flat surfaces, analytic references, AO off) | `O/Renderer/AmbientOcclusion/**/*.cpp`, `O/Renderer/Internal/AmbientOcclusion/**`, `OSh/AmbientOcclusion/**`, `OSh/Include/AmbientOcclusion.glslh` (transfer), `T/{Unit,GPU,Golden}/Renderer/AmbientOcclusion/**` | 7.0 | 7.1, 7.3 |
| 7.3 | **Bloom and auto exposure** (CoD:AW chain; 256-bin histogram, 10–90 % average, adaptation) | `O/Renderer/Passes/{Bloom,AutoExposure}*.cpp`, `O/Renderer/Internal/{Bloom,Exposure}/**`, `OSh/Post/{Bloom,Exposure}*`, `T/{Unit,GPU,Golden}/Renderer/{Bloom,Exposure}/**` (incl. the `ExposureMath` unit tests) | 7.0 | 7.1, 7.2 |
| 7.4 | **Integration.** Pass wiring, presets with MSAA/anisotropy clamping, debug views and `renderer.set_debug_view`, perf project (the Renderer.md §15 scene) and report, `docs/Performance.md`; enables 7.1–7.3's golden tests (`OX_TEST_PENDING("7.4")`) and generates their images | `O/Renderer/{SceneRenderer,Renderer,RenderSettings,DebugViews}*.cpp` (transfer), `O/Renderer/Internal/Quality/**`, `OSh/Debug/DebugView*`, `OE/Commands/RendererCommands.cpp` (transfer), the pending golden tests of 7.1–7.3 (transfer), `T/Unit/Renderer/{Quality,RenderSettings}*`, `T/GPU/Commands/Renderer/DebugView*`, `T/Perf/{Project,Renderer}/**` (each other `T/Perf/<Module>/**`, helper and `Tests.cmake` included, belongs to the measuring module's WP: Physics 8.2, Audio 8.3, Script 9.1), `T/Golden/Quality/**`, `docs/Performance.md` (created here; later rows are the orchestrator's, §0) | 7.1–7.3 | — |

**Merge order:** 7.0 → 7.1 → 7.2 → 7.3 → 7.4. **Cross-WP tests:** every golden of 7.1–7.3 carries
`OX_TEST_PENDING("7.4")` (pass wiring and presets are 7.4's); numeric tests run on 7.0's stubs.

**Acceptance.**
- Goldens:
  - Cascade boundaries and blend band, spot shadows, and the 3×3/5×5/7×7 PCF kernels.
  - GTAO on and off; bloom; AgX.
  - Every preset including `Low` (1x MSAA path) and `Test`, and every debug view.
- Unit tests:
  - Cascade bounds are invariant under camera rotation (texel snapping).
  - MSAA and anisotropy requests clamp to the device caps: the result is the highest sample count the device's masks
    report at or below the request, and the anisotropy is at most `maxSamplerAnisotropy` (exact values only with fake
    caps in unit tests; lavapipe's counts differ between Mesa releases); `PrewarmAll` skips and counts pipeline keys
    whose sample count the device lacks.
- Numeric shadow tests (`gpu`, Renderer.md §10, read from the HDR target as the ratio of a shadowed to an unshadowed
  render):
  - No acne: an uncovered receiver lit at normal and at 80° incidence has no pixel with a shadow term below 0.999, in
    every cascade, in every blend band and in a spot tile.
  - No peter-panning: the shadow of a box resting on the receiver starts within one shadow texel of the contact line.
  - Soft edges: the 10–90 % penumbra width across a straight caster edge is 1.66, 2.76 and 3.87 shadow texels for the
    3×3, 5×5 and 7×7 tent kernels, each within ±0.5 texel, and strictly increasing.
- Numeric GTAO tests (`gpu`, Renderer.md §11, read as the ratio of an AO-on to an AO-off render lit only by a constant
  environment):
  - A flat plane facing the camera and one tilted 60° have visibility ≥ 0.98 everywhere, in perspective and
    orthographic views.
  - A 90° corner and a box on a plane match a CPU brute-force cosine-weighted visibility of the analytic geometry
    (same radius, falloff and power) with a mean absolute error ≤ 0.06 and a 95th percentile ≤ 0.12, outside 2 px of
    depth discontinuities.
  - With `AmbientOcclusion` off the term is exactly 1.
- Auto exposure: after a +4 EV step it is within 2 % of its target in ≤ 120 frames at 1/60 s; a −4 EV step follows the
  analytic adaptation curve (1/s) within 2 % (darkening is slower by design, Rendering §7).
- The lavapipe golden suite runs in under 5 minutes.
- Performance on the dev box (RX 9070 XT, 1080p, `High`): `OnyxPlayer --project $TMP/perf --gpu discrete --frames 600
  --report $TMP/perf.json` meets the Rendering §13 budget. That budget is shadows 1.5, prepass 0.5, GTAO 0.6, lit 3.0
  and post 0.7 ms, so median GPU frame ≤ 6.3 ms; the result is recorded in `docs/Performance.md`.

**Verification.** The player shows a glTF model under the Outdoor HDRI with soft shadows, AO and bloom; the presets are
switched via `Project.oxproj` and compared.

## Phase 8 — Simulation runtime: play mode, physics, audio

**Goal.** The deterministic `SceneRuntime` with Jolt and miniaudio; play, pause, step and stop on a scene copy;
frame-stamped input; `StateHash` parity between headless editor and player.
**Inputs:** scenes and serialization (Phase 3), commands (Phase 4), main loop and input (Phase 5), renderer for
screenshot frames (Phase 6).

| WP | Scope | Owned paths | Depends on | Parallel-safe with |
|---|---|---|---|---|
| 8.0 | **Frozen interfaces (lead).** `SceneRuntime`, specification (incl. `RunTests`, Arch D90), `FixedStepper`, `Session`, `StateHash`, runtime services, `Systems/*` bridges (`PhysicsSystem` with the observer hooks and `CollectPresentationPoses`, `AudioSystem` without script interfaces, and a `ScriptSystem.h` that does nothing without a `ScriptEngine`; Arch D86), `ScriptHost` with the plain data Runtime stores (`ScriptError`, `TestReport` with `Checks`, `ScriptSessionData`, the per-receiver `ScriptContactEvent` and time types; implemented without scripts until Phase 9), `PhysicsWorld`, `AudioEngine`/`AudioWorld`, `InputScript`, editor `PlaySession`; empty registration functions for `play.*`, `input.inject`, `physics.get_body`, `audio.get_state`. **Amendments:** `PlayerReport.h` gains `Tests` and `ScriptErrors` with the `ScriptHost.h` types (an additive field, no format bump); the `InputScript` format of `schema.get` (its case carries `OX_TEST_PENDING("8.1")`) | `O/Runtime/{SceneRuntime,FixedStepper,Session,StateHash,RuntimeServices,InputScript}.h`, `O/Runtime/Systems/*.h`, `O/Script/ScriptHost.h`, `O/Physics/*.h`, `O/Audio/*.h` except `AudioClipProbe.h` (3.0), `OE/PlayMode/**/*.h` | Phase 7 | — |
| 8.1 | **Runtime core.** Creation from JSON, frame order (Arch §5) with debug-draw expiry and `Log::SetFrame` at step 1 (Arch D51, D57), flush points incl. `ReplaceComponent`, stepper, interpolation, `Session`, RNGs, `StateHash`, scene switching, quit, `InputPlayback` (the one pending-input queue: Tap expansion, the attach rule of Arch D52, carry-over across switches; Arch D86), the `EntityContactEvent` → `ScriptContactEvent` copy in Physics order | `O/Runtime/{SceneRuntime,FixedStepper,Session,StateHash,InputScript}*.cpp`, `O/Runtime/Internal/SceneRuntime/**`, `T/Unit/Runtime/{SceneRuntime,FixedStepper,Session,StateHash,InputScript,InputPlayback,DebugDraw,RuntimeDeterminism,ComponentLaw}*` | 8.0 | 8.2, 8.3 |
| 8.2 | **Physics.** Jolt init/shutdown (Sim §1.2), layers, bodies, compounds from child colliders, sensors, scale baking, pre/post sync, sorted contacts with End-before-destroy and dormant pairs, queries, debug-draw feed | `O/Physics/**/*.cpp`, `O/Physics/Internal/**`, `O/Runtime/Systems/PhysicsSystem*.cpp`, `T/Unit/Physics/**` (the bridge's tests included, Arch §16.1), `T/Support/Physics/**`, `T/Perf/Physics/**` | 8.0 | 8.1, 8.3 |
| 8.3 | **Audio.** Engine (device, null fallback, offline deterministic mode), VFS bridge, sources, listener, audio clock driven by the imported clip length (Arch D59), one-shot pool, streaming | `O/Audio/**/*.cpp` except `AudioClipProbe.cpp` (3.2), `O/Audio/Internal/**`, `O/Runtime/Systems/AudioSystem*.cpp`, `Vendor/Integration/MiniaudioImpl.c` (transfer), `T/Unit/Audio/**` except `AudioClipProbe*` (3.2), `T/Support/Audio/**`, `T/Perf/Audio/**` | 8.0 | 8.1, 8.2 |
| 8.4 | **Play mode and player loop (integration).** Editor play session (Edit → Play JSON copy, Simulate, Pause, Step, Stop; the session viewport size, Arch D50; `play.start {RunTests}` and the `Tests` counts of `play.step`, Arch D90, D102), `play.*`, `input.inject`, `physics.get_body`, `audio.get_state`; the `Colliders` and `PhysicsBodies` overlays of `viewport.screenshot` (Arch D85: `OE/Viewport/ColliderLines`, a `DebugDrawList` built from `CollectColliderLeaves` and `PhysicsWorld::DrawDebug`, which 11.2 reuses); Runtime's `ScriptPhysics` and `ScriptAudio` adapters over `PhysicsSystem` and `AudioSystem` (the one deg/s ↔ rad/s conversion, Arch D56; the teardown guard of Runtime.md §3.6); the audio engine and Jolt runtime in `Application`; player runtime loop, verification flags (incl. `--tests`) and report; parity scenarios and `Tests/Scenarios/Play/UpdateExpectations.jsonl` (a `Fixture` directive naming `Fixtures/UpdateExpectations/`, the `Environment` directive and exactly one recorded `play.step` `StateHash`) with the test `Scenario: --update-expectations rewrites the seeded hash` in `Tests/Scenarios/Play/Tests.cmake`, which proves `OnyxEditor run --update-expectations` end to end; the Phase 8 agent-run prompt and its import inputs; skill `onyx-debug` | `OE/PlayMode/**/*.cpp`, `OE/Commands/{Play,Input,Physics,Audio}Commands.cpp`, `OE/Viewport/{Headless,ColliderLines}*` and `OE/Commands/ViewportCommands.cpp` (transfer from 6.5; to 11.2), `OP/**` (transfer; except `CMakeLists.txt`), `O/Runtime/Application*.cpp` (transfer from 6.5), `O/Runtime/{GameBootstrap,RenderSceneBuilder}*.cpp` (transfer: runtime scenes, presentation poses), `O/Runtime/{PlayerReport,PlayerOptions}*.cpp` (transfer from 5.6; `PlayerReport*` to 10.2), `O/Runtime/Internal/ScriptServices/**`, `T/Editor/Commands/{Play,Input,Physics,Audio}/**`, `T/GPU/Commands/Viewport/Colliders*`, `T/Unit/Runtime/{ScriptServices,PlayerReport}*` (`PlayerReport*` by transfer from 5.6; to 10.2), `T/Scenarios/Play/**`, `T/System/Parity/**`, `T/AgentRuns/Phase8/{Prompt.md,Inputs/**}`, `.claude/skills/onyx-debug/**` | 8.1–8.3 | — |

**Merge order:** 8.0 → 8.2 → 8.3 → 8.1 → 8.4 (8.1's frame-order, flush and determinism tests drive the physics and
audio bridges). **Cross-WP tests:** none known; tests needing the editor play session live in 8.4.

**Acceptance.**
- Physics:
  - A drop test matches the analytic fall within tolerance.
  - A three-child L-shaped compound has the expected mass properties and collides as one body.
  - A trigger reports Begin/End while a sleeping body rests inside it, sleeping never ends a collision, and the layer
    matrix filters contacts.
  - Raycast hit points and normals are correct; equal-distance hits break ties by owner UUID.
  - Through Runtime's `ScriptPhysics` adapter (C++; the Lua-level checks are Phase 9's): `SetAngularVelocity(0, 90, 0)`
    (deg/s, zero damping) turns a body 90° about +Y in 1 s; a force on a Static or Kinematic body returns
    `InvalidArgument` naming the body type, and a call on an inactive entity is ignored (Arch D56).
  - A 200-body scene gives equal `StateHash` with 0 and 11 workers.
  - Destroying an entity mid-contact delivers End to the partner while the entity is still valid.
  - A non-uniformly scaled sphere warns once; a dynamic non-convex mesh collider warns and becomes convex.
- Audio:
  - The offline PCM hash is identical in two runs; a source at +X has a left/right energy ratio > 10.
  - A looping stream plays; the null-backend fallback works; `IsPlaying` is deterministic.
- Runtime:
  - The frame-order trace equals Arch §5; flush semantics hold.
  - `Session`, the RNG states and the frame counter survive a scene switch.
  - Interpolation never changes `StateHash`; Simulate mode runs.
  - A debug line drawn with duration 1 s is still listed 59 frames later and gone after 61 (Arch D57).
  - `PlaySession: stop restores the edit scene byte-identically and leaves revision, undo history and Dirty unchanged`,
    after script, physics and agent changes during play.
- Determinism:
  - The same seed and input give the same hash twice, and `play.step(100)` equals 100 × `play.step(1)`.
  - Headless editor and `OnyxPlayer --project <copy> --headless --input F.oxinput` give the same hash every frame.
  - A `Tap` makes `WasKeyPressed` true on exactly one frame; a second `InputFile` while events are pending is
    `Conflict` (Arch D52); `play.start {ViewportWidth, ViewportHeight}` is what `ScriptHost::GetViewportSize()` and
    `play.step` screenshots report (Arch D50; Lua's `Application.GetViewportSize` is checked in Phase 9).
- Expectations (Arch D73, D94): `Scenario: --update-expectations rewrites the seeded hash` copies
  `Tests/Scenarios/Play/UpdateExpectations.jsonl` and its fixture into `TestOutput/`, seeds its one recorded
  `play.step` hash wrong and runs `OnyxEditor run --update-expectations` on the copy: exit 1, and the diff is exactly
  that value plus the `Environment` directive (unchanged where the copy's directive already equals this build's); a
  rerun without the flag exits 0. With one recorded hash the criterion holds in every environment, CI included.
- `viewport.screenshot {Source: "Editor"}` draws collider outlines and physics bodies only when `Overlays.Colliders`
  and `Overlays.PhysicsBodies` request them, at the placement `CollectColliderLeaves` gives (Arch D85).
- **Agent run `Phase8`** (§0): the agent imports the run's inputs, an Onyx-authored CC0 `Crate.gltf` with its `.bin`
  and PNG texture and a small `Sky.hdr` (absolute paths through `{{InputsDir}}`), instantiates the model with a
  `Translation` and sets the scene's `Environment.EnvironmentMap` to the imported HDR; it then builds a stack of five
  dynamic boxes on a static floor, starts play with a seed and a 640×360 viewport, steps with an injected key and a
  mouse move, takes an inline screenshot, reads `physics_get_body` until every box sleeps, and reproduces the same
  `StateHash` after `play_stop` and a second identical run. Criteria: `asset_import` returns the model's mesh,
  material and texture sub-assets; the model root exists with its node children; the screenshot is non-empty; the
  recorded scenario, its import sources rewritten to `${InputsDir}` (Arch D95), replays green from a fresh worktree.
- `RunTests.py --preset linux-clang-tsan --labels unit,editor` is clean.

**Verification.** A test project with stacked boxes falls and settles in the player window on RADV. `OnyxEditor call
play.start '{"Seed":7,"Paused":true}'` then `play.step '{"Frames":120}'` returns the same `StateHash` twice.

## Phase 9 — Lua scripting

**Goal.** The complete sandboxed Lua API, with isolation, hot reload, the Test API, generated `api.json` and LuaLS
stubs, script commands, and the scripted Feature Test at 100 % Lua coverage.
**Inputs:** runtime, physics and audio services behind `ScriptHost` (Phase 8); component reflection (Phase 3).

| WP | Scope | Owned paths | Depends on | Parallel-safe with |
|---|---|---|---|---|
| 9.0 | **Frozen interfaces (lead).** `ScriptEngine`, `ScriptRuntime`, script class/instance types, Test runner; where the `ScriptEngine` lives (Arch D55); a **working** `ScriptAPIBuilder`, registry, argument conversions and `ScriptCoverage` (naming assertions, the coverage kinds of Arch D53 with the per-case marks behind `AssertedBindings`, Arch D78, the dumps with their `Asserted` maps, Arch D101, yielding bindings) so 9.2 and 9.3 bind and test coverage in parallel; `ScriptRuntimeSpecification::RunTests` (Arch D90); binding registration list with per-area stubs; a fake `ScriptHost` with a bare test state for binding tests; skill `onyx-add-script-api`. As the builder's implementer it owns exactly the shared private headers below, never the other `Internal/` files (Arch D28). **Amendments:** `EditorProject::GetScripts()` (`ScriptEngine*`, null until 9.4 constructs it) in `OE/Core/EditorContext.h`; `PlayerApplication`'s `ScriptEngine` member in `OnyxPlayer/Source/OnyxPlayer/PlayerApplication.h`; `RegisterScriptCommands` and the `ScriptingAPI` docs-topic registration (empty); the stub post-build docs-export step in `OnyxEditor/CMakeLists.txt` | `O/Script/*.h` except `ScriptHost.h` (8.0) and `ScriptLimits.h` (3.0), `O/Script/Internal/{ScriptAPIBuilder,ScriptValue,ScriptContext,ScriptSol}*`, `O/Script/{ScriptAPIRegistry,ScriptAPIBuilder,ScriptValue,ScriptCoverage}*.cpp`, `O/Script/Bindings/BindAll.cpp`, `T/Support/ScriptTestHost*`, `.claude/skills/onyx-add-script-api/**` | Phase 8 | — |
| 9.1 | **VM and sandbox.** Lua as C++, `OnyxLuaUser.h` (constant seed and sort pivot, Arch D63; vendored by 2.1, verified here), allocator limit, count hook, per-script environments, `math.random` on the session RNG, `Properties` via the metadata state, instances, lifecycle dispatch, fault isolation, hot reload, script system (with the scripted `SceneRuntime` cases: spawns, destroy order with `OnDestroy`, teardown ignoring structural requests), the count-hook and dispatch measurements | `O/Script/{ScriptEngine,ScriptRuntime,Sandbox,ScriptLimits,ScriptClass,HotReload,ScriptErrors}*.cpp` (`ScriptLimits*` by transfer from 3.4), `O/Script/Internal/{ScriptClass,ScriptInstance,Sandbox}*`, `O/Runtime/Systems/ScriptSystem*.cpp`, `Vendor/Integration/OnyxLuaUser.h` (transfer), `T/Unit/Script/Vm/**` (incl. the `ScriptSystem:` cases), `T/Unit/Script/ScriptLimits*` (transfer from 3.4), `T/Perf/Script/**`, `T/Data/Script/**` | 9.0 | 9.2, 9.3, 9.4 |
| 9.2 | **Bindings A.** Math types, `Color`, `Entity` (tags, active state), component proxies from `TypeInfo`, `Transform` methods, `Scene`, `Input`, `Time`, `Random`, `Session`, `Log`, `Application`, `Debug` | `O/Script/Bindings/{Math,Color,Entity,Components,Transform,Scene,Input,Time,Random,Session,Log,Application,Debug}*.cpp`, `T/Unit/Script/BindingsA/**` | 9.0 | 9.1, 9.3, 9.4 |
| 9.3 | **Bindings B.** `Physics`, `RigidBody`, `Camera`, `AudioSource`, `Audio`, `Script` instance access, collision/trigger dispatch (per-receiver `ScriptContactEvent`s in Physics order), `Test` (Case, WaitFrames via sol2 yielding, Assert, Equal, Near, Fail, GetSummary; the `Checks` count and the "no checks" failure, Arch D78; registration only when the session runs tests, Arch D90; failing checks as catchable errors and re-registration of finished names, Arch D91) | `O/Script/Bindings/{Physics,RigidBody,Camera,Audio,Script,Test}*.cpp`, `O/Script/TestRunner*.cpp`, `O/Script/Internal/TestRunner*`, `T/Unit/Script/BindingsB/**` | 9.0 | 9.1, 9.2, 9.4 |
| 9.4 | **Editor hosting, API export and script commands.** Editor script hosting (Arch D55, D103): the `ScriptEngine` constructed at project open and passed through `PlaySession`'s `RuntimeServices`, `ValidationContext` and `SceneReadContext::ResolveScriptFieldType`; `.onyx/Types/onyx.d.lua` at project open, and `.luarc.json` when absent (tooling, not an agent file, Arch §12.2). `api.json`, `onyx.d.lua` (with the stub-grammar test and a reviewed golden excerpt), Markdown; `script.*`; the `ScriptingAPI` docs topic; `project.validate`'s script rules (V8, the script-field parts of V5 and V6, V4's script-field typing); `InspectScript` diagnostics from `project.write_file` and `asset.refresh` (Arch D64) | `O/Script/APIExport*.cpp`, `OE/Commands/ScriptCommands.cpp`, `OE/Commands/{Project,Asset}Commands.cpp` and `T/Editor/Commands/{Project,Asset}/**` (transfer from 4.4 and 4.5), `OE/Project/**` (transfer from 4.4), `OE/Core/EditorContext*.cpp` (transfer from 4.1), `OE/PlayMode/**/*.cpp` (transfer from 8.4), `OE/Docs/ScriptingAPI*`, `OT/Export/ProjectValidator*.cpp` (transfer from 4.4; to 10.1), `T/Unit/Script/API/**`, `T/Editor/Commands/Script/**`, `T/Editor/ScriptHosting/**` | 9.0 | 9.1, 9.2, 9.3 |
| 9.5 | **Player hosting and Feature Test scripts (integration).** Constructs the `ScriptEngine` per game (player, before the start scene) and passes it through `RuntimeServices` (Arch D55); `--tests` reaches the runtime (Arch D90). One script per API area with `Test.Case`s (`Assets/Tests/<Area>Tests.lua`, each binding call followed by a check of its effect, Arch D78), the runner with its `Runner:` cases (Arch §16.4, D92), the scene wiring, the editor-only error-path session (`Log.Error` inside a passing case, hot reload), whose `TestCaseRecord` says `MainRun: false` while the main runs' say `true` (Testing.md §3); the three Lua kinds in `CheckCoverage.py` and the `AssertedBindings` report (gated from Phase 10); the Phase 9 agent-run prompt | `OP/**` (transfer from 8.4; except `CMakeLists.txt`), `O/Runtime/{Application,GameBootstrap}*.cpp` (transfer from 8.4), `T/FeatureTest/**` (transfer), `T/System/Feature/**`, `T/Golden/Images/System/Feature/**`, `Scripts/CheckCoverage.py` (transfer), `T/AgentRuns/Phase9/Prompt.md` | 9.1–9.4 | — |

**Merge order:** 9.0 → 9.1 → 9.2 → 9.3 → 9.4 → 9.5. **Cross-WP tests:** 9.1's `Lifecycle: trace matches Arch section 5`
needs 9.2's and 9.3's bindings and carries `OX_TEST_PENDING("9.3")`.

**Acceptance.**
- Sandbox suite:
  - `io`, `os`, `debug`, `package`, `load`, `require`, `string.dump`, `collectgarbage` and `math.randomseed` are
    absent, and binary chunks are rejected.
  - The string metatable and the engine tables are read-only.
- Limits: a runaway loop, a pcall-swallowing loop, an infinite coroutine and a memory bomb are each stopped, and the
  state stays usable.
- A faulted instance is isolated while the others keep running.
- Hot reload keeps fields, and a failed reload keeps the old class.
- `pairs()` order over string keys is identical in two processes, and `math.random` follows the session RNG.
- Lua-level physics and viewport rules (from Phase 8's C++ checks): `RigidBody:AddForce` on a Static or Kinematic body
  raises a Lua error naming the body type, a call on an inactive entity is ignored, `SetAngularVelocity` takes deg/s,
  and `Application.GetViewportSize()` returns `play.start`'s `ViewportWidth` and `ViewportHeight`.
- A `Test.Case` that returns without a passing check fails with "no checks"; `TestCaseResult.Checks` counts passing
  checks (Arch D78). A failing check caught by `pcall` does not fail its case; re-registering a finished case's name
  is ignored with one Info line; without `RunTests` (`play.start {RunTests: false}`, a player without `--tests`)
  `Test.Case` registers nothing and `Test.GetSummary()` returns zeros (Arch D90, D91).
- Feature Test:
  - It passes through editor `play.step` and `OnyxPlayer --project <copy> --tests` with 0 errors; the runner's
    `Runner:` cases make the scene switches and the quit (Arch D92); the editor-only error-path session covers
    `Log.Error` and hot reload (`OnReload`) with exactly its one expected error.
  - Lua coverage is 100 % for the three Lua kinds (Arch D53): functions, methods, constructors, operators, field
    get/set, constants and callbacks; every component field written and read; every component added, removed,
    tested and accessed through `Entity`. `AssertedBindings` is reported (its gate starts in Phase 10).
  - The editor run's `audio.get_state.Listener.Entity` names the scene's first active `AudioListener`.
  - The editor and player `StateHash` are equal.
- Generated stubs and diagnostics:
  - `onyx.d.lua` parses with the embedded Lua and declares every binding; every `---@` line parses against the
    annotation subset Onyx emits (`meta class field param return overload operator alias enum`), every referenced type
    is declared, and a reviewed golden excerpt (`Vec3`, `Entity`, `Physics.Raycast`) matches byte for byte.
  - `script.check` and `project.write_file` report `{Line, Message}` diagnostics.
- The script engine is wired into every host: `RuntimeServices.Scripts` and `ValidationContext.Scripts` are non-null in
  the editor (WP 9.4), `RuntimeServices.Scripts` in the player (WP 9.5), and edit-mode prefab instantiation remaps
  script `Entity` fields; `ExportContext` (Phase 10) takes the same engine.
- **Agent run `Phase9`** (§0): the agent writes a script that adds 10 points to a score `UIText` on each Space press and
  a `Test.Case` that asserts the score after two injected presses; `play_step` reports `Tests.Total` > 0 and
  `Failed` = 0 (Arch D102), and an inline screenshot shows the score; its recorded scenario replays green from a fresh
  worktree.
- The count-hook overhead on the Feature Test is measured and recorded, which fixes the player default.

**Verification.** `OnyxEditor docs export --out $TMP/docs` produces the API files; a scripted sample scene runs in the
player window. (LuaLS itself is not pinned and is not part of acceptance; the stub-grammar test stands in for it.)

## Phase 10 — Export, player completion, Feature Test completion

**Goal.** Distributable host-platform exports that provably behave like the editor; a complete player; the coverage
gates at 100 %: the Feature Test covers every component, field and Lua binding, and every command is covered by its
in-process tests (the `Commands` gate, Arch §16.5). **Inputs:** everything runtime-side (Phases 3–9).

| WP | Scope | Owned paths | Depends on | Parallel-safe with |
|---|---|---|---|---|
| 10.0 | **Frozen interfaces (lead).** Exporter API, `ExportManifest` (with the `Publishing` game version and build, Arch D66), runtime resolver (`PlayerVersionInfo` with `Environment`, which the probe reads and never compares, Export.md §5, §9), user-settings format (`OutputVolume`, Arch D58), `GetRuntimeFormatVersions`, `GetShippedLicenses()` (`OT/Export/ShippedLicenses.{h,cpp}`: the `.cpp` only includes the generated `ShippedLicenses.inc`, so 10.0 writes it complete), `Package.py` CLI contract. **Amendments:** `PlayerReport.h` fields the export needs, if any (additive, never a re-freeze); `GameData` in `GameBootstrap.h` gains `User` and `UserConfigDirectory` (Runtime.md §11.6); `RegisterExportCommands` and `RegisterPlayerCommands` (empty); `include(OnyxPackaging)` and the `ox_add_player_packaging(OnyxPlayer)` call over a stub `cmake/OnyxPackaging.cmake` that generates an empty `ShippedLicenses.inc` (the player's packaging, `Resources/Licenses/` and `Resources/Templates/Info.plist.in`, lives in that function and reuses `ox_copy_moltenvk`, so no implementing WP edits `OnyxPlayer/CMakeLists.txt`); the `ExportManifest` and `UserSettings` formats of `schema.get` (their cases carry `OX_TEST_PENDING("10.1")` and `OX_TEST_PENDING("10.2")`); `PlayerReport.h` gains `Environment` (Arch D111; 10.2 fills it, 10.3's `player.run` derives `HashComparable` from it); read-only accessors of the asset-type table (`GetImportExtensions()`, Asset) and the frame pass list (`GetFramePassNames()`, Renderer) for the `FeatureMatrix` universe (Arch D93) | `OT/Export/**/*.h` except `ProjectValidator.h` (4.0), `OT/Export/ShippedLicenses.cpp`, `O/Runtime/{UserSettings,FormatVersions}.h`, `cmake/OnyxPackaging.cmake` (stub; transfer to 10.2) | Phase 9 (Phase 11 when the user swaps Phases 10 and 11) | — |
| 10.1 | **Exporter.** `project.validate` completion (rules V9–V10), cook everything under `Assets/`, deterministic pak with registry and engine resources, runtime resolution, licenses, per-platform layout (the macOS dylib copied unchanged and codesigned, Arch D100), manifest with SHA-256, 3-frame smoke run without `--tests` (Arch D90), `project.export` job | `OT/Export/**/*.cpp` except `ShippedLicenses.cpp` (`ProjectValidator*` by transfer from 9.4), `OT/Export/Internal/**`, `OE/Commands/ExportCommands.cpp`, `T/Unit/Tools/Export/**`, `T/Tools/FakePlayer/**` (the `OnyxFakePlayer` executable with its own `Tests.cmake`, outside every test executable's globs, Arch §16.1), `T/Editor/Commands/Export/**` (in-process `project.export` tests with `OnyxFakePlayer`) | 10.0 | 10.2, 10.3 |
| 10.2 | **Player completion.** Pak discovery and CRC verification, runtime settings and user overrides (`OutputVolume` only scales the output), the windowed pixel ratio (Arch D89), error screen and `ShowErrorDialog` use, the export bundle template `OnyxPlayer/Platform/MacOS/Info.plist.in` (`Publishing` tokens), `--version [--json]` with format versions and `Environment`, and `PlayerReport.Environment` filled (Arch D111), with the report's fixture test updated; `cmake/OnyxPackaging.cmake` (`ox_add_player_packaging`): the only copier of license texts (`Resources/Licenses/<Name>.txt` from the `Player` entries of `Vendor.json`) and the `ShippedLicenses.inc` generator, the `Info.plist.in` token contract, and `ox_copy_moltenvk` reused for the plain dev `OnyxPlayer` (Arch D84, D100) | `OP/**` (transfer from 9.5; except `CMakeLists.txt`), `O/Runtime/{GameBootstrap,UserSettings,FormatVersions,PlayerReport}*.cpp` (`GameBootstrap*` by transfer from 9.5, `PlayerReport*` from 8.4), `cmake/OnyxPackaging.cmake` (transfer from 10.0), `T/Unit/Runtime/{PlayerCommandLine,PlayerWindow,GameBootstrap,UserSettings,PlayerReport}*` (`GameBootstrap*` by transfer from 6.5, `PlayerCommandLine*` from 5.6, `PlayerReport*` from 8.4), `T/System/Player/**`, `T/Golden/Player/**` | 10.0 | 10.1, 10.3 |
| 10.3 | **Release runtimes and packaging.** `Package.py` (rootless podman with in-repository storage, a digest-pinned `ubuntu:24.04` and a pinned Ubuntu snapshot on Linux, Arch D45; `--container none` inside CI's container and for D46's native Dist runtime; native elsewhere; `.app` assembly from the plain player on macOS with the dylib copied unchanged and `otool -D` checked, Arch D84, D100), `Scripts/Containers/*.conf`, the image digest and snapshot timestamp in `ToolVersions.json` (10.3 reports them for the orchestrator's Dependencies §8 and `Decisions.md` entries in the `10.gate` commit), `CheckGlibc.py`, `player.run` (with `CheckpointInterval`, `RunTests` and `HashComparable`, Export.md §8, Arch D90, D111), packaging tests incl. the in-repository storage check; `Tests/Packaging/ExportSmoke.jsonl`, the export smoke that the `windows` and `macos` Command steps of `Scripts/Ci/Jobs.json` (written by WP 2.3, Design/Testing.md §12) run as `OnyxEditor run --gpu none --project build/<preset>/TestOutput/Tmp/ExportSmoke --commands Tests/Packaging/ExportSmoke.jsonl` | `Scripts/{Package,CheckGlibc}.py`, `Scripts/Containers/**`, `Scripts/ToolVersions.json` (transfer from 4.6; to 12.3), `OE/Commands/PlayerCommands.cpp`, `T/Editor/Commands/Player/**`, `T/Packaging/**` | 10.0 | 10.1, 10.2 |
| 10.4 | **Feature Test completion and gates (integration).** Every component, field, enum value, binding, constant, callback and command covered (all four kinds) and every Lua ID asserted (`AssertedBindings` gated, Arch D78); `Tests/FeatureTest/FeatureMatrix.json` complete and gated (Arch D93); export parity (Export.md §11's one procedure); export determinism; the Feature Test's `--gpu none` variant as the three-process set (Arch §16.4, D92); the interactive windowed run of the exported Feature Test (Arch D90); player symbol scan (`Tests/Lint/PlayerSymbols.py`, which takes the Dist `OnyxPlayer` path as its only argument: `--gate release` runs `python3 Tests/Lint/PlayerSymbols.py <OnyxPlayer>`, Design/Testing.md §10.1); the harness's `Coverage/FeatureUniverse.json` from the 10.0 accessors, beside the `TestCaseRecord`s whose `MainRun` flag the harness sets since 9.5 (Arch §16.5, Testing.md §6.3); the like-with-like pak rerun in `Scripts/AgentRun.py` with its `Lint: AgentRun self-test` cases (Arch §12.2 step 7, D111), so the Phase 10 agent run has it; the Phase 10 agent-run prompt | `T/FeatureTest/**`, `T/System/{Feature,Export,Parity}/**`, `T/Golden/Images/System/Feature/**`, `Scripts/CheckCoverage.py`, `Scripts/AgentRun.py` and `T/Lint/AgentRun/**` (transfer from 4.6; to 12.1), `T/Lint/PlayerSymbols*`, `T/AgentRuns/Phase10/Prompt.md`, `T/AgentRuns/Trifall/Prompt.md` (a draft with the observable contract for the gate's dry run; transfer to 12.1) | 10.1–10.3 | — |

**Merge order:** 10.0 → 10.2 → 10.1 → 10.3 → 10.4 (10.1's license-set test reads 10.2's real `ShippedLicenses.inc`).
**Cross-WP tests:** none known.

**Acceptance** (`ctest -L "export|feature|coverage"`).
- Validation and determinism:
  - `project.validate` refuses a missing start scene, a script syntax error and a dangling reference, each with a JSON
    Pointer.
  - Two exports of the Feature Test produce byte-identical paks.
- Exported player:
  - It runs the Feature Test headless with 0 errors and the editor's `StateHash` at every checkpoint frame, by Export.md
    §11's procedure (`player.run {CheckpointInterval: 100}` against the Feature Test editor run's hashes).
  - The `ExportManifest` hashes verify, and the smoke run (no `--tests`) passes.
  - `player.run` (with `RunTests: true`, so `--tests`) returns the report; a corrupt pak exits 3 with a message.
  - A project whose `Test.Case` waits 100 frames exports (its smoke run passes), and `player.run` reports that case
    `Passed` (Arch D90).
  - `Player: a windowed run of the exported Feature Test logs no error and exits 0` (GLFW Null through
    `ONYX_WINDOW_PLATFORM=Null`, `--frames 300`, no `--report` and no `--tests`; Arch D90).
- The Feature Test's `--gpu none` variant passes over its three-process set (editor main run, player main run,
  error-path session; Arch D92): every case passed, no error in the main runs and exactly the expected one in the
  error-path session, equal editor and player checkpoint hashes, 100 % of the three Lua kinds and of
  `AssertedBindings` from that run set.
- `Tests/FeatureTest/FeatureMatrix.json` has a row for every ID of the engine-reported universe (every component field,
  enumerator and boolean value, import extension and frame pass), each naming entries (CTest names or globs, `Golden`
  images, `FeatureTest` cases) that exist and passed in the gate (Arch D93), and `Lint: CheckCoverage self-test` rejects
  a missing row, a row without an entry, an unlisted name and a glob matching nothing.
- Symbol scan: neither the dev nor the Dist `OnyxPlayer` contains ImGui, `cgltf_`, `stbi_load`, glslang,
  `genTangSpace`, `CommandExecutor` or `EditorContext` symbols.
- All four coverage gates and `AssertedBindings` are at 100 % with no allowlist, and the component, undo, undo-property
  and budget laws pass.
- Packaging, release-gate form (Arch D45, D46):
  - Always: the native `linux-gcc-dist` runtime gives the Release editor's `StateHash` at every Feature Test checkpoint
    (a mismatch blocks the gate), passes the symbol scan, and ships exactly `GetShippedLicenses()`.
  - Container (U3): the release gate's `python3 Scripts/Package.py --platform linux --container podman --no-install`
    step (Arch §16.6; `build/Runtimes/Linux/` removed first) produces `build/Runtimes/Linux/` from the tested tree, with
    glibc ≤ 2.39, in the rootless podman that the user installs on the dev box before this gate (WP 10.3's tests use a
    fake `podman`, so this release gate is the first real container build), whose `graphRoot`, `runRoot` and temporary
    directory lie under `.cache/containers/`; no editor directory receives it, and an export with it as `PlayerRuntime`
    is `Distributable: true` and passes the parity test on the dev box.
  - If the container path cannot run at a release gate (podman unavailable, or the pinned image or snapshot
    unobtainable; Arch D46, Design/Export.md E16): that step exits 3, and `--gate release` records each container case
    that then skips as `NotVerified` with its reason in its `GateRecord` and passes when every other case passes (any
    other `Package.py` failure, or a container case that skips after a successful build, fails it); Linux exports say
    `Distributable: false`, and `Scripts/ToolVersions.json` keeps `Containers.Status: Approved`. `--check-requirements`
    passes only once the user has accepted the items at that gate: it reads the acceptance from the working tree
    (`NotVerified` entries in `ToolVersions.json`, each citing the `docs/Decisions.md` heading of the acceptance), which
    that gate's `N.gate` commit then records (§0).
- **Agent run `Phase10`** (§0): the agent builds a small scripted game with a `Test.Case`, writes an `.oxinput`, gets a
  `StateHash` from `play_step`, exports with `project_export` and `job_wait`, and `player_run` with the same input
  returns `ExitCode` 0, the passing tests and that `StateHash`, compared like with like (Arch D111: directly where the
  result says `HashComparable`, else through the harness's rerun of the export's pak with the tested build's own
  `OnyxPlayer` and every hash-relevant argument of the call, WP 10.4's `AgentRun.py`, which `Lint: AgentRun self-test`
  covers); its recorded scenario replays green from a fresh worktree. Then the Trifall run (10.4's draft prompt with the
  observable contract, the `AgentRun.py` harness) runs as a dry run against WP 12.5's criteria; its findings become
  Phase 11–12 work items, and its project is never copied to `Examples/` (Arch D72).

**Verification.** `OnyxEditor call project.export '{"OutputDirectory":"Exports/FeatureTest"}'`, then run the exported
game windowed and read `ExportManifest.json`.

## Phase 11 — Editor GUI

**Goal.** The full human editor on top of the command layer: dockspace, hierarchy, inspector for every component,
content browser with import, viewport with editor camera, ImGuizmo gizmos, grid, selection outline, picking, icons,
console, settings, stats, an automation journal, and play controls.
**Inputs:** commands and undo (Phase 4), ImGui backend (Phase 5), overlay hook and screenshots (Phase 6), play mode
(Phase 8), script evaluation (Phase 9).

| WP | Scope | Owned paths | Depends on | Parallel-safe with |
|---|---|---|---|---|
| 11.0 | **Frozen interfaces (lead).** `Panel`, `PanelContext` (`const EditorContext&` + `GUICommandQueue&`), `TypeInfo` field drawers, viewport/gizmo/picking interfaces, overlay passes, `EditorActions` (action → command map), windowed `EditorApplication`, `EditorGUI`, `GUICommandQueue`, `EditorPreferences`, `EditorState`, `EditorLayout`, `EditorStyle`, `EditorFonts`, `IWindowCapture` (`WindowCapture.h`), the CPU GUI test harness header. **Amendments:** the GUI-mode entry (`EditorRunMode::GUI` → `EditorApplication`) in `OnyxEditor/Source/Main.cpp` and `OE/CLI`; `EditorContext::SetWindowCapture(IWindowCapture*)` and `GetWindowCapture()` (null headless, so `Source: Window` answers `Unsupported`) | `OE/{Panels,Widgets,Viewport,Overlays}/**/*.h` except the files that exist on `main` when 11.0 starts (`OE/Viewport/{Headless,ColliderLines}*` and `OE/Overlays/Grid*` of 6.5 and 8.4, which transfer to 11.2), `OE/Core/EditorActions.h`, `OE/App/{EditorApplication,EditorGUI,GUICommandQueue,EditorPreferences,EditorState,EditorLayout,EditorStyle,EditorFonts,WindowCapture}.h`, `T/Support/EditorGUI*.h` | Phase 10 (Phase 9 when the user swaps Phases 10 and 11) | — |
| 11.1 | **App shell.** Windowed editor app, dockspace and the code-built default layout (DockBuilder), menus, toolbar (Play/Simulate/Pause/Step/Stop; Play passes `RunTests: false` unless the `RunTestsInPlay` preference is on, Arch D90), status bar with agent toasts, dialogs (new/open project), fonts (Roboto, Cousine) and DPI, preferences data (load, save, apply), the `IWindowCapture` implementation it installs with `SetWindowCapture`, the game view letterboxing the session viewport (Arch D50), the CPU GUI test harness and the app's CPU tests (`EditorPreferences`, `EditorState`, `EditorStyle`, `FormatShortcut`, `GUICommandQueue`) | `OE/App/**/*.cpp` (transfer), `OE/App/Internal/**`, `OE/Panels/{MenuBar,Toolbar,StatusBar,Dialogs}*`, `T/Support/EditorGUI*.cpp`, `T/Editor/App/**` | 11.0 | 11.2, 11.3, 11.4 |
| 11.2 | **Viewport and overlays.** Editor camera, ImGuizmo with `IsUsing()`-edge interactions and snapping, GPU picking with ring readback, CPU icon picking, grid, selection outline, icons, collider/light/camera lines, drag-drop into the viewport, `viewport.pick`, `viewport.screenshot {Source: Window}` through `EditorContext::GetWindowCapture()`; the GUI overlays reuse 6.5's `GridOverlayPass` and 8.4's `ColliderLines` | `OE/{Viewport,Overlays}/**/*.cpp`, `OE/{Viewport,Overlays}/Internal/**`, `OESh/Overlays/**`, the files of 6.5 and 8.4 under `OE/Viewport/`, `OE/Overlays/` and `OESh/Overlays/` and `OE/Commands/ViewportCommands.cpp` (transfer from 8.4), `T/{GPU,Golden}/Editor/**`, `T/Editor/Gizmo/**` | 11.0 | 11.1, 11.3, 11.4 |
| 11.3 | **Hierarchy, inspector and preferences panel.** Scene-order tree, multi-select, drag reparenting, context menus; inspector generated from `TypeInfo` (units, ranges, sRGB colors, enum combos, asset and entity pickers), script `Properties`, material editor, import settings; the Preferences panel, drawn with the same field drawers (Arch D103) | `OE/Panels/{Hierarchy,Inspector,MaterialEditor,Preferences}*`, `OE/Widgets/**/*.cpp`, `T/Editor/Panels/{Hierarchy,Inspector,Preferences}/**` | 11.0 | 11.1, 11.2, 11.4 |
| 11.4 | **Content browser and tool panels.** Folder tree and grid, import (button and OS file drop), create/rename/move/delete; console (filters, jump to file:line, `script.eval` line in Play); project settings; stats; automation journal | `OE/Panels/{ContentBrowser,Console,ProjectSettings,Stats,Automation}*`, `T/Editor/Panels/{ContentBrowser,Console}/**` | 11.0 | 11.1, 11.2, 11.3 |
| 11.5 | **GUI tests (integration).** Panel actions checked against the command journal, GUI smoke test and GUI-editor parity on GLFW Null + lavapipe, window golden, co-editing tests (incl. an MCP client attaching on open, Arch D70), GUI hot reload through file polling | `T/Editor/GUI/**`, `T/GPU/EditorGUI/**`, `T/Golden/EditorWindow/**`, `T/Scenarios/GUI/**` | 11.1–11.4 | — |

**Merge order:** 11.0 → 11.1 → 11.2 → 11.3 → 11.4 → 11.5.

**Acceptance.**
- When Phase 10 has been gated (the default order), `python3 Scripts/RunTests.py --gate release` is green at this gate,
  Dist/Release parity and `packaging` included, and `--check-requirements` reads its `GateRecord`, so the release-only
  proofs due since Phase 10 (B2's `Packaging.DistParity: *`, B21's and M4's `Packaging.Export: *`, or that container
  case's accepted `NotVerified` item where the container path cannot run, Arch D46) hold (Arch D116).
- Goldens: grid, selection outline (visible and occluded), collider and light lines.
- Picking: a numeric test returns the known entity at a pixel, and icon picking happens before GPU picking.
- Undo grouping:
  - A gizmo drag produces exactly one undo entry; an inspector slider drag produces exactly one entry.
  - Esc restores the state from before the drag.
- Gizmos (CPU harness, the real ImGuizmo, injected drags) on the root of an instantiated multi-node glTF model:
  translate (unsnapped and snapped to 0.5 m), rotate (snapped to 15°) and scale drags, in World and Local space, give
  the expected local `Transform` within 1e-4; the children's world transforms follow their root; each drag makes
  exactly one undo entry.
- Every `EditorActions` entry maps to a registered command, and every panel action yields the expected journal entries;
  the toolbar's Play sends `RunTests: false` unless the `RunTestsInPlay` preference is on (Arch D90).
- GUI smoke test on GLFW Null + lavapipe: 300 frames with every panel open, driven by commands (create, select, drag
  interaction, undo, play, pause, step, stop), with zero validation messages and zero errors; after stop the edit
  scene, `SceneRevision`, undo stacks and dirty flag equal their pre-play state.
- The `Window` screenshot of the default layout matches its golden.
- GUI-editor parity: `play.step` in the GUI editor gives the headless editor's `StateHash` at every Feature Test
  checkpoint (Arch §14), with the game panel at a size other than the session's 640×360 (letterboxed, Arch D50).
- Co-editing:
  - An agent edit over TCP appears in the inspector.
  - An undo after an agent edit honours `ExpectedRevision`.
  - An agent mutation during a human drag returns `Busy` after 2 s.
  - An `OnyxEditor mcp` client started in the repository root opens `Games/<X>` while a GUI editor holds it, attaches
    (Arch D70), and its `scene_set_components` edit appears in the inspector.
- Inspector for every component (CPU harness): for every field of every component, committing a value from
  `NonDefaultValues.h` through its drawer produces exactly one `scene.set_components` journal entry and stores that
  value.
- Asset import in the GUI: `ImportAssets` from the Content Browser button and from a simulated OS file drop
  (`FileDropEvent`) imports into the current folder, through `asset.import` with origin `GUI`.
- Hot reload in the GUI: rewriting a script on disk during GUI Play is detected by the file polling, journals one
  `asset.refresh` with origin `GUI`, and runs the instance's `OnReload` with its fields kept.

**Verification.** The user opens a project in `OnyxEditor`, drops in a glTF, places it with gizmos, adds a script,
plays, pauses, steps and stops, then undoes everything.

## Phase 12 — Agent end-to-end, hardening, CI, guides

**Goal.** Prove the zero-intervention agent workflow end to end, harden every input surface, complete multi-platform CI
(WP 12.3's `golden` job, macOS RHI cases and Wayland smoke, Arch §16.7), and finish the documentation. **Inputs:** the
complete engine (Phases 2–11).

| WP | Scope | Owned paths | Depends on | Parallel-safe with |
|---|---|---|---|---|
| 12.1 | **Trifall contract, checks and harness.** The final `T/AgentRuns/Trifall/Prompt.md` with the observable contract of Design/Automation.md §15 (well, tags, names, text formats, keys, periods, scoring); `T/System/Trifall/**` written from that contract alone, injecting its own input with `play.start {RunTests: false}` (the agent's own cases, written for its recorded input, stay off, Arch D90) to check each mechanic on `Examples/Trifall/`, plus `Trifall: a windowed run of Examples/Trifall logs no error and exits 0` and `Lint: Trifall provenance` (file hashes of `Examples/Trifall/` against the passing attempt's `AgentRunReport`, Arch D72), each registered only when `Examples/Trifall/Project.oxproj` exists (the `Trifall:` cases through `ox_add_system_tests`' `REQUIRES_INPUT`, the lint through its own `Tests.cmake`; Design/Testing.md §2.2, §2.4), so none carries an `OX_TEST_PENDING` marker (Arch D118); the prompts of the two workflow runs (Arch D71); `AgentRun.py`'s final form (`workflow repository\|project`: the repository run in a local clone, never a worktree, Arch D71; the ancestor `claudeMdExcludes` with `.claude/AGENTS.md` and the `InstructionsLoaded` log with its positive control and `<repo>` paths, Arch D110; the bundled-runtime check of `setup`) with the workflow part of `Lint: AgentRun self-test`. Merging this WP is the review of the contract and the checks before any counted Trifall attempt | `T/AgentRuns/Trifall/Prompt.md` (transfer from 10.4), `T/AgentRuns/{WorkflowRepository,WorkflowProject}/Prompt.md`, `T/System/Trifall/**` (to 12.5), `T/Lint/TrifallProvenance*` (to 12.5), `Scripts/AgentRun.py` and `T/Lint/AgentRun/**` (transfer from 10.4) | Phase 10 | 12.2, 12.3, 12.4 |
| 12.5 | **Trifall and workflow runs (integration).** U5 is declined (Arch D118), so no run happens: `Examples/Trifall/**` and the Trifall replay, golden and attempt records are not created, 12.1's tests that read them stay unregistered (no `OX_TEST_PENDING` marker), and the refinements of `onyx-make-game` that runs would motivate wait for U5; the WP then has nothing to merge, and 12.6 follows 12.4. If the user grants U5, the orchestrator runs `AgentRun.py run Trifall` (Arch §12.2: in-repo run directory with its own git root, generated `.mcp.json`, `claude --bare -p`, only `mcp__onyx__*` tools and `ToolSearch`, `system/init` precheck, U5) and the two workflow runs; the agent builds *Trifall*, an original falling-block puzzle (the two trominoes on an 8×16 well, Decisions.md), from the one prompt: the project, materials, script and scene (camera, light, environment, walls, `Score` and `GameOver` `UIText`), `Assets/Tests/TrifallTests.lua` and an input script, play-tests with injected input and screenshots, exports with the bundled distributable runtime where one exists (on Linux the one that rootless podman builds, U3; natively on Windows and macOS: `AgentRun.py setup` runs `Package.py --install-to build/<preset>/bin`, Arch §15) and verifies with `player.run`. On the first passing attempt after the last change (Arch D69) this WP copies the run's trackable project files (`AgentRunReport.ProjectFiles`, Arch D96) verbatim into `Examples/Trifall/`, where git stores them under the project's own `.gitattributes` exactly as `ProjectFiles` hashed them (Arch D114; never edited by hand: a fix needs a new run, Arch D72), commits every attempt's records and the replay, and generates the `System/Trifall/Score` golden, so 12.1's tests that read them register. Refinements of `onyx-make-game` that the runs motivate land before the counted attempt | `Examples/Trifall/**`, `T/AgentRuns/{Trifall,WorkflowRepository,WorkflowProject}/Attempts/**`, `T/Scenarios/AgentRuns/Trifall.jsonl`, `T/System/Trifall/**` and `T/Lint/TrifallProvenance*` (transfer from 12.1), `T/Golden/Images/System/Trifall/**`, `.claude/skills/onyx-make-game/**` (transfer from 4.3) | 12.1, 12.4 | 12.2, 12.3 |
| 12.2 | **Hardening.** libFuzzer targets (JSON-RPC, scene reader, glTF importer, image importer, pak reader, Lua loader), robustness corpora, a 30-minute play soak with memory-growth check (label `perf`, release gate), sanitizer sweeps; fixes go to owning areas via amendments | `T/{Fuzz,Robustness,Sanitizers,Soak}/**` | Phase 11 | 12.1, 12.3, 12.4 |
| 12.3 | **CI.** Only 12.3's own jobs and steps, added to the workflow of WP 2.3 (Arch §16.7, D108; triggered only by pushes to `main`, on standard GitHub-hosted runners only, Arch D117), whose other steps join with their `From` WPs and whose ported research probes are the module WPs' own `unit` cases: the `golden` job with its Mesa-pinned container (image chosen in CI by measuring cross-Mesa diffs, never pulled on the dev box) and the steps it introduces in `Scripts/Ci/Jobs.json`; the LunarG SDK on macOS with `Scripts/Ci/MacOSRHICases.txt`, the explicit list of RHI cases each run as its own process; the Wayland smoke under headless weston in `release-linux` (Arch D80); the `release-linux` container pinned by the digest of `Containers.BaseImage` and weston taken from the `UbuntuSnapshot` that WP 10.3 records (until then the job uses the `ubuntu:24.04` tag); the evaluation of a lavapipe build for Windows GPU tests; fixes for the causes of the CI known-issue files that earlier gates recorded, the validation layer of Arch §18 included if the Phase 5 gate left it open (changes outside its owned paths go through orchestrator amendments, and WP 12.6 closes the files) | `.github/**`, `Scripts/Ci/**` (transfer from 2.3), `Scripts/ToolVersions.json` (transfer from 10.3: the golden-container digest and the macOS LunarG SDK pin; the Xcode and MSVC toolset pins are 2.3's, Design/Testing.md §10.4) | Phase 11 | 12.1, 12.2, 12.4, 12.5 |
| 12.4 | **Agent documents and guides (before the counted runs).** User guide (incl. the undo scope, Arch D65, the external-editor script workflow of Arch §1, that `Test.Case`s run only in harness sessions, Arch D90, and the one-time rootless podman host setup for Linux release runtimes, Design/Export.md §16, U3), agent guide (the zero-prompt setup of Arch §12.2 for the user's own "build me a game": `AgentRun.py setup` with a preset that no gate builds (the final demo's `linux-clang-release`), the repository's `.mcp.json` and `.claude/settings.json`, the one-time workspace trust, games under `Games/`), scripting and automation guides, README with its quick-start commands and each platform's verification status (compiled, unit-tested, Feature Test `--gpu none`, GPU-tested; minimum toolchains), `AGENTS.md`, `CLAUDE.md` and skills refresh; a test that runs the README quick-start commands; the project template's `AGENTS.md` and `CLAUDE.md` reviewed against the final tool set (Arch D112). It merges before WP 12.5's counted attempts, so every agent-facing document (Arch §12.2 step 9) that the counted runs load is the one that ships; the §0 exception lets it edit `AGENTS.md` and `CLAUDE.md` | `docs/Guides/**`, `README.md`, `AGENTS.md`, `CLAUDE.md`, `.claude/skills/**` except `onyx-make-game`, `OnyxEditor/Resources/ProjectTemplate/{AGENTS.md,CLAUDE.md}` (transfer from 4.4), `T/System/Readme/**` | Phase 11 | 12.1, 12.2, 12.3 |
| 12.6 | **Records (documentation integration).** Triage of the known issues of merged WPs and of the orchestrator's gate-recorded `KI-N-<n>` files (closing the CI ones whose causes 12.3 fixed), as-built updates via `Decisions.md` (incl. the counted runs' outcomes), the final `docs/Requirements.md` check (Arch D93). Nothing an agent loads changes here (Arch §12.2 step 9), so the counted runs stay valid; the §0 exception lets it edit `Decisions.md`: it merges last in the last phase | `docs/KnownIssues/README.md` and, by transfer, the known-issue files of merged WPs and of earlier gates, `docs/Decisions.md` | 12.5 (12.4 while U5 is declined, Arch D118) | — |

**Merge order:** 12.2 → 12.3 → 12.1 → 12.4 → 12.5 → 12.6 (Arch D103: the agent documents land before the counted
runs, the records after them); while U5 is declined, 12.5 merges nothing and 12.6 follows 12.4 (Arch D118).

**Acceptance.**
- `python3 Scripts/RunTests.py --gate release` is green: every label on GCC and Clang, ASan+UBSan and TSan subsets, the
  Dist build, `packaging` (its container cases included; one the gate cannot run is a `NotVerified` item that the user
  accepts, Arch D46) and `perf`; Dist/Release parity holds.
- Trifall, harness (Arch §12.2): the precheck passes; the counted attempt is the first after the last change (Arch
  D69), and every attempt is recorded; the run's `system/init` lists only `mcp__onyx__*` tools and `ToolSearch` (Arch
  D97); the transcript has no other `tool_use` and no permission denial; the run ends in success with no human input.
- Trifall, gameplay: the agent's `TrifallTests.lua` passes under both `play_step` and `player_run` with seed 1234 and
  its recorded `.oxinput` (`Tests.Total` > 0, `Failed` = 0; `RunTests` on, the automation default); independently,
  `T/System/Trifall/**`, written from the prompt's contract and reviewed before the run (WP 12.1), drives
  `Examples/Trifall/` with its own injected input and `RunTests: false` (Arch D90) and checks:
  - pieces spawn at the contract's cells and fall one row per gravity period;
  - Left and Right move the piece one column and stop at walls and the stack;
  - rotation turns the piece clockwise about its pivot and is refused when a turned cell would leave the well or
    overlap the stack;
  - soft drop speeds the fall to the contract's period and hard drop places the piece at once;
  - a full row clears, the rows above fall, and the `Score` `UIText` reads `Score <n>` with the contract's points, with
    a screenshot golden showing the score (`System/Trifall/Score`);
  - a top-out makes the `GameOver` `UIText` visible, and R reloads the scene with `Score 0`;
  - `Trifall: a windowed run of Examples/Trifall logs no error and exits 0` (GLFW Null, `--frames 300`, no `--tests`):
    the shipped game never runs its developer's test cases (Arch D90).
- Trifall, provenance (Arch D72, D96, D114): `Lint: Trifall provenance` passes: every file of `Examples/Trifall/`, as
  git stores it under the project's own `.gitattributes`, has the content hash the passing attempt's
  `AgentRunReport.ProjectFiles` lists (the project's trackable files: nothing its own `.gitignore` ignores, so no
  `Exports/`, `.onyx/` or `.claude/settings.local.json`), and no file is missing or extra.
- Trifall, regression and distribution: the replay scenario passes in CTest from a fresh worktree; the exported Trifall
  runs on the dev box, and `player.run` with the recorded input returns the editor's `StateHash` like with like (Arch
  D111: with the bundled container runtime `HashComparable` is false, and the harness's rerun of the export's pak with
  the tested build's own `OnyxPlayer` must return it; the container runtime's own equality is the release gate's Dist
  parity). Its `ExportManifest` says `Distributable: true` and `VerifyExport` passes (on Linux with the runtime that
  rootless podman builds, U3; natively on Windows and macOS); at a release gate whose container path cannot run, that
  case is a `NotVerified` item that the user accepts (Arch D46).
- Workflow runs (Arch D71): `AgentRun.py workflow repository` and `workflow project` each pass: no `permission_denials`
  under `--permission-mode dontAsk` with only the repository's or the template's own settings; the game exists (under
  `Games/<Name>/` in the repository run); its `Test.Case`s pass in `play_step`; it exports and `player_run` passes;
  `InstructionFiles` lists the session root's own `CLAUDE.md` and no file outside the session root, except a managed
  policy `CLAUDE.md` (Arch D110).
- `Lint: AgentRun self-test` also covers the workflow runs (WP 12.1): `AgentRun.py workflow` exiting 3 without starting
  `claude` while the `ToolVersions.json` it reads holds Arch D118's `NotVerified` entry, the `repository` run's local
  clone with its own `.claude/settings.local.json` (Arch D71), the `claudeMdExcludes` canaries (`CLAUDE.md` and
  `.claude/AGENTS.md` in an ancestor directory inside the repository), the `InstructionsLoaded` registration, a
  `HarnessError` when the session root's `CLAUDE.md` is not logged, and a failure for a logged file outside the session
  root, while a logged managed-policy `CLAUDE.md` path passes (Arch D110).
- `Lint: AgentDocs` and `Lint: AgentDocs references` pass on the refreshed `AGENTS.md`, `CLAUDE.md`, every skill and
  the project template, and every Arch §17.2 skill exists; `Readme: quick-start commands run` passes; WP 12.4 merged
  before the counted attempts, and no agent-facing document (Arch §12.2 step 9) changed after them.
- `RunTests.py --check-requirements` passes for every row of `docs/Requirements.md` (Arch D93).
- Each fuzzer runs 10 minutes without findings; soak memory growth stays under 5 %.
- Every open item in Arch §18 is resolved or recorded in a known-issue file with a plan; the report states each
  platform's verification status.

**Verification (final demo).** The user's own check, outside the gates (Arch D118). In this repository, after
`python3 Scripts/AgentRun.py setup --preset linux-clang-release` (which also installs the distributable runtime beside
the editor, on Linux the one that rootless podman builds, U3; a preset that no gate builds, because the next gate's
`export` cases would resolve a runtime beside a gate preset's editor instead of the dev sibling, Design/Export.md §5),
the user starts Claude Code with their own login and gives the brief's own request: "Build me a game like Tetris." The
game is built under `Games/<Name>/`, played headless with its `Test.Case`s passing, exported (its `ExportManifest.json`
says `Distributable: true` and `VerifyExport` passes, unless the Linux container path could not run, the accepted
`NotVerified` case of Arch D46) and launched, with no human edit and no permission prompt (a never-trusted folder asks
for workspace trust once).
