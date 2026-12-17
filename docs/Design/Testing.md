# Onyx Design: Testing, Tooling and CI

Status: **Phase 1 design** (WP 1.4), 2026-12-01. Refines `docs/Architecture.md` (authoritative, cited Arch §x) and
`docs/Roadmap.md` (built incrementally from Phase 2, §1) and never contradicts them; the changes it needed were settled
by the WP 1.5 review (§20, `docs/Decisions.md`, Arch §17.6). Research: Rendering §12–§13, RHI §5, Assets §5.
**[verified]** = checked on the dev box with clang-format/clang-tidy 23.1.2, ctest 4.4.3 (manual 3.28), the pinned
doctest 2.5.3 discovery script and the cached Vulkan loader documentation. Companions: Core.md, RHI.md §5/§15,
Renderer.md §22, Editor.md §16, Automation.md §8/§13/§22, Runtime.md §11–§12/§15, Scripting.md §10/§12/§20, Scene.md
§15, Assets.md §13, Physics.md §12, Audio.md §14, Export.md.

## 0. Decisions

| # | Decision | Rationale |
|---|---|---|
| T1 | Five doctest executables, one label each (Arch §16.1); every case is one CTest test and one process (`doctest_discover_tests`, never `ADD_LABELS`) | Per-case isolation, timeouts and JUnit records; no hidden ordering |
| T2 | `OnyxSystemTests` is discovered twice with disjoint `TEST_SPEC` name patterns (`feature`, `export`); a lint test proves the partition, in which a case whose input does not exist yet is in neither (§2.2, Arch D118) | Discovery filters by case name only: it passes `--test-case=<spec>` [verified] |
| T3 | Extra registrations live in `Tests/**/Tests.cmake`, included by sorted glob | No WP edits a shared list (Arch §2) |
| T4 | Coverage is a CTest fixture: `CoverageReset` (setup) → producers → `CoverageCheck` (cleanup) | CTest orders it, also with `-j` and `--schedule-random` |
| T5 | `Commands` dumps come only from in-process test executables; the three Lua kinds (`LuaBindings`, `ComponentFields`, `Components`, Arch D53) only from Feature Test runs, recorded by their harness | Coverage proves dedicated command tests and Feature Test API use; no hidden file writes in OnyxEditor or OnyxPlayer |
| T6 | Every Error or Critical log entry that no `LogCapture` expects fails the test: the end of a capture checks every entry logged so far outside the live captures, its own window included, and fails the running case (a `FAIL_CHECK` on the doctest thread); an entry that no capture's end checked is checked after the case and fails the process (exit 1, naming the case) | Error paths are tested on purpose, never by accident. doctest 2.5.3's `Context::run` finalizes a case's result before `test_case_end`, so no listener hook can fail a case after its body; under CTest each case is its own process, so both forms fail exactly that test |
| T7 | Goldens: Rendering §12 metric, lavapipe only, one manifest sidecar per image; `ONYX_UPDATE_GOLDENS=1` rewrites and still fails | Parallel-safe updates; an update run is never green (Arch §16.3) |
| T8 | Feature Test main run = exactly 3,000 frames (indices 0–2,999, Arch D51) at seed 1234 and viewport 640×360, tests on (`RunTests`, `--tests`); the runner's `Runner:` cases request the reload at the fixed frame 2,899 and `Application.Quit(0)` during frame 2,999, and the final screenshot is taken after frame 2,999 (Arch D92) | Golden and checkpoints do not move when cases change length; `Scene.Load` and `Application.Quit` run inside passing cases, so they are asserted |
| T9 | Error-producing API (`Log.Error`) and editor-only callbacks (`OnReload`) are covered by a separate editor error-path session, which also belongs to the `--gpu none` set (Arch D92) | Main runs stay error-free (Arch §16.4); coverage stays allowlist-free (Arch §16.5) on every platform |
| T10 | One fuzz entry function per corpus area, shared by its libFuzzer target and its ASan corpus test | Every finding becomes a permanent regression input |
| T11 | `.clang-format` and `.clang-tidy` at major 23 encode CodeStyle; NamingSamples and script self-tests prove them | Style is checked by tools; reviewers check semantics |
| T12 | Lint rules are data (`Scripts/LayeringRules.json`); every script has `--self-test`, which seeds violations in a temporary tree | Rules review as data; no committed bad fixtures to exclude |
| T13 | `RunTests.py` is the only gate entry; gates imply `--ci`, random scheduling and no retries | A skipped or flaky test is a failure (Q5) |
| T14 | Tidy results are cached under a key over every input of a translation unit, only while the unit's Ninja dependency list is current and never with a compiler error (§9.2) | Fast gates without staleness (the D6 principle) |
| T15 | Timeouts are per label, scaled at configure time by the sanitizer (ASan ×3, TSan ×10) and by 5 in an MSVC Debug build, clang-cl included; the factors multiply (§2.2) | ctest has no timeout multiplier [verified]; MSVC Debug (the debug CRT's checked iterators and debug heap, and `/Od /Ob0 /RTC1`) runs the heavy `unit` cases about 9 to 13 times as long as Clang debug, and 5 keeps a `feature` run within the `windows` CI job's 120 minutes, where 10 would not (docs/Decisions.md, 3.amend-11, B-a) |
| T16 | LeakSanitizer runs only on labels that never create a Vulkan device (`unit`, `editor`); device-creating labels run ASan and UBSan with `detect_leaks=0` (Arch D61) | lavapipe's leaks are unattributable after the loader unloads the ICD in `vkDestroyInstance` [verified: 240 bytes in 3 allocations from `<unknown module>`, also without validation and with the loader preloaded] |
| T17 | A test that needs a later-merging WP carries `OX_TEST_PENDING("N.k")`: compiled, not registered, listed as `Pending`; gates fail on a marker naming a merged WP, `--gate wp` also on one naming the WP under test, and `--gate phase` on any marker (Roadmap §0) | Cross-WP tests exist from the start and cannot be forgotten |
| T18 | Gates and reviews leave records keyed by tree hash and patch id in the git common directory; the `commit-msg` hook commits only a tested and approved change and writes the `Tests:` and `Reviewed-by:` trailers (Arch D47) | "Review and tests before every commit" is enforced, not attested |
| T19 | `doctest_discover_tests` gets scalar properties only; list-valued properties are set after discovery by an Onyx CTest include script, and `RunTests.py` checks every registered test's environment (Arch D82) | doctest 2.5.3 passes `PROPERTIES` as one flat list, so a list value keeps only its first element [verified in the pinned `doctest.cmake` and `doctestAddTests.cmake`] |
| T20 | The loader notices that the CTest environment's own loader filters cause are logged at Info; every other loader warning fails (Arch D81) | Measured: `VK_LOADER_DRIVERS_SELECT` and `VK_LOADER_LAYERS_DISABLE` emit three WARNING loader messages on the dev box |
| T21 | A `Test.Case` without a passing check fails; `AssertedBindings` is gated from Phase 10 (Arch D78) | The Feature Test asserts, it does not merely call |
| T22 | Goldens and recorded `StateHash` expectations that a change alters are updated in that change's own commit (`ONYX_UPDATE_GOLDENS`, `--update-expectations`); a separate commit only for environment refreshes (Arch D73, D75) | A reviewed patch equals the committed one |
| T23 | `Test.Case`s run only in harness sessions: `play.start {RunTests}` (default true), `player.run {RunTests}` (default true) and `OnyxPlayer --tests`; smoke runs, GUI Play and interactive players run none (Arch D90) | A shipped game never runs, and fails, its developer's harness |
| T24 | `Tests/FeatureTest/FeatureMatrix.json` names behaviour tests (a CTest name or glob, `Golden <Suite>/<Name>` or `FeatureTest <case>`) for every component field, enumerator and boolean value, import extension and render pass of universes the engine reports; `docs/Requirements.md` names the proofs of every brief sentence; both are checked by the gates (Arch D93, D107) | Reach (coverage) and behaviour (named, passing tests) are both proven, and a missing row fails |
| T25 | Recorded `StateHash` expectations compare only in their recorded environment, else self-consistency; golden comparisons inside `feature` and `export` cases only where lavapipe's `driverInfo` equals the manifest (Arch D94) | CI on Ubuntu, other presets and a rolling dev box never fail by construction |
| T26 | Sanitizer presets compile their default options and ASan/LSan/TSan suppressions into every executable (no option set names a suppressions file); third-party UBSan/ASan instrumentation exemptions are a preset-wide compile-time ignorelist with per-sanitizer sections (Arch D98) | Build-time runs (shader compiler, cooker, POST_BUILD discovery) behave like CTest runs; runtime UBSan suppressions work only for recoverable checks, and a relative `suppressions=` path resolves against the executable's directory [verified: clang sanitizer documentation, cached in `.cache/research/sanitizers/`] |
| T27 | Each gate step writes its own JUnit, listed in the `GateRecord`, and the whole gate's `Summary.json` into its own directory (§10.2); a selected label without tests is allowed only until the WP that first registers a test with it has merged or is the WP under test, and a step of only such labels is `Empty`, listed with `"JUnit": null` (§2.1, Arch D106) | Two steps of one preset never overwrite results, and labels that no merged WP populates yet never fail a gate |
| T28 | CI jobs run the `Scripts/Ci/Jobs.json` steps whose `From` WP has merged; `RunTests.py --fetch-ci` brings their results into the phase report (§12, Arch D108) | Every job can pass in every phase, and the report shows real results |

## 1. Scope

**Responsibilities:** everything that decides whether a change may be committed: executables, registration,
`OnyxTestSupport`, GPU and golden rules, Feature Test, coverage, laws, robustness, sanitizers, lints, runner, gates,
hooks, tool pins, performance and CI.

| Non-goal (v1) | Rationale |
|---|---|
| Line or branch coverage (gcov, llvm-cov) | The gates measure API, component and command coverage, which the brief asks for |
| GPU labels on Windows and macOS | No software Vulkan device there in v1 (Arch §18); Phase 12 evaluates lavapipe for Windows |
| Golden or hash equality across environments | Hashes are promised within one environment (Arch §14, D94) and goldens for one Mesa (Arch §16.3); recorded hashes and in-case goldens compare only in their recording environment (T25) |

| Phase (WPs) | Testing infrastructure that lands |
|---|---|
| 2 (2.0, 2.3, 2.4) | `cmake/OnyxTesting.cmake`, `ox_configure_executable` with the sanitizer defaults (T26), TestMain, `LogCapture`, `TempDirectory`, `FixtureFile`, `OX_TEST_PENDING` (2.0); all lints with self-tests (incl. `CheckAgentDocs.py`, Arch D48); NamingSamples; `RunTests.py` (gate steps and records, post-run checks, `--check-requirements`, `--ci-job`, `--fetch-ci`, `--check-origin` for the `pre-push` hook), `PreCommit.py` (the commit hooks, review records, generated trailers, the audit's validity), `NewWorkPackage.py`, `OnyxGit.py` (the git helpers these three share), `ToolVersions.json`, `TestLabels.json`; `ci.yml` with `Scripts/Ci/Jobs.json` (2.3); `vendor` (2.1); the TestMain, `LogCapture` and `TempDirectory` cases, the sanitizer self-tests and `OnyxSanitizerProbe` (2.4) |
| 3–4 (3.amend-4, 3.5; 4.0, 4.1, 4.6) | Generated fixtures: `CheckGeneratedFixture` and `Scripts/PromoteFixtures.py` (3.amend-4, §3); Feature Test skeleton; `EditorFixture`, `ProcessRunner`, `CoverageDump`, `CoverageRecorder`; scenarios; `CheckCoverage.py` (Commands); undo laws; `AgentRun.py` (Arch D49) |
| 5–7 (5.2, 5.4; 6.5; 7.4) | `GPUTestFixture`, `ImageCompare`, `GoldenTest`, partition lint; scene and player goldens (a dedicated static project); `perf`, `docs/Performance.md` |
| 8–11 (8.4; 9.5; 10.4; 11.5) | Parity, TSan; Feature Test scripts and runs, the three Lua kinds gated; export variants, `PlayerSymbols`, `FeatureMatrix.json` gated (T24) with the harness's `FeatureUniverse.json` and main-run records, the `AgentRun.py` pak rerun (10.4); GUI parity |
| 12 (12.1, 12.2, 12.3) | The workflow-run mode of `AgentRun.py` (12.1); robustness corpora, fuzz targets, soak, sanitizer sweeps; final CI and golden container |

## 2. Executables, labels, registration

### 2.1 Labels

| Label | Runner (sources) | Device | Timeout s | CTest properties | Default |
|---|---|---|---|---|---|
| `unit` | OnyxUnitTests (`Tests/Unit/**`, `Tests/Robustness/*.cpp`, `Tests/Fuzz/Entries/**`, `Tests/Perf/<Module>/**/*.cpp`; never `Tests/Tools/**`, where test-only stand-in executables such as `OnyxFakePlayer` live with their own `Tests.cmake`, §20 R14) | none | 60 | — | yes |
| `editor` | OnyxEditorTests (`Tests/Editor/**`) | none | 120 | coverage producer | yes |
| `gpu` | OnyxGPUTests (`Tests/GPU/**`) | lavapipe | 300 | `PROCESSORS 4`, producer | yes |
| `golden` | OnyxGoldenTests (`Tests/Golden/**/*.cpp`) | lavapipe | 300 | `PROCESSORS 4` (not a producer: CI runs without goldens) | yes |
| `scenario` | `OnyxEditor run --gpu cpu --validation --project TestOutput/Scenarios/<Name> --commands <file>` per `Tests/Scenarios/**/*.jsonl` (`run` is always headless) | lavapipe | 600 | `PROCESSORS 4`; setup test `Scenario setup: <Name>` (`cmake -E rm -rf`) as fixture `Scenario.<Name>` | yes |
| `feature`, `export` | OnyxSystemTests (`Tests/System/**`), §2.2 specs | lavapipe | 900, 1,200 | `PROCESSORS 4`, producer | yes |
| `coverage` | `CoverageReset`, `CoverageCheck` (§6.3) | none | 120 | fixture setup / cleanup | yes |
| `lint` | §9 scripts and meta-tests, each script's `Lint: <Script> self-test` among them (§18; incl. `Lint: AgentDocs`, `Lint: AgentDocs references` from WP 4.3, `Lint: PreCommit self-test`, `Lint: AgentRun self-test`), `PlayerSymbols` (Runtime.md) | none | 1,800 | `Lint: tidy`, `Lint: Tidy self-test` and `Lint: NamingSamples` only in Clang presets | yes |
| `vendor` | `Vendor.py verify`, tamper test, smoke target (§9.6) | none | 600 | — | yes |
| `packaging` | `Tests/Packaging/` (Export.md): native Dist cases and container cases (where the release gate's container path cannot run, they are `NotVerified`, §10.1, Arch D46) | native Dist runtime; rootless podman (Arch D45) | 3,600 | `RUN_SERIAL` | opt-in |
| `perf` | `Tests/Perf/`, `Tests/Soak/` (§11) | discrete GPU, CPU | 3,600 | `RUN_SERIAL` | opt-in |
| `fuzz` | libFuzzer targets, exhaustive sweeps (§8.2) | none | 900 | `PROCESSORS 1` | opt-in |

Every doctest registration also sets `SKIP_RETURN_CODE 77` and `EXTRA_ARGS --no-intro=true --no-version=true`.
**Producers** require the `Coverage` fixture (§6.3). `PROCESSORS 4` equals `LP_NUM_THREADS`, so `-j` never
oversubscribes the CPU rasteriser. **First tests** (T27, Arch D106): the WP whose merge first registers a test with each
label is `lint` 2.3, `vendor` 2.1, `unit` and `fuzz` 2.2 (the float32 sweep), `editor` 4.1, `scenario` and `coverage`
4.6, `gpu` 5.2, `golden` 5.4, `feature` 5.6 (`Shell:`), `perf` 7.4, `export` 10.2 (`Player:`) and `packaging` 10.3;
`Scripts/TestLabels.json` (Type `TestLabels`, WP 2.3) holds the table in its order as `{FormatVersion,
Labels[{CreatesDevice, Default, FirstTestWorkPackage, Name}], Type}`, which `Lint: RunTests self-test` compares with
the `OX_TEST_LABELS` and `OX_TEST_DEVICE_LABELS` of `cmake/OnyxTesting.cmake`. `RunTests.py` lets a selected label
have no registered test only until its WP appears in a `Work-Package:` trailer on `main` or is the WP under test
(`OnyxWorkPackage.json`); after that a label without tests fails its step, and a step whose labels all have none is
`Empty`.

### 2.2 `cmake/OnyxTesting.cmake` (WP 2.0)
```cmake
ox_add_test_executable(OnyxGPUTests LABEL gpu SOURCE_DIRS GPU COVERAGE_PRODUCER
	COMPILE_DEFINITIONS VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1 VK_NO_PROTOTYPES) # PRIVATE definitions of the executable
ox_add_system_tests(FEATURE_SPEC "FeatureTest:*,Parity:*,PlayerShell:*,Shell:*"
	EXPORT_SPEC "Export*,Player:*,Trifall:*,Readme:*" # doctest wildcards; a lint test proves the partition
	REQUIRES_INPUT "Trifall:*" "Examples/Trifall/Project.oxproj") # Arch D118: in no spec while the path is absent
ox_add_helper_test(NAME "Sweep: every finite float32 round-trips" EXECUTABLE OnyxUnitTests HELPER Float32Sweep
	LABEL fuzz)
```
- `ox_add_test_executable` globs its sources (through `ox_filter_platform_sources`, Arch D88) and creates the target
  only once the glob finds a test source (Arch D109: no empty executable links test support before Core exists), links
  `OnyxTestSupport`, applies `ox_configure_executable` (the Windows UTF-8 + `longPathAware` manifest, the stack size,
  the sanitizer defaults of T26 and, on macOS, `ox_copy_moltenvk`, Arch D98, D100) and calls `doctest_discover_tests`
  with `TEST_LIST <Target>_<Label>_TESTS` and the scalar §2.1 properties only (`LABELS`, `TIMEOUT`, `PROCESSORS`,
  `SKIP_RETURN_CODE`, `FIXTURES_REQUIRED`) (T19). doctest forwards `PROPERTIES` as one flat list and re-emits each
  element as a separate `set_tests_properties` argument, so a list value would keep only its first element and the rest
  would become bogus name/value pairs [verified with the pinned scripts and CMake 4.4.3: the child saw the variables
  unset]. The list-valued properties (the §2.3 `ENVIRONMENT_MODIFICATION` and the §8.4 sanitizer option sets) are
  therefore written by `OnyxTesting.cmake` into `<build>/Tests/<Target>-<Label>-Properties.cmake`, a CTest script that
  runs `set_tests_properties(${<Target>_<Label>_TESTS} PROPERTIES ENVIRONMENT_MODIFICATION "<escaped list>")` and is
  appended to the directory's `TEST_INCLUDE_FILES` right after doctest's own include file, so it sees the discovered
  list. `ox_add_script_test` registers Python lints. `Tests/CMakeLists.txt` then includes every `Tests/**/Tests.cmake`
  (sorted glob, `CONFIGURE_DEPENDS`).
- The module's interface, with its synopses at the top of `cmake/OnyxTesting.cmake`:
  `ox_add_test_executable(<Target> LABEL <label> SOURCE_DIRS <dir>... [SOURCE_GLOBS <glob>...] [COVERAGE_PRODUCER]
  [COMPILE_DEFINITIONS <definition>...])` (directories and globs relative to `Tests/`), `ox_add_system_tests(...)`,
  `ox_add_helper_test(NAME <name> EXECUTABLE <Target> HELPER <helper> LABEL <label> [ARGS <argument>...]
  [WORKING_DIRECTORY <dir>] [PROPERTIES <name> <value>...])`, `ox_add_script_test(NAME <name> LABEL <label> SCRIPT
  <script.py> [ARGS …] [WORKING_DIRECTORY …] [PROPERTIES …])` and, for a `Tests.cmake` that calls `add_test` itself,
  `ox_apply_test_label(<test> LABEL <label> [COVERAGE_PRODUCER])`, which gives that test its label's §2.1 properties
  and §2.3 environment, and `ox_get_test_environment(<label> <outVariable>)`, the label's `ENVIRONMENT_MODIFICATION`
  list. A test registered without them lacks the environment that `RunTests.py`'s pre-check demands (T19).
- `ox_add_system_tests` discovers `OnyxSystemTests` once per spec (T2). `REQUIRES_INPUT <pattern> <path>` (Arch D118)
  drops `<pattern>` from its spec while the repository-relative `<path>` does not exist: the `Trifall:` cases (WP 12.1)
  read `Examples/Trifall/`, which only an agent run creates (Roadmap 12.5), so until then they compile with the rest,
  are registered by neither spec and carry no `OX_TEST_PENDING` marker, and the partition lint expects them in neither
  listing (§18). A `file(GLOB … CONFIGURE_DEPENDS)` on `<path>` makes the next build reconfigure when it appears or
  disappears, and the changed spec gives doctest's POST_BUILD discovery new file names (the pinned `doctest.cmake`
  hashes `TEST_SPEC` into them [verified]), so that build reruns the discovery.
- `OX_BUILD_TESTS` requires `OX_BUILD_EDITOR` (configure error), since `OnyxTestSupport` links `OnyxEditorLib`. Without
  Python ≥ 3.12 each script test is registered as a failing test ("Python 3.12 not found"), never dropped. Timeouts are
  multiplied by the build's factor (T15), which `_ox_get_test_timeout_multiplier(<sanitize> <msvcDebug> <outVariable>)`
  computes from `OX_SANITIZE` and whether the build is MSVC Debug: 3 under `OX_SANITIZE=Address;Undefined` and 10 under
  `Thread`, times 5 in an MSVC Debug build, one with `MSVC` true and `CMAKE_BUILD_TYPE` `Debug`, clang-cl included,
  since the Debug configuration and not the compiler makes it slow: the debug CRT (`/MTd`, Arch D20) with its checked
  iterators and debug heap, and `/Od /Ob0 /RTC1` (docs/Decisions.md, 3.amend-11). The factors multiply, though no
  preset combines them (`OX_SANITIZE` requires Clang without `MSVC`). A `unit` case gets 180 s under ASan, 600 s under
  TSan, 300 s in `windows-msvc-debug` and 60 s elsewhere. Any other `<sanitize>` value is a `FATAL_ERROR` that names it.

### 2.3 Environment (CTest `ENVIRONMENT_MODIFICATION`, CMake ≥ 3.22 [verified])

| Variable | Value | Labels | Why |
|---|---|---|---|
| `VK_LOADER_DRIVERS_SELECT` | `set:*lvp*` | lavapipe labels: gpu golden scenario feature export | Only lavapipe's ICD loads (Arch §16.2, RHI §5.2) |
| `VK_LOADER_LAYERS_DISABLE` | `set:~implicit~` | every device-creating label: gpu golden scenario feature export packaging perf | User implicit layers (overlays, capture tools) never join a test, the `packaging` players and the discrete-GPU `perf` runs (the soak included) too; the validation layer is explicit [verified]. Both loader filters make the loader emit one WARNING per ignored driver and per disabled layer (GENERAL, `pMessageIdName` "Loader Message"; three on the dev box, measured with the swapchain probe); `ValidationSink` logs exactly these at Info (T20, RHI.md §5.1) |
| `LP_NUM_THREADS` | `set:4` | lavapipe labels | Fixed rasteriser threading (Rendering §12) |
| `VK_LAYER_SETTINGS_PATH VK_LAYER_VALIDATE_SYNC VK_INSTANCE_LAYERS VK_ICD_FILENAMES VK_DRIVER_FILES ONYX_GPU` | `unset:` | lavapipe labels | Settings come from the application only (RHI.md §5.1) |
| `MESA_SHADER_CACHE_DIR` | `set:<TestOutput>/MesaShaderCache` | every device-creating label: gpu golden scenario feature export packaging perf | No writes into the user's home (Arch D110); Mesa's cache is multi-process safe |
| `XDG_CACHE_HOME` | `set:<TestOutput>/Cache` | every label (script tests through `ox_add_script_test`) | Any other cache that defaults to `~/.cache/` stays inside `TestOutput/` (Arch D110) |
| `TMPDIR` | `set:<TestOutput>/Tmp` (created at configure time) | every label | Temporary files stay inside `TestOutput/` (Arch §16.1): every script's `--self-test` puts its scratch directory there (it falls back to `build/Tmp/` only when `TMPDIR` names no directory inside the repository) |
| `PYTHONDONTWRITEBYTECODE` | `set:1` | every label | Script tests run from the repository root and import `Scripts/OnyxJSON.py`; no test writes `Scripts/__pycache__/` (Arch §16.1) |
| `ONYX_SETTINGS_DIR` | `set:<TestOutput>/Settings/CTest`; TestMain replaces it with `TestOutput/Settings/<pid>` when doctest starts a test run (`WriteEnvironmentVariable`, `GetCurrentProcessID`, Core.md §3.3); listings and other queries, such as the discovery's `--list-test-cases`, leave it alone, and a process that cannot set it exits 1 before its first case | every label | Arch §8.1; children inherit it, so a script that starts a windowed player (`RunSoak.py`) never reads or writes its `Settings.json` under `~/.config/` |
| `ONYX_TEST_WRITE_ROOTS` | `set:<TestOutput>`; TestMain checks it when doctest starts a test run and before a helper runs: unset or empty, it becomes `GetTestOutputDirectory()`, which the children inherit, and an inherited value must lie at or below that directory, both resolved as the guard resolves its root, so a parent may only narrow it; otherwise, or when the value cannot be set or resolved, the process exits 1 with a message before its first case or its helper. Listings and other queries, such as the discovery's `--list-test-cases`, leave it alone | every label | The test write guard (below): no Platform call of a test process, or of an Onyx child that inherits the variable, changes the tree outside `TestOutput/` (Arch §16.1; docs/Decisions.md, 2.amend-4, I-b) |
| Sanitizer options | §8.4 (two ASan sets: with LeakSanitizer for `unit editor`, `detect_leaks=0` for device-creating labels) | sanitizer presets | Arch D61 |

`ONYX_UPDATE_GOLDENS` and `ONYX_VALIDATION_ABORT` pass through (Arch §3.2). Every row is list-valued, so it reaches the
tests through the post-discovery script of §2.2 (T19); `RunTests.py` verifies each registered test's
`ENVIRONMENT_MODIFICATION` and sanitizer options over `ctest --show-only=json-v1` before running, including that every
test sets `XDG_CACHE_HOME`, `ONYX_SETTINGS_DIR`, `TMPDIR` and `ONYX_TEST_WRITE_ROOTS`, and every test of a
device-creating label `MESA_SHADER_CACHE_DIR`, at or below its preset's `TestOutput/` (§10.1), so a
`cmake/OnyxTesting.cmake` that lost one of them fails the step even when every test agrees with its property file;
TestMain checks the value of `ONYX_TEST_WRITE_ROOTS` in every test process, doctest runs and helpers alike.

**Test write guard** (docs/Decisions.md, 2.amend-4, I-b; `Platform/TestWriteGuard.h`, Core.md §3.1). In every build but
Dist, each Platform function that creates, changes or removes an entry reads `ONYX_TEST_WRITE_ROOTS` before its OS call;
while the variable names a directory, the write root, a change outside it ends the process before it happens: one
Critical log line names the function, the path as given, its resolved form and the root, the log is flushed and
`std::abort()` runs, so no cleanup can change the tree either. Unset or empty, the variable confines nothing. The
guarded calls are `FileSystem::WriteFileAtomic`, `Copy` (its target), `CreateDirectories` (each level before its
`mkdir`, so no parent above the write root is created; the write root itself may be created), `Remove`, `RemoveAll`,
`Move` (both paths), `AtomicFileWriter::Create` and `Commit` (the target and each temporary file before it is created,
the target again before the rename), Core's log-file hook `Detail::OpenFileForAppend` with its rollover, and the files
that `Termination::Install` prepares for removal (checked when `Install` runs: the handler that removes them must stay
async-signal-safe). A path is resolved physically, as the OS call will resolve it
(`NativeFileSystem::ResolveTreeChange`): made absolute without changing what it names (POSIX joins a relative path to
`getcwd()` and keeps every `.` and `..`, which the kernel resolves through links, and a trailing `/`; Windows takes
exactly the path that every Windows call receives: a drive or share path with `.` and `..` removed as text and a
trailing separator dropped except after a root, a rootless path made absolute by `GetFullPathNameW` first, and an input
that already has the `\\?\` or `\\.\` form with its segments as they are, `.`, `..` and a trailing separator included),
then the longest existing prefix of its parent is resolved through every link (`realpath`; `GetFinalPathNameByHandleW`
on Windows) and the rest appended as text. A root, a last segment `.` or `..` and a trailing `/` that the absolute form
keeps name a directory by an alias, so such a path is resolved whole that way: POSIX resolves a link before a trailing
`/`, while on Windows, which drops the separator of every other input, the call acts on a link there itself. A link at
the log file's path, which its open follows, resolves to its target. The change is inside when the result lies
at or below the resolved root by whole segments (`/T/Inside/x` lies below `/T/Inside`, `/T/InsideX` does not), the write
root itself only for `CreateDirectories`. Whatever cannot be resolved fails closed and counts as outside: a `.` or `..`
after a part that does not exist yet, a dangling link that the open would follow and create, a root that cannot be
resolved, every OS failure but not-found. The guard does not see a test's own OS calls, programs without Onyx's Platform
code (scripts, CMake), Dist builds, or a link that another process swaps between the check and the change, so the rules
of §3 still apply. The variable holds one absolute directory; making it a list of roots needs a `docs/Decisions.md`
entry.

### 2.4 Conventions
- **Names:** `Tests/Unit/<Module>/<Type>Tests.cpp` mirroring sources, `TEST_SUITE("<Module>")`, cases
  `"<Type>: <behaviour>"`, unique case-insensitively across the repository, printable ASCII only (0x20–0x7E: the pinned
  `doctestAddTests.cmake` reads the `--list-test-cases` output through `execute_process` and sets no policy, so on
  Windows CMake decodes the names in the console or ANSI code page, `ENCODING AUTO` before CMake 3.31 or while CMP0176
  is unset, and can register a name like `V0 → V1` garbled, whose `--test-case` filter then selects no case; so `->`,
  `-`, `...`, `<=` and `section 3.1` stand in for `→`, `−` or `–`, `…`, `≤` and `§3.1`, `x` for `×` only in a dimension
  (`5x5`) and `times` for a product, `·` or `×` in a formula (`Rz times Ry times Rx`), also in the names that the design
  documents quote; `docs/Decisions.md`, 2.amend-5, J-f, and 3.amend-3), free of `*` and `?` (they are
  `--test-case` filters; `RunTests.py` checks these three rules, §10.1) and of `;`: the pinned `doctestAddTests.cmake`
  reads the `--list-test-cases` output as a CMake list, so `"A: b; c"` would register the tests `A: b` and ` c`, each
  of which selects no case and passes while the case never runs [verified in WP 2.2]. A case joins its clauses with
  `,`, `while` or `and` instead. `RunTests.py` sees only the registered parts, so the source scan of rule F18
  (`CheckFiles.py`, §9.5) rejects the `;`, and with it a case name of any other form than string literals.
- **Determinism:** constant seeds (base 1234; property tests use `1234 + i` and print it); injected clocks; rule F9
  bans clock and `rand` APIs in `Tests/{Unit,Editor,GPU,Golden,System}/`.
- **Output** only under `build/<preset>/TestOutput/` (`Temp/ Tmp/ Logs/ Golden/ Fixtures/ Coverage/ Scenarios/ Fuzz/
  Perf/ Settings/ MesaShaderCache/ Cache/ CI/ CI-<job>-<n>/ Gate-<gate>-<n>/ JUnit.xml Summary.json`; a `--ci-job` step
  directory also holds the step's `Configure.log`, `Build.log` or `Command.log`, §10.1; `Tmp/` is the `$TMP` of manual
  commands, Roadmap §0); fixture projects are copied there before use. A case changes the tree only inside its
  `TempDirectory` (§3, S1), while the test support's own outputs (`Summary.json`, `JUnit.xml`, logs, golden images,
  the candidates of generated fixtures in `Fixtures/` (§3), coverage dumps, warnings, settings, caches) go to the
  directories of this list; the test write guard (§2.3) stops a Platform call that would change the tree outside
  `TestOutput/`.
- **Independence:** one process per case; file-local helpers in anonymous namespaces (`misc-use-internal-linkage`).
  **No retries:** a flaky test is a bug, fixed or reverted before the next commit.
- **Skips** only for an absent host capability (§15), never for missing features. **Expected errors** are declared
  with `LogCapture` (T6); validation messages are error-level (RHI.md §5.1).
- **Doctest children** (WP 2.4): a case that proves a failure path of doctest mode itself (an unexpected error log, an
  unmet `LogCapture` expectation, a failed check in a `TempDirectory`, an assertion off the doctest thread) runs a
  sibling case of its file, named `<Type>: child …` and decorated with a plain `* doctest::skip()`, in a child process
  (`--test-case=<name> --no-skip`; `RunDoctestChild` in `Tests/Unit/Support/ChildProcess.h`) and checks how it ends.
  Discovery never registers a child, and unlike `OX_TEST_PENDING` no scan sees a plain skip decorator, so reviews
  check that each one decorates a child that a case of the same file runs.
- **Pending tests** (T17): `TEST_CASE("<Type>: <behaviour>" * OX_TEST_PENDING("N.k"))` compiles the case with
  doctest's skip decorator (`::doctest::skip`, whose argument is the value of an immediately invoked `noexcept` lambda
  whose `static_assert` checks the form `N.k`, so the static initializer that registers the case calls nothing that may
  throw and needs no `NOLINT` for clang-tidy's bugprone-throwing-static-initialization), so the discovery's
  `--list-test-cases`, which the pinned `doctestAddTests.cmake` runs without `--no-skip`, never lists it and CTest never
  registers it (CMake filters nothing itself); `RunTests.py` finds the pending cases through
  `Scripts/CheckFiles.py pending --json`, the source scan of rule F13 (no executable's listing can name the WP: the
  marker compiles to `::doctest::skip(true)`), lists them under `Pending`, fails `--gate wp` when `N.k` appears in a
  `Work-Package:` trailer on `main`, and fails `--gate phase` and `--gate release` on any marker.
- **Input-dependent tests** (Arch D118): a test that reads an agent run's output is registered only while that output
  exists, so it needs no `OX_TEST_PENDING` marker: the `Trifall:` system cases through `REQUIRES_INPUT` (§2.2) and
  `Lint: Trifall provenance` through its own `Tests.cmake` under the same condition on
  `Examples/Trifall/Project.oxproj` (its self-test is always registered, §18). Until a run adds that input, their
  proofs hold through the standing `NotVerified` entry (§10.4).

## 3. `OnyxTestSupport`

STATIC (Arch §3.1), namespace `Onyx::Testing`, include root `Tests/` (`"Support/GPU/GPUTestFixture.h"`); links `Onyx`,
`OnyxTools`, `OnyxEditorLib`, `OnyxStbImage`, doctest. Module helpers live in `Tests/Support/<Module>/`, owned by their
modules' WPs: `Scene/NonDefaultValues.h` WP 3.4, `Physics/` (`PhysicsFixture`) WP 8.2, `Audio/` (tone generator) WP 8.3,
`ScriptTestHost` WP 9.0; the editor GUI harness `EditorGUI*`: header WP 11.0, implementation WP 11.1.
`JSONSchemaValidator.h` (WP 3.4) checks a JSON value against a generated schema of the Arch D39 subset, reporting every
violation with its JSON Pointer and failing on any keyword outside the subset (Scene.md §15 component law; Automation.md
§22's Registry case; Editor.md's action exemplars): `Create` fails with `Unsupported` for a keyword outside the subset,
a boolean schema or a schema as `additionalProperties`, and with `InvalidArgument` for a subset keyword of the wrong
form; values that JSON text cannot hold (NaN, an infinity, a string or key that is not well-formed UTF-8, a binary or
discarded value) are violations whatever the schema; and `enum`, the bounds, the counts and the lengths compare exactly,
through `Utils::CompareJSON` (docs/Decisions.md, WP 3.4, V-aa). Shared fixture data:
`Tests/Data/Projects/{Empty,Scene,Play}` WP 4.0 (frozen; 4.1–4.6 use them in parallel; `Empty` is a `Project.oxproj`
whose start scene has no entity, committed with its `.meta` files, so players run a copy uncooked),
`Tests/Data/{Core,Platform}/` WPs 2.2 and 2.4, `Tests/Data/Script/` WP 9.1, `Tests/Data/Projects/PlayerStatic/` WP 6.5.
Tests that include a module's `Internal/` headers live under that module's `Tests/Unit/<Module>/` and link its
third-party targets (Arch D28): `Tests/CMakeLists.txt` (WP 2.1) gives `OnyxUnitTests` PRIVATE `glfw`, `Vulkan::Headers`,
`nvrhi_vk`, `Jolt::Jolt`, `OnyxLua`, `OnyxSol2`, `OnyxMiniaudio`, `OnyxStbRuntime`, `OnyxCgltf` (`cgltf_decode_uri`,
Assets.md §13), `OnyxMikkTSpace` and `OnyxShaderTools` (the `ShaderCompiler` cases, RHI.md §15), and `OnyxGPUTests`
PRIVATE `glfw`, `Vulkan::Headers`, `nvrhi_vk` and `OnyxShaderTools` (`ShaderBindings` and `BindingProbes` recompile
shaders with reflection, RHI.md §15); both compile with `VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1 VK_NO_PROTOTYPES` (Arch
§3.2). EnTT and NVRHI come with `Onyx`, stb_image with `OnyxTestSupport`. `Vendor/Integration/DoctestImpl.cpp` holds
`DOCTEST_CONFIG_IMPLEMENT`, so no Onyx file defines a non-`OX_` macro.

```cpp
// Tests/Support/: Testing.h, LogCapture.h, TempDirectory.h, FixtureFile.h (WP 2.0); GeneratedFixture.h (3.amend-4);
// JSONSchemaValidator.h (3.4); EditorFixture.h, ProcessRunner.h, CoverageRecorder.h (4.0, implemented by 4.1);
// GPU/GPUTestFixture.h (5.0, 5.2); Image/, Golden/ (5.0, 5.4)
namespace Onyx::Testing {

	// Reads a committed fixture (repository-relative path) with the standard library only, so Core's tests (WP 2.2)
	// run before Platform's FileSystem exists (it stays a stub until WP 2.4, Roadmap Phase 2); every later test reads
	// fixtures through Platform. Binary, whole file; NotFound or IOError with the path.
	Result<std::string> ReadFixtureFile(std::string_view repositoryPath);

	// Checks a generated fixture ("Generated fixtures" below): true for equal bytes; for a missing or different file
	// writes the candidate <TestOutput>/Fixtures/<repositoryPath>, records one MESSAGE with the command that promotes
	// it and returns false. Asserts a path below Tests/ and a running doctest case.
	[[nodiscard]] bool CheckGeneratedFixture(std::string_view repositoryPath, std::span<const std::byte> bytes);

	// TestMain's assert handler throws AssertionFailure (Core.md §2.1) on the doctest thread; on any other thread it
	// logs, flushes and aborts, so the process fails.

	// "<TestExecutable> --onyx-helper <Name> [arguments]" runs a registered helper instead of doctest and exits with its
	// return value: child processes, sweeps and benchmarks (Core.md §9). A helper that failed the test (ReportFailure,
	// a failed doctest assertion, an unexpected Error or Critical entry, an escaped exception) exits 1 whatever it
	// returned (T6). Names are unique (asserted); OX_TEST_HELPER registers each under its C++ identifier, PascalCase by
	// the naming lint (Float32Sweep, AtomicWrite).
	inline constexpr int SkipExitCode = 77;           // CTest's SKIP_RETURN_CODE (§2.1)
	inline constexpr int HelperUsageExitCode = 2;     // A helper call that names no registered helper, or none
	inline constexpr std::string_view HelperOption = "--onyx-helper"; // The first argument of a helper call
	using HelperFunction = int (*)(std::span<const std::string_view> arguments);
	// noexcept: it runs in static initializers (clang-tidy bugprone-throwing-static-initialization)
	bool RegisterHelper(std::string_view name, HelperFunction helper) noexcept;
	#define OX_TEST_HELPER(name) /* defines static int name(std::span<const std::string_view>) and registers it */
	// A pending case (§2.4, T17): doctest's skip decorator. A static_assert inside a noexcept lambda rejects a
	// workPackage other than "N.k", so registering a marked case calls nothing that may throw and needs no
	// clang-tidy suppression
	#define OX_TEST_PENDING(workPackage) \
		::doctest::skip([]() noexcept { \
			static_assert(::Onyx::Testing::Detail::IsPendingWorkPackage(workPackage), \
				"OX_TEST_PENDING takes a work package such as \"2.4\""); \
			return true; \
		}())

	const std::string& GetTestOutputDirectory(); // Compiled-in absolute paths: build/<preset>/TestOutput,
	const std::string& GetRepositoryDirectory(); // the source root (fixtures, goldens)
	const std::string& GetBinaryDirectory();     // and build/<preset>/bin (OnyxEditor, OnyxPlayer, Resources/)

	// Exits 77 (CTest SKIP) after flushing logs and writing coverage dumps; only for an absent host capability (§2.4).
	[[noreturn]] void SkipProcess(std::string_view reason);

	// For test support code (TempDirectory, LogCapture, fixtures), not for cases. Testing.h:
	namespace Detail {
		// FAIL_CHECK at the running case's TEST_CASE line on the doctest thread inside a case; elsewhere (other
		// threads, helpers, between cases) a stderr line naming the test, and the process exits 1 after the run
		void ReportFailure(std::string_view message) noexcept;
		std::string GetCurrentTestName(); // The running case, the helper in a helper process, "" between cases
		bool HasCurrentTestFailed();      // A failed check, FAIL, escaped exception or ReportFailure (TempDirectory)
		// OX_TEST_PENDING's "N.k" check: true exactly for digits, '.', digits
		consteval bool IsPendingWorkPackage(std::string_view workPackage) noexcept;
	}
	// LogCapture.h, for TestMain: T6's check of the entries since the last one (after each case) and the final check
	// at exit (live captures, Error or Critical entries evicted before any check read them). Main thread.
	namespace Detail {
		void CheckUnexpectedLogErrors();
		void FinishLogChecks();
	}

	// Scoped expectations over every logger and thread, made and destroyed on the doctest thread; unmet ones fail the
	// case at scope exit. An Error or Critical entry that no capture expects fails the case when a capture's end finds
	// it (each end checks the entries so far outside live captures), else the process after the case (exit 1; T6).
	class LogCapture
	{
	public:
		LogCapture();
		~LogCapture();
		// Exactly count entries at exactly level (not "at least"), from any logger, whose message contains
		// substring, so a doubled log line fails
		void Expect(LogLevel level, std::string_view substring, uint32_t count = 1);
		std::vector<LogEntry> GetEntries(LogLevel minimumLevel = LogLevel::Trace) const;
	};

	// TestOutput/Temp/<case>-<pid>-<n>/, removed after a passing case and kept after a failing one (TestMain's doctest
	// listener records failed assertions). Platform FileSystem only (Arch §8.1). Main thread.
	class TempDirectory
	{
	public:
		TempDirectory();
		~TempDirectory();
		const std::string& GetPath() const;
		Result<void> CopyFrom(std::string_view repositoryPath, std::string_view destination = ""); // Never follows links
	};

	struct EditorFixtureSpecification
	{
		std::string Project = "Empty"; // Copy of Tests/Data/Projects/<Name> (Empty, Scene, Play); "" = no project
		bool UseGPU = false;           // gpu and golden labels: share the GPUTestFixture device; else --gpu none
		uint64_t UUIDSeed = 1;         // Reproducible edit-time UUIDs (Automation.md A17)
	};

	// In-process headless editor: EditorContext (Host Headless, ManualClock), CommandExecutor and the default registry
	// (CommandDomains), origin Test. editor.shutdown disposes the context instead of exiting. Main thread.
	class EditorFixture
	{
	public:
		explicit EditorFixture(const EditorFixtureSpecification& specification = {});
		Result<JSON> Execute(std::string_view command, const JSON& params = JSON::object());
		JSON Run(std::string_view command, const JSON& params = JSON::object()); // FAIL_CHECK on an error result
		JSON CaptureState() const; // Canonical open scene, ProjectSettings, every .oxmat and .oxprefab (undo laws)
		const EditorContext& GetContext() const;
		ManualClock& GetClock();
	};

	// Children on Platform's Process (Core.md §3.3). ProcessRunSpecification {Program (bin-directory name or absolute),
	// Arguments, Environment (over §2.3), WorkingDirectory (empty = new TempDirectory), TimeoutMs = 600000};
	// ProcessRunResult {Exit, Stdout, Stderr (also TestOutput/Logs/<Program>.<pid>.stderr), Pid}. Main thread.
	class ProcessRunner
	{
	public:
		static Result<ProcessRunResult> Run(const ProcessRunSpecification& specification);
		// OnyxEditor --headless --rpc-stdio --gpu cpu --validation --project <directory>, with a JSON-RPC client
		static Result<Scope<EditorProcess>> StartEditor(std::string_view projectDirectory);
	};

	class EditorProcess
	{
	public:
		Result<JSON> Call(std::string_view method, const JSON& params = JSON::object()); // RPC error → Error with data
		uint32_t GetPid() const;
		Result<ProcessRunResult> Close(); // Closes stdin, waits ≤ 10 s, then kills; a nonzero exit is an error
	};

	// Base of every GPU case (TEST_CASE_FIXTURE): one lazy headless device per process, driverID 13 (ONYX_GPU outside
	// CTest), Khronos layer with sync validation, NVRHI wrapper (Arch §16.2). Construction snapshots the validation
	// count; destruction waits for idle and FAIL_CHECKs every new message. No lavapipe → SkipProcess; no layer → FAIL.
	class GPUTestFixture
	{
	public:
		GPUTestFixture();
		~GPUTestFixture();
		GraphicsDevice& GetDevice();
		Result<Image> ReadImage(nvrhi::ITexture* texture); // RHI.md §6 ReadTexture + ConvertToImage
		static void ReleaseSharedDevice();                 // For cases that create their own device (RHI.md §15)
	};

	// Image/ImageCompare.h is Rendering §12's sketch verbatim (ImageDiffThresholds 4 / 0.2 % / 0.5, ImageDiffResult,
	// CompareImages with the |delta| x 8 heat map) over RGB channels: outputs are opaque. A size mismatch fails, never
	// asserts. CheckGolden compares with Tests/Golden/Images/<Suite>/<name>.png, Suite = the calling file's directory
	// relative to Tests/ without a leading "Golden/" (§4.2); an overriding threshold needs a justification comment.
	// Outside the golden label (feature, export) it compares only when the adapter's driverInfo equals the manifest's,
	// else writes the image and records GoldenNotCompared (T25). Every call writes
	// TestOutput/Golden/Results/<Suite>/<name>.json (Type GoldenResult {Compared, Passed, TestCase}) for RunTests.py's
	// requirement proofs and feature-matrix check, which count it only when that TestCase passed in the gate.
	void CheckGolden(std::string_view callingFile, std::string_view name, const Image& actual, const AdapterInfo& adapter,
		const ImageDiffThresholds& thresholds = {});
	#define OX_CHECK_GOLDEN(name, image, adapter, ...) \
		::Onyx::Testing::CheckGolden(__FILE__, name, image, adapter __VA_OPT__(, ) __VA_ARGS__)

	// TestOutput/Coverage/<Kind>.<Pid>.json (".<n>" when a reused pid's file exists), canonical, atomic (§6.2).
	// A run's test results go to Coverage/TestCases.<Producer>.<pid>.json, Type TestCaseRecord {MainRun, Pid,
	// Producer, TestCase (the doctest case that records it), Tests (the Test API report: PlayerReport.Tests or
	// play.get_state's)}; mainRun is true only for the editor and player main runs of the §5.3 FeatureTest cases and
	// false for error-path sessions, whose records never decide a FeatureTest entry (§6.3).
	class CoverageRecorder
	{
	public:
		static Result<void> Write(const CoverageDump& dump);
		// PlayerReport.Coverage (--coverage) and its Tests as a TestCaseRecord
		static Result<void> RecordPlayer(const JSON& playerReport, uint32_t pid, bool mainRun);
		// script.get_api_coverage {OnlyMissing: false}; play.get_state {IncludeTestCases} after the session
		// stopped as a TestCaseRecord; component.list_types as Coverage/ComponentTypes.json (Type ComponentTypes
		// {Components}), the FeatureMatrix component universe. The import and render-pass universe,
		// Coverage/FeatureUniverse.json, is not recorded here: the Feature Test harness (T/System/Feature/, WP 10.4)
		// writes it in-process (§6.3)
		static Result<void> RecordEditor(EditorProcess& editor, bool mainRun);
		static void WriteProcessDumps(); // TestMain at exit in producer executables: this process's Commands dump
	};

}
```

**Test processes** (WP 2.4). Before any case or helper runs, TestMain turns off what a crash would leave behind or wait
for, since tests crash on purpose (the `Crash` helper, sanitizer reports, Core's default assert handler) and no core
dump may land in the system's crash store outside the repository (docs/Decisions.md, WP 2.4, G-a): on Linux the soft
core-file limit becomes min(1, hard), the value at which the kernel also drops a dump that `core_pattern` pipes to a
program, and the process non-dumpable (`PR_SET_DUMPABLE` 0); on macOS the soft limit becomes 0; on Windows a crash and
`abort()` (exit code 3) end the process without a dialog, and a debug CRT's error or assertion report is written to
stderr instead of a dialog and returns to its caller (`SetErrorMode` adds
`SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX`, `_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT)`, and
under `_DEBUG` `_CRT_ERROR` and `_CRT_ASSERT` in file mode to stderr). A process that cannot make a setting prints the
reason and exits 1. Doctest's own Windows handler changes the CRT report settings inside every case, so only a helper
child proves TestMain's settings. A report type counts as off when its mode has `_CRTDBG_MODE_FILE` without
`_CRTDBG_MODE_WNDW`, the process has a usable standard-error handle, and the report file is that handle, which the debug
UCRT appears to keep for `_CRTDBG_FILE_STDERR`, or that value itself; a second helper child, `TestMainDebugReports`,
proves by behaviour that its CRT error and assertion reports reach its stderr and return 0, without a dialog
(docs/Decisions.md, 2.amend-6, N-d). Doctest's POSIX crash handler is not async-signal-safe, so ThreadSanitizer would
end the one doctest child that crashes on purpose, `TestMain: child that fails an assertion off the doctest thread`,
with its exit code 66 instead of the `SIGABRT` that its parent expects; that child runs with `report_signal_unsafe=0`
appended to `TSAN_OPTIONS` (`KI-2.4-8`), and every other test process keeps the report. `ReadFixtureFile` reads in
64 KiB chunks and compares the count with the size the file reported, so a directory is `IOError` with every C library.

**Test safety** (docs/Decisions.md, 2.amend-4, I-c). Tests change the file tree on purpose, and a regression proof
reverts a fix on purpose, so four rules keep both behind two layers; reviews check them (skill `onyx-review`):
- **S1, temporary paths only.** A test case changes the tree only inside its `Testing::TempDirectory`: every call that
  changes the tree (creates, writes, removes, moves or renames: `FileSystem::WriteFileAtomic`, `Copy`,
  `CreateDirectories`, `Remove`, `RemoveAll`, `Move`, `AtomicFileWriter`, a helper child's writes) gets only paths
  inside it. The `TempDirectory`s that the case's helper and doctest children create for themselves, beside its own in
  `<TestOutput>/Temp/`, count as the case's: it inspects or removes one only after it `REQUIRE`s that exact path, as
  `TempDirectory: unique per case, removed after a pass, kept after a failure` does. The test support's own outputs
  (`Summary.json`, logs, golden images, the candidates of generated fixtures, coverage dumps, warnings, settings,
  caches) stay below `build/<preset>/TestOutput/` in the directories of §2.4; only the cases of
  `CheckGeneratedFixture` itself remove candidates, by the exception that "Generated fixtures" below states. A refusal
  test may name a path outside its `TempDirectory` only while the process's write root is narrowed to that
  `TempDirectory` or a directory in it, which the case `REQUIRE`s first, so a refusal that regressed aborts before any
  change; S3's root cases are of this kind. An agent's own file commands in the shell (`rm`, `mv`, `cp`, `mkdir`,
  redirections) create, change or delete files only below the checkout's `build/` and `.cache/` directories (scratch in
  `$TMP`), never through a variable that may be empty (`rm -r "$OUT"/*` with `OUT` empty names every entry of `/`); the
  documented tools (`Format.py`, `cmake`, `RunTests.py`) write where their contracts say. The test write guard (§2.3)
  confines Platform calls to `TestOutput/`, which parallel cases share, so it backs this rule without replacing it.
- **S2, one layer at a time.** A regression proof, which shows that a test fails with the old code, never disables,
  reverts or weakens a safety check (the root refusal, the test write guard, the `O_NOFOLLOW` walk of `RemoveTree` and
  of recursive listings, `PrepareEntryPath`'s `.` and `..` refusal) unless it is confined: it runs only `TempDirectory`
  tests, every other layer stays on, and it never disables two at once.
- **S3, a second layer behind every safety refusal.** A test that creates or inspects an outside target, an entry
  outside its write root that a call under test could change, puts the write root and that target in one
  `TempDirectory`; a path that a case names only for a refusal, or only for a call that changes nothing
  (`NativeFileSystem::CheckTreeChange`, `GetRootForm`), and neither creates nor inspects follows S1 instead. `Remove`,
  `RemoveAll` or `Move` of a file-system root runs only in a process where the test write guard is active and narrowed,
  which the case `REQUIRE`s first (`ONYX_TEST_WRITE_ROOTS` names a directory below the test output directory, never that
  directory itself), and where a `NativeFileSystem::SetTreeWalkHook` hook that calls `std::abort()` is installed, so
  nothing can be removed even if the refusal regressed.
- **S4, no throwing helper inside a check.** doctest's `CHECK` evaluates its expression inside `try { … } catch (...)`
  and records an exception as a failed check, so a helper whose `REQUIRE` or `FAIL` fails inside a `CHECK` does not
  stop the case, which goes on to its next call, perhaps one that changes the tree. A helper that a `CHECK` calls
  returns what failed (`GetErrorCode` a `std::optional<ErrorCode>`, a listing helper the error in angle brackets) or
  records it with `FAIL_CHECK`, and never throws; a helper that `REQUIRE`s or `FAIL`s is called as a statement.

**Generated fixtures** (docs/Decisions.md, 3.amend-4). A binary fixture enters the tree only by this route, since a WP
agent's shell commands change only `build/` and `.cache/` (S1; skill `onyx-work-package`, rule 6), an agent's file
tools write text only, and tests change only `TestOutput/` (§2.3):
- **Definition.** A generated fixture is a committed file below `Tests/` whose exact bytes a committed generator
  produces deterministically from Onyx-authored data: fixed integers and seeds, no clock, no third-party bytes and no
  dependence on the host, so every platform, compiler and C library gives the same bytes (integer arithmetic or
  literal tables, as Assets.md A10 converts sRGB, never a math-library function whose result can differ between C
  libraries, such as `std::sin` or `pow`). A binary fixture is always a generated fixture; a text fixture may still be
  written directly. The Feature Test's own binary assets (§5.1, WP 3.5) and the binary negative fixtures of
  `Tests/Data/<Kind>/Corrupt/` (§8.1), whose generators write their defects, are generated fixtures. Golden images
  keep their own update path (§4.2, D75); the robustness corpora (§8.1, §8.2), whose inputs come from fuzzing rather
  than from a generator, lie outside this rule; and Phase 2's binary files under `Tests/Data/`
  (`Core/ImagePattern.png`, `Platform/Support/{AllBytes,Empty}.bin`, `Platform/VFSTree/**/*.bin`) predate it and stay
  as they are.
- **Generator.** One test case per fixture, or per set of fixtures that one generator writes, builds the bytes and
  checks each file with `CHECK(CheckGeneratedFixture(repositoryPath, bytes))` (`Tests/Support/GeneratedFixture.h`).
  Equal bytes pass. A missing or different file fails the case: the bytes go atomically to the candidate
  `TestOutput/Fixtures/<repositoryPath>`, a test-support output like a golden's `.actual` image (§2.4), and one doctest
  `MESSAGE` names the path, the reason (missing, or both sizes and the first differing byte offset), the candidate and
  the command that promotes it. The path is asserted to be one that the script accepts (below `Tests/`, a valid
  project path, no name that starts with `.`); the check logs nothing and writes nothing else. A generator case
  neither removes a candidate nor narrows the write root, under which writing a candidate ends the process (§2.3).
- **Removing candidates** (an exception to S1). Only the cases that prove `CheckGeneratedFixture` itself
  (`Tests/Unit/Support/GeneratedFixtureTests.cpp`) remove candidates: each removes the candidates of its own
  repository paths, which no other case names and which its own calls and children write, with `FileSystem::Remove`
  (never `RemoveAll`), when the case starts (a killed run may have left one) and when it ends, and only after it
  `REQUIRE`s that the path lies below `<TestOutput>/Fixtures/Tests/`, so no case leaves a candidate for a run of the
  script without PATHs. The cases of that file whose calls must write nothing narrow the write root to a
  `TempDirectory` instead, which they `REQUIRE` first (S1), so a check that regressed ends the process before it
  writes.
- **Promotion** only through `python3 Scripts/PromoteFixtures.py --preset <preset> [--list] [PATH ...]`, run as
  `Format.py` is run and never replaced by `cp`. It copies each candidate of `build/<preset>/TestOutput/Fixtures/` (or
  each named one) whose file is missing or differs over its repository path, atomically and byte for byte, creates
  missing directories below `Tests/` only, prints each path with its size and SHA-256 and deletes nothing; `--list`
  copies nothing. Nothing removes a stale candidate either (one that an earlier generator or a killed run left), so an
  agent names the paths that the messages of the failing cases give, or runs `--list` before a run without PATHs. It
  skips the names below `Fixtures/` that start with `.` (the temporary files of atomic writes). Before it copies
  anything it refuses, with exit code 1 and the path named, a path outside `Tests/`, an empty, `.` or `..` segment, a
  backslash, a name that starts with `.` (in a named PATH) or that Windows cannot hold, a link or junction on the
  candidate's path from `Fixtures/` down or on the target's path in the tree, and a candidate or target that is not a
  regular file or cannot be read.
- **Commit.** The generator and the bytes that it produced land in the same commit, so its case passes on every commit
  that holds the file; a changed generator promotes its fixtures again in the commit that changes it.
- **Review.** The reviewer reads the generator rather than the bytes: Onyx-authored data only, determinism, the
  format, and a check of every file that it writes.
- Tests: `GeneratedFixture: ...` (`Tests/Unit/Support/GeneratedFixtureTests.cpp`) and
  `Lint: PromoteFixtures self-test`, which proves every refusal and the copy in scratch repositories.

**Warnings for the run summary.** A test process with a warning for `Summary.json` (`GoldenDriverMismatch` and
`GoldenNotCompared` from `CheckGolden`, WP 5.4; `ExpectationNotCompared` from the `ScenarioRunner`, WPs 4.6 and 8.4)
writes one document of Type `TestWarning` `{FormatVersion: 1, Kind, Message, Type}` per warning into its preset's
`TestOutput/Warnings/`, under a file name unique to the process (`<pid>-<n>.json`) and atomically (a dot-file
temporary renamed into place, Arch §8.1, §8.3). `RunTests.py` (WP 2.3) collects them into `Warnings` after each step
(§10.2), so the producers write files only and the runner needs no change when they arrive. A doctest process finds
the directory through `GetTestOutputDirectory()`; how the `scenario` label's `OnyxEditor run` process finds it is WP
4.6's to define (for example an `ONYX_TEST_WARNINGS_DIR` entry of that label's environment, which an orchestrator
amendment adds to `cmake/OnyxTesting.cmake` and the environment pre-check then compares like every entry).

## 4. GPU and golden policy

### 4.1 Rules
- GPU cases derive from `GPUTestFixture`; any validation or NVRHI warning or error fails the case; a missing layer
  fails; a missing lavapipe skips (77), and `--ci` turns that into a failure (Arch §16.2, D23). The negative
  meta-tests (invalid `pNext`, missing barrier, write-after-write hazard, disabled layer, no lavapipe) are RHI.md §15's
  `ValidationProbe` cases, run as `--onyx-helper` children.
- **Numeric GPU tests** compare against CPU references with stated tolerances and never use images; they also run on
  real GPUs outside CTest (`ONYX_GPU=discrete build/<preset>/bin/OnyxGPUTests`).
- **Goldens** (Arch §16.3, Rendering §12): lavapipe only (`CheckGolden` fails on any other `DriverID`); `Test` preset,
  MSAA 4x, manual exposure, fixed time and frame index; 256² per feature, 640×360 for scenes (Editor.md's window
  golden is 1280×720); failures write `TestOutput/Golden/<Suite>/<Name>.{actual,diff}.png`. A comparison inside a
  `feature` or `export` case (the Feature Test's final frame, ExportParity) runs only where lavapipe's `driverInfo`
  equals the manifest's (T25); the `golden` label always compares; the `packaging` repeats of the parity procedure
  compare hashes only (Export.md §11).

### 4.2 Golden files and the update workflow
`Tests/Golden/Images/<Suite>/<Name>.png` plus a manifest sidecar `<Name>.json` per image, so parallel updates never
share a file:
```json
{ "DriverInfo": "Mesa 26.2.4 (LLVM 23.1.2)", "DriverName": "llvmpipe", "FormatVersion": 1, "Height": 256,
	"Type": "GoldenManifest", "Width": 256 }
```
- A `DriverInfo` mismatch warns (doctest `MESSAGE`, `Summary.json` `Warnings`); the comparison still decides. A
  missing golden fails ("run with ONYX_UPDATE_GOLDENS=1") and writes the actual image.
- `ONYX_UPDATE_GOLDENS=1 python3 Scripts/RunTests.py --labels golden` rewrites missing or mismatching goldens and
  sidecars, leaves matching files untouched and fails every golden case ("updated, re-run"); `--ci` refuses it (exit
  2). Goldens that a WP's code change produces or changes belong to that WP's squash commit, whose body names the
  suites, the reason and the Mesa version; the reviewer opens every changed `.diff.png` (T22, Arch D75). A separate
  commit `Tests: Update <Suite> goldens` (`Work-Package: env-<date>`, its own review record) exists only for an
  environment refresh (a Mesa or LLVM update) with no code change.

### 4.3 Inventory (owners' test tables are authoritative)

| Phase | Goldens (`Suite/Name`) | Numeric GPU tests (`gpu`) |
|---|---|---|
| 5 | `Triangle/Triangle`, `ImGui/DemoWindow` (RHI.md §15) | Device windowed (GLFW Null) and headless; clear and buffer readback exact; readback ring; timers; 150 swapchain frames with 2 resizes; ImGui texture lifecycle; `ShaderBindings` reflection over every `OX_REGISTER_PIPELINES` registration (subset rule); validation probes |
| 6 | `Renderer/Lighting/{SphereGrid, NormalTangentMirror, AlphaBlendMode, TextureTransform, EmissiveStrength, MSAAEdges, TransparencyOrder, TintedInstances}`, `Renderer/Environment/{StudioSky, OutdoorSky, ConstantAmbient, BackgroundColor}`, `Renderer/Post/Tonemap{None, PBRNeutral, AgX}`, `Renderer/UI/{SDFTextSizes, AnchorsPivots}`, `Renderer/Debug/LinesXRay` (all generated by 6.5, Roadmap Phase 6), `Scenes/PlayerStatic` (the static project `Tests/Data/Projects/PlayerStatic`, so later phases never change it; Renderer.md §22, Runtime.md `PlayerScreenshot`) | White furnace ±2 %; DFG LUT ≤ 1e-3; exact cube-face round trip; constant-environment irradiance and prefilter ≤ 0.5 %; cluster masks equal the CPU reference; two renders byte-identical; bad data validation-clean; each set probe's reflection equals its layout table (WP 6.0, RHI.md §15) |
| 7 | `Renderer/Shadows/{CascadeBlend, SpotAtlas, PCF3x3, PCF5x5, PCF7x7}`, `Renderer/AmbientOcclusion/{GTAOOn, GTAOOff, GTAOOrthographic}`, `Renderer/Bloom/Bloom`, `Quality/Preset{Low, Medium, High, Test}`, `Quality/DebugView<Name>` × 9 | Shadows (Renderer.md §10): no acne at normal and 80° incidence in every cascade, blend band and a spot tile; contact within one texel (no peter-panning); 10–90 % penumbra widths 1.66 / 2.76 / 3.87 texels ± 0.5. GTAO (Renderer.md §11): flat planes ≥ 0.98; corner and box-on-plane against a CPU reference (MAE ≤ 0.06, p95 ≤ 0.12); off = 1. Auto exposure +4 EV within 2 % in ≤ 120 frames and the −4 EV curve; MSAA and anisotropy requests on lavapipe clamp to the highest sample count its masks report at or below the request and to `maxSamplerAnisotropy` (values read from the device: Mesa releases differ; exact values only with fake caps in unit tests) |
| 10 | `Player/ErrorScreen` (Runtime.md), `System/Feature/Final` (§5; owned with `Tests/System/Feature/`, 9.5 then 10.4) | — |
| 11 | `Editor/{Grid, SelectionOutlineVisibleAndOccluded, ColliderAndLightLines}`, `EditorWindow/DefaultLayout` (Editor.md §16) | Picking at a known pixel; icon before GPU pick; overlay reflection; GUI smoke 300 frames |
| 12 | `System/Trifall/Score` (Roadmap 12.5, owned with `Tests/System/Trifall/`; made only from a passing Trifall run, Arch D118) | — |

## 5. Feature Test

### 5.1 Project (`Tests/FeatureTest/`, a real Onyx project; Arch §16.4)

| Path | Content |
|---|---|
| `Project.oxproj` | `Name` `FeatureTest`, start scene `Assets/Scenes/FeatureTest.oxscene`, layers `Default`, `Player`, `Trigger` (one pair off), `Rendering.Quality` `Test`, `Window` 640×360 (the session viewport, Arch D50) |
| `Assets/Scenes/FeatureTest.oxscene` | Presence per (component, field) (Arch D54, §16.4): every registered component appears on at least one entity active in the hierarchy; each field is non-default on at least one instance; every enumerator appears on some instance (several entities where one value per entity is possible; inactive entities carry the copies that would otherwise take over, such as `Primary = false`, `ShowSkybox = false`, `AmbientOcclusion = false`); the first-wins `Environment`, `PostProcess` and `AudioListener` and the primary camera keep their features on. Laid out for the final frame of §5.2; one entity per test script |
| `Assets/Scenes/Second.oxscene`, `ErrorPaths.oxscene` | Scene-switch target; the editor-only error-path session (§5.3) |
| `Assets/Tests/<Area>Tests.lua` | One per binding area in `BindAll` order (Scripting.md §12): Math, Color, Entity, Components (every field of every component written and read), Transform, Scene, Input, Time, Random, Session, Log, Application, Debug, Physics, RigidBody, Camera, Audio, Script, Test (`Test.Fail` and failing checks via `pcall`), Sandbox (`math.random`, `print`, `getmetatable`, `setmetatable`), Callbacks; plus `Runner.lua`, `SceneSwitchTests.lua`, `ErrorPathTests.lua`, `HotReloadTarget.lua` |
| `Assets/{Models,Textures,Environments,Audio,Materials,Prefabs}/` | Own assets created for Onyx (CC0-1.0, ≤ 64 KiB each): `Tiny.glb` (a parent and a child node, embedded PNG), `Grid.png`, `Tiny.hdr`, `Tone.wav`, `Loop.wav` (3 s mono, imported with `Stream`), `.oxmat` files, `Crate.oxprefab`; no third-party content (an OGG needs an encoder Onyx does not have; OGG and FLAC decoding is unit-tested with `Vendor/MiniaudioTestData`, Audio.md §14) |
| `Inputs/FeatureTest.oxinput`, `Provenance.md` | Frame-stamped keys, buttons, moves and scroll for `InputTests`; asset provenance (outside `Assets/`, so not registered; PascalCase per rule F6) |
| `FeatureMatrix.json` (Type `FeatureMatrix`, T24, Arch D93) | `Rows[{Feature, Tests[]}]`, one row per ID of the universe the engine reports (§6.3), never self-declared: `<Component>.<Field>`, `<Component>.<Field>=<Enumerator>` and, for a boolean field, `<Component>.<Field>=true` and `=false` of `component.list_types` (`<Component>` for field-less components), `Import:<extension>` for every source extension of the asset-type table (Assets.md §2.1) and `Render:<Pass>` for every pass of the frame pass list (Renderer.md §5). Each entry of `Tests[]` is one of three kinds: a CTest name or `fnmatch` glob (`AutoExposure: *`), `Golden <Suite>/<Name>`, or `FeatureTest <case name>` (a Lua `Test.Case` of this project that must end `Passed` in the editor and player main runs). A field or value whose effect is observable names a test that observes it (`PostProcess.ExposureMode=Automatic` → `AutoExposure: *`; `Camera.Projection=Orthographic` → `GTAO: *` orthographic and `FeatureTest Camera: WorldToScreen with Orthographic`; `AudioSource.Spatial=false` → `AudioWorld: a non-spatial mono voice renders identical channels`); a set-then-get round trip never suffices alone (`onyx-review`) |

### 5.2 Runner (`Runner.lua`, an entity in `FeatureTest.oxscene` and `Second.oxscene` only; stage in `Session["FeatureTest.Stage"]`; Arch D92)

Frames are `Time.GetFrameCount()` values, 0-based (Arch D51); a 3,000-frame run has frames 0–2,999. The runs have
tests on (T23). In each stage the runner registers exactly one case of its own, makes the stage's transition inside
it and returns in the same frame, before step 8 applies the transition, so the case has ended `Passed` and nothing is
pending then; `Scene.Load` and `Application.Quit` are therefore entered inside passing cases (`AssertedBindings`).
"Only pending case" means `Test.GetSummary().Pending == 1` (the runner's own case counts).

| Frames | Stage, scene | Runner case and rule |
|---|---|---|
| 0 → A | Main, FeatureTest | Area scripts register their `Test.Case`s in `OnCreate` (first resumed at frame 0). `Runner: Main` waits until it is the only pending case (frame A), sets Stage `Switch`, calls `Scene.Load(Second)` (loads at step 8 of frame A), checks the stage and `Time.GetFrameCount() < 2899`, returns |
| A + 1 → 2,899 | Switch, Second | Cases check that `Session`, RNG states and the frame counter survived (the effect of Main's `Scene.Load`). `Runner: Second` waits until frame 2,899; if it is not the only pending case it calls `Application.Quit(1)` and fails (`Test.Fail` naming the pending cases); else it sets Stage `Final`, calls `Scene.Load(FeatureTest)` (loads at step 8 of frame 2,899), checks the stage and the frame, returns |
| 2,900 → 2,999 | Final, FeatureTest | Area scripts see Stage `Final` and register nothing and draw no `Random`; `Runner: Final` waits until frame 2,999, calls `Application.Quit(0)` (effective at its step 8 after the frame rendered), checks the stage and `Time.GetFrameCount() == 2999`, returns; the screenshot after 3,000 frames (640×360) is the final golden, and the harness checks the quit (`StopReason: Quit`, exit 0) |

If `Runner: Main` is still waiting at frame 2,899, it too calls `Application.Quit(1)` and fails. Case names are unique
per session; a scene reload re-running `OnCreate` re-registers finished names harmlessly (Arch D91).
`ErrorPaths.oxscene` has no runner: its 20-frame session (§5.3) never switches scenes, so no `Runner:` case is left
pending there.

**Final frame** (Arch §16.4): an instantiated `Tiny.glb` hierarchy with its texture on a floor, a shadowed
directional light and a shadowed spot light both casting visible shadows, a point light, the IBL skybox, GTAO and bloom
on, a `UIText` and a `UIImage`.

### 5.3 Runs and pass criteria (seed 1234; checkpoints every 100 frames plus the final frame)

| Case (`Tests/System/Feature/` and `Export/`) | Label, phase | Procedure | Passes when |
|---|---|---|---|
| `FeatureTest: editor play.step run passes` | feature, 9 | Copy; `EditorProcess`; `asset.refresh`; `play.start {Seed: 1234, Paused: true, ViewportWidth: 640, ViewportHeight: 360, RunTests: true}`; `play.step {Frames: 100, InputFile: "Inputs/FeatureTest.oxinput"}` (the input script attaches once, Arch D52), then 28 × `play.step {Frames: 100}` (frames 100–2,899); `play.get_state {IncludeSession: true, IncludeTestCases: true}` (stage `Final`; exactly one case pending, `Runner: Final`, which `OnCreate` of the reloaded scene registered); `audio.get_state` (`Listener.Entity` is the scene's first active `AudioListener`); `play.step {Frames: 100, ScreenshotFrames: [100], ScreenshotWidth: 640, ScreenshotHeight: 360}` ends with `StopReason: Quit` after frame 2,999; `play.get_state {IncludeTestCases: true}` in Edit (the last session's cases, Arch D102); `log.read {MinLevel: Error}`; `RecordEditor` as a main run; from WP 10.4 the harness also writes `Coverage/FeatureUniverse.json` (§6.3) | The final `play.step` result's `Tests` counts show every case passed (`Total` > 0, `Failed` = `Pending` = 0) and the cases read after the stop are all `Passed`, the three `Runner:` cases included; no error entry; the listener check holds; screenshot equals `System/Feature/Final` where T25 allows the comparison |
| `FeatureTest: OnyxPlayer --project run passes` | feature, 9 | Copy, cook via the editor, then `OnyxPlayer --project <copy> --headless --gpu cpu --validation --width 640 --height 360 --frames 3000 --seed 1234 --input <copy>/Inputs/FeatureTest.oxinput --checkpoint-interval 100 --screenshot 3000:<png> --report <json> --coverage --tests`; `RecordPlayer` as a main run | Exit 0 (the game's `Quit(0)`); `ErrorCount` 0; tests as above; same golden |
| `FeatureTest: StateHash equal at every checkpoint` | feature, 9 | Both runs in one case | Equal hashes at every checkpoint and the final frame; equal final `Tests` counts; the editor's cases read after its session stopped and the player report's `Tests.Cases` have equal names and statuses |
| `FeatureTest: error-path session covers Log.Error and OnReload` | feature, 9 | `scene.open Assets/Scenes/ErrorPaths.oxscene`; `play.start {Seed: 1234, Paused: true, RunTests: true}`; `play.step {Frames: 10, StopOn: Never}` (a case calls `Log.Error("FeatureTest: expected error")` and checks that the call returned; the harness checks its effect); `project.write_file` a new `HotReloadTarget.lua`; `asset.refresh`; 10 more frames; `RecordEditor`, not a main run | Exactly one error entry, `FeatureTest: expected error` (logger `Script`); `OnReload` ran and kept fields; every case passed |
| `ExportParity: exported player matches editor checkpoints` | export, 10 | Export.md §11's one procedure: `project.export` of the copy; an editor run of 30 × `play.step {Frames: 100}` (input attached on the first, `ScreenshotFrames: [100]` on the last); `player.run {Frames: 3000, Seed: 1234, ViewportWidth: 640, ViewportHeight: 360, InputFile, CheckpointInterval: 100, ScreenshotFrames: [3000], RunTests: true}` | `Outcome` `Passed`, exit 0, 0 errors, every case passed; every `Report.Checkpoints` hash and the final `StateHash` equal the editor's at the same frames; the screenshot equals `System/Feature/Final` where T25 allows the comparison |
| `FeatureTest: --gpu none run passes` | feature, 10 (also the `windows` and `macos` CI jobs) | The three-process set of Arch D92, all with `--gpu none` and no screenshot: the editor main run (`EditorProcess` with `--gpu none`, `RecordEditor` as a main run), the player main run (its flags above with `--gpu none` and without `--screenshot`; `--tests`, `--report` and `--coverage` kept; `RecordPlayer` as a main run) and the editor error-path session (`RecordEditor`, not a main run) | Every case passed with ≥ 1 check each; no error entry in the main runs and exactly the expected one in the error-path session; equal editor and player checkpoint hashes; `CheckCoverage.py --dumps <the set's dumps>` reports 100 % of `LuaBindings`, `ComponentFields`, `Components` and `AssertedBindings` |
| `Player: a windowed run of the exported Feature Test logs no error and exits 0` | export, 10 | `project.export` of the copy; the exported player with `ONYX_WINDOW_PLATFORM=Null` (GLFW Null, lavapipe), `--frames 300`, no `--report` and no `--tests` (an interactive run, Arch D90) | Exit 0 and no error line on stderr: no `Test.Case` ran, so the shipped game never runs its developer's harness |
| GUI-editor parity | gpu, 11 | `EditorApplication` on GLFW Null (Editor.md harness) | Checkpoints equal the headless editor's (Runtime.md law L5) |
| Release runtime parity | packaging, every gate from Phase 10 (Arch D116) | Export with `PlayerRuntime` = the native `linux-gcc-dist` build and the container runtime that the gate's `Package.py` step rebuilds from the tested tree (Arch D45, §10.1, Export.md §17; only when that step exits 3, podman being unavailable or the pinned image or snapshot unobtainable, does the gate record the container case as `NotVerified` with `Package.py`'s reason, Arch D46); player flags without `--validation` (Dist rejects it), with `--tests` | Checkpoints and the final hash equal the Release editor's (Arch §14; no screenshot comparison, Export.md §11); a mismatch always fails the release gate (Arch D46) |

Hot reload and `script.eval` are outside the determinism contract (Scripting.md §15), so they live in the error-path
session and never in a hash-compared run. **Growth:** Phase 3 skeleton (presence, round trip and seeded mutations,
Scene.md §15; `Assets/Tests/ScriptTests.lua` is an inert class whose `Properties` declare every declarable
`ScriptFieldType`, all but `Unknown`, and the Script component sets each in `Script.Fields`; docs/Decisions.md,
3.amend-5, Q-p); Phase 9 scripts, runner and the four `FeatureTest:` cases; Phase 10 export variant, the `--gpu none`
variant, the windowed interactive run, release-runtime parity (in the release gate, which every gate from Phase 10 runs,
Arch D116) and all gates at 100 % (`AssertedBindings` and `FeatureMatrix.json` included); Phase 11 GUI parity.
**Assertions** (T21, Arch D78): every case records at least one passing check, and every binding call in a case is
followed by a check of its observable effect (reviewed through `onyx-review` and `onyx-add-script-api`). (The Phase 6
player golden renders the static project `Tests/Data/Projects/PlayerStatic`, never the Feature Test, so Phases 8–10 do
not change it.) From Phase 9, a new component, field, binding or callback lands with its Feature Test case in the same
WP (skills `onyx-add-component`, `onyx-add-script-api`), or `CoverageCheck` fails; from Phase 10 a new field,
enumerator, import format or render feature also lands with its `FeatureMatrix.json` row (T24).

## 6. Coverage gates (Arch §16.5; no allowlist)

### 6.1 Definitions

| Kind | Universe (IDs) | One count | Counted from | Covered |
|---|---|---|---|---|
| `Commands` | Every command of the default registry (`CommandDomains`) | A handler run that returned success (Automation.md A19) | `Commands` dumps of OnyxEditorTests, OnyxGPUTests and OnyxSystemTests processes | Every ID ≥ 1 |
| `LuaBindings` | Every function, method, constructor and operator overload, every non-component usertype field `@Get`/`@Set`, every constant as `<Table>.<Name>@Get` (`Vec3.Up`, `VecN.Zero`, `Quat.Identity`; enum tables are data), every callback (Scripting.md §12 IDs) | Entry into the binding body after argument conversion; one dispatch of the callback | Feature Test runs (§5.3): editor children via `script.get_api_coverage`, players via `--coverage` | Every ID ≥ 1 |
| `ComponentFields` | `<Component>.<Field>@Get` and `@Set` for every `TypeInfo` field of every registered component | A proxy read or write that passed conversion | As `LuaBindings` | Every ID ≥ 1 |
| `Components` | `<Component>@Add`, `@Remove`, `@Has`, `@Access` for every registered component (Arch D53), so a field-less component such as `AudioListener` is gated too | Entry into `Entity:AddComponent`, `:RemoveComponent`, `:HasComponent` or the `entity.<Component>` accessor after the name converted to that component | As `LuaBindings` | Every ID ≥ 1 |
| `AssertedBindings` (gated from Phase 10, WP 10.4; reported from 9.5) | Every ID of the three Lua kinds except `Callback.*` | An entry (as above) while a `Test.Case` coroutine runs, counted when that case ends `Passed` with `Checks` ≥ 1 (Scripting.md §10) | As `LuaBindings` (each Lua dump carries an `Asserted` map) | Every ID ≥ 1 |

**Command test paths.** Every WP that implements a command owns an in-process producer test path for it (Roadmap §0):
4.4 and 4.5 `T/Editor/Commands/<Domain>/**`; 6.5 `T/GPU/Commands/{Viewport,Renderer}/**`; 7.4
`T/GPU/Commands/Renderer/DebugView*`; 8.4 `T/Editor/Commands/{Play,Input,Physics,Audio}/**`; 9.4
`T/Editor/Commands/Script/**`; 10.1 `T/Editor/Commands/Export/**` (with `OnyxFakePlayer`); 10.3
`T/Editor/Commands/Player/**`; 11.2 `T/GPU/Editor/**` (`viewport.pick`, `Source: Window`). Child `OnyxEditor`
processes, scenarios and goldens never count.

Counting at entry covers bindings that always raise (`Test.Fail` under `pcall`) without counting calls rejected for
their argument types. Component presence (per component and field, Arch D54) is Scene.md's `FeatureTest:` presence
test and the component law (§7.1); listener selection, which Lua cannot observe, is asserted through
`audio.get_state` in the editor run (§5.3). Anything that cannot run headless gets a headless
implementation (Arch §16.5): `Input.SetCursorMode` is recorded, audio uses the offline engine, screenshots and picks
render offscreen on lavapipe, `Debug.Draw*` fills the `DebugDrawList`. `CheckCoverage.py` has no exclusion option.

### 6.2 `CoverageDump` (`Onyx/Core/CoverageDump.h`, Arch D101)
Reflected data: OnyxPlayer embeds it, Script and OnyxEditorLib produce it, `CoverageRecorder` writes the files.
```json
{
	"Asserted": { "Physics.Raycast": 3, "Vec3.__mul#2": 1 }, "BuildID": "3f2a9c1",
	"Entries": { "Callback.OnUpdate": 2999, "Physics.Raycast": 4, "Vec3.__mul#2": 1 },
	"FormatVersion": 1, "Kind": "LuaBindings", "Pid": 48211, "Producer": "OnyxPlayer", "Project": "FeatureTest",
	"TestCase": "FeatureTest: OnyxPlayer --project run passes", "Type": "CoverageDump", "UniverseHash": "9c41e07a5b2d3f86"
}
```
`Entries` lists every ID of the producer's registry, zeros included, so each dump carries its universe. `Asserted`
(sorted ID → count) lists the IDs entered inside a case that ended `Passed` with checks (Scripting.md §10); it is empty
in `Commands` dumps. `Producer` is
a fixed program identity (an exported player still reports `OnyxPlayer`); `Project` names the only project the
counting process opened, else `""`; `TestCase` is the doctest case that wrote or recorded the dump; `UniverseHash` =
FNV-1a 64 over the sorted IDs joined by `\n`. File: `TestOutput/Coverage/<Kind>.<Pid>.json` (the counting process).

### 6.3 Fixture and `CheckCoverage.py` (WP 4.6; the three Lua kinds added by WP 9.5)
- `CoverageReset` = `cmake -E rm -rf <TestOutput>/Coverage` (`FIXTURES_SETUP Coverage`). Producers carry
  `FIXTURES_REQUIRED Coverage`; each producer process writes exactly one `Commands` dump at exit. `CoverageCheck`
  (`FIXTURES_CLEANUP Coverage`) runs `python3 Scripts/CheckCoverage.py --build-dir build/<preset> --ctest <ctest>`.
- **Completeness:** the script lists the tests that require the fixture (`ctest --show-only=json-v1`); if any has no
  `Commands` dump with its `TestCase`, the run was partial (`ctest -L editor`, a crash) and the check exits 77, listing
  up to 20 missing tests. `RunTests.py` adds `-FA ^Coverage$` when `coverage` is not among the selected labels
  (sanitizer steps), so CTest does not pull the fixture in.
- **Evaluation** of the gated kinds (`Commands` from 4.6; all four from 9.5; `AssertedBindings` from 10.4): all dumps of
  a kind must agree on `UniverseHash` and `BuildID`; Lua dumps must have `Project` `FeatureTest` (else exit 1: misuse);
  counts are summed; `Missing` = IDs whose sum is 0. Exit 0 = every gated kind complete; 1 = missing IDs or invalid
  dumps; 2 = usage; 77 = partial run.
- **Report** `TestOutput/Coverage/Report.json` (`Type` `CoverageReport`): per kind `{Gated, Total, Covered, Missing[]
  (sorted), Dumps, Producers[]}`, plus `Complete` and `MissingTests[]`; stdout lists each missing ID with its kind.
- **`--dumps FILE…`** evaluates exactly the named dumps for the named `--kinds`, without the completeness check: the
  `FeatureTest: --gpu none run passes` case uses it on its three-process set (editor main run, player main run,
  error-path session; Arch D92), which is how the Windows and macOS CI jobs gate Lua coverage without the GPU
  producers.
- **Feature matrix** (gated from WP 10.4, T24): `CheckCoverage.py` reads `Tests/FeatureTest/FeatureMatrix.json` and the
  universe that the Feature Test editor main run's harness records: `ComponentTypes.json` (`RecordEditor`, §3:
  `component.list_types`, with fields, enumerators and both values of each boolean field) and `FeatureUniverse.json`
  (Type `FeatureUniverse` `{Imports, RenderPasses}`), which the harness itself (`T/System/Feature/`, WP 10.4) writes
  from `GetImportExtensions()` (every source extension of the asset-type table, Assets.md §2.1) and
  `GetFramePassNames()` (the frame pass list, Renderer.md §5), read in-process from the engine `OnyxSystemTests` links.
  It fails on a universe ID without a row, a row without an entry, an entry of an unknown kind, a CTest entry that
  `ctest --show-only=json-v1` does not list (a glob must match at least one), a `Golden` entry without its image under
  `Tests/Golden/Images/`, and a `FeatureTest` entry naming a case absent from the main-run records. The **main-run
  records** are the `TestCaseRecord`s (§3) with `MainRun: true`, written for the editor and player main runs of
  `FeatureTest: editor play.step run passes`, `FeatureTest: OnyxPlayer --project run passes` and `FeatureTest: --gpu
  none run passes`; the error-path sessions' records (`MainRun: false`) are ignored. Outcomes are known only after CTest
  finishes (golden tests are not producers, so they may run after `CoverageCheck`), so `RunTests.py` checks them after
  the CTest steps (§10.1): a CTest entry has a Passed result in at least one of the gate's JUnit files and no other
  result in any, a `Golden` entry's `CheckGolden` result says `Compared` and `Passed` and its `TestCase` passed in the
  gate, and a `FeatureTest` entry is `Passed` in every main-run record (editor and player).

## 7. Law and determinism tests

### 7.1 Component law (registry walk over every descriptor; values from `Tests/Support/Scene/NonDefaultValues.h`, WP 3.4)

| Part | Test (owner, phase) |
|---|---|
| Completeness; JSON round trip and generated-schema validation | `ComponentTypes: every data member is described exactly once`; `ComponentLaw: non-default values survive JSON and validate against the generated schema` (Scene.md, 3) |
| Play copy (Edit → Play JSON → `SceneRuntime`) | `ComponentLaw: the play copy preserves every non-default field` (`T/Unit/Runtime/`, WP 8.1; §20 R10) |
| Lua get/set | `Components: every TypeInfo field round-trips through Lua` (Scripting.md, 9) |
| Inspector | `FieldDrawerRegistry: every field ... has a drawer` (Editor.md, 11) |

### 7.2 Undo law and property test (`Tests/Editor/Laws/`, WP 4.6; command set in Automation.md §22)
- **Undo law** (`UndoLaw: every undoable command's examples undo and redo byte-identically`, a registry walk): for
  every command with `Undoable`, each `CommandExample` runs in its `Fixture` project; `CaptureState()` before, after,
  after undo and after redo: undo = before, redo = after (byte-equal canonical JSON), `SceneRevision` +1 per step. A
  failed command leaves the state and the undo stack unchanged.
- **Property test** (`UndoProperty: 1,000 seeded sequences undo to the initial and redo to the final state`): 1,000
  sequences of 1–30 commands, sequence i seeded `1234 + i`, params from per-command generators over the current
  state, random undo/redo walks, `Scene::CheckInvariants` after each step. A failure prints the seed, shrinks the
  sequence (drop commands while it still fails, ≤ 200 attempts) and writes `TestOutput/Laws/UndoProperty-<seed>.jsonl`,
  which replays with `OnyxEditor run`.

### 7.3 Determinism (Arch §14; laws L1–L5 of Runtime.md §12)

| Property | Test (owner) | Label, phase |
|---|---|---|
| L1 two runs equal; L2 chunking; L3 0 vs 11 Jolt workers; L4 interpolation and rendering never change hashes | `RuntimeDeterminism: laws L1-L4` (Runtime.md) | unit, 8 |
| L2 through `play.step(100)` vs 100 × `play.step(1)` | Automation.md play tests | editor, 8 |
| L5 headless editor vs player, every frame | `Parity: editor and player agree every frame` (Runtime.md) | feature, 8 |
| L5 Feature Test: player directory, pak, GUI editor, Dist runtime | §5.3 | feature, export, gpu, packaging |
| 200-body hash with 0 and 11 workers; offline PCM hash twice | Physics.md §12, Audio.md §14 | unit, 8 |
| `pairs()` order across processes; `math.random` on the session RNG | `DeterminismTests` (Scripting.md §20) | unit, 9 |
| Byte-identical outputs: `JSONWriter`, cooks, paks, exports, `api.json`, SPIR-V, `CommandsHash`, engine resources | Core.md, Assets.md, Export.md, Scripting.md, RHI.md, Automation.md | unit, export |

## 8. Robustness, fuzzing, soak, sanitizers

### 8.1 Corpora (`Tests/Robustness/<Area>/`, WP 12.2)
Areas: `JSONRPC` (NDJSON lines), `Documents` (scene, prefab, material, project, `.meta`, `.oxinput`), `Gltf`, `Images`
(PNG, HDR), `Pak`, `Lua`. Each file is a regression input whose only expectation is "no crash, hang, assert, sanitizer
report or uncaught exception". `Tests/Data/<Kind>/Corrupt/` stays separate: negative fixtures with exact expected
diagnostics, owned by module tests, hand-written when they are text and generated fixtures when they are binary (§3,
"Generated fixtures"; docs/Decisions.md, 3.amend-4, M-a). The entry contract (`Tests/Fuzz/Entries/<Area>Entry.cpp`):
`void Fuzz<Area>(std::span<const std::byte> input)`: memory VFS only, no GPU, no threads, bounded work (Lua: 10⁶
instructions, 32 MiB), returns for every input. `Robustness: <Area> corpus never crashes or asserts` (unit, in every
gate and under ASan at phase gates) feeds every file in path order; `Documents` maps the file extension to the selector
byte its fuzz target reads first.

### 8.2 Fuzzing (`OX_BUILD_FUZZERS`, Clang only, preset `linux-clang-fuzz`)
ASan + UBSan + `-fsanitize=fuzzer-no-link` everywhere; one target per area (`Fuzz<Area>`, `-fsanitize=fuzzer`,
`LLVMFuzzerTestOneInput` calling the entry), a superset of Roadmap 12.2's five targets (`Images` added, because every
corpus area gets a target). `Fuzz: <Area> runs 600 s without findings` (label `fuzz`): `-max_total_time=600
-timeout=10 -rss_limit_mb=2048 -seed=1234 -max_len=<64 KiB JSONRPC and Lua, 256 KiB Documents, 1 MiB others>
-dict=Tests/Fuzz/<Area>.dict -artifact_prefix=TestOutput/Fuzz/<Area>/`, seeded from `Tests/Robustness/<Area>/` and
the valid fixtures in `Tests/Data/`. A finding fails; its minimized input is added to the corpus with the fix. The
label also holds exhaustive sweeps (`Sweep: every finite float32 round-trips`, Core.md).

### 8.3 Soak (`Tests/Soak/`, WP 12.2; label `perf`, release gate)
`Soak: 30-minute play keeps memory growth under 5 %`: `Tests/Soak/RunSoak.py` copies `Tests/Soak/Project/` (scripted
churn each frame: prefab spawns and destroys, bodies, `UIText` strings, one-shots, `Session` writes; a scene switch
every 18,000 frames) and runs `OnyxPlayer --project <copy> --gpu discrete --vsync on --frames 108000 --report <json>`
windowed (≈ 30 min at 60 Hz), in the CTest environment of §2.3, so the windowed player's `Settings.json` and caches stay
under `TestOutput/`. It samples the player's RSS every 10 s; it passes when the median of minutes 25–30 is ≤ 1.05 × the
median of minutes 5–10, the exit code is 0 and the report has no errors. No display or discrete GPU → 77. Linux only.

### 8.4 Sanitizers (Arch §3.4, §16.6; vendor code instrumented, Dependencies §1)

| Preset | Flags | Gate labels | Runtime options |
|---|---|---|---|
| `linux-clang-asan` | RelWithDebInfo, `-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -fsanitize-ignorelist=<source>/Tests/Sanitizers/Ignorelist.txt`, global compile and link flags set before `add_subdirectory(Vendor)` (Arch §3.2, §3.3), so vendor libraries see the ignorelist too | `unit editor` (no device: `EditorFixture` uses `--gpu none` and child editors stay `Lazy`; a test that renders belongs to `gpu`) | `ASAN_OPTIONS=detect_leaks=1:halt_on_error=1:detect_stack_use_after_return=1:check_initialization_order=1:strict_init_order=1`; `UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1` (no `suppressions=` path in any set: the suppressions are compiled in, below) |
| `linux-clang-asan`, device-creating labels | as above | `gpu scenario feature` (and `golden export` when run) | The same `ASAN_OPTIONS` with `detect_leaks=0`; ASan and UBSan errors still fail (T16, Arch D61) |
| `linux-clang-tsan` | RelWithDebInfo, `-fsanitize=thread -fsanitize-ignorelist=<source>/Tests/Sanitizers/Ignorelist.txt`, set as in asan | `unit editor` | `TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1` |
| `linux-clang-fuzz` | ASan + UBSan + fuzzer instrumentation | `fuzz` (release gate) | As asan |

**Compiled-in defaults** (T26, Arch D98). Build-time runs never see CTest's environment: `OnyxShaderCompiler` for every
shader module, `OnyxCooker` for the engine environments, every test executable's POST_BUILD `--list-test-cases`
discovery (the pinned `doctest.cmake:135-136`) and the editor's docs-export post-build step. So
`ox_configure_executable` links `Vendor/Integration/SanitizerDefaults.cpp` into every executable of a sanitizer preset:
`__asan_default_options`, `__ubsan_default_options`, `__lsan_default_options` and `__tsan_default_options` return the
option sets of the table (`HOST_TOOL` executables with `detect_leaks=0`), and `__asan_default_suppressions`,
`__lsan_default_suppressions` and `__tsan_default_suppressions` return the contents of `Asan.supp`, `Lsan.supp` and
`Tsan.supp`, generated into `<build>/Generated/SanitizerSuppressions.inc` at configure time. No option set names a
`suppressions=` file: a relative path is resolved relative to the executable's location [verified: the cached
AddressSanitizer documentation], and `build/<preset>/bin/` holds no `Tests/Sanitizers/`, so such a path could never be
read; compiling the lists in removes the path altogether. The CTest environment still overrides the options (sanitizer
runtimes parse the compiled-in defaults first), so the table's per-label sets keep precedence, and `RunTests.py`'s
pre-check compares each test's options with the values its generated `<Target>-<Label>-Properties.cmake` assigns, never
with literal strings (§10.1). UBSan's runtime suppressions apply only to recoverable checks, and
`-fno-sanitize-recover=all` makes none recoverable, so a third-party UBSan or ASan instrumentation report is exempted
only through the compile-time ignorelist; ASan's interceptor and allocator reports (`interceptor_via_lib`,
`alloc_dealloc_mismatch`), which no ignorelist affects, go to `Asan.supp`. One `Ignorelist.txt` serves both presets, so
every entry sits under its sanitizer's section (`[address]`, `[undefined]`, `[thread]`; an entry without a section would
apply to every sanitizer, TSan included), and `src:` entries start with `*/` (`src:*/Vendor/<Name>/*`), because CMake
passes absolute source paths [verified: clang's UBSan and sanitizer special-case-list documentation, cached in
`.cache/research/sanitizers/`].

Suppressions and ignorelist entries name only third-party symbols, sources or libraries whose frames the sanitizer can
attribute (miniaudio `ma_` functions, TSan reports inside miniaudio's threads), each after a `# <reason>; KI-<WP>-<n>`
line citing a known-issue file (CheckFiles F11; Audio.md §15). Mesa, LLVM, the loader and the validation layer are not
suppressed: their leaks reach LeakSanitizer as `<unknown module>` frames because the loader unloads the ICD in
`vkDestroyInstance` (verified with the RHI probe, also without validation and with `libvulkan.so.1` preloaded), so the
device-creating labels run with `detect_leaks=0` instead (T16). The choice is in `docs/Decisions.md`. Self-tests (WP
2.4, `Tests/Unit/Sanitizers/`, compiled only when the preset's sanitizer is: `__has_feature` checks in the test files)
prove instrumentation and the compiled-in defaults live: `Sanitizers: ASan reports a seeded heap overflow`, `Sanitizers:
UBSan reports a seeded signed overflow`, `Sanitizers: TSan reports a seeded data race` (helper children whose report the
parent asserts) and `Sanitizers: compiled-in defaults apply without the environment` (asan preset): started with an
empty environment, an `--onyx-helper` child that leaks one seeded allocation is reported by LeakSanitizer (non-zero
exit, a `detected memory leaks` report), while `OnyxSanitizerProbe` (`Tests/Tools/SanitizerProbe/`, configured with
`ox_configure_executable(… HOST_TOOL)`, the one way to observe the host-tool defaults) leaks the same allocation and
exits 0; and `__lsan_default_suppressions()` in the test process returns exactly the bytes of `Lsan.supp`; it also
checks that `__lsan_default_options()` is `detect_leaks=1` and that UndefinedBehaviorSanitizer's compiled-in
`print_stacktrace=1` prints a report's stack in an empty environment (ASan's compiled-in suppressions are not
compared: no sanitizer header declares `__asan_default_suppressions`). Each self-test has its own file behind nested
`__has_feature` checks, so only its preset registers it; the parents assert the exit codes 1 (ASan, UBSan) and 66
(TSan). `OnyxSanitizerProbe` exists only where `OX_SANITIZE` is `Address;Undefined` and builds before
`OnyxUnitTests`. Every test process (§3) and `OnyxSanitizerProbe` turn off core dumps at startup (docs/Decisions.md,
WP 2.4, G-a): on Linux a soft core-file limit of min(1, hard) and a non-dumpable process (`PR_SET_DUMPABLE` 0), on
macOS a soft limit of 0 (the ASan and TSan runtimes set the same Linux limit of 1 before `main`). One doctest child runs
ThreadSanitizer with `report_signal_unsafe=0` appended to `TSAN_OPTIONS`, because doctest's POSIX crash handler is not
async-signal-safe (§3, `KI-2.4-8`).

## 9. Static checks (label `lint`; WP 2.0 initial, 2.3 final)

### 9.1 `.clang-format` (CodeStyle §2–§3) [verified: idempotent on the CodeStyle §2 example; include output matches §3]

| CodeStyle | Options |
|---|---|
| Tabs, width 4; continuation by one tab | `UseTab: ForContinuationAndIndentation`, `TabWidth`, `IndentWidth`, `ContinuationIndentWidth`, `ConstructorInitializerIndentWidth`: 4; `AlignAfterOpenBracket: false` (without it clang-format 23 aligns wrapped parameters to the open bracket with tabs plus spaces) |
| Namespace contents indented; blank line after `{` and before `}`; brace on the same line | `NamespaceIndentation: All`, `WrapNamespaceBodyWithEmptyLines: Always`, `BraceWrapping.AfterNamespace: false`, `FixNamespaceComments: false` |
| Allman for classes, structs, unions, enums, functions, control flow; lambdas open on the same line | `BreakBeforeBraces: Custom`; `BraceWrapping` `AfterClass AfterStruct AfterUnion AfterEnum AfterFunction AfterCaseLabel BeforeCatch BeforeElse: true`, `AfterControlStatement: Always`, `BeforeLambdaBody: false`, `Split*: false` |
| Access specifiers at the brace column | `AccessModifierOffset: -4`, `IndentAccessModifiers: false`, `EmptyLineBeforeAccessModifier: Leave` |
| Initializer list on the next line, indented | `BreakConstructorInitializers: BeforeColon`, `PackConstructorInitializers: NextLineOnly` |
| One-line bodies only inside class definitions (every member definition that fits); outside them an empty body is `{}` on its own line and a single-statement body goes on the next line | `AllowShortFunctionsOnASingleLine: {Empty: false, Inline: true, Other: false}`, `AllowShort{Blocks,If,Loops}…: Never/false`, `InsertBraces: false` |
| Pointers and references bind to the type; `template<` | `PointerAlignment: Left`, `ReferenceAlignment: Pointer`, `DerivePointerAlignment: false`, `SpaceAfterTemplateKeyword: false`, `BreakTemplateDeclarations: Yes` |
| Continuation lines start with the operator | `BreakBeforeBinaryOperators: NonAssignment`, `AlignOperands: DontAlign` |
| `{ 1.0f, 1.0f }`; indented `case`; 120 columns; LF, final newline | `Cpp11BracedListStyle: Block`, `SpaceBeforeCpp11BracedList: false`, `IndentCaseLabels: true`, `ColumnLimit: 120`, `LineEnding: LF`, `InsertNewlineAtEOF: true`, `MaxEmptyLinesToKeep: 1`, `KeepEmptyLines` all false, `ReflowComments: Never` |
| §3 include groups | `IncludeBlocks: Regroup`, `IncludeIsMainRegex: '$'`; categories `"oxpch.h"` −1 (before the main header, 0), quoted Onyx and test-root includes 3, `<…/…>` and `<….h>` 4, `<[a-z_]+>` 5; `SortIncludes` case-sensitive |

clang-format 23 cannot express two CodeStyle permissions: a short enum stays on one line only with attached braces, and
a one-line initializer list cannot be limited to empty bodies. The configuration therefore always wraps enums
(Allman) and always puts initializer lists on the next line (§20 R12). Format.py (`[--check] [--staged | --changed
[--base REF]] [--root DIR] [PATH…]`) formats C and C++ sources under Onyx-owned roots and `Vendor/Integration/`;
shaders are checked by CheckFiles only. A file that it cannot write (read-only, or held open by another process on
Windows) is named with its reason, the other files are still formatted, and the run exits 1. Comments keep their lines
(`ReflowComments: Never`) and raw string literals are never split, so `CheckFiles.py` rule F19 (§9.5) holds every line
of a C, C++ or GLSL file to the 120 columns.

### 9.2 `.clang-tidy` [verified: Good gives no diagnostic; Bad exactly its 28 annotated lines, all 25 kinds]
Checks: `bugprone-*` minus `bugprone-easily-swappable-parameters` (flags every adjacent same-type pair such as
`Lerp(a, b, t)`), `performance-*` minus `performance-enum-size` (would demand an underlying type on every enum),
`modernize-use-override`, `cppcoreguidelines-pro-type-cstyle-cast` (with `-Wold-style-cast` already an error),
`misc-use-internal-linkage` (enforces CodeStyle §3 file-local helpers and prevents ODR clashes between test files),
`readability-identifier-naming`; `WarningsAsErrors: '*'`.

| CodeStyle §1 | Kinds | Style |
|---|---|---|
| Namespace, class, struct, union, enum, alias, typedef, concept, template parameter | `Namespace Class Struct Union Enum TypeAlias Typedef Concept TemplateParameter` | `CamelCase` (= PascalCase) |
| Function, method | `Function Method` | `CamelCase`; `MethodIgnoredRegexp: ^(begin\|end)$` (range-for) |
| Private and protected data members; public fields | `PrivateMember ProtectedMember`; `PublicMember` | prefix `m_` + `CamelCase`; `CamelCase` |
| Static data member; function-local static | `ClassMember`; `StaticVariable` | prefix `s_` + `CamelCase` |
| Namespace-scope variable | `GlobalVariable` | prefix `g_` + `CamelCase`; `GlobalVariableIgnoredRegexp: ^s_[A-Z][A-Za-z0-9]*$` (§20 R13) |
| Constants: `constexpr` at any scope, `static const` member, `const` at namespace scope, `static const` local | `ConstexprVariable ClassConstant GlobalConstant StaticConstant` | `CamelCase`, no prefix |
| Locals (plain `const` and structured bindings included), parameters, lambda parameters | `LocalVariable Parameter` | `camelBack` |
| Enumerator | `EnumConstant` | `CamelCase` |
| Macro | `MacroDefinition` | prefix `OX_` + `UPPER_CASE`; `MacroDefinitionIgnoredRegexp: ^ENTT_(USE_ATOMIC\|ASSERT)$` (Scene.md `EnTT.h`) |

`ConstantMember`, `LocalConstant`, `ConstantParameter` and `Constant` stay unset, so `const` members follow their
access rule and `const` locals stay `camelBack` [verified]. Scope: compile commands under Onyx-owned roots, never
`Vendor/` (SYSTEM headers; `Vendor/Integration/` exempt, Arch §2); only Clang presets register `Lint: tidy`,
`Lint: Tidy self-test` and `Lint: NamingSamples`. `NOLINT` names its checks and gives a reason
(`// NOLINT(performance-no-int-to-ptr): VkSurfaceKHR travels as uint64_t`).
**Tidy.py** `(--preset P | --build-dir DIR) [--changed [--base REF] | --staged] [--fix] [--jobs N] [--root DIR]`
(`Lint: tidy` passes `--build-dir ${CMAKE_BINARY_DIR}`) gives clang-tidy a compile database derived from the build's
without the precompiled-header flags, so `oxpch.h` is parsed like any header (an unreadable PCH fails as
`clang-diagnostic-error`, "is not a valid PCH file", and CI builds with Clang 17 while it runs clang-tidy 23). It caches
each translation unit's diagnostics in `<build>/TidyCache/<key>.json`, key = SHA-256 of tool version, the `.clang-tidy`
files that apply, compile command, source and every header in its Ninja dependency list (`ninja -t deps`), only while
that list is current (recorded for every compile command of the unit, no file missing or newer than its object) and
never with a compiler error; a run over every unit prunes the entries unused for 14 days. `--changed` and `--staged`
select a unit by its source and recorded headers, plus every unit below a changed `.clang-tidy`. Sources that no target
builds join the compile database through `EXCLUDE_FROM_ALL` OBJECT libraries of the Clang presets, so tidy checks them:
the naming samples (§9.3) and the `Lint: DoctestProperties` probe (`OnyxDoctestPropertiesProbe`). Its cache can serve
a stale result in a manual run between a reconfigure and the next build (`docs/KnownIssues/KI-2.3-4.md`); the gates and
`PreCommit.py check` build first.

### 9.3 NamingSamples (Arch §16.6)
`Tests/Lint/NamingSamples/Good.cpp` covers every §9.2 row; each offending line of `Bad.cpp` ends with
`// EXPECT: <kind>` (the clang-tidy kind text, e.g. `private member`). Both compile in the `EXCLUDE_FROM_ALL` OBJECT
library `OnyxNamingSamples` (for compile commands); the main tidy run skips `Bad.cpp`. `Lint: NamingSamples`
(`Tidy.py --build-dir <build> --naming-samples`) requires no diagnostic of any check in Good and exactly the annotated
(line, kind) pairs in Bad, which must cover every naming kind that `.clang-tidy` configures (25 kinds on 28 lines).

### 9.4 `CheckLayering.py` and `Scripts/LayeringRules.json` (Arch §4)
Includes, `#if` conditions and tokens are read textually after stripping comments and string literals (abridged):
```json
{
	"Components": [ { "HeaderThirdParty": ["fmt", "glm", "nlohmann", "nvrhi", "spdlog"],
		"IncludePrefixes": ["OnyxPlayer/"], "IncludeRoot": "OnyxPlayer/Source", "MayInclude": ["Onyx"],
		"Name": "OnyxPlayer", "Roots": ["OnyxPlayer"], "ThirdParty": ["fmt", "glm", "nlohmann", "nvrhi", "spdlog"] } ],
	"ExclusiveThirdParty": { "entt": ["Onyx/Source/Onyx/Scene/EnTT.h"],
		"sol2": ["Onyx/Source/Onyx/Script/Internal/ScriptSol.h"] },
	"ForbiddenCalls": [ { "AllowedIn": ["Onyx/Source/Onyx/RHI/**", "Tests/**"],
		"Names": ["executeCommandList", "runGarbageCollection"], "Reason": "RHI.md §5.2" } ],
	"ForbiddenTokens": [ { "AllowedIn": [], "Pattern": "\\bstd::format\\b|#include <format>", "Reason": "Arch §1" },
		{ "AllowedIn": [], "Pattern": "\\b(near|far)\\b",
			"Reason": "<minwindef.h> defines both as empty macros (Arch §4)" },
		{ "AllowedIn": ["Onyx/Source/Onyx/*/Internal/**"], "AppliesTo": ["Onyx/Source/**/*.h"],
			"Pattern": "\\bstd::source_location\\b", "Reason": "Arch §1" } ],
	"FormatVersion": 1,
	"GeneratedIncludes": ["Acronyms.inc", "BuildInfo.inc", "ShaderModules.inc", "ShippedLicenses.inc"],
	"L4Exempt": ["Tests/Vendor/VendorSmoke.cpp"],
	"ModuleRoot": "Onyx/Source/Onyx",
	"Modules": [ { "Files": ["Onyx/Source/oxpch.cpp", "Onyx/Source/oxpch.h"], "MayInclude": [], "Name": "Core",
			"PublicThirdParty": { "JSON.h": ["nlohmann"], "Log.h": ["fmt", "spdlog"] },
			"ThirdParty": ["fmt", "nlohmann", "spdlog", "stb_image_write"] },
		{ "MayInclude": ["Asset", "Platform"], "Name": "Scene", "PublicThirdParty": { "EnTT.h": ["entt"] },
			"ThirdParty": ["entt"] } ],
	"PlatformConditionals": { "AllowedIn": ["Onyx/Source/Onyx/Platform/**", "Onyx/Source/Onyx/RHI/VulkanLoader*",
		"OnyxEditor/Source/OnyxEditor/Automation/Transport/**", "Tests/**"],
		"Macros": ["OX_PLATFORM_*", "TARGET_OS_*", "WIN32", "_WIN32", "_WIN64", "__ANDROID__", "__APPLE__",
			"__CYGWIN__", "__FreeBSD__", "__MACH__", "__MINGW32__", "__MINGW64__", "__linux", "__linux__", "__unix",
			"__unix__", "linux", "unix"] },
	"PrivateHeaders": [ { "Owner": "Onyx/Source/Onyx/{Name}", "UnitTests": "Tests/Unit/{Name}" },
		{ "Owner": "OnyxEditor/Source/OnyxEditor/{Name}", "UnitTests": "Tests/Editor/{Name}" },
		{ "Owner": "OnyxTools/Source/OnyxTools/{Name}", "UnitTests": "Tests/Unit/Tools/{Name}" } ],
	"ThirdParty": { "entt": ["entt/"], "glm": ["glm/"], "nvrhi": ["nvrhi/"], "sol2": ["sol/"] },
	"Type": "LayeringRules"
}
```

| Rule | Fails on |
|---|---|
| L1 | A quoted include rooted at none of the components' `IncludePrefixes` (`oxpch.h`, `Onyx/`, `OnyxEditor/`, `OnyxTools/`, `OnyxShaderTools/`, `OnyxPlayer/`, `OnyxCooker/`, `OnyxShaderCompiler/` or, in tests, `Support/`, `Unit/`…) unless it names a `GeneratedIncludes` file (`Acronyms.inc`, `BuildInfo.inc`, `ShaderModules.inc`, `ShippedLicenses.inc`); an Onyx header included with angle brackets (CodeStyle §3) |
| L2 | A module include edge not in the Arch §4 table (Core is allowed everywhere) |
| L3 | A component edge other than Onyx → Onyx; OnyxTools → Onyx, OnyxTools; OnyxEditor → Onyx, OnyxTools, ImGui; OnyxPlayer → Onyx; OnyxShaderTools → itself; `Tools/OnyxCooker` → Onyx, OnyxTools; `Tools/OnyxShaderCompiler` → OnyxShaderTools; Tests → anything; and `Onyx/` including `Tests/`; a third-party include in a source file of a component other than Onyx and Tests that its `ThirdParty` does not list (OnyxPlayer never ImGui or asio, Arch D2); a C or C++ file outside `Vendor/` that no component's `Roots` covers |
| L4 | `<entt/…>` outside `Onyx/Scene/EnTT.h`; `<sol/…>` outside `Onyx/Script/Internal/ScriptSol.h` (Arch D99), tests included, except the vendor smoke source `Tests/Vendor/VendorSmoke.cpp` (WP 2.1), which includes every vendored public header by design (`LayeringRules.json` lists it under `L4Exempt`, the one entry) |
| L5 | A platform macro (`OX_PLATFORM_*`, `_WIN32`, `__APPLE__`, `__linux__`, `TARGET_OS_*` and the other OS macros of `PlatformConditionals.Macros`) in `#if`/`#ifdef`/`#elif` outside the allowed paths (`Tests/**` is allowed: tests check OS behaviour such as mode 0600, console attachment and termination signals with OS APIs, Arch D88); compiler macros (`_MSC_VER`, `__clang__`, `__GNUC__`) are not platform macros |
| L6 | A third-party include in a public engine header (an `Onyx/Source/Onyx/**` `.h` outside `PrivateHeaders`) beyond glm anywhere, nlohmann in `Core/JSON.h`, spdlog and fmt in `Core/Log.h`, EnTT in `Scene/EnTT.h`, NVRHI in RHI and Renderer headers; in an `OnyxEditor/Source/**` or `OnyxTools/Source/**` header, beyond those plus ImGui and ImGuizmo (editor only: `EditorActions.h` uses `ImGuiKeyChord`, `OE/ImGui` headers use NVRHI), so asio, glslang, cgltf, stb, Jolt, Lua, sol2, miniaudio, GLFW and Vulkan stay in `.cpp` files (Arch §4); in an `OnyxPlayer`, `OnyxShaderTools` or tool (`Tools/*`) header, beyond its component's `HeaderThirdParty` |
| L7 | A private header (`<Owner>/Internal/**` of a `PrivateHeaders` entry: the Onyx modules, OnyxEditor areas and OnyxTools areas, Arch D28) included from outside its owner, except by the owner's unit tests (`Tests/Unit/<Module>/`, `Tests/Editor/<Area>/`, `Tests/Unit/Tools/<Area>/`); third-party includes are allowed in private headers |
| L8 | `ForbiddenCalls`, token lists owned by the designs that need them (RHI.md §5.2 and Arch D34: throwing NVRHI calls outside `O/RHI/`; Scripting.md §12: sol2 registration (`new_usertype`, `new_simple_usertype`, `new_enum`, `set_function`, `create_named_table`, `create_table_with`; not the generic `set`) outside `Script/Internal/ScriptAPIBuilder`) |
| L10 | A third-party include in a module's source file or private header that the Arch §4 table does not list for that module, and a library that the module's `ThirdPartyFiles` restricts outside the files of its globs: Platform's `vulkan` (`vulkan.h`, types only) only in its GLFW window TU, `Platform/Window*.cpp`, `Platform/Glfw*.cpp` and `Platform/Internal/Window/**` (WP 5.1's paths); Core reaches Platform only through the link-time `PlatformHooks.h` definitions, Arch D29, never an include |
| L9 | `ForbiddenTokens` (each over the files its `AppliesTo` selects, every file when absent): Arch §1 banned features, whole families (`std::format` and the rest of `<format>`: every `std::` name containing `format` but `std::chars_format`, so `std::formatter`, `std::format_error` and `std::format_context` fail too, `std::jthread`, `std::stop_token`, `<stacktrace>`, chrono time zones, `co_await`/`co_yield`/`co_return`, modules, `<execution>`, `std::source_location` in public headers, `std::to_chars`/`from_chars` outside reviewed `Core/` files); `std::filesystem` outside `Platform/FileSystem*`, `OnyxShaderTools/**` and `Tools/OnyxShaderCompiler/**` (no Onyx dependency there, RHI.md §8.2), and `setlocale` (Arch §8.1); a vulkan.hpp include (`<vulkan/vulkan*.hpp>`) or a `vk::` name outside `O/RHI/` and `Tests/` (Arch D34: the calls that can throw `vk::SystemError` stay in `O/RHI/` wrappers); `std::random_device`, `rand(` and `std::*_distribution` outside `Platform/SecureRandom*` (Arch §14); the identifiers `near` and `far` anywhere in Onyx C and C++ files (`<minwindef.h>` defines both as empty macros even under `WIN32_LEAN_AND_MEAN`, and every TU that includes `vulkan.h` with NVRHI's PUBLIC `VK_USE_PLATFORM_WIN32_KHR` gets them, so `float near` breaks only Windows builds; write `nearClip`, `farClip`); an identifier followed by `(` that equals a Win32 A/W function-like macro, in every Onyx C and C++ file (GLSL is not affected; Arch D62: `GetEnvironmentVariable`, `SetEnvironmentVariable`, `CreateDirectory`, `RemoveDirectory`, `CopyFile`, `MoveFile`, `DeleteFile`, `GetObject`, `LoadImage`, `DrawText`, `GetMessage`, `PostMessage`, `SendMessage`, `CreateWindow`, `CreateEvent`, `CreateMutex`, `CreateSemaphore`, `CreateFont`, `GetClassName`, `MessageBox`, `Yield`; Windows code calls the explicit `…W` functions) |

Diagnostics read `path:line: [L2] Scene includes Onyx/Renderer/RenderScene.h; allowed: Core, Platform, Asset (Arch §4)`.

### 9.5 `CheckFiles.py` (`files [--staged | --changed]`, `downloads --preset P`, `pending [--json]`, `include-directories --build-dir DIR`, `--self-test`)

| Rule | Scope |
|---|---|
| F1 valid UTF-8 without BOM; F2 LF only; F3 a final newline and no trailing whitespace | Every tracked text file outside `Vendor/<Name>/` and the content-locked `Examples/Trifall/` (Arch D114: the agent's project as git stores it under the project's own `.gitattributes`, which `Lint: Trifall provenance` checks) (`.bat`, `.cmd`, `.ps1` keep CRLF per `.gitattributes`) |
| F4 in comments (a marker inside a string literal is text): `TODO` only as `TODO(<Area>): KI-<WP>-<n> <text>`, `<Area>` a module or a commit area of Arch §17.5, with an existing `docs/KnownIssues/KI-<WP>-<n>.md` that is not Closed; `FIXME`, `XXX` and `HACK` never (Arch D67, CodeStyle §5) | Onyx-owned C/C++, GLSL, CMake, Python and Lua files (not `Examples/Trifall/`, Arch D114) |
| F5 no generated file in the index: `api.json`, `onyx.d.lua`, `commands.json`, `*.spv`, `compile_commands.json`, `CMakeUserPresets.json`, `*.oxpak`, cooked `.ox{mesh,tex,env,model,clip}` (Arch §8.3, D59), `*.actual.png`, `*.diff.png`, `.onyx/`, `build/`, `Exports/` (D25) | `git ls-files` |
| F6 PascalCase file and folder names (of a file, the part before its first `.`; exceptions `oxpch.*`, `Main.cpp`, `CMakeLists.txt`, `Tests.cmake` and names starting with `.`) | `*/Source/`, `*/Shaders/`, `Tests/` |
| F7 headers begin with the line `#pragma once`; `.cpp` files of PCH targets start their code with `#include "oxpch.h"` (the sources under `Onyx/Source/`, `OnyxTools/Source/OnyxTools/`, `OnyxEditor/Source/OnyxEditor/`, `Tests/{Support,Unit,Editor,GPU,Golden,System}/`, `Tests/Fuzz/Entries/`, `Tests/Perf/<Module>/` and `Tests/Robustness/*.cpp`). The PCH targets, each precompiling `oxpch.h` itself (`REUSE_FROM` needs identical flags), are `Onyx`, `OnyxTools`, `OnyxEditorLib`, `OnyxTestSupport` and every test executable; `OnyxEditor`, `OnyxPlayer` and `OnyxCooker` (few sources) and `OnyxShaderTools` and `OnyxShaderCompiler` (no Onyx dependency, so `oxpch.h` is not on their include path) use none, and `Vendor/Integration/DoctestImpl.cpp` is compiled into `OnyxTestSupport` with `SKIP_PRECOMPILE_HEADERS` | Onyx-owned sources |
| F8 `DescribeType` field lint: each `.Field("X", &T::Y` has X equal to Y (Scene.md §3.1) | `Onyx/Source/Onyx/` |
| F9 no `*_clock::now` (qualified by `std::chrono::` or not), no alias of a `std::chrono` clock (`using Clock = std::chrono::steady_clock`, `typedef`), no `using namespace std::chrono` or using-declaration of a clock, no `time(`, `rand(`, `std::random_device` | `Tests/{Unit,Editor,GPU,Golden,System}/` |
| F10 `NOLINT` and `NOLINTNEXTLINE` name their checks and give a reason | Onyx-owned sources |
| F11 sanitizer suppressions and ignorelist entries are `<type>:<pattern>` with a type their sanitizer knows and name only third-party symbols, sources or libraries (no Onyx frame, library or source, no pattern of wildcards alone; ignorelist `src:` patterns start with `*/Vendor/<Name>/`), each after a `# <reason>; KI-<WP>-<n>` line (directly or in a block of entries) naming an existing known-issue file that is not Closed; ignorelist entries sit under an `[address]`, `[undefined]` or `[thread]` section | `Tests/Sanitizers/{*.supp,Ignorelist.txt}` |
| F12 GLSL function definitions are PascalCase (`^[A-Z][A-Za-z0-9]*$`, `main` excepted) and locals camelCase where a declaration is recognised; the `a_ v_ u_ o_` prefixes are asserted by the binding-reflection test (RHI.md §15), which sees every reflected interface variable | `*/Shaders/**/*.{vert,frag,comp,glslh}` |
| F13 each `OX_TEST_PENDING` marker takes a string literal `"N.k"`; `pending` lists the markers for `RunTests.py` (T17), with `--json` as one `PendingMarkers` document `{FormatVersion, Markers[{Case, File, Line, WorkPackage}], Type}` (`Case` null for a marker that decorates no `TEST_CASE`) | `Tests/**` |
| F14 acronyms (Arch D87, CodeStyle §1): an identifier, file or folder name containing a listed acronym in any casing other than the listed one (`Gpu`, `Json`, `Uuid`, `IoError`) at a word boundary; an all-lower-case word is never a violation (camelCase starts an acronym lower case, `jsonText`, and Python's snake_case and module names write words so); the third-party proper names of CodeStyle §1 (`ImGui`, `ImGuizmo`, `EnTT`, `NVRHI`, `GLFW`, `Vulkan`, `MoltenVK`, `Lua`, `Jolt`, `Mesa`, `NlohmannJson`) are taken out of a name wherever they appear before its words are judged (`ImGuiRenderer.h`, `OnImGuiRender` and `OnyxEditor/Shaders/ImGui/` pass, `ImGuiJsonDump.h` and `WriteImGuiJsonDump` fail on `Json`; a name that starts with `ImGui` is ImGui's own and skipped, below); tokens carrying a third-party prefix (`ImGui…`, `ma_`, `stbi`, `cgltf`, `glfw`, `vk`), tokens whose qualifier chain holds a third-party namespace or prefix (`nvrhi::CpuAccessMode::Read`, `std::chrono::duration`, `JPH::`, `ImGuiIO::Fonts`; a template-id qualifier counts by its template name), names that the global scope qualifies directly (`::GetCurrentProcessId`, a C or OS API, also after a C++ keyword, which names no scope: `return ::GetCurrentProcessId()`, `public ::Base`) and member names after `.` or `->` (not after a pack's `...`) are skipped, while Onyx's own qualified names (`Onyx::GpuError`, `Renderer::JsonStats`, `::Onyx::UuidSeed`, also after a keyword) are checked; the list is `Scripts/Acronyms.json`, the same data that Core's reflected-name assertion compiles in | Onyx-owned C/C++, GLSL, Lua under `Tests/FeatureTest/`, Python, file and folder names under `*/Source/`, `*/Shaders/`, `Tests/`, `Scripts/` |
| F15 no CMake command, command keyword, variable, property, policy, generator expression, presets schema version, preset field or preset macro newer than CMake 3.28 (data in `Scripts/CMakeCompat.json`, compiled by WP 2.3 from the official CMake 3.29–4.5 release notes; e.g. `CMAKE_LINKER_TYPE`, 3.29); `cmake_minimum_required` and `cmake_policy(VERSION)` name at most 3.28, and a newer policy is set only under `if(POLICY CMP<NNNN>)`: every policy from CMP0156, the first after CMake 3.28's CMP0155, listed or not, since policies are numbered in release order (the data lists CMP0156 to CMP0226 without a gap) | Every Onyx-owned `CMakeLists.txt` and `*.cmake` file, `CMakePresets.json` |
| F16 platform file names (Arch D88): a file or directory whose name contains `Windows`, `Win32`, `Win`, `MacOS`, `Darwin`, `Apple`, `Posix`, `Unix` or `Linux` as a whole PascalCase word (starting the name or after a lower-case letter, digit or `_`, and followed by an upper-case letter, a digit, `.` or the end; so `Window.h`, `WindowEvents.h` and `Tests/Golden/EditorWindow/` pass) must be an `<OS>/` directory or a `<Name><OS>.<ext>` file with `OS` ∈ Linux, Windows, MacOS, Posix | `*/Source/`, `Tests/` |
| F17 no absolute path in a committed scenario (Arch D95): in a request line of `Tests/Scenarios/**/*.jsonl`, a param that accepts an absolute path (`project.create` and `project.open` `Path`, `asset.import` `Sources[]`, `project.export` `OutputDirectory` and `PlayerRuntime`, `player.run` `Directory`, `docs.export` `OutputDirectory`: Automation.md §10.4's list, as data in `CheckFiles.py`) must be relative or start with `${ProjectDir}`, `${ScenarioDir}`, `${TempDir}` or `${InputsDir}`, every line is a JSON object, and no decoded string of any line (keys included) contains a home-directory prefix (`/home/`, `/Users/`, `/root/`, or `<drive>:/Users/` and `<drive>:\Users\` for any drive letter); free text such as a `UIText` "R: Restart" or "~ Paused ~" passes, and every other path param is project-relative by `ValidateProjectPath` at run time; `Expect` pointers are not paths | `Tests/Scenarios/**/*.jsonl` |
| F18 no `;` in a test-case name (§2.4): every doctest case outside a preprocessor directive (`TEST_CASE`, `TEST_CASE_CLASS`, `TEST_CASE_FIXTURE`, `TEST_CASE_TEMPLATE`, `TEST_CASE_TEMPLATE_DEFINE` and the `SCENARIO` forms, also spelled `DOCTEST_…`) is named by string literals, adjacent ones joined and only decorators (`* …`) after them, and the name they spell, escapes decoded and raw literals included, holds no `;`, which would split its CTest registration into parts that select no case. A source scan sees every direct use of these macros, also in files that a preset does not compile (platform files) and in the pending cases that the discovery never lists; a case registered through a project macro that wraps or aliases one is not seen, so a preprocessor directive that names one of these macros outside comments and literals fails (`#include` and `#import` header names excepted), and such a macro needs F18 extended first; `SUBCASE` names never reach CTest | C and C++ files under `Tests/` |
| F19 no line wider than 120 columns (CodeStyle §2), also where clang-format leaves a line as it is: comments, which `ReflowComments: Never` keeps as written, and raw string literals, which it never splits (it splits ordinary ones, `BreakStringLiterals`). Columns count as clang-format counts them: a tab advances to the next multiple of 4, a wide or full-width East Asian character takes 2, a non-spacing or enclosing combining mark none and every other code point 1; each such line is reported with its width (3.amend-1) | C, C++ and GLSL files outside `Vendor/<Name>/`, `Vendor/Integration/` included (not `Examples/Trifall/`, Arch D114) |

`downloads --preset P` configures `P` into a scratch build directory under `$TMPDIR` (`cmake --preset P -B <scratch>`
from the work tree, no `-S`; never the preset's own build directory) with `--trace-expand --trace-format=json-v1
--trace-redirect` and `-DFETCHCONTENT_FULLY_DISCONNECTED=ON` and fails if any executed command is `FetchContent_*`,
`ExternalProject_Add*` or `file(DOWNLOAD …)` (`Lint: configure makes no downloads`, Arch §3.5); without
`--trace-expand` a CMake 4.4.3 probe traced `file(${verb} …)` unexpanded. That test takes its preset from the name of
its build directory, `build/<preset>`, and in any other build directory (an agent's `-B` folder `build/Agent-*`
included) it is registered as a failing test that names the reason; CI, the gates and the workflows use
`build/<preset>`.

`include-directories --build-dir DIR` (`Lint: include directories`, 2.amend-5) reads `DIR/compile_commands.json` and
fails when a file or directory directly inside an include directory of a compile command takes the name of a C or C++
standard header with letter case ignored: macOS and Windows file systems ignore case, and user, `-isystem` and
`/external:I` directories are searched before the toolchain's own headers, so the vendored `VERSION` files of Phase 2
became `<version>` there (Dependencies §7.2; Linux never notices). The names are `Scripts/StandardHeaders.json` (C23
7.1.2, C++26 [headers] with the `<cxxx>` headers and the removed C++ headers), the data with which `Vendor.py sync`
refuses such a name in a vendored tree's root. It reads both database forms (`arguments`, and `command`, split as
clang's tools split it: by the Windows C runtime's rules on Windows, else by the POSIX shell's), skips a compiler
launcher (`ccache`, `sccache`, `buildcache`, `distcc`, `icecc`), expands `@file` response files (split by the Windows
rules for `cl` and `clang-cl`, else by the POSIX ones) and takes `-I`, `-isystem`, `-isystem-after`, `-iquote`,
`-idirafter`, `-cxx-isystem` and `--include-directory[-after]` joined or as the next argument, and for `cl` and
`clang-cl` `/I`, `/external:I` and `/imsvc` with either prefix instead. It lists only include directories and response
files inside the work tree or `DIR`, resolving each path component with `lstat` and `readlink` (a symbolic link, and on
Windows a directory junction or another name-surrogate reparse point, is a link), so it never opens or lists anything
outside them; a directory outside both, or a missing one, is counted and skipped, a response file outside them fails,
and a database none of whose include directories exists inside them fails as one of another build. Every configure
preset writes the database (Ninja, `CMAKE_EXPORT_COMPILE_COMMANDS`); a build without one registers the test as a failing
one that names the reason.

### 9.5a `CheckAgentDocs.py` (`Lint: AgentDocs`, `Lint: AgentDocs references`; Arch D48, §17.1; `--self-test`)
Rules are data in `Scripts/AgentDocsRules.json` (Type `AgentDocsRules`, in the layout that `CheckAgentDocs.py --help`
defines and reads strictly): the hard-rule sentences of Arch §17.1 (verbatim), the required `AGENTS.md` section
headings, the project template's own required headings (`Purpose`, `Workflow`, `Conventions`, `Project layout`,
`Verification`; a game project carries none of the engine's hard rules or headings), the line limits (200, skills 150,
template `AGENTS.md` 120) and the Arch §17.2 skill table with each skill's owning WP and required frontmatter keys, and
(Arch D112) `PlannedScripts` and `PlannedCommands`: each script or command that a later WP adds, with that WP
(`AgentRun.py` 4.6, `Package.py` 10.3, `play.step` 8.4, `player.run` 10.3, …; 79 commands, filled from the Roadmap and
Automation.md §8 by WP 2.3).

- **Structure** (`Lint: AgentDocs`, `CheckAgentDocs.py [structure]`, from WP 2.3): it fails on a missing or overlong
  `AGENTS.md`, a missing heading, a hard rule that is not exactly its item of the hard rules' numbered list (item k,
  with its continuation lines and every indented line after it up to the next item, after a blank line too, equals
  rule k after whitespace runs become one space; a qualifier, an appended exception, an exception in an indented
  paragraph, fenced block or heading of any level below the item, a repeated or an extra item fails, while a paragraph
  that starts in the first column after the list is no part of a rule; a `##` or `#` heading ends the section in the
  first column, or indented where no item is open; text that ends an item, a heading or fence in the first column or
  any first-column line after a blank line, belongs to no rule and is compared with none, so a first-column paragraph,
  `###` heading or fenced block between two rules or right after the last one passes like the paragraph after the
  list, although it renders beside the rules: reviews check that no such text qualifies a rule), a first `##` section
  other than the hard rules, a
  `CLAUDE.md` without the line `@AGENTS.md`, a skill directory without `SKILL.md`, a skill whose frontmatter is not
  the strict YAML subset that skills use (Claude Code reads a skill whose frontmatter is no YAML with no fields at
  all) or whose frontmatter `name` differs from its directory or whose `description` is empty, a missing `paths:` or
  `disable-model-invocation: true` where the table requires it, a table skill missing although its WP appears in a
  `Work-Package:` trailer on `main` (an `N.k` value, Arch D76), a template `AGENTS.md` over 120 lines or without its
  own headings, a template `CLAUDE.md` without `@AGENTS.md`, any `onyx-make-game` copy under
  `OnyxEditor/Resources/ProjectTemplate/` (the build copies the repository skill, Arch §12.2), a `Scripts/<Name>.py`
  path in a code span or fenced code block (of these documents and every Markdown file of a skill directory) that does
  not exist (unless `PlannedScripts` lists it with a WP not yet on `main`, so `onyx-phase-gate` can name `AgentRun.py`
  from WP 2.0 on), and a flag written after an existing script's path that its `--help` does not list; a checkout
  without a `main` branch is exit 4.
- **References** (`Lint: AgentDocs references`, `CheckAgentDocs.py references --editor <exe> --player <exe>`,
  implemented by WP 2.3 and registered by WP 4.3 in `Tests/Lint/AgentDocsReferences/Tests.cmake`; it runs
  `<editor> docs export --out <scratch>` into a scratch directory inside the repository and reads `Commands[].Name` of
  its `commands.json`): over the same documents, the template's agent
  files and the MCP server instructions (the `MCPInstructions.md` that `docs export` writes, Automation.md §11.3), it
  extracts code spans (every word of the plain-text instructions, as the build serves them: only the units whose
  commands are registered, Automation.md §11.3) and fails on an MCP tool name (`<domain>_<verb>` of a command domain,
  the first `_` read as `.`, or written `mcp__onyx__<name>`) or a `<domain>.<verb>` command name of a command domain
  (a domain of `commands.json` or `PlannedCommands`, so `detect_leaks` or `build.ninja` are no commands) absent from
  the `commands.json` that `OnyxEditor docs export` writes, unless `PlannedCommands` lists it with a WP not yet on
  `main`, and on an `OnyxEditor` or `OnyxPlayer` flag absent from that executable's `--help` grammar. A renamed
  command or flag therefore fails a test instead of turning the zero-intervention recipe into wrong guidance, while
  texts may describe the tools a later phase adds.

The self-test seeds a missing hard-rule sentence (rules 2, 9 and 10 included), a hard rule with a qualifier or an
appended exception, an exception below a rule after a blank line in a paragraph indented by 2, 3 or 4 spaces or a tab,
in an indented fenced block and in an indented `###`, `##` or `#` heading, and in an indented `##` or `#` heading
directly below the last rule, an extra hard-rule item, a renamed MCP tool against a fixture `commands.json` (on fake
executables, in a document and in the MCP instructions), an unknown `OnyxEditor` or `OnyxPlayer` flag, a missing
script and an unknown script flag, and a planned command and script whose WP is already on `main`; it accepts a
template `AGENTS.md` without the engine's hard rules, a paragraph after the hard-rule list, a numbered list below an
indented `##` heading after that paragraph and a planned command or script whose WP has not merged.

### 9.6 Vendor
`Vendor: verify` (`Vendor.py verify`, Dependencies §7.2); `Vendor: verify detects a modified file` (a CMake script test,
`Tests/Vendor/VerifyDetectsModifiedFile.cmake`: it copies `Vendor/Vendor.json` and `Vendor/MikkTSpace/` into
`TestOutput/Tmp/VendorVerifyDetectsModifiedFile/`, checks that `Vendor.py --root <copy> verify MikkTSpace` passes,
flips one bit of `mikktspace.c` and expects exit 1 with the changed `TreeSHA256` reported; a doctest case could not run
before WP 2.4, because `TempDirectory` calls the Platform file-system stubs); `Vendor: smoke target runs`
(`OnyxVendorSmoke`, source `Tests/Vendor/VendorSmoke.cpp`, includes every vendored public header with strict warnings
and `-Werror` and asserts `static_assert(LUA_VERSION_RELEASE_NUM == 50409)` after `<sol/sol.hpp>`, Arch D99; built in
`all`, run in every preset incl. ASan); `Vendor: a host lua/lua.h on CPATH or -isystem never reaches sol2` (a CMake
script test, `Tests/Vendor/HostLuaHeaders.cmake`, registered in GCC and Clang presets only, since MSVC has neither
`CPATH` nor `-isystem`: it reads `OnyxVendorSmoke`'s compile command from `compile_commands.json` and checks that it
passes the forwarding headers' directory as a plain `-I` and `Vendor/Lua/src` not at all, since `OnyxLua` keeps that
directory PRIVATE; it writes a fake `lua/{lua.h,lauxlib.h,lualib.h}` with `LUA_VERSION_RELEASE_NUM 50408` below
`TestOutput/Tmp/VendorHostLuaHeaders/`, then compiles `VendorSmoke.cpp` with the target's own flags twice, once with
the fake's directory on `CPATH` and once added as `-isystem`; both compiles succeed, so the generated forwarding headers
won and the assertion held, and the same two compiles without the forwarding headers' `-I` fail at that assertion, so
the compiler did see the fake). On MSVC the `windows` and `windows-min` CI builds of `OnyxVendorSmoke` (`/W4` with
warnings as errors, from the Phase 2 gate) prove that the forwarding headers' `_MSC_VER` branch, MSVC's
`#pragma system_header`, compiles warning-free (Arch D99).

## 10. Runner, gates, hooks, tools

### 10.1 `Scripts/RunTests.py` (WP 2.3)
```
python3 Scripts/RunTests.py [--preset P] [--labels L[,L…]] [--tests REGEX] [--jobs N] [--no-build]
                            [--repeat-until-fail N] [--ci]
python3 Scripts/RunTests.py --gate wp|phase|release [--keep-going] [--jobs N]
python3 Scripts/RunTests.py --check-requirements [--phase N]
python3 Scripts/RunTests.py --ci-job JOB [--jobs N]   # CI only: the job's merged steps of Scripts/Ci/Jobs.json (§12)
python3 Scripts/RunTests.py --fetch-ci                # CI job results of the gate-tested HEAD (Arch D108, D116, D117)
python3 Scripts/RunTests.py --check-origin REMOTE URL # pre-push hook: refuses unless the repo is public (Arch D117)
python3 Scripts/RunTests.py --self-test
```
- Steps: tool checks (§10.4: the CMake, Ninja, git and Python minimums; clang-format only when a step selects `lint`,
  clang-tidy only for such a step of a Clang preset; the GLFW X11 headers on Linux, Dependencies §8); with `--gate`,
  the hooks-path precheck (`git config core.hooksPath` must be `.githooks`, else exit 4); before the first step, the
  `OX_TEST_PENDING` markers, which CTest never lists and `Scripts/CheckFiles.py pending --json` (§2.4, F13) does,
  failing one that names a merged WP or the WP under test (its worktree's `OnyxWorkPackage.json`) under `--gate wp`
  and any under `--gate phase` and `--gate release` (T17; a run whose markers cannot be listed fails); `cmake --preset
  P`, also when `build/P` is configured (`CMakePresets.json` is no regeneration dependency of the build, so only this
  applies a changed preset before the build that the step records); build; pre-checks over `ctest
  --show-only=json-v1` (duplicate or illegal names; exactly one known label per test, and doctest's
  `<Target>_NOT_BUILT` placeholder of an executable that was not built is named; every test carries exactly the
  `ENVIRONMENT_MODIFICATION` list and sanitizer option set that its generated `<Target>-<Label>-Properties.cmake`
  assigns, compared as values, never as literal strings, T19, and keeps `XDG_CACHE_HOME`, `ONYX_SETTINGS_DIR`, `TMPDIR`,
  `ONYX_TEST_WRITE_ROOTS` and, on a device-creating label, `MESA_SHADER_CACHE_DIR` at or below its preset's
  `TestOutput/`, §2.3); around each step,
  its preset's `TestOutput/Warnings/` cleared before and its `TestWarning` documents read after (§3, §10.2); under
  `--gate phase` also `PreCommit.py audit` (§10.3) and, before the sanitizer steps, `build/linux-clang-asan` and
  `build/linux-clang-tsan` emptied but for the other gate's step directories `TestOutput/Gate-<other gate>-<n>/` (whose
  JUnit files that gate's record lists, so `--gate phase`, `--gate release` and `--check-requirements` over both
  records work in Arch D116's order, also after a rerun),
  so they configure and build from clean with every build-time tool run and test discovery (Arch D98); the
  empty-selection rule (T27): `RunTests.py` counts the registered tests of each selected label over `ctest
  --show-only=json-v1`; a label with none fails the step once its first-test WP (§2.1) is on `main` or under test, and
  a step whose labels all have none before that is `Empty` (`Result: Passed`, no CTest run, `"JUnit": null`); `ctest
  --preset P --output-junit
  <TestOutput>/<step dir>/JUnit.xml --output-on-failure --no-tests=error -L '^(<labels>)$'` (the step directory is
  `Gate-<gate>-<n>` under a gate, else none; the mirrored test presets carry no label filter, because ctest ANDs `-L`
  options, and set `noTestsAction` `error`, while only the bootstrap workflows' `ci-*` test presets filter labels and
  use `ignore`, Arch §3.4), adding `-FA ^Coverage$` when `coverage` is not selected; JUnit →
  `Summary.json` beside it; post-run checks: every `FeatureMatrix` entry passed in this gate (a CTest entry with a
  Passed result in at least one of its JUnit files and no other result in any, a `Golden` entry's result `Compared` and
  `Passed` from a case that passed in this gate, a `FeatureTest` entry `Passed` in every main-run record, the
  `TestCaseRecord`s with `MainRun: true`; from WP 10.4, T24, §6.3), and under `--gate phase` every committed scenario's
  `Environment` directive equals the reference preset's environment on this machine, read from
  `build/linux-clang-debug/bin/OnyxEditor --version --json` (T25: a toolchain or libc update forces an `env-<date>`
  refresh first); with `--gate`, the `GateRecord` (§10.2: a failed run beside the tree's passed record, never over
  it), unless the working tree changed while the gate ran, which fails it and writes no record. `ONYX_CI_TOKEN` reaches
  no child process of a run or gate and no git process, so no build, test or script can print or write it.
- `--check-requirements` (run by `onyx-phase-gate` after the phase's agent run and `--fetch-ci`, before the `N.gate`
  commit, Arch D116) implements Arch §16.6's requirements check exactly (D93, D107): it reads `docs/Requirements.md`,
  takes as due every proof whose own `(N)`, or else its row's `Closes`, is a phase with a `phase-<k>` tag or the phase
  being closed (`--phase`, default the `Phase:` trailer of `HEAD`), reads the `phase` `GateRecord` of `HEAD`'s tree and,
  whenever Phase 10 is in the due set, its `release` one (every such gate runs `--gate release`, Arch D116; a record
  that is missing, failed or names another `Gate` or `TreeHash` than its file name, a newer failed run of the tree
  (`<TreeHash>-<gate>.failed.json`), a JUnit file that a record lists but that is missing, and a step's build
  directory that is not configured, where `ctest` never runs, fail the check)
  and, from the working tree, the user's acceptances (the `NotVerified` entries of `Scripts/ToolVersions.json`, each
  citing the `docs/Decisions.md` heading of the acceptance, §10.4; the `N.gate` commit then records those of this
  gate), and fails unless each due proof holds: a CTest name or `fnmatch` glob (case-sensitive; a `*` or `?` makes a
  glob) that `ctest --show-only=json-v1` of the presets of the records' steps lists (a glob at least once), every test
  it lists having a Passed result in at least one JUnit file that the records list and no other result in any (`Empty`
  steps list `"JUnit": null` and are skipped); a `Golden <Suite>/<Name>` whose image exists and whose `GoldenResult`
  (§3) in a preset of those steps says `Compared` and `Passed` and names a `TestCase` that passed in that preset's
  step; an `AgentRun <Run>` whose last attempt, the one its gate counted (Arch D69), says `Result: Passed` (only that
  field is read, leniently, since WP 4.6 defines the report); a `CI <job>` whose `TestOutput/CI/<job>.json` says passed
  for `HEAD`; a `Decision <text>` that a `docs/Decisions.md` heading contains; or an acceptance that names the proof:
  the standing one of every agent-run proof and every proof that reads a run's output (U5 declined, Arch D118), or the
  user's acceptance of a container case that the release gate could not run (Arch D46) or of a CI job that failed at
  the gate and has its known-issue file (Arch D108; Requirements.md §1). It also fails unless every `NotVerified` item
  that the records report is accepted. The `N.gate` commit adds a gate's `docs/Decisions.md` headings and `KI-N-<n>`
  files only after this check, so the check reads both from the working tree: an acceptance counts only when the
  heading it cites is there (an entry whose heading is missing fails the check), an accepted CI job only when the
  `KI-N-<n>` file that its entry's `Reason` names is there too and the job's result for `HEAD` is no success, and an
  accepted container case only while `HEAD`'s `docs/Decisions.md` lacks that heading, so it counts at the gate that
  adds it, and each later release gate that cannot run the container path asks the user again (Roadmap Phase 10). Only
  this check reads acceptances, so no gate step waits for one (Arch D46). Its table, with every accepted item, joins
  the phase report.
- `--ci-job JOB` (CI only, T28): runs the steps that `Scripts/Ci/Jobs.json` (Type `CiJobs`: `Jobs{<job>: Steps[{From,
  Preset, Labels | Tests | Command, Exclude}]}`, where the optional `Exclude` is a regular expression passed to CTest as
  `-E`, §12; read strictly) lists for the job whose `From` WP appears in a `Work-Package:` trailer of the checked-out
  history; the empty-selection rule applies as in gates. The merged steps are numbered 1…n into
  `TestOutput/CI-<job>-<n>/` (the job's earlier step directories are removed first), and the job stops at its first
  failed step. A `Tests` step runs `ctest -R <Tests>` without `-L` and with `--no-tests=error`; a `Command` step runs
  from the repository root in its preset's verification environment (Roadmap §0's `$TMP` variables), is never built
  first, runs `python3` as the running interpreter and, on Windows, appends `.exe` to its program. A job none of whose
  steps has merged exits 0 before any tool check; an unknown job exits 2; a checkout whose `HEAD` names no commit, or
  that git refuses ("detected dubious ownership"), exits 4, since it would read as one where no step has merged.
  A failure must be readable from the run itself (2.amend-5): each configure, build and `Command` step streams its
  output to the console as a gate's does and also writes all of it, decoded as UTF-8 with invalid bytes replaced
  (MSVC prints in the console code page), to `Configure.log`, `Build.log` or `Command.log` in its step directory,
  keeping only its last 200 lines in memory. A helper thread reads the output; once the step's process has exited it
  reads for at most 30 more seconds (`OUTPUT_DRAIN_SECONDS`), since a process that the step started can inherit the
  pipe and outlive the build (Ninja on Windows lets every command inherit its output, and MSVC's PDB server can stay),
  and then one line in the log says that reading stopped. A failed step's check messages name its log and quote what
  explains the failure: Ninja's first `FAILED:` block (up to the next `[n/m]` status line, `FAILED:` line or
  `ninja: build stopped`), else the first `CMake Error` message (its indented, blank and `Call Stack` lines, and for a
  `CMake Error: ` message, which `cmSystemTools::Error` prints, such as an invalid preset or a generator that does not
  match the cache, also its lines at column 0 up to a blank line, a `-- ` line or the next `CMake ` line), else the last
  lines, at most 60 lines and 8 KiB. With `GITHUB_ACTIONS=true` the job then prints
  `::error title=<job>: <check>::<message>` for each failed check, in the toolkit's escaping (`%`, CR and LF in the
  message; also `:` and `,` in the title): a failed CTest run gives one per failed test (name, result, label, output
  tail), and after 8 one more counts the rest, so a step stays below GitHub's 10 error annotations; an error that ends
  the job before its checks (an unknown job, a missing tool, an invalid document) is annotated the same way. Each
  message is cut at a line to 4000 UTF-16 code units with a `[...]` line at the cut (a failed test's keeps its first
  line and the end of its output), since GitHub's runner cuts a message at 4096 without a mark; the check messages and
  `Summary.json` keep the whole excerpt. Local runs and gates print no workflow command, and their configure and build
  write straight to the console.
  `--fetch-ci` (Arch D117) reads `GET /repos/<owner>/<repo>/actions/runs?event=push&head_sha=<HEAD>&per_page=100` of the
  public `origin` with the stdlib `urllib`, without authentication, and takes the newest run whose `path` is
  `.github/workflows/ci.yml` (with or without `@<ref>`), since `/actions/workflows/ci.yml/runs` can answer 404 before
  GitHub has registered the workflow and so refuse where the 15-minute rule waits. It replaces
  `build/linux-clang-debug/TestOutput/CI/` with one `<job>.json` per job (Type `CiJobResult`: `{Commit, Conclusion,
  FormatVersion, Job, Type, Url}`) and exits 1, after writing every result, when a job did not succeed. For each job
  that did not succeed it then reads `GET /repos/<owner>/<repo>/check-runs/<job id>/annotations?per_page=100` (a job's
  id is its check run's; one request, GitHub keeps at most 50 annotations a job), prints each annotation's level,
  title, path and message under the job and writes them beside its result as `<job>.Annotations.json` (Type
  `CiJobAnnotations`: `{Annotations[{EndLine, Level, Message, Path, RawDetails, StartLine, Title}], CheckRun,
  FormatVersion, Job, Type}`); a refused request, a network failure or an unreadable answer there is printed and the
  fetch goes on, and a job named like another job's annotations file fails the fetch. It waits for the
  `ci.yml` run of `HEAD` to complete: it reads the runs at once and then every 5 minutes (one request each) and, once
  the run has completed, its jobs (one request per 100 jobs) and the annotations of each job that did not succeed, so a
  gate stays far below GitHub's 60 unauthenticated requests an hour; counting from its start, it exits 4 with the
  repository's Actions URL when no run of `HEAD` exists after 15 minutes (Actions disabled, or `ci.yml` not triggered)
  and with the run's URL when the run has not completed within 6 hours (GitHub's job time limit). Every request sends
  `Accept: application/vnd.github+json`, `X-GitHub-Api-Version: 2026-03-10` and `User-Agent: Onyx-RunTests`, times
  out after 30 seconds and follows redirects only to `https://api.github.com/`; `ONYX_CI_TOKEN` travels only when that
  variable is set, as an `Authorization: Bearer` header that no redirect forwards (never logged or written), and a
  credential in the remote URL is redacted from every message. It exits 4 without a remote, on a 5xx response and,
  with a message that names `ONYX_CI_TOKEN`, on a 401, 403 or 404 response or a reached rate limit (a 429, or a 403
  with `x-ratelimit-remaining: 0` or `retry-after`).
  The orchestrator pushes that `HEAD` before the `N.gate` commit, which reaches the remote with the next gate's push
  (Arch D116); it pushes only `main`, with the user's own git credentials and never forced or with `--no-verify`, and
  only after GitHub's REST API has shown that `origin` is still public (otherwise it stops and asks the user, Arch
  D117). `--check-origin REMOTE URL`, which `.githooks/pre-push` runs for every push, makes that check: it accepts only
  a GitHub URL (`https://github.com/<owner>/<repo>`, `git@github.com:<owner>/<repo>` or
  `ssh://git@github.com/<owner>/<repo>`, with or without `.git`), reads `GET /repos/<owner>/<repo>` with the same token
  and request rules and exits 0 only when the response says `"private": false`; any other host, a private repository, a
  401, 403 or 404 response, a reached rate limit or a network failure exits 4 with a message, which refuses the push.
- Defaults: `linux-clang-debug` and the default labels; opt-in labels run only when named. `--ci`: skipped and
  disabled tests fail (CTest reports a `DISABLED` test as not run: it counts as `NotRun` and fails only under `--ci`,
  while CTest's own `Not Run`, such as the dependant of a failed fixture, always fails), `--schedule-random`,
  `ONYX_UPDATE_GOLDENS` refused (exit 2). `--gate` takes no `--preset`, `--labels`, `--tests`, `--no-build` or
  `--repeat-until-fail` (exit 2; it takes `--jobs`), implies `--ci` and stops at the first failed step unless
  `--keep-going`. Before its steps it removes
  `bin/Runtimes/` from the build directory of each preset it runs, so the `export` cases export with the tested build's
  own player (Export.md §17, Arch §16.6).

| Gate | Steps (preset: labels), exactly Arch §16.6 |
|---|---|
| `wp` | `linux-clang-debug`: default · `linux-gcc-debug`: `unit` |
| `phase` | `wp` · `linux-gcc-release`: default · `linux-clang-asan`: `unit editor` (LeakSanitizer on), `gpu scenario feature` (`detect_leaks=0`, T16) · `linux-clang-tsan`: `unit editor` |
| `release` | `phase` · `linux-gcc-dist`: build, `OnyxPlayer --version --json`, `Tests/Lint/PlayerSymbols.py` on the Dist player · `Package.py --platform linux --container podman --no-install` with `build/Runtimes/Linux/` removed first (rootless podman, Arch D45: the tested tree's container runtime there, which the container cases check and export with, installed beside no editor, so an export that names no `PlayerRuntime` still resolves the editor's sibling player, Export.md §5, §10, §17) · `linux-gcc-release`: `packaging perf` (when the `Package.py` step exits 3 because the container path cannot run (podman unavailable, or the pinned image or snapshot unobtainable), each container case that then skips is recorded as `NotVerified` with that reason, and the gate passes when every other case passes; any other `Package.py` failure, or a container case that skips after a successful build, fails it; a Dist/Release `StateHash` mismatch always fails it, Arch D46) · `linux-clang-fuzz`: `fuzz` |

Exit codes: 0 passed; 1 a test failed (skips under `--ci` included; a container case that skips after the `Package.py`
step of `--gate release` exited 3 is no failure: `Summary.json` and the `GateRecord` list it as `NotVerified`, Arch
D46), a pre-check, the pending-marker rule, the audit or a post-run check failed, an invalid `TestWarning` or
repository document (`Scripts/TestLabels.json`, `Scripts/ToolVersions.json`, `Scripts/Ci/Jobs.json`,
`CMakePresets.json`, `docs/Requirements.md` and the records it reads), or a CI job that `--fetch-ci` fetched did not
succeed; 2 usage (an unknown CI job, and `--check-requirements` without `--phase` while `HEAD` has no single `Phase:`
trailer, included); 3 configure or build failed (a failed `Package.py` step included); 4 environment (tool missing,
older than its minimum or of the wrong major, git's included, Python < 3.12, a missing build header, `core.hooksPath`
not `.githooks` under `--gate`, a git that fails or refuses the repository, `--ci-job` without a `HEAD` commit,
`--fetch-ci` without a remote, refused by the API (a 5xx response included) or without a completed run of `HEAD` in
time, `--check-origin` for a non-GitHub URL, a repository that is not public, a 401, 403 or 404 response, a reached
rate limit or a network failure). A green `--gate wp` is step 1 of the review gate (Arch
§17.3); `--gate phase` closes a phase (Arch §17.4).
`CheckCoverage.py --build-dir B --ctest C [--report F]` (§6.3).

### 10.2 `Summary.json` (per run, or per gate step in `TestOutput/Gate-<gate>-<n>/`) and `GateRecord`
Every document a script writes (`Summary.json`, `CoverageReport`, `LayeringRules`, `ToolVersions`, `WorkPackage`,
`PerfReport`, `Vendor.json`, `RuntimeManifest.json`) goes through the shared `Scripts/OnyxJSON.py`, which implements
Arch §8.2's canonical layout (sorted keys, tabs, LF, one-line scalar arrays, multi-line objects) and its number rule
(Core.md §2.5: exact float32 values with their shortest float32 digits, others with the shortest double digits, both
in fixed notation for decimal exponents −4 to 15, `-0` as `0`).
```json
{
	"BuildID": "3f2a9c1",
	"Checks": [ { "Messages": ["0 pending markers"], "Name": "Pending markers", "Result": "Passed" } ],
	"DurationSeconds": 1412.6, "ExitCode": 0, "FormatVersion": 1, "Gate": "wp", "NotVerified": [], "Pending": [],
	"Result": "Passed",
	"Steps": [ { "Coverage": { "Commands": { "Covered": 79, "Missing": [], "Total": 79 } },
		"Counts": { "Failed": 0, "NotRun": 0, "Passed": 1204, "Skipped": 0 }, "DurationSeconds": 611.0, "Empty": false,
		"Failures": [], "JUnit": "build/linux-clang-debug/TestOutput/Gate-wp-1/JUnit.xml",
		"LabelSeconds": { "golden": 212.4, "unit": 48.1 },
		"Labels": ["unit", "editor", "gpu", "golden", "scenario", "feature", "export", "coverage", "lint", "vendor"],
		"Preset": "linux-clang-debug", "Result": "Passed" },
		{ "Counts": { "Failed": 0, "NotRun": 0, "Passed": 412, "Skipped": 0 }, "DurationSeconds": 801.6, "Empty": false,
		"Failures": [], "JUnit": "build/linux-gcc-debug/TestOutput/Gate-wp-2/JUnit.xml",
		"LabelSeconds": { "unit": 39.7 }, "Labels": ["unit"], "Preset": "linux-gcc-debug", "Result": "Passed" } ],
	"Tools": { "CMake": "4.4.3", "ClangFormat": "23.1.2", "ClangTidy": "23.1.2", "Ninja": "1.13.2",
		"Python": "3.13.15" },
	"Type": "TestSummary",
	"Warnings": [ { "Kind": "GoldenDriverMismatch", "Message": "Renderer/Lighting/SphereGrid: Mesa 26.2.4 → 26.3.0" } ]
}
```
A gate step's `JUnit` is `build/<preset>/TestOutput/Gate-<gate>-<n>/JUnit.xml` (the top-level `DurationSeconds` sums the
steps'), and under a gate every step directory holds the whole gate's `Summary.json` (all steps so far); `Gate` is
`null` in the run form. An `Empty` step carries `"Empty": true` and `"JUnit": null`, since it runs no CTest and writes
no file, and `--check-requirements` skips it (T27); a step's `Result` is `Passed`, `Failed` or `NotRun` (a step after
the gate stopped), and a step that selected `coverage` carries `Coverage` from `TestOutput/Coverage/Report.json`.
`Checks[]` = `{Name, Result (Passed|Failed|Skipped), Messages[]}`, at the top for the run's own checks (pending markers,
audit, post-run checks, working tree) and per step for its configure, build, pre-checks, CTest run and warnings.
`Failures[]` = `{Name, Label, Reason (Failed|Timeout|Skipped|NotRun), OutputTail (≤ 40 lines), Artifacts[]}`;
`LabelSeconds` sums test durations per label; `Tools` names the versions found (CMake, Ninja, Python and, when a step
runs `lint`, ClangFormat and, in a Clang preset, ClangTidy). `Warnings[]` = `{Kind, Message}` are the `TestWarning`
documents of the run's test processes (§3): before each step `RunTests.py` clears its preset's `TestOutput/Warnings/`,
and after it reads every document there strictly into `Warnings` and removes it; an invalid one fails the step, naming
its path, and stays for inspection. `Kind` is `GoldenDriverMismatch`, `GoldenNotCompared` (an in-case golden skipped
under T25) or `ExpectationNotCompared` (recorded hashes of another environment, with their count). `Pending[]` = `{File,
Line, Name, WorkPackage}` lists the `OX_TEST_PENDING` cases (`Name` is `null` for a marker that decorates no
`TEST_CASE`); `NotVerified[]` (`{Name, Reason}`) lists the `packaging` container cases that skipped after the
`Package.py` step of `--gate release` exited 3, each with that step's reason (Arch D46).
**`GateRecord`** (Arch D47): a gate also writes `$(git rev-parse --git-common-dir)/onyx/gates/<TreeHash>-<gate>.json`
when it passed (removing `<TreeHash>-<gate>.failed.json`) and `<TreeHash>-<gate>.failed.json` when it failed, beside the
tree's passed record, which a failed run never replaces: a commit's `Tests:` trailer names the passed record, and a
later failing run of its tree (a first-test WP's baseline gate in a fresh worktree, a rerun after a toolchain update)
must not contradict it (`Scripts/OnyxGit.py` `store_gate_record`); the `.failed.json` file says that the newest run of
the tree failed. Both are `{FormatVersion, Gate, Result, TreeHash, Steps[{Preset, Labels, Counts, Result, Empty,
JUnit}], NotVerified[], BuildID, Type: "GateRecord"}` (each step's JUnit path, `Result` `NotRun` after the gate stopped
and `Preset` `null` for the `Package.py` step, and the gate's `NotVerified` items, which `--check-requirements` reads,
Arch D46, D106), where `TreeHash` is `git write-tree` of the working tree staged into a temporary index
(`GIT_INDEX_FILE` = a copy of the real index, then `git add -A`), so the real index is untouched and
untracked-but-not-ignored files count; a gate whose working tree changed while it ran fails and writes no record.
Records live in the shared git directory, so every worktree and the orchestrator's checkout see them; nothing under
`.git/` is committed.

### 10.3 Hooks, `PreCommit.py`, `NewWorkPackage.py`
- `PreCommit.py check --staged | --base REF` checks changed files with the four lints, each given `--staged` (or
  `--changed --base REF`): `Format.py --check`, `Tidy.py --preset linux-clang-debug` (cached; Tidy.py reads that
  build's compile commands and Ninja dependency lists, so `cmake --preset linux-clang-debug` runs first when the build
  has no `CMakeCache.txt` and, when a changed path is a C or C++ file or a `.clang-tidy`, `cmake --build --preset
  linux-clang-debug` then brings it up to date: headers generated at build time exist, and every dependency list
  belongs to its unit's current compile command; after a gate in the same checkout Ninja has nothing to do),
  `CheckFiles.py files` and `CheckLayering.py`; then `CheckAgentDocs.py` when an agent document changed (`AGENTS.md`,
  `CLAUDE.md`, `.claude/skills/`, the template's agent files, `Scripts/AgentDocsRules.json`, or a `Scripts/*.py`, whose
  flags the lint checks where documents cite them), `Vendor.py verify` when `Vendor/` changed, `NewWorkPackage.py check`
  inside a WP worktree (with `--staged` under `check --staged`).
- `PreCommit.py commit-msg F` enforces Arch §17.5 and §17.3: `<Area>: <summary>` ≤ 72 characters (`Area` a module
  name or Editor, Automation, Player, Tools, Build, Vendor, Tests, Docs), a blank line, the author's `Phase:` and
  `Work-Package:` trailers in one of the four forms of Arch D76 (`N.k`, `N.amend-<k>`, `N.gate`, `env-<YYYY-MM-DD>`,
  with `Phase:` equal to `N`, or to the current phase for `env-`: the phase of the newest work-package commit on `HEAD`
  while it has no `phase-N` tag, else the lowest untagged phase, 10 or 11 while both are open); the trailers are the
  message's last paragraph, made only of `Key: value` lines. It judges the message as git's cleanup leaves it (`git
  stripspace --strip-comments` up to a scissors line) and refuses a merge (`MERGE_HEAD` exists, as when `git commit`
  concludes a merge or `git merge` commits one: `main` is linear). Then it requires a passed `wp` `GateRecord` whose
  `TreeHash` equals the staged tree (`git write-tree`) and no failed run of that tree after it (§10.2), and an
  `approve` `ReviewRecord` whose `Scope` equals the `Work-Package:` value and whose `PatchId` equals the patch-id of
  `git diff --cached HEAD` (`git patch-id --stable` over the fixed diff options of `Scripts/OnyxGit.py`), with no
  `changes` record of the same scope and patch, and writes back exactly the message it judged with `Tests: wp gate
  passed, <passed> passed in <steps> steps, tree <hash>` and `Reviewed-by: <Reviewer> (review <record>, patch
  <patch-id>, scope <Work-Package value>)` appended to the author's trailer block, so any clone can check them (Arch
  D113) and every `--cleanup` mode commits the judged text (`git commit -m` and `-F` without an editor use
  `whitespace`, which would keep `#` lines). Harness attribution lines are allowed; hand-written `Tests:` or
  `Reviewed-by:` trailers are rejected, so an amended commit that keeps its message, which already carries them, is
  refused; an amend with a fresh message is compared with the commit it replaces, which the `post-commit` hook
  reports. `core.commentChar=auto` is an environment error (exit 4): the hook could not tell comment lines from the
  message.
- `PreCommit.py post-commit` (the `post-commit` hook) checks the commit just made by the audit's rules for a gated
  commit below and, when it breaks them, names the problems and how to take it back (`git reset --soft HEAD@{1}`);
  git keeps the commit whatever the hook returns.
- `PreCommit.py record-review --verdict approve|changes --reviewer NAME --scope <Work-Package value> [--base REF]`
  (run by the reviewer, skill `onyx-review`; `NAME` has letters, digits, spaces, `.`, `_` and `-`, at most 64
  characters) writes the `ReviewRecord` `{FormatVersion, Verdict, Reviewer, Scope, PatchId, TreeHash, Type:
  "ReviewRecord"}` as `<Scope>-<Verdict>-<16 hex digits of its SHA-256>.json` under `$(git rev-parse
  --git-common-dir)/onyx/reviews/`. It stages the worktree into a temporary index exactly as the `GateRecord` does
  (`GIT_INDEX_FILE` = a copy of the real index, then `git add -A`) and takes `PatchId` = `git patch-id --stable` of that
  index's diff against the merge base, with the same fixed diff options, so the new, still untracked files of a WP
  count as they will in the commit; a conflict-free rebase that leaves the three context lines of each hunk alone
  keeps it, and a resolved conflict changes it. The newest verdict on a scope and patch wins: recording one removes the
  records of the other verdict for the same scope and patch, so a `changes` verdict revokes an earlier `approve`. The
  records are read strictly as written (a `Reviewer` like `NAME`).
- `PreCommit.py audit [REF]` (in `--gate phase`) fails unless every commit of `REF` (default `main`) after the one that
  added `.githooks/commit-msg` carries valid generated trailers, and that commit and its ancestors are exactly the three
  bootstrap commits of Arch D74 (`1.gate`, `2.0`, `2.3`, in that order), each with its own `Phase:` and
  `Work-Package:` pair (1 and `1.gate`, 2 and `2.0`, 2 and `2.3`) and a "Bootstrap review: approve by <reviewer>" line
  in its body. **Valid** (Arch §17.3, D113), per commit and in any clone: a single-parent commit (a merge commit fails)
  with a `Phase:` and `Work-Package:` pair of Arch D76; the `Tests:` tree hash equals `git rev-parse <commit>^{tree}`,
  and the `Reviewed-by:` patch-id equals `git show <commit> | git patch-id --stable` computed with those fixed diff
  options and its scope the commit's `Work-Package:` trailer. Each record the trailers name is also checked where
  `$(git rev-parse --git-common-dir)/onyx/` has it: a named `GateRecord` (`<TreeHash>-wp.json`; a later failed run
  of the tree is stored beside it and contradicts nothing) must be a passed `wp` record of the commit's tree with the
  trailer's counts, and a named `ReviewRecord` an `approve` by the trailer's reviewer with the commit's
  patch-id and scope; a missing record is no error, so a fresh clone, a clone that has run its own gates and a clone
  that committed its own work packages all audit the other commits by their trailers alone. Trailers copied from
  another commit, or a commit amended after its gate, fail in every clone.
- `.githooks/{pre-commit,commit-msg,post-commit}` call it, and `.githooks/pre-push` runs `RunTests.py
  --check-origin` (§10.1, Arch D117). They are required in the committing checkout: every gate refuses to
  run unless `core.hooksPath` is `.githooks` (shared by all worktrees of the repository); `AGENTS.md` forbids
  committing with `--no-verify`, and Arch D117 pushing with it; WP agents never commit (Arch §17.4).
  `Lint: PreCommit self-test` proves every commit-hook rejection in a temporary repository, and
  `Lint: RunTests self-test` the `--check-origin` refusals (§18).
- `NewWorkPackage.py create N.k <slug> --owned GLOB… [--frozen-list FILE] [--target-cmake] [--preset P]` branches
  `wp/N.k-<slug>` from `main` into `.claude/worktrees/wp-N.k`, configures `P` (when that fails, it removes the worktree
  and the branch again, exit 3), and stores `OnyxWorkPackage.json` (`Type` `WorkPackage`, with `OwnsTargetCMake`) in the
  worktree's git directory. `--owned` expands the path shorthands of Roadmap §0 (`O/`, `OSh/`, `OT/`, `OE/`, `OESh/`,
  `OP/`, `T/`) and takes `!` exclusion globs; every read of `OnyxWorkPackage.json` checks it as `create` writes it
  (slug, branch `wp/N.k-<slug>`, preset name, globs that compile). `--frozen-list` names a text file with one frozen
  header path per line (blank lines and `#` comment lines ignored): the explicit list each `N.0` handoff records
  (Roadmap §0), accumulated over the phases, never a glob; `create` refuses a glob or a path missing on `main` in it, an
  owned glob that would own a frozen header, and a second branch for the same `N.k`. `--target-cmake` is the one
  exception to the target-`CMakeLists.txt` rule: WP 2.1 alone receives the target `CMakeLists.txt` files by transfer
  from 2.0 to add every Arch §3.1 link edge, and `create` refuses the flag for any other WP value. `check [--base main]
  [--staged]` fails on a changed path (between the merge base and the working tree staged as for the `GateRecord`,
  §10.2, or with `--staged` the staged tree, as the pre-commit hook commits it; its name diff passes
  `--ignore-submodules=none`, like those of the lints' `--staged` and `--changed`, `Scripts/OnyxGit.py`, so every
  gitlink change between the two trees counts whatever `diff.ignoreSubmodules` or a submodule's `ignore` setting says,
  but `git add -A` decides which gitlink commits the staged working tree holds: while a submodule's `.gitmodules` entry
  says `ignore = all`, git 2.56's `git add -A` leaves its gitlink at the staged commit when the submodule's repository
  moves to another, so `check` without `--staged`, the lints' `--changed`, `PreCommit.py check --base` and the
  `GateRecord`'s tree omit that move, as a commit staged with `git add -A` does, until `git add --force` stages it,
  and `--staged` lists it then) outside the owned globs and the WP's own `docs/KnownIssues/KI-<N.k>-<n>.md` files
  (`<n>` a number from 1; target `CMakeLists.txt` files are never owned by an implementing WP, except with
  `OwnsTargetCMake`) or on a frozen header, and lists new headers (allowed under owned globs); outside the owned globs
  it admits only forced updates (Roadmap §0), as additions or modifications: golden images and sidecars, and scenario
  files whose change, diffed as text, has changed lines and every one of them a recorded `StateHash` `Expect` or the
  `Environment` directive (Arch D73, D75, D94); `list`; `remove N.k`, which refuses a worktree with uncommitted changes
  (its `git status` passes `--ignore-submodules=none` too, so a gitlink whose repository moved on counts, which
  `worktree remove --force` would otherwise delete with its new commits) and keeps a branch that is not merged. These
  checks hold in every phase, v1 and after it (Arch D113): a post-v1 WP that needs a frozen header, a target
  `CMakeLists.txt` or another shared registration point gets it through an orchestrator amendment (`N.amend-<k>`)
  that lands first.
- **Bootstrap** (Arch D74). The Phase 1, WP 2.0 and WP 2.3 commits exist before the hooks; each is reviewed by a
  fresh-context reviewer (verdict in the commit body as "Bootstrap review: approve by <reviewer>" and in
  `docs/Decisions.md`), the code commits tested with `cmake --workflow --preset ci-linux-clang` and `ci-linux-gcc`. The
  2.3 commit may carry reviewed fixes to 2.0 files that 2.3's lints expose (a frozen header, `AGENTS.md`, a skill, CMake
  code), each listed in its body and in `docs/Decisions.md`, since no amendment channel exists before the hooks.
  Right after 2.3 merges, the orchestrator sets `core.hooksPath`, runs `--gate wp` on `main` and keeps the
  `GateRecord` before WPs 2.1, 2.2 and 2.4 are created.

### 10.4 `Scripts/ToolVersions.json`
```json
{ "Containers": { "BaseImage": "docker.io/library/ubuntu:24.04@sha256:<WP 10.3>", "Status": "Approved",
	"UbuntuSnapshot": "<WP 10.3>" },
  "FormatVersion": 1,
  "NotVerified": [ { "Decision": "2026-12-02 — Phase 1 gate", "Items": ["AgentRun *", "Golden System/Trifall/*",
	"Lint: Trifall provenance", "Trifall: *"], "Reason": "U5 declined: no agent run executes (Arch D118)" } ],
  "Type": "ToolVersions",
  "Tools": { "ClangFormat": { "Major": 23 }, "ClangTidy": { "Major": 23 }, "ClaudeCode": { "Minimum": "2.1.286" },
	"CMake": { "Minimum": "3.28" }, "Git": { "Minimum": "2.41" }, "MSVCToolset": { "Version": "14.38" },
	"Ninja": { "Minimum": "1.11" }, "Python": { "Minimum": "3.12" }, "VulkanSDKMacOS": { "Version": "<WP 12.3>" },
	"XcodeMacOS": { "Version": "16.0" } } }
```
Scripts look up `clang-format-23`, then `clang-format`, and refuse another major (exit 4: "clang-format 23 required,
found 18; install it from apt.llvm.org"), so the lint tests fail; `RunTests.py` checks clang-format only when a step
selects `lint`, and clang-tidy only for such a step of a Clang preset (§12: the `linux-gcc13` job installs no
clang-tidy, and the Windows and macOS jobs neither tool). `Tools.Git.Minimum` is the oldest git the commit gate works
with: every patch-id needs git's global option `git --attr-source=<tree>` (§10.3), which git 2.41 added (its release
notes; only git 2.56 has computed the patch-ids, `docs/KnownIssues/KI-2.3-1.md`);
`Scripts/OnyxGit.py` reads it for `PreCommit.py` and `NewWorkPackage.py`, and `RunTests.py`'s tool checks read it too,
each exiting 4 on an older git (Dependencies §8). A value that a later WP fills stays a placeholder string (`<WP 10.3>`,
`<WP 12.3>`), since `RunTests.py`'s strict reader wants strings there. `Containers.Status` is `Approved` (U3, granted at
the Phase 1 gate; `Package.py` builds no container runtime otherwise, Export.md E15) and stays so when a release gate
cannot run the container path; that gate records the container cases as `NotVerified` items instead (Arch D46).
`NotVerified` lists the user's acceptances, `{Decision, Items[], Reason}`: `Items` are proofs as
`docs/Requirements.md` writes them, or case-sensitive `fnmatch` patterns over them and over the CTest names that a
`GateRecord` reports; `Decision` is the `docs/Decisions.md` heading of the user's acceptance; `Reason` says why the
items are not verified (for a CI job, naming its `KI-N-<n>` file). WP 2.3 writes the standing entry of Arch D118: U5
was declined at the Phase 1 gate, so it accepts every `AgentRun` proof and every proof that reads an agent run's output
(`Examples/Trifall/**`, the attempt records, the replay scenarios, `Golden System/Trifall/*`); while an entry accepts
`AgentRun` proofs, `AgentRun.py run` and `workflow` exit 3 before starting `claude`, whatever credential the
environment holds (Arch D68, §12.2 step 1). If the user grants U5 at a later gate, that gate's `N.gate` commit (after
its `--check-requirements`, which still counts the entry) removes the entry and adds `AgentRunGrant` `{Decision,
MaxBudgetUSD {<Run>: <USD>}}`: the `docs/Decisions.md` heading of the grant and the cost cap in US dollars that the
user set for each run. `AgentRun.py` then exits 3, also before starting `claude`, for a run without a cap and passes
the run's cap as `--max-budget-usd` (Arch §12.2 step 3), and every due agent run runs at the next gate. The
orchestrator adds every other entry (a container case that `--gate release` could not run, Arch D46, which counts only
at that gate, §10.1; a CI job that failed at a gate, Arch D108) in the `N.gate` commit of the gate at which the user
accepted it; `--check-requirements` reads the entries from the working tree before that commit (§10.1), and no gate
step needs them. An acceptance that no proof names, such as an unverified item of a known-issue file that no test or CI
job checks, is an entry whose `Items` name the items in words that match no proof and no CTest name, as the Phase 2
gate's entry for the two Windows items of `KI-2.4-3` does: the entry documents the acceptance, its `Decision` heading
must still exist, and `--check-requirements` lists it with "accepted at this gate: nothing", since it accepts no proof
and no `NotVerified` item of a record. The orchestrator amendment that verifies an accepted item, or fixes an accepted
CI job, removes the item from its entry, and the entry with its last item (docs/Decisions.md, 3.amend-10, Y-d).
`Tools.ClaudeCode.Minimum` is the agent-run floor that `AgentRun.py` checks (Arch D68, WP 4.6). Ownership moves 2.3 →
4.6 → 10.3 → 12.3 (Roadmap): WP 10.3 fills the digest and snapshot; WP 12.3 adds the CI golden-container digest and the
LunarG Vulkan SDK version of the `macos` job; `XcodeMacOS` (16.0, whose Apple Clang 16 is the macOS floor) and
`MSVCToolset`, the CI minimum toolchains of Arch D104, are WP 2.3's from the start, because the Phase 2 `windows-min`
and `macos` jobs use them; a LunarG validation-layer pin for the Linux GPU jobs, if the Phase 5 gate needs one (Arch
§18), is an orchestrator amendment that the user approves there.

## 11. Performance (`perf`, opt-in; Arch §18, Rendering §13)

| Test | Workload | Budget or record | Gates |
|---|---|---|---|
| `Perf: renderer budgets on the discrete GPU` | `Tests/Perf/Project/`, exactly the Renderer.md §15 perf scene (that document owns its content); `OnyxPlayer --project <copy> --gpu discrete --frames 600 --report` at 1080p `High` | Median GPU frame ≤ 6.3 ms; shadows 1.5, prepass 0.5, GTAO 0.6, lit 3.0, post 0.7 ms, from `PlayerReport.Performance` | Phase 7, release |
| `Perf: physics step` | 1,000 active boxes, 11 workers (helper) | ≤ 2 ms (Physics.md §12) | Phase 8, release |
| `Perf: audio mixer` | 128 spatial voices (helper) | Recorded (Audio.md §15) | Phase 8, release |
| `Perf: script dispatch` | 10,000 empty `OnUpdate`; count-hook overhead on the Feature Test | ≤ 3 ms per frame; overhead recorded (Scripting.md §15) | Phase 9, release |
| `Soak: ...` | §8.3 | RSS growth < 5 % | release |

CPU benchmarks are TestMain helpers in `Tests/Perf/<Module>/` with their own `Tests.cmake`, owned by the measuring
module's WP (Physics 8.2, Audio 8.3, Script 9.1; renderer and the perf project 7.4) and exempt from rule F9. Each test
writes `TestOutput/Perf/<Name>.json` (`Type` `PerfReport`: `BuildID`, `Preset`, `Machine`, `Metrics {<Name>: {Median,
P95, Budget, Unit}}`, `Passed`) and prints one Markdown row per metric for `docs/Performance.md`, which WP 7.4 creates;
afterwards only the orchestrator appends rows, in the `N.gate` commits of Phases 7–9 and every release (Roadmap §0).
`RUN_SERIAL`, a load-average warning before the step, no retries; no
discrete adapter → 77.

## 12. CI (`.github/workflows/ci.yml`, `Scripts/Ci/`; runs on the user's public `origin` from the Phase 2 gate; Arch §16.7, D117)

**Staging** (T28, Arch D108). `ci.yml` (WP 2.3; final form WP 12.3) runs only on pushes to `main` (no `schedule` or
other trigger, so Arch D117's public-origin check precedes every run), checks out with `actions/checkout`
`fetch-depth: 0` (full history, so `Work-Package:` trailers are visible) and runs
`python3 Scripts/RunTests.py --ci-job <job>` in each job (the Windows jobs run `python Scripts\RunTests.py` in `cmd`
after `vcvarsall.bat`, assuming that the `windows-2022` image offers Python 3.12 as `python` and no `python3` command,
which the first CI run verifies, `docs/KnownIssues/KI-2.3-3.md`). Every job runs on a standard GitHub-hosted runner,
free for the public repository; `ci.yml` uses no larger or self-hosted runner and no paid service (Arch D117). Every
job has a `timeout-minutes` (120; `macos` and `release-linux` 150), far below GitHub's 360-minute default, so a hung
step ends its job and `--fetch-ci` sees the run complete; WP 12.3 tunes them. `release-linux` runs as root in its
container over the runner user's workspace, so right after the checkout it trusts that workspace with
`git config --global --add safe.directory "$GITHUB_WORKSPACE"` (`actions/checkout` removes the temporary global
configuration in which it trusted it, and `--ci-job` exits 4 in a repository that git refuses). The workflow sets
`PYTHONUTF8=1` for every job, so the scripts' console streams, files and pipes use UTF-8 whatever the runner's code
page, and every job uploads, beside the artifacts of the table, the step logs of `--ci-job`
(`TestOutput/CI-<job>-<n>/*.log`), whose failures it also prints as annotations that `--fetch-ci` reads (§10.1,
2.amend-5).
`Scripts/Ci/Jobs.json` decides which steps run: WP 2.3 writes every
job of the table below but `golden` (whose container 12.3 chooses) and every step whose `From` WP is in Phases 2–11, so
a step joins when that WP has merged and no WP of Phases 3–11 edits `.github/**` or `Scripts/Ci/`; WP 12.3 adds the
`golden` job and its own steps (`From` 12.3: the golden run, the macOS LunarG SDK with its RHI case list, the Wayland
smoke). From the Phase 2 gate every job but `golden` and `release-linux` builds and runs `unit` (`linux-gcc13` also
`lint`; `linux-clang` and `linux-asan` every populated default label but `golden`, by the empty-selection rule, T27);
`editor` joins with 4.1, the Feature Test's `--gpu none` variant with 10.4, `Package.py` and the export smoke with 10.3,
`release-linux` with 10.3, and `golden`, the macOS SDK with its RHI cases, and the Wayland smoke with 12.3; a job none
of whose steps has merged (`release-linux` before WP 10.3) passes before any tool check (§10.1). Results
reach the phase report through `RunTests.py --fetch-ci`, which reads the gate-tested `HEAD` before the `N.gate` commit
(§10.1, Arch D116); a job that fails at a gate is fixed at that gate or recorded in a `KI-N-<n>` file that the user
accepts as `NotVerified` (Requirements.md §1); WP 12.3 fixes the causes of the files still open (through orchestrator
amendments outside its paths) and WP 12.6 closes them (Roadmap §0).

| Job | Runner or container | Toolchain | Runs (`RunTests.py … --ci`) | Artifacts |
|---|---|---|---|---|
| `linux-gcc13` | `ubuntu-24.04` | GCC 13, CMake 3.28, Ninja, clang-format 23, GLFW X11 headers (Dependencies §8) | `linux-gcc-debug`: `unit lint` (minimum-compiler gate) | JUnit, Summary |
| `linux-clang` | `ubuntu-24.04` | Clang 17 (Ubuntu's `clang-17`, the minimum, Arch §1); clang-format and clang-tidy 23 (apt.llvm.org); distro Mesa lavapipe, loader, validation layers | `linux-clang-debug`: default labels except `golden`; recorded scenario hashes and in-case goldens compare only where T25 allows (another glibc, compiler and Mesa here, so they check self-consistency and report `NotCompared`) | + coverage report |
| `linux-asan` | same | Clang 18; clang-format and clang-tidy 23 (apt.llvm.org) with `libclang-rt-23-dev`, whose `<sanitizer/lsan_interface.h>` in clang-tidy's own resource directory `Lint: tidy` needs for this preset's `-fsanitize=address` units (the install step fails when that header is missing); distro Mesa lavapipe, loader, validation layers; `sysctl vm.mmap_rnd_bits=28` (defensive, keeping ASan's fixed shadow mappings free on a runner kernel with more mmap randomization; not verified as needed) | `linux-clang-asan`: default labels except `golden` (T25 as in `linux-clang`) | + sanitizer logs |
| `golden` | Container pinned to the manifests' Mesa (image chosen in Phase 12 by measuring cross-Mesa diffs in CI, never on the dev box) | Clang 18 | `golden` | `.actual`/`.diff` PNGs |
| `windows-min` | `windows-2022` | MSVC 14.38 (VS 2022 17.8) toolset component installed by the job and selected with `vcvarsall.bat x64 -vcvars_ver=14.38` (`Tools.MSVCToolset`, Arch D104), Ninja, a standalone CMake 3.28 | `windows-msvc-debug`: build, `unit` (minimum-compiler gate) | JUnit, Summary |
| `windows` | `windows-2022` | The image's current MSVC, Ninja (developer environment) | `windows-msvc-debug`: build, `unit editor` (the ported research probes included), `FeatureTest: --gpu none run passes` (its Lua coverage included); Command steps of `windows-msvc-debug`: `Package.py --platform windows` natively and the `--gpu none` export smoke of a minimal project (manifest, platform checks), `build/windows-msvc-debug/bin/OnyxEditor run --gpu none --project build/windows-msvc-debug/TestOutput/Tmp/ExportSmoke --commands Tests/Packaging/ExportSmoke.jsonl` (the scenario WP 10.3 adds) | JUnit, Summary, coverage report, the runtime |
| `macos` | `macos-15` (arm64) | Xcode 16.0 through `DEVELOPER_DIR` (`Tools.XcodeMacOS`, the oldest installed: Apple Clang 16, the macOS floor, Arch D104), universal, deployment target 12.0; the LunarG Vulkan SDK at `Tools.VulkanSDKMacOS.Version` (loader and validation layer) | `macos-debug`: build, `unit editor` (the ported research probes included), `FeatureTest: --gpu none run passes`, and an explicit list of RHI cases (`Scripts/Ci/MacOSRHICases.txt`: device creation and destruction, capabilities and coherency, readback, uploads, timers, the swapchain on GLFW Null, `ShaderLibrary`, `PipelineCache`, the negative validation probes; never the lavapipe and Mesa loader-notice cases such as `cpu selects driverID 13` or `no lavapipe returns 77`), each run as its own `OnyxGPUTests --test-case=<name>` process with `ONYX_GPU=auto`, `ONYX_VULKAN_LIBRARY` = the SDK's `libvulkan.1.dylib` and `VK_DRIVER_FILES` = the `MoltenVK_icd.json` that `ox_copy_moltenvk` put beside the test executable (Arch D100), so a skip in one case cannot hide the rest and the pinned MoltenVK 1.4.2 runs with validation; Command steps of `macos-debug`: `Package.py --platform macos` natively and the `--gpu none` export smoke (bundle assembly, codesign, manifests, platform checks), `OnyxEditor run` of `Tests/Packaging/ExportSmoke.jsonl` as in `windows` | JUnit, Summary, coverage report, the runtime |
| `release-linux` | `ubuntu:24.04` container, by tag until WP 12.3 pins it by the digest of `Containers.BaseImage` that WP 10.3 records | GCC 13, `OX_GLFW_WAYLAND=ON` (the `linux-gcc-dist` configure step passes `-DOX_GLFW_WAYLAND=ON`, so missing Wayland packages fail configure), and from WP 12.3 `weston` from the Ubuntu snapshot that WP 10.3 records | Command steps of `linux-gcc-dist`: `cmake --preset linux-gcc-dist -DOX_GLFW_WAYLAND=ON`, `cmake --build --preset linux-gcc-dist`, `build/linux-gcc-dist/bin/OnyxPlayer --version --json` and `Package.py --platform linux --container none --no-install` (the Dist runtime, Export.md §10); then `linux-gcc-release`: Release editor, Feature Test export with `PlayerRuntime`, `packaging` except `Packaging.Storage: *` (the step's `Exclude` `^Packaging\.Storage: `, §10.1: that case checks the dev box's rootless podman storage, and this container has no podman); **Wayland smoke** (Arch D80): `weston --backend=headless` with `DISPLAY` unset and `XDG_SESSION_TYPE=wayland`, then the windowed `Application` loop tests and 120 frames of the exported Feature Test player windowed on lavapipe with a resize, every cursor mode and a content-scale change, zero validation messages | `Runtimes/Linux/`, the export |

The ported research probes (Sim §6: Jolt, sol2, Lua as C++, miniaudio, EnTT; Assets: glslang) are the module WPs' own
`unit` cases: the WP that owns the probed code ports each probe as a unit case (WP 8.2 ports `probes/jolt`, which
Physics.md §11 cites, into `T/Unit/Physics/`), so every job that runs `unit` runs them from that WP's merge on, the
Windows and macOS jobs included, and WP 12.3 adds none; on macOS the RHI probe cases also run against the bundled
MoltenVK with the SDK's validation layer (the `macos` row) from the Phase 12 gate (WP 12.3).
Every phase report states per platform: compiled, unit-tested, Feature Test `--gpu none` (from Phase 10), GPU-tested,
and whether the minimum toolchains were verified (Arch §1). The first CI run of `gpu`, at the Phase 5 gate, settles
whether the distro validation layer offers `VK_EXT_layer_settings` (RHI.md §5.1, Arch §18): if not, an orchestrator CI
amendment installs LunarG layers at a version the user approves there and pins in `ToolVersions.json`, or the failing
jobs become a user-accepted known issue whose cause WP 12.3 fixes.

## 13. Invariants
1. A gate passes only if every selected test passed (no skip, not-run test or timeout; the one exception is a
   `packaging` container case that skips after the `Package.py` step of `--gate release` exited 3, which the gate
   records as `NotVerified`, Arch D46), never with `ONYX_UPDATE_GOLDENS` set.
2. Outcomes do not depend on order, parallelism, other cases, the wall clock or user configuration; a test case changes
   the tree only inside its `TempDirectory` (§3, S1), the test support's own outputs stay in the directories of §2.4,
   and nothing of a test process changes the tree outside `build/<preset>/TestOutput/`, which the test write guard
   enforces for Platform calls (§2.3).
3. Coverage counts only executions of the current run and has no exclusion list.
4. Vendored files match their manifest hashes; no configure step downloads; each lint configuration is proven by its
   meta-test in every gate.
5. Every Roadmap acceptance criterion maps to a named automated test or a named command (§19).

## 14. Threading
One case per process, doctest on the main thread, engine threads as in Arch §6. The assert handler throws only on the
doctest thread; `LogCapture` and the error rule read every thread's entries through the thread-safe log ring.
`ProcessRunner` pumps child pipes on the calling thread (Core.md C12). Parallel CTest processes share only
multi-process-safe or uniquely named files (Mesa cache, per-pid dumps, per-image goldens). `Tidy.py` runs N clang-tidy
processes, and `RunTests.py` reads a streamed step's output on a helper thread while the calling thread waits for the
step's process (§10.1); the other scripts are single-threaded.

## 15. Error handling
- Assert in a case, unexpected Error or Critical log entry, validation message → the case fails (on other threads the
  process aborts or exits 1).
- No lavapipe, discrete GPU (perf), container runtime (packaging container cases) or display (soak) → exit 77, a
  failure under `--ci`. The one exception: when the `Package.py` step of `--gate release` exits 3 because the container
  path cannot run (podman unavailable, or the pinned image or snapshot unobtainable), the gate records each container
  case that then skips as `NotVerified` with that reason for the user's acceptance (§10.1, Arch D46); any other
  `Package.py` failure (exit 1, a build or check failure) fails the gate, and so does a container case that skips after
  a successful build.
- Missing layer or golden, child crash or timeout, invalid dump or manifest → failure naming the file or child and the
  TestOutput artifacts. Script misuse → exit 2; wrong tool major → exit 4.

## 16. Platform notes
- **Windows:** test executables are console programs with the UTF-8 + `longPathAware` manifest and `/MT[d]`; because
  the manifest needs the machine-wide `LongPathsEnabled` value, Platform also uses `\\?\` extended-length paths
  (Core.md §6), and TestOutput paths stay short where possible; children use `CreateProcessW` with overlapped pipes; no
  GPU labels in v1.
- **macOS:** plain binaries with the pinned MoltenVK and its ICD JSON beside them (`ox_copy_moltenvk`, Arch D100);
  children via `posix_spawn`; no GPU labels in v1 (the `macos` job runs its RHI case list outside CTest, §12).
- **Linux only:** GPU labels (lavapipe), sanitizers, fuzzing, soak, perf, the release container and `unshare -rn`.
- **Scripts:** Python ≥ 3.12 stdlib (Ubuntu 24.04 ships 3.12.3; every 3.12 has `tarfile` extraction filters),
  `pathlib`, explicit `encoding="utf-8"`, LF output on every OS.

## 17. Exposure to the editor, Lua and automation
- **Lua:** the Test API (Scripting.md §9.7, §10) asserts in the Feature Test and in game projects, only in sessions that
  run tests (T23); results reach `play.step.Tests` (counts), `play.get_state.Tests` and `PlayerReport.Tests`. **Editor
  GUI:** nothing test-specific (Editor.md §16).
- **Automation:** agents run `RunTests.py` and read `Summary.json`; `OnyxEditor run` replays scenarios and `--record`
  creates them (Automation.md §13); `player.run` verifies exports; `script.get_api_coverage` reports Lua coverage.
- **Skills:** `onyx-build-test` (2.3: presets, labels, gates, `Summary.json`), `onyx-gpu-testing` (5.4: lavapipe,
  validation triage, golden updates), `onyx-debug` (8.4: `StateHash` bisection with `--checkpoint-interval 1`,
  sanitizer triage), `onyx-review` (tests present, goldens viewed).

## 18. Tests of this subsystem

| Case | Label, phase |
|---|---|
| `TestMain: an unexpected error log fails the process` · `TestMain: helpers dispatch by name, while an unknown helper exits 2` · `TestMain: a helper that fails its test exits 1 whatever it returned` · `TestMain: test processes disable core dumps and crash dialogs` · `TestMain: each doctest process gets its own ONYX_SETTINGS_DIR` · `TestMain: each doctest process confines tree changes to TestOutput, while an inherited ONYX_TEST_WRITE_ROOTS outside it ends the run with exit code 1` (2.amend-4, through the skipped doctest child `TestMain: child that prints ONYX_TEST_WRITE_ROOTS` and the helper `TestMainPrintWriteRoots`: both keep a value at or below the test output directory, a missing one included, and turn an unset or empty one into it, while with a value outside it, a sibling that only shares its prefix, a `..` that climbs out of it, a relative path or (on POSIX) a path below the case's `TempDirectory` that leaves the test output directory through a link, both exit 1 with the message and run no case or helper; §2.3) · `TestMain: SkipProcess exits 77 with its reason` · `TestMain: an assertion off the doctest thread logs at Critical and fails the process` · `LogCapture: an expected error passes, while an unmet expectation fails` · `LogCapture: nested captures each judge their own window` · `LogCapture: entries evicted before a check read them fail the test` · `TempDirectory: unique per case, removed after a pass, kept after a failure` · `TempDirectory: CopyFrom copies a fixture file and tree, while links and invalid paths fail` · `FixtureFile: reads a committed fixture, while a missing one is NotFound` · `FixtureFile: a path that is not repository-relative asserts` (helper children and doctest children, run with `--no-skip` (§2.4), for every failing half; the off-thread case's child runs with `report_signal_unsafe=0` appended to `TSAN_OPTIONS`, `KI-2.4-8`; all WP 2.4 but the one marked 2.amend-4, `T/Unit/Support/`: it merges last in Phase 2, after Core and Platform exist) | unit, 2 |
| `GeneratedFixture: equal committed bytes pass and write no candidate` · `GeneratedFixture: a missing fixture fails and writes the generated bytes as its candidate` · `GeneratedFixture: different bytes fail, write the candidate and report the first differing offset` · `GeneratedFixture: the candidate lies under TestOutput/Fixtures/ at the repository path` · `GeneratedFixture: a committed file that cannot be read fails without a candidate` · `GeneratedFixture: a candidate that cannot be written fails with a message and logs nothing` · `GeneratedFixture: a path that PromoteFixtures.py refuses asserts before anything is written` · `GeneratedFixture: a call outside a doctest case asserts` (3.amend-4, `T/Unit/Support/GeneratedFixtureTests.cpp`, through the skipped doctest children `GeneratedFixture: child with ...` and the helper `GeneratedFixtureOutsideCase`; §3, "Generated fixtures") | unit, 3 |
| `JSONSchemaValidator: type accepts the JSON types it names and counts integral numbers as integers` · `JSONSchemaValidator: enum accepts exactly the values it lists, in any number representation` · `JSONSchemaValidator: minimum, exclusiveMinimum and maximum compare exact numeric values` · `JSONSchemaValidator: minLength and maxLength count code points` · `JSONSchemaValidator: minItems, maxItems and items check arrays element by element` · `JSONSchemaValidator: uniqueItems finds 1, 1u and 1.0 equal but not 9007199254740993 and 9007199254740992.0` · `JSONSchemaValidator: properties, required and additionalProperties check objects member by member` · `JSONSchemaValidator: description and default never fail a value` · `JSONSchemaValidator: every violation of a nested value is reported at its pointer` · `JSONSchemaValidator: a keyword outside the subset fails, wherever it appears` · `JSONSchemaValidator: a subset keyword whose value has the wrong form fails` · `JSONSchemaValidator: values that JSON text cannot hold are violations, whatever the schema` · `JSONSchemaValidator: the generated schema of every field kind accepts what ToJSON writes and reports the rest` (WP 3.4, `T/Unit/Support/JSONSchemaValidatorTests.cpp`, `TEST_SUITE("Support")`; §3, docs/Decisions.md, WP 3.4, V-aa) | unit, 3 |
| Every lint test of WP 2.3, one `Lint: <Script> self-test` per script among them: in every GCC and Clang preset (17) `Lint: format` · `Lint: layering` · `Lint: files` · `Lint: configure makes no downloads` (§9.5: in a build directory other than `build/<preset>` it is a failing test naming the reason) · `Lint: include directories` (§9.5, 2.amend-5: in a build without a compile database it is a failing test naming the reason) · `Lint: AgentDocs` · `Lint: DoctestProperties` · `Lint: Format self-test` · `Lint: CheckLayering self-test` · `Lint: CheckFiles self-test` · `Lint: CheckAgentDocs self-test` · `Lint: RunTests self-test` · `Lint: PreCommit self-test` · `Lint: NewWorkPackage self-test` · `Lint: OnyxGit self-test` · `Lint: Vendor self-test` · `Lint: OnyxJSON self-test`; in Clang presets also (20) `Lint: tidy` · `Lint: Tidy self-test` (it needs the pinned clang-tidy) · `Lint: NamingSamples` (§2.1) | lint, 2 |
| `Lint: CheckLayering self-test` (a back-edge, a platform `#if` outside `Platform/` and `Tests/`, a third-party include in a public engine header, an asio include in an `OnyxEditor/Source/` header while `imgui.h` there passes, a private header used outside its module, a forbidden token, a Win32 macro name, a parameter named `near` or `far`, `std::filesystem` outside its paths, `std::formatter`, `std::format_error` and `std::format_context` (L9), a vulkan.hpp include or a `vk::` call outside `O/RHI/` and `Tests/` (L9) and `vulkan.h` in a Platform file other than its GLFW window TU (L10), while `<sol/sol.hpp>` in `Tests/Vendor/VendorSmoke.cpp` passes and in any other test fails) · `Lint: CheckFiles self-test` (CRLF, missing newline, trailing space, BOM, `TODO` without a known-issue file, a generated file, a bare `NOLINT`, an Onyx frame in a suppression, a camelCase GLSL function, a mis-cased acronym (F14) also in an Onyx-qualified name (`Onyx::GpuError`, `Renderer::JsonStats`), after a keyword (`return Onyx::GpuError()`, `return ::Onyx::Detail::UuidSeed`, `public ::Onyx::GpuBase`) and in a pack's `JsonTypes`, while `return ::GetCurrentProcessId()`, global-qualified names after `typedef`, `struct` and `public`, `nvrhi::CpuAccessMode` and the ImGui names `ImGuiRenderer.h`, `OnImGuiRender` and `OnyxEditor/Shaders/ImGui/` pass, `CMAKE_LINKER_TYPE` and an unguarded CMP0226 or CMP0999 (F15), a clock alias and `using namespace std::chrono` in a test (F9), a cooked `.oxclip` (F5), `FileSystemWin.cpp` (F16) while `Window.h` and `WindowEvents.h` pass, an absolute `Sources` path in a scenario (F17) while a `UIText` "R: Restart" and "~ Paused ~" pass, a `;` in a test-case name, also split over lines, escaped, raw or in a fixture, template, scenario or `DOCTEST_` form, a name of other tokens and a `#define` that wraps or aliases a case macro (F18) while a `;` in a comment, a string, a decorator or a `SUBCASE` and a case macro in a directive's comment, string or header name pass, a C, C++ or GLSL line of 121 columns, also through leading and inner tabs and wide characters and in `Vendor/Integration/` (F19), while exactly 120 columns, 120 columns of two-byte characters or with combining marks and long Markdown and Python lines pass, and under `Examples/Trifall/` a file without a final newline, a CRLF line in a `.lua` file and a bare `TODO` in it pass F1–F4 and GLSL and C++ lines of 121 columns pass F19, Arch D114; `include-directories` (2.amend-5) over temporary compile databases: every include option form, both command forms with POSIX and Windows splitting, a compiler launcher and a response file give the directories, a `VERSION` file and a `String/` directory in an include directory fail with their headers while a `VERSION.txt` passes, a directory reached through a link to outside the sandbox, a missing one and `/usr/include` are skipped without a file-system call outside the work tree (every `lstat`, `stat`, `readlink`, `scandir` and `open` recorded), a simulated Windows directory junction (a directory whose reparse tag is a name surrogate, with an extended-length target) is followed inside the trees and not into a directory outside them, a response file outside the trees, a database of only outside directories, a malformed or missing database fail, and a `--build-dir` that is not a directory is a usage error) · `Lint: RunTests self-test` (gate composition equals Arch §16.6 incl. the two ASan option sets, label regex, JUnit → `Summary.json`, a git older than `Tools.Git.Minimum` exits 4 like every other tool below its minimum, a `TestWarning` that a test process wrote reaches `Summary.json`'s `Warnings` while a stale one is cleared before the step and an invalid one fails the step, naming its path, skip → failure under `--ci` (under `--gate release`, a stubbed `Package.py` step runs with `--no-install` after `build/Runtimes/Linux/` was removed; after its exit 3 every container case that skips is listed as `NotVerified` with that step's reason in the `GateRecord` and `Summary.json` and the gate passes, while its exit 1, or a container case that skips after its exit 0, fails the gate), a pending marker naming a merged WP or, under `--gate wp`, the WP under test, the hooks-path precheck, a failed gate run stored beside the passed record of its tree without replacing it, every step configuring its preset also when it is configured, `ONYX_CI_TOKEN` reaching no child of a gate, the `GateRecord` tree hash leaves the real index untouched, a discovered test whose `ENVIRONMENT_MODIFICATION` list or sanitizer options differ from its generated property file fails the pre-check, T19; T27: a label without tests passes before its first-test WP merged and fails its step after, also next to populated labels and in the worktree of that WP itself (the WP under test), a step of only such labels is `Empty` with `"JUnit": null`, and two steps of one preset keep separate JUnit files that the `GateRecord` lists; every test's environment keeps `TMPDIR`, `XDG_CACHE_HOME`, `ONYX_SETTINGS_DIR`, `ONYX_TEST_WRITE_ROOTS` and, on device-creating labels, `MESA_SHADER_CACHE_DIR` at or below `TestOutput/`, a seeded test without one of them or with one outside fails the pre-check, and so do lists without `ONYX_TEST_WRITE_ROOTS` that agree with their property files (a `cmake/OnyxTesting.cmake` that lost it); every gate first removes `bin/Runtimes/` from the build directory of each preset it runs, and `--gate phase` and `--gate release` empty the two sanitizer build directories but for the other gate's step directories (`--gate phase`, `--gate release`, `--check-requirements --phase 10`, a phase rerun and the check again, in one fixture); a `FeatureMatrix` entry of each kind that failed fails the gate, a `Golden` entry whose result was written by a case that did not pass in the gate fails, and a `FeatureTest` entry decided only by an error-path record (`MainRun: false`) fails; a scenario `Environment` other than the one `OnyxEditor --version --json` prints fails `--gate phase`; `--check-requirements` reads only the JUnit files of the `phase` `GateRecord` of `HEAD`'s tree and, when Phase 10 is in the due set, of its `release` one (a Phase 11 gate after Phase 10 reads `Packaging.DistParity: *` from the `release` record and fails without one, Arch D116), takes as due the proofs of tagged phases plus the closing one (a Phase 11 gate before Phase 10 does not demand `(10)` proofs), accepts a glob with `*` mid-name, a proof present in one step's JUnit only (an ASan-only test), a record with an `Empty` step, an `AgentRun` proof without attempts that a `NotVerified` entry of the working tree's `ToolVersions.json` accepts (the D118 entry) and acceptances of a container case and of a failed CI job whose entries, headings and (for the job) `KI-N-<n>` file exist only in the working tree, and rejects an unlisted CTest proof, a glob matching a failed test, a test that passed in one step and failed in another, a golden result without `Compared` or written by a case that did not pass in the gate, a missing `Decision` heading, a CI summary that failed, an `AgentRun` whose last attempt did not pass, a `NotVerified` item of a record that no entry accepts, an entry whose `Decision` heading does not exist, an accepted CI job without its `KI-N-<n>` file and a container case accepted only by an entry whose heading `HEAD` already has (an earlier gate's acceptance); `--ci-job` runs only steps whose `From` WP has merged and passes a step's `Exclude` to CTest as `-E`, and exits 4 without a `HEAD` commit and in a repository that git refuses; `--fetch-ci` against a stubbed `urllib` opener reads the runs and jobs without authentication, sends `ONYX_CI_TOKEN` only when it is set and never writes or logs it, and exits 4 with a message naming `ONYX_CI_TOKEN` on a 401, 403 or 404 response and on an exhausted rate limit (Arch D117), and with a stubbed clock it reads a queued or running run at most once every 5 minutes, reads the jobs only after the run completed, and exits 4 when no run of `HEAD` exists after 15 minutes or the run has not completed within 6 hours; `--ci-job` (2.amend-5) writes `Configure.log`, `Build.log` and `Command.log`, quotes Ninja's first `FAILED:` block (not the second), the first `CMake Error` message without the lines around it or a failed command's last 60 lines, and with `GITHUB_ACTIONS=true` prints one escaped `::error` annotation per failed check, one per failed test up to 8 and one for the rest, and one for an unknown job, while without it, and in the run form, it prints none (the run form also writes no log); a `CMake Error: ` message keeps its lines at column 0 (an invalid preset, a generator that does not match the cache) while a `CMake Error at` one ends there, and every annotation message stays within 4000 UTF-16 code units, cut at a line with `[...]`, a failed test's long output keeping its first line and its end while `Summary.json` keeps the whole tail; `SubprocessRunner` merges a real child's streams, logs every line in UTF-8 with LF and replaced invalid bytes and keeps 200 lines, and returns 0.2 s (the case's drain time) after a child whose own child still holds the pipe, saying so in its output, log and echo and recording nothing later; a test name outside printable ASCII fails the pre-check; `configure_console` makes a cp1252 stream escape `→` and `--help` print on an ASCII console (the old script raised `UnicodeEncodeError`); `--fetch-ci` reads the annotations of each job that did not succeed in one request each, prints and writes them canonically, prints a refused or unreadable answer and goes on, and fails on a job named like another job's annotations file; `--check-origin` against the same stubbed opener passes a public GitHub repository in each accepted URL form and exits 4 for a private one, a non-GitHub URL, a 401, 403 or 404 response, an exhausted rate limit and a network failure, sending `ONYX_CI_TOKEN` only when it is set and never logging or writing it (Arch D117); running every script leaves `git status --porcelain` empty, so no `__pycache__` or other output reaches a tree hash) · `Lint: AgentDocs` and its self-test (§9.5a) · `Lint: PreCommit self-test` (bad subject, missing author trailer, one accepted and one rejected commit per `Work-Package:` form, format, tidy and layering violations, no `GateRecord` for the staged tree, no `approve` record for the patch, a review recorded while the change was an untracked file matches the commit, a conflict-free rebase that leaves the context lines of each hunk alone keeps the review, a resolved conflict voids it, a git older than `Tools.Git.Minimum` makes `PreCommit.py` and `NewWorkPackage.py` exit 4, generated trailers with the tree hash and the patch-id, the judged message committed exactly in every cleanup mode (an edited message, `-F` and `-m` without an editor with `#` lines, `--cleanup=verbatim`), a merge, a newer failed gate run of the staged tree and a patch whose newest verdict is `changes` refused, `post-commit` reporting an amend with a fresh message, `check` building `linux-clang-debug` before `Tidy.py` for a C or C++ change and passing `--staged` to `NewWorkPackage.py check`, `audit` with the three bootstrap commits and with a fourth trailer-less commit, a commit with trailers copied from another commit and one whose tree differs from its `Tests:` tree hash, each also in a fresh clone without records, in a clone that has run `--gate phase` and then `--gate release`, and in a clone that committed its own WP after cloning, where valid trailers pass and only a present record that contradicts its commit fails, while a later failed gate run of a commit's tree contradicts nothing; `NewWorkPackage.py create --target-cmake` accepted for 2.1 and refused for any other WP) · `Lint: NewWorkPackage self-test` (its own cases: the glob forms `*`, `?`, `**`, `{a,b}` and `!` exclusions, the Roadmap shorthands and the target `CMakeLists.txt` files; `create` with its branch from `main`, worktree, `OnyxWorkPackage.json` in the worktree's git directory and configured preset, `--target-cmake` accepted for 2.1 and refused for 2.2, and its refusals of bad values, slugs, globs and frozen lists and of an existing work package, with a failed configure rolled back; `check`'s path rules (owned paths, new headers and the WP's own known issues pass, unowned paths, frozen headers, target `CMakeLists.txt` files and renames fail; forced updates of golden images, sidecars, `StateHash` expectations and `Environment` directives, while a binary or empty scenario change is none), `check --staged` on the staged tree, and its usage errors outside a work-package worktree, for an unknown base and for an invalid document or owned glob; `check` failing on a gitlink at an unowned path under `diff.ignoreSubmodules=all`, in the working tree and staged, and on a gitlink of `main` whose repository moved under a `.gitmodules` `ignore = all` once `git add --force` staged it, in the working tree and staged, while before that the working-tree `check` fails exactly when `git add -A` stages the move (git 2.56's does not); `list`; `remove` deleting a clean worktree with its merged branch, keeping an unmerged branch, refusing a dirty worktree, a worktree whose document is invalid, a call from inside the worktree and an unknown work package, and refusing a worktree whose committed gitlink moved on, under either setting) · `Lint: OnyxGit self-test` (temporary-index tree hashes with the real index untouched, patch-ids that equal the committed patch and ignore diff, colour, abbreviation, attribute, binary-detection and submodule configuration, `GIT_DIFF_OPTS` and replacement refs (each setting that changes what plain `git show` prints for a commit with empty context lines in two hunks, a gitlink, files of two diff drivers and a binary file, such as `GIT_DIFF_OPTS=-u1`, `diff.suppressBlankEmpty`, `core.bigFileThreshold`, `diff.default.binary`, the `binary` of a driver whose name holds `=` and `diff.ignoreSubmodules`, leaves the helpers' patch-id unchanged, and a replaced blob or commit changes no patch-id, tree, message or history that they read), an attribute line in `$GIT_DIR/info/attributes` refused, the pinned patch-ids of a fixed text, binary, mode, rename and addition change, a repository that git refuses raising instead of reading as an empty history, the gate-record store, the trailer parser, the `Work-Package:` grammar, the git minimum read strictly from `Tools.Git.Minimum`, and staged and changed file lists that keep a gitlink under `diff.ignoreSubmodules=all` or a `.gitmodules` `ignore = all`, a staged working tree equal to the one a plain `git add --all` stages, so the changed list holds a moved gitlink exactly when that stages it, and both lists holding it once `git add --force` staged it) · `Lint: DoctestProperties` (the real `lint` and `gpu` lists of `ox_get_test_environment`, 5 and 15 entries since 2.amend-4 added `ONYX_TEST_WRITE_ROOTS`, reach discovered probe cases whole: `ctest --show-only=json-v1` lists each list exactly, each case fails when run directly without them and passes under `ctest`; since 3.amend-11 the scratch configure also proves T15's factors: `_ox_get_test_timeout_multiplier` gives an empty, `Address;Undefined` and `Thread` sanitizer 1, 3 and 10, and 5, 15 and 50 with MSVC Debug, the scratch build's factor is that of its own pair, and a child `cmake -P`, which loads the module without its optional `find_package(Python3)`, fails with a message that names the unknown sanitizer whose factor it asks for; the probe registers its cases under the factor that the function gives an MSVC Debug build, and that listing gives each case its label's `TIMEOUT` times that factor as a JSON number, 9,000 and 1,500 s, so a registration that drops the factor fails; docs/Decisions.md, 3.amend-11, B-b) | lint, 2 |
| `Lint: PromoteFixtures self-test` (3.amend-4, every GCC and Clang preset; §3, "Generated fixtures") | lint, 3 |
| `Vendor: verify` · `Vendor: verify detects a modified file` · `Vendor: smoke target runs` · `Vendor: a host lua/lua.h on CPATH or -isystem never reaches sol2` (§9.6; GCC and Clang presets) | vendor, 2 |
| `Sanitizers: ASan reports a seeded heap overflow` · `Sanitizers: UBSan reports a seeded signed overflow` · `Sanitizers: TSan reports a seeded data race` · `Sanitizers: compiled-in defaults apply without the environment` (§8.4: with an empty environment a helper child's seeded leak is reported, `OnyxSanitizerProbe`'s, a `HOST_TOOL`, is not, the compiled-in LSan suppressions equal `Lsan.supp`, the LSan options are `detect_leaks=1` and UBSan prints a report's stack); WP 2.4, `T/Unit/Sanitizers/` and `T/Tools/SanitizerProbe/` | unit (sanitizer presets), 2 |
| `ProcessRunner: exit code, stderr file, timeout kill and environment` · `EditorProcess: a call round-trips, and closing stdin exits 0` · `CoverageRecorder: dumps are canonical, named <Kind>.<pid>.json and never overwritten` · `TestMain: SkipProcess exits 77 after writing coverage dumps` | editor, 4 |
| `Lint: AgentRun self-test` (recorded `system/init` fixtures: a connected `onyx` passes; a failed server, a `mcp_server_errors` entry or a missing registry tool fails; the deny list holds every tool other than `mcp__onyx__*` and `ToolSearch`, and `ToolLoading` follows `system/init`; a transcript with another `tool_use` or a permission denial fails; the repository root is replaced by `<repo>`; a fake `claude` on `PATH` proves: against a fixture `ToolVersions.json` that holds Arch D118's `NotVerified` entry, a seeded `ANTHROPIC_API_KEY` → exit 3 and no `claude` started; against fixtures without that entry, a run without a cap in `AgentRunGrant` (§10.4) with the key still seeded → exit 3 and no process, and a capped run without a credential → exit 3 and no process (Arch §12.2 step 1); a seeded key never appears in any file written; a version below `Tools.ClaudeCode.Minimum` → exit 4; the child environment has `CLAUDE_CONFIG_DIR`, `CLAUDE_CODE_TMPDIR`, `TMPDIR`, `XDG_CACHE_HOME` and `MESA_SHADER_CACHE_DIR` inside the run directory, `VK_LOADER_LAYERS_DISABLE=~implicit~` and `ENABLE_TOOL_SEARCH=true`, and the arguments include `--no-session-persistence` and `--max-budget-usd` with the fixture's cap for the run; a recorded `asset.import` source under `<Dir>/Inputs/` becomes `${InputsDir}` with the `Inputs` directive, a run without inputs gets no directive, a recorded `player.run {Directory: <abs project>/Exports/X}` replays as `${ProjectDir}/Exports/X`, and no absolute path remains; the replay check runs the new scenario from a detached worktree of `HEAD` before `Result` is written, with `XDG_CACHE_HOME`, `MESA_SHADER_CACHE_DIR`, `VK_LOADER_LAYERS_DISABLE=~implicit~` and the rest of the `scenario` label's environment, and removes the worktree; `ProjectFiles` omits what the project's `.gitignore` ignores and hashes a CRLF `.lua` under the project's `* text=auto eol=lf` as the LF content a commit stores (Arch D114); attempts are numbered under `Attempts/Attempt<n>/` and never overwritten; from WP 10.4, the pak rerun for a `player.run` that reports `HashComparable: false` runs the tested build's `OnyxPlayer` with `--project <pak>`, the cache and layer environment above and every hash-relevant argument of the call (`--frames`, `--seed`, `--width`/`--height`, `--input`, `--fixed-dt` for a non-zero `FixedTimestep`, `--tests` for `RunTests: true`) and no `--screenshot`; from WP 12.1, the workflow runs: `workflow` against D118's entry → exit 3 and no `claude` started, as `run`; `repository` runs in a local clone, never a worktree, whose own `.claude/settings.local.json` holds `ONYX_EDITOR`; the generated settings list in `claudeMdExcludes` a canary `CLAUDE.md` and a canary `.claude/AGENTS.md` planted in an ancestor directory inside the repository and register the `InstructionsLoaded` hook; a logged instruction file outside the session root fails the run while a logged managed-policy `CLAUDE.md` path passes, a log without the session root's own `CLAUDE.md` is a `HarnessError`, and the report writes the repository root as `<repo>` (Arch D110); Arch D68, D69, D95–D97, D111) · `Lint: Trifall provenance` (12.1, registered only when `Examples/Trifall/Project.oxproj` exists, §2.4, Arch D118: every file of `Examples/Trifall/`, staged into a temporary index of the repository, has the content hash that the passing attempt's `ProjectFiles` lists, and none is missing or extra, Arch D114; its self-test, 12.1 and always registered, passes a CRLF `.lua` under a nested `.gitattributes` with `* text=auto eol=lf` and fails a changed byte or an extra file) | lint, 4 (10, 12) |
| `Lint: CheckCoverage self-test` (sums across dumps, missing IDs, mixed universes or builds, a Lua dump from another project, an incomplete run → 77; from 10.4 the feature matrix: a universe ID without a row, a boolean field with only one value's row, a row without an entry, an unknown entry kind, an unlisted CTest name, a glob matching nothing, a `Golden` entry without its image and a `FeatureTest` entry naming no case of a main-run record, while an error-path record, `MainRun: false`, is ignored) · `CoverageReset` · `CoverageCheck` | lint, coverage, 4 (10) |
| `ImageCompare: identical images pass` · `one channel off by 5 on 0.3 % of pixels fails, on 0.1 % passes` · `a +1 global shift fails by the mean rule alone` · `a size mismatch fails without asserting` · `the heat map is the absolute difference times 8, clamped` | unit, 5 |
| `GoldenTest: a missing golden fails and writes .actual` · `ONYX_UPDATE_GOLDENS rewrites golden and sidecar and still fails` · `a DriverInfo mismatch warns` · `a non-lavapipe adapter fails` · `an in-case comparison with another DriverInfo records GoldenNotCompared and the result file` · `SystemTests: every case belongs to exactly one of feature and export` (CMake script comparing the three listings; `Readme:*` is export; a `Trifall:` case belongs to neither while `Examples/Trifall/Project.oxproj` is absent, §2.2) | golden, lint, 5 |
| Feature Test cases (§5.3) · `Robustness: <Area> corpus never crashes or asserts` × 6 · `Fuzz: <Area> runs 600 s without findings` × 6 · `Soak: 30-minute play keeps memory growth under 5 %` | feature/export 9–10; unit, fuzz, perf 12 |

## 19. Roadmap acceptance → tests and checks

**Agent runs** (Arch D118). U5 is declined, so no agent run executes: the agent-run entries below (Phases 4, 8, 9, 10
and 12) and every proof that reads a run's output (`Examples/Trifall/**`, the attempt records, the replay scenarios,
`Golden System/Trifall/*`) hold through the standing `NotVerified` entry of §10.4, whose items every phase report
lists; the tests that read those outputs are registered only when their input exists (§2.4), so no `OX_TEST_PENDING`
marker waits for a run; the model-free parts (`Lint: AgentRun self-test`, the MCP and scripted-client tests, the
agent-document lints) are gated as listed. If the user grants U5 at a later gate, the entry is removed and every due
run runs at the next gate.

| Phase | Criterion → test or check |
|---|---|
| 2 | Workflows `ci-linux-{clang,gcc}` with `-Werror` → `cmake --workflow --preset …`; offline proof → `unshare -rn cmake --workflow --preset ci-linux-clang` in a fresh worktree plus `Lint: configure makes no downloads`; ASan `unit` → `RunTests.py --preset linux-clang-asan --labels unit`; vendor → `Vendor: verify`, `Vendor: verify detects a modified file`; naming → `Lint: NamingSamples`; layering and file fixtures → the two self-tests; agent documents → `Lint: AgentDocs`; commit gate → `Lint: PreCommit self-test`, the hooks-path precheck and the bootstrap check (the three bootstrap commits' review lines, the `GateRecord` on `main` before 2.1, 2.2 and 2.4); doctest properties → `Lint: DoctestProperties` and the RunTests pre-check; Core and Platform → Core.md §9; TestMain, `LogCapture`, `TempDirectory` → their §18 cases (2.4); smoke target → `Vendor: smoke target runs` (GCC, Clang, ASan; the Lua version assertion of Arch D99), `Vendor: a host lua/lua.h on CPATH or -isystem never reaches sol2` (GCC and Clang presets) and, for MSVC's pragma, the `windows` and `windows-min` CI builds of `OnyxVendorSmoke`; ASan `unit` clean and the sanitizer self-tests → `Sanitizers: *` (2.4); sanitizer presets from clean → the `phase` gate's `linux-clang-{asan,tsan}` steps, which remove their build directories first (§10.1), with `Sanitizers: compiled-in defaults apply without the environment`; gate steps and empty labels → `Lint: RunTests self-test` (T27); requirements → `RunTests.py --check-requirements`; CI (Arch D108, D117) → the first `--fetch-ci` summaries of `linux-gcc13` (build, `unit lint`), `linux-clang`, `linux-asan` (build and every populated default label but `golden`), `windows-min`, `windows` and `macos` (build and `unit`, T28) |
| 3 | Component law (JSON), completeness, serializer, migrations, prefab remapping, presence → Scene.md §15; glTF, cooking, built-ins, engine resources, corrupt inputs, fallbacks → Assets.md §13; pak robustness → Core.md §9; asan and tsan presets from clean with the build-time `OnyxCooker` runs → the `phase` gate's fresh sanitizer builds (§10.1) |
| 4 | `ctest -L "editor\|scenario\|coverage"`, 100 % of commands → Automation.md §22 cases + `CoverageCheck`; undo law and property test → §7.2; budget law → Automation.md §22 `ResultBudget`; transports, MCP goldens, attach on open, the `tools/list` size bound, `SceneAuthoring.jsonl` byte equality, expectation updates and directives (in-process `ScenarioRunner`), CLI exit codes → Automation.md §22; references → `Lint: AgentDocs references`; agent-run harness → `Lint: AgentRun self-test`; agent run → `Tests/AgentRuns/Phase4/` and its replay from a fresh worktree |
| 5 | Device, swapchain, readback, the device-wide timer pool, negative meta-tests, loader notices (T20), goldens, ImGui, shader toolchain incl. sidecar reconfigure and pruning, `--gpu` → RHI.md §15 (§4.3); Linux windowing and GLFW error mapping → Core.md §9 (5.1); player shell → `PlayerShell: headless report` (with `--project` on a copy of `Empty`); ASan on GPU labels → the `phase` gate's `linux-clang-asan` step (T16); asan and tsan presets from clean with every build-time `OnyxShaderCompiler` run → the `phase` gate's fresh sanitizer builds (§10.1); `ShaderBindings` over `OX_REGISTER_PIPELINES` → RHI.md §15; validation layer on CI (Arch §18, D108) → the Phase 5 `--fetch-ci` summaries of `linux-clang` and `linux-asan` |
| 6 | Goldens and numeric tests → Renderer.md §22 (§4.3); player golden → `PlayerScreenshot: the static player scene matches its golden`; `Tests/Scenarios/Rendering/Screenshot.jsonl`; per-pass timers → `Renderer: stats name every pass with a timer`; four outputs → `Renderer: four SceneRenderers share the timer pool` |
| 7 | Goldens, cascade and clamp unit tests, the numeric shadow and GTAO tests, auto exposure → Renderer.md §22; suite < 5 min → `Summary.json` `LabelSeconds.golden` ≤ 300 at the gate; budget → `Perf: renderer budgets on the discrete GPU` |
| 8 | Physics.md §12, Audio.md §14, Runtime.md §15 (`RuntimeDeterminism: laws L1-L4`, `Parity: editor and player agree every frame`, `InputScript: ... Tap`, frame-order trace, flush, switch, Simulate); screenshot overlays → Automation.md §22 `ViewportCommands` (8.4); end-to-end `--update-expectations` → `Scenario: --update-expectations rewrites the seeded hash` (8.4, registered in `Tests/Scenarios/Play/Tests.cmake` over `Tests/Scenarios/Play/UpdateExpectations.jsonl`: a copy with its one recorded `play.step` hash seeded wrong exits 1 with exactly that value and the `Environment` directive rewritten (unchanged where the copy's directive already equals this build's), then passes); TSan → `phase` gate step `linux-clang-tsan`; agent run (with asset import, `${InputsDir}` replay) → `Tests/AgentRuns/Phase8/` |
| 9 | Sandbox, limits, isolation, hot reload, `pairs()`, stubs and their grammar, `script.check`, the Lua-level physics and viewport rules, "no checks" → Scripting.md §20; Feature Test → §5.3; the three Lua kinds → `CoverageCheck` (`AssertedBindings` reported); host wiring → `ScriptHosting:` cases (Scripting.md §20); count hook → `Perf: script dispatch`; agent run → `Tests/AgentRuns/Phase9/` |
| 10 | `project.validate`, byte-identical paks, manifest hashes, smoke run (no `--tests`), a 100-frame test case → Export.md; exported player → `ExportParity: exported player matches editor checkpoints` (Export.md §11); interactive run → `Player: a windowed run of the exported Feature Test logs no error and exits 0`; `--gpu none` variant (three-process set) → `FeatureTest: --gpu none run passes`; feature matrix → `CoverageCheck` and the RunTests post-run check; `AssertedBindings` → `CoverageCheck`; `player.run`, corrupt pak → `Player: exit codes and --version`; symbol scan → `PlayerSymbols: no editor, importer or socket symbols` (dev; Dist in the `release` gate); gates and laws → `CoverageCheck`, §7; packaging → Export.md `Packaging:` cases (native Dist and container cases; a container case that the gate could not run is a `NotVerified` item that the requirements check needs accepted at that gate, Arch D46, §10.1) in `RunTests.py --gate release`, whose `GateRecord` the requirements check reads from this gate on (Arch D116); agent run → `Tests/AgentRuns/Phase10/` and the Trifall dry run, with 10.4's pak rerun for a runtime of another toolchain (`Lint: AgentRun self-test`) |
| 11 | Editor.md §16 table (incl. every field drawer's commit, GUI import, GUI hot reload, MCP attach to the GUI); GUI parity → §5.3; release gate (when Phase 10 is gated, Arch D116) → `RunTests.py --gate release`, Dist parity included, and its `GateRecord` in the requirements check |
| 12 | `RunTests.py --gate release`; Trifall → the `AgentRun.py` harness checks and attempts, `TrifallTests.lua` under `play_step` and `player_run`, the contract-based `Trifall:` system cases (`RunTests: false`) with the `System/Trifall/Score` golden and the windowed run, `Lint: Trifall provenance`, `Tests/Scenarios/AgentRuns/Trifall.jsonl`, the export's `Distributable: true` (where a release gate cannot run the container path, the accepted `NotVerified` case, Arch D46); workflow runs → `AgentRun.py workflow repository` and `workflow project` reports (their `InstructionFiles`: the session root's `CLAUDE.md` and nothing outside the session root except a managed policy `CLAUDE.md`; Arch D110) and the workflow part of `Lint: AgentRun self-test` (12.1); agent documents → `Lint: AgentDocs` and `Lint: AgentDocs references` (WP 12.4 before the counted runs); README → `Readme: quick-start commands run`; requirements → `RunTests.py --check-requirements` over every row; fuzzing → `Fuzz:` cases; soak → `Soak:`; Arch §18 → phase report review |

## 20. Risks, open items, requests

| Risk or open item | Mitigation or resolution |
|---|---|
| Mesa or LLVM updates churn goldens (Tumbleweed is rolling) | Tolerances, `DriverInfo` warnings, update runs that always fail, Mesa-pinned CI container (Phase 12) |
| Partial raw `ctest` runs | `CheckCoverage` detects them and skips (77); gates always run complete label sets |
| Tidy time on sol2-heavy translation units | Input-keyed cache (T14), `--staged` (or `--changed`) in `PreCommit.py`, Clang presets only |
| Perf noise on a desktop machine; Feature Test runtime grows with cases | §11 measures (medians, `RUN_SERIAL`, load warning); fixed 3,000-frame budget (T8) |
| Sanitizer reports inside Mesa, LLVM or miniaudio | Mesa and LLVM leaks are unattributable, so device-creating labels run without LeakSanitizer (T16); other suppressions name third-party frames only (F11), each citing a known-issue file |
| doctest 2.5.3's POSIX crash handler is not async-signal-safe (`FatalConditionHandler::handleSignal`) | `KI-2.4-8`: the one doctest child that crashes on purpose runs with `report_signal_unsafe=0` appended to `TSAN_OPTIONS` (§3); the file closes with a doctest update that makes the handler async-signal-safe (skill `onyx-vendor-update`) or when no doctest child crashes on purpose |

| Request | Resolution (WP 1.5, `docs/Decisions.md`) |
|---|---|
| R1 `CoverageDump` lives in `Onyx/Core/CoverageDump.h` | Core.md §2.7; part of the Phase 2 Core headers (WP 2.0), so no later amendment |
| R2 `script.get_api_coverage {OnlyMissing: false}` returns the `LuaBindings` and `ComponentFields` dumps; `PlayerReport.Coverage` holds the same two (revision round 1 adds the `Components` dump, Arch D53) | Automation.md §8, Runtime.md §11.4–§11.5 |
| R3 Script coverage becomes two per-kind dumps; counters count on entry after argument conversion; harnesses write children's dumps | Scripting.md §12, Arch §11.4, §16.5 |
| R4 Command coverage comes from in-process test executables with embedded universes, not from `docs export` | Automation.md §22, Arch §16.5 |
| R5 Headless `play.resume` clears `Paused`; frames still advance only through `play.step` | Automation.md §8, Arch §12.2, §16.5 |
| R6 `play.get_state` reports `Tests` | Automation.md §8 (already present) |
| R7 In-process `editor.shutdown` disposes the context; the editor's GPU service accepts an injected `GraphicsDevice` | Automation.md §7–§8 |
| R8 `OnyxEditor run --validation` exits 1 on any validation message | Automation.md §12, Arch §12.2 |
| R9 One golden manifest sidecar per image; golden image ownership; `ProcessRunner` and `CoverageRecorder` (4.0/4.1), `LogCapture` (2.0); perf helpers to the measuring module's WP; `T/Golden/Player/**` to WP 10.2 | Arch §16.3, Roadmap §0 and Phases 2, 4, 10 |
| R10 Play-copy component law; GUI-editor Feature Test parity | Runtime.md §15, Editor.md §16 |
| R11 Document types `CoverageDump`, `CoverageReport`, `TestSummary`, `GoldenManifest`, `LayeringRules`, `ToolVersions`, `PerfReport`, `WorkPackage` | Arch §8.2; scripts write them through `Scripts/OnyxJSON.py` |
| R12 clang-format 23 always wraps enums (Allman) and always puts initializer lists on the next line | CodeStyle §2 follows the tool; design-document sketches may stay compact (CodeStyle §8) |
| R13 clang-tidy classifies file-scope statics as globals; `misc-use-internal-linkage`; the two excluded checks | Arch §16.6, CodeStyle §1 |
| R14 One child entry mechanism, `--onyx-helper` | RHI.md §15, Arch §16.1; the exceptions are `OnyxFakePlayer` (`Tests/Tools/FakePlayer/`, revision round 3), a stand-in that the exporter and `player.run` find and spawn by file name, and `OnyxSanitizerProbe` (`Tests/Tools/SanitizerProbe/`, verification round 1), a `HOST_TOOL`-configured child for the compiled-in sanitizer defaults; a helper of a test executable can be neither |
| R15 Soak under `perf`; the Feature Test runner's fixed frames and the error-path session; Feature Test script names `Assets/Tests/<Area>Tests.lua` | Arch §16.4, Physics.md §12, Audio.md §14, Roadmap 12.2 |
| R16 `N.0` registration stubs register nothing | Arch D43, Roadmap §0, Automation.md §2.1 |
| T6 (any unexpected Error or Critical entry fails the test) and the Phase 10 reading of "every command" (the Commands gate fed by in-process command tests) | Confirmed: Arch §16.1, Roadmap Phase 10 |
| The Ubuntu 24.04 distro validation layer may lack `VK_EXT_layer_settings` | Arch §18: settled at the Phase 5 gate, the first CI run of `gpu`: a CI amendment that installs LunarG layers at a version the user approves there, pinned in `ToolVersions.json`, or a user-accepted known issue whose cause WP 12.3 fixes |
