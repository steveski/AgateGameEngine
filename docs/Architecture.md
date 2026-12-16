# Onyx Architecture

Status: **final v1 design**, Phase 1, 2026-12-02, including the Phase 1 consistency review (WP 1.5: D28–D44), design
revision rounds 1 (D45–D67), 2 (D68–D89) and 3 (D90–D105), verification fix rounds 1 (D106–D115) and 2 (D116) and the
user's Phase 1 gate answers (D117, D118), with the refinements logged in `docs/Decisions.md`.
The single source of truth for every cross-cutting decision; `docs/Design/*.md` refine it and must not contradict it,
and a change here needs a `docs/Decisions.md` entry (§17.6). Companions: `docs/Roadmap.md` (phases, work packages,
acceptance), `docs/Dependencies.md` (pins, vendoring), `docs/Requirements.md` (every brief sentence and must-have
outcome traced to its design sections and proving tests, §1). Inputs: the brief `GameEngineDoc.md` (authoritative),
`docs/CodeStyle.md`, and `docs/Research/*.md` (verified facts, cited as `RHI`, `Rendering`, `Assets` = AssetsAndBuild,
`Sim` = SimulationScripting, `Auto` = Automation), plus three proposals and three judge reviews (base: proposal A).
**Tie-break rule:** when two designs meet every requirement, choose the one with fewer moving parts (threads, code
paths, caches, dependencies, files that can drift); prefer explicit behaviour; whatever does not need a window or a GPU
runs without one.

## 0. Decisions

| # | Decision | Rationale |
|---|---|---|
| D1 | One engine static library `Onyx`, layered by directory; a lint enforces the layering (§4) | The brief asks for one engine library; a checked table gives strict layering without a dozen targets |
| D2 | `OnyxEditorLib` (static) + thin `OnyxEditor` exe. `OnyxPlayer` links only `Onyx`. Importers, cookers and the pak writer live in `OnyxTools`, the glslang wrapper in `OnyxShaderTools` | The player cannot contain editor, ImGui, importer or compiler code; a symbol-scan test proves it |
| D3 | Single-threaded main loop. Other threads: Jolt workers, miniaudio, automation I/O (§6) | Determinism and simplicity; nothing in v1 needs a job system |
| D4 | One reflection system (`TypeInfo`) for components, assets, settings and command params/results | JSON, JSON Schema, inspector, Lua fields, docs and coverage come from one source and cannot drift |
| D5 | Play mode copies the edit scene through an in-memory JSON round trip into `SceneRuntime::Create(json)`, the player's own load path | Editor play and the exported player share creation order and state by construction |
| D6 | Import once, cook deterministically, load cooked data everywhere. Meshes, textures and environments are cooked into a content-addressed cache (SHA-256 key) and into the pak; the player never runs an importer | Fast loads; no source parsers in shipped games; a cache entry cannot go stale because its key changes with any input |
| D7 | Assets are identified by 64-bit handles in committed `.meta` sidecars; files store handles; every API also accepts project paths | References survive renames; parallel agents adding assets never conflict |
| D8 | Engine shaders compile to SPIR-V at build time only; no runtime GLSL compiler and no shader hot reload in v1 | Shader errors are build errors; no compiler ships |
| D9 | The renderer consumes a flat `RenderScene` and never reads the ECS | Golden tests need no scene; Renderer does not depend on Scene |
| D10 | Physics and Audio are ECS-agnostic. `Runtime/Systems` bridges them to scenes; scripts reach them through `ScriptHost` service interfaces | Each module is testable alone; one place maps entities to bodies and voices |
| D11 | Every editor operation is a registered command. Panels receive `const EditorContext&` and submit commands through `GUICommandQueue`, which runs them at the frame boundary (§5) | GUI, RPC, MCP, CLI and tests share one path; a direct mutation does not compile; no command runs while ImGui builds a frame |
| D12 | Snapshot undo: each transaction stores before/after JSON of the targets it touched; drags coalesce into one entry | No hand-written inverse operations |
| D13 | Headless editor first: commands, transports, MCP and CLI land right after the data model (Roadmap Phase 4), before GPU and GUI | Every later feature is agent-drivable and scenario-tested when it lands |
| D14 | PascalCase keys in every Onyx JSON document and payload. Canonical writer (sorted keys, shortest float32); strict reader (unknown key = error with a JSON Pointer and a suggestion) | One vocabulary across C++, JSON, Lua, RPC and docs; agent typos fail loudly |
| D15 | Colors are sRGB-encoded in every authored format, in Lua and in the inspector; the renderer linearizes once. Imported vertex colors (glTF `COLOR_0`, cooked into `.oxmesh`) keep glTF's linear encoding | Agents and humans write the colors they see; one rule for everything authored |
| D16 | One Lua state per runtime scene; a plain-data `Session` store survives scene switches; constant Lua string-hash seed; `math.random` draws from the session RNG | No stale references across scenes; `pairs()` and randomness are reproducible |
| D17 | Determinism contract (§14): builds of one environment (D94) with the same project, seed and input give the same `StateHash` (scene JSON, body velocities and sleep, RNG states, `Session`) | Agents and tests compare runs; the export provably behaves like the editor |
| D18 | Child-entity compound colliders; triggers are separate kinematic sensor bodies (§10.4) | Multi-part bodies are authored naturally; no "collider becomes a teleported static body" trap |
| D19 | Third-party code is vendored at pinned versions under `Vendor/` and built from source offline; `FetchContent` is banned | Reproducible builds in every worktree |
| D20 | MSVC static CRT `/MT[d]` for every target | Jolt's default; exported games need no redistributable |
| D21 | Dist = Release + `OX_DIST`. Jolt: `DEBUG_RENDERER_IN_DEBUG_AND_RELEASE=OFF`, `DEBUG_RENDERER_IN_DISTRIBUTION=NOT OX_DIST` | Jolt keys its default on configuration names (`Jolt.cmake:919-922`); Dist is not a configuration name |
| D22 | Descriptor sets 0 View, 1 Material, 2 Lighting, 3 reserved (Rendering §10) with RHI §4's rules (§13.3) | Designed against the real pass list |
| D23 | GPU tests run on lavapipe with validation; any message fails; a missing layer fails; a missing lavapipe skips, and every gate turns skips into failures | "Validation clean" is a tested property |
| D24 | Export copies an explicitly resolved Dist player runtime; Linux release runtimes are built in an Ubuntu 24.04 container (D45); the export manifest records whether the output is distributable | Exports are never silently non-Dist or tied to the build host's glibc |
| D25 | Generated API descriptions, stubs and docs are build outputs, never committed | Parallel work never conflicts on generated files |
| D26 | Built-in fonts: Roboto-Medium (Apache-2.0) and Cousine-Regular (OFL-1.1) from the pinned Dear ImGui tag, their license texts in `Vendor/FontLicenses` (§0) | No new pin |
| D27 | TCP sockets use asio 1.39.0 (BSL-1.0), a locked pin since the user approved it at the Phase 1 gate (U1), confined to one `.cpp` | Battle-tested sockets on two platforms that cannot be tested here |
| D28 | Module-private headers: `<Module>/Internal/*.h` may include the module's third-party headers and are included only by that module's `.cpp` files and its unit tests; `N.0` WPs never freeze them (§4) | RHI, Physics, Audio and Script share Vulkan, Jolt, miniaudio and sol2 types across `.cpp` files without leaking them into public headers |
| D29 | Core reaches the OS only through link-time hooks declared in `Core/PlatformHooks.h` and defined in `Platform/<OS>/` (debugger detection and break, UTF-8 append-file open with the log's size rollover) | No include back-edge; no `main` must remember to install anything |
| D30 | Input codes (`KeyCode`, `MouseButton`) and the render vocabulary shared by Scene and Renderer (`CameraProjection`, `ExposureMode`, `Tonemapper`, `TextAlignment`, `QualityPreset`) are Core enums (`Core/KeyCodes.h`, `Core/RenderTypes.h`); Platform keeps only the GLFW key mapping | Hazel keeps key codes in Core; one declaration per enum, no back-edge, no mapping code |
| D31 | One injected-input type, `InputEvent` (§12.1), shared by `InputState`, `.oxinput`, `play.step` and `input.inject`; its `Frame` is relative to the frame the events attach at | One schema everywhere; mouse moves and the wheel are injectable |
| D32 | `AssetHandle` is a 64-bit handle type distinct from `UUID`, declared next to it in Core; reflection tells asset from entity references by member type | A forgotten modifier cannot turn an asset field into an entity reference |
| D33 | Data errors carry the caller's code: `InvalidArgument` for command params and Lua arguments, `ParseError` for file content; `NotFound` and `VersionTooNew` keep their meaning | An agent opening a broken scene file is not told its params were invalid |
| D34 | NVRHI and vulkan.hpp calls that can throw are made only inside `O/RHI/` wrappers; a `vk::SystemError` after device creation enters the fatal device-lost path; a lint bans the raw calls elsewhere (tests exempt) | NVRHI lets `vk::SystemError` escape from waits, submission and garbage collection (Design/RHI.md §5.2) |
| D35 | glTF values are converted to Onyx conventions at import: `.oxmodel` holds Euler degrees, sRGB light colors, cone angles in degrees, computed ranges, camera fields and the Model `Scale` baked in; `Scene::InstantiateModel` maps records one to one under one root entity | Cooked data is deterministic and converted exactly once |
| D36 | Script-visible audio state (voice state, position, end) comes from an Onyx audio clock advanced by the unscaled frame delta in every mode; only Offline-mode PCM is bit-exact | A process-wide engine cannot switch modes under a live world, yet the GUI editor's `play.step` must match headless hashes (§14) |
| D37 | Document migrations: a generic runner in Core (`Core/Migrations.h`), per-type step tables in the owning modules | Asset documents (`.meta`, `.oxmat`) migrate without including Scene |
| D38 | User data: the editor and tools use `<OS config dir>/Onyx/`; OnyxPlayer uses `<OS config dir>/<GameName>/` (settings and, for pak runs, logs); headless runs read and write neither (§8.1) | Players do not know the engine's name; installs may be read-only |
| D39 | The JSON Schema subset adds `exclusiveMinimum`, `minLength`, `maxLength` and `uniqueItems`; string lengths count Unicode code points; a generated schema accepts exactly what the reader accepts except cross-field, reference and project-dependent rules, which its `description` states, and float values that round to the same float32 as a bound, which the reader judges after rounding to float32 (KI-2.2-1) | Agents can trust a schema; lengths mean what JSON Schema says |
| D40 | The build ID is computed at build time (`<12-hex commit>[-dirty]`, else `unknown`); the cache variable `OX_BUILD_ID` overrides it | A configure-time ID goes stale after commits, and containers cannot read worktree `.git` files |
| D41 | The GPU floor adds `R16G16B16A16_UNORM` with sampled-image and linear-filter support (§1) | 16-bit linear PNGs upload unchanged; lavapipe, desktop GPUs and MoltenVK support it; no conversion path |
| D42 | v1 audio clips are WAV, OGG Vorbis and FLAC; MP3 is not imported and its decoder is compiled out (`MA_NO_MP3`) | No redistributable MP3 test fixture exists, and every supported format must be tested |
| D43 | A command enters the registry together with its handler and tests; `N.0` registration stubs register nothing | The success-counting command-coverage gate stays green between an `N.0` and the implementing WP |
| D44 | Shadow depth and normal bias are applied at the receiver (`Shadows.glslh`), never as raster depth bias | NVRHI enables raster bias only for a non-zero integer `depthBias` and bakes it into pipelines, so per-light bias would need a pipeline per value |
| D45 | `Scripts/Package.py` builds Linux release runtimes with rootless **podman only**, every container byte inside the repository: `--root .cache/containers/storage --runroot .cache/containers/run`, `TMPDIR=.cache/containers/tmp`, `CONTAINERS_CONF`/`CONTAINERS_STORAGE_CONF`/`CONTAINERS_REGISTRIES_CONF` = `Scripts/Containers/*.conf`; the base image is pinned by digest and apt reads a pinned Ubuntu snapshot; it refuses docker and any other storage (U3) | Hard rule: downloads stay under `.cache/`; docker's daemon stores images in `/var/lib/docker`; pinned inputs make runtimes reproducible |
| D46 | Every release gate builds the native Dist runtime (`linux-gcc-dist`) and runs Dist parity, the symbol scan and the license check with it, and rebuilds the container runtime from the tested tree with `Scripts/Package.py`, installed beside no editor; every gate first removes `bin/Runtimes/` from the build directory of each preset it runs, so the `export` cases export with the tested build's own player (§16.6). Where D45's container path cannot run (podman unavailable, or the pinned image or snapshot unobtainable: `Package.py` exits 3), `--gate release` records each container case that then skips as `NotVerified` with `Package.py`'s reason in the release `GateRecord` and passes when every other case passes; any other `Package.py` failure, and a container case that skips after a successful build, fail it; `Containers.Status` in `Scripts/ToolVersions.json` stays `Approved`, and Linux exports, lacking a container runtime, say `Distributable: false`. No gate step needs an acceptance: `--check-requirements` reads the user's acceptances from the working tree that the `N.gate` commit then records (`Scripts/ToolVersions.json` `NotVerified` entries, each citing the `docs/Decisions.md` heading of the acceptance) and fails unless every `NotVerified` item that the records report is accepted at that gate (§16.6, §17.4); accepted CI failures (D108) and agent-run proofs (D118) take the same route. A Dist/Release `StateHash` mismatch always fails the release gate (§14) | No silent skip; the user decides what is not verified, and no gate step waits for an acceptance committed only after it; the export must behave like the editor |
| D47 | Commits are gated mechanically: `RunTests.py --gate` records the tested tree hash (a gate whose working tree changed while it ran fails and records nothing), `onyx-review` records its verdict for the reviewed patch, and the `commit-msg` hook refuses a commit without a passed `wp` record for the staged tree and an `approve` record for its patch, then writes the `Tests:` and `Reviewed-by:` trailers itself (§17.3) | The brief's "review and tests before every commit" becomes a checked property, not a convention |
| D48 | `AGENTS.md`, `CLAUDE.md`, every skill and the project-template agent files are checked by `Lint: AgentDocs` (`Scripts/CheckAgentDocs.py`, rules in `Scripts/AgentDocsRules.json`) | Must-have 10 gets an automated acceptance; the user's hard rules cannot silently drop out of `AGENTS.md` |
| D49 | Real agent runs (`Scripts/AgentRun.py`) prove the MCP surface at the Phase 4, 8, 9 and 10 gates and in WP 12.5: an in-repo directory with its own git root, `claude --bare -p` with a generated `.mcp.json`, every tool other than `mcp__onyx__*` and `ToolSearch` (D97) disallowed and checked in `system/init`; transcripts are kept (§12.2) | Agent-usability defects surface in the phase that owns them; "MCP tools only" is enforced, not reviewed |
| D50 | Every play session has a logical viewport size (`play.start {ViewportWidth, ViewportHeight}`, player `--width/--height`), defaulting to `ProjectSettings.Window`; the GUI game view letterboxes it; it is a determinism input (§14) | Scripts, input positions, UI layout and screenshots see the same size in GUI, headless editor and player |
| D51 | Frame indices: `Time.GetFrameCount()` is the 0-based index of the running frame; `InputEvent.Frame` is a 0-based offset from the attach frame; `ScreenshotFrames` entries and `--screenshot N` mean "after N stepped frames of this call or run" (1 ≤ N ≤ Frames); checkpoint and result `Frame` values count completed frames; event-stamped `Frame` fields (log entries, `Errors[]`, `ScriptError.FirstFrame`, `TestCaseResult.StartFrame`/`EndFrame`, `ValidationMessages[]`) carry the running frame index: `SceneRuntime` calls `Log::SetFrame(F)` at step 1 and `Log::SetFrame(F + 1)` after step 8, so an event between frames (a host flush, a command, `script.eval`) carries the next frame to run, and 0 outside play | One convention across `play.step`, `player.run`, `OnyxPlayer` and Lua, so editor and player procedures reach the same frames and an error correlates with the right checkpoint |
| D52 | Attaching an input script (`play.step {InputFile}`, `--input`) while an earlier script still has pending events fails with `Conflict`; `Input[]` and `input.inject` events merge into the pending queue by (absolute frame, submission order) | A repeated `InputFile` would silently duplicate input and break parity |
| D53 | Lua coverage has three gated kinds: `LuaBindings` (functions, methods, constructors, operators, non-component fields, callbacks and constants as `<Table>.<Name>@Get`), `ComponentFields`, and `Components` (`<Component>@Add`, `@Remove`, `@Has`, `@Access` per registered component) | Field-less components (`AudioListener`) and per-component uses of the generic `Entity` bindings are counted, so "the entire scripting API" is gated |
| D54 | Feature Test presence is per (component, field): every registered component appears on at least one entity active in the hierarchy, each field holds a non-default value on at least one instance and every enumerator appears on some instance (inactive entities may carry the extra copies); the primary camera and the first-wins `Environment`, `PostProcess` and `AudioListener` keep their features on; the final frame shows the rendering features; presence proves reach, and `FeatureMatrix.json` (D93) names the test that asserts each field's and enumerator's behaviour (§16.4) | One reading for the WPs that build it; a component carried only by inactive entities never gets a body, voice or draw, so it would be counted without running |
| D55 | The `ScriptEngine` is a member of `EditorProject` (created at project open) and of `PlayerApplication` (created before the start scene); hosts pass it through `RuntimeServices`, `ExportContext`, `ValidationContext` and `SceneReadContext`; `Application` holds none | One engine per project or game; `Application.h` stays as frozen in Phase 5 |
| D56 | Script physics calls on a Static or Kinematic body raise a Lua error; on an entity without a body (inactive) they are ignored and getters return zero; on a body awaiting the next pre-sync they are queued. Lua angular velocities are deg/s and are converted to rad/s exactly once, in Runtime's `ScriptPhysics` adapter | Physics, Runtime and Scripting implement one rule; a double conversion is impossible by construction |
| D57 | Debug draws expire by duration: step 1 of each frame calls `DebugDrawList::Advance(previous frame's scaled delta)`, never `Clear()` | `Debug.Draw*(…, duration)` keeps its meaning; the previous frame has rendered by then |
| D58 | The player's user volume is `UserSettings.OutputVolume`, applied only through `AudioEngine::SetOutputVolume`; it never overrides `ProjectSettings.Audio.MasterVolume` | Scripts read a deterministic master volume; user preferences stay outside the simulation |
| D59 | Audio import records the clip length in 48 kHz frames (`ProbeAudioClip`'s full decode) as a cooked clip-info product (`.oxclip`); voices end by that length, never by `ma_sound_get_length_in_pcm_frames` | miniaudio's Vorbis decoders opened through a VFS run stb_vorbis in push mode and report length 0 (`miniaudio.h:66248`) |
| D60 | One device-wide `GPUTimerPool` owned by `GraphicsDevice` (`maxTimerQueries` 1024; 3 frame slices × 256 scopes); `SceneRenderer`s take named scopes from the current slice; an exhausted slice leaves scopes untimed and counted | NVRHI's timer-query allocator is device-wide; per-output rings overflow it with two outputs (`vulkan-queries.cpp:94-99`) |
| D61 | ASan runs with LeakSanitizer only on labels that never create a Vulkan device (`unit`, `editor`); `gpu golden scenario feature export` run ASan and UBSan with `detect_leaks=0` | The loader unloads the ICD in `vkDestroyInstance`, so lavapipe's leaks are unattributable and cannot be suppressed (measured on this machine) |
| D62 | No Onyx identifier equals a Win32 A/W function-like macro (`GetEnvironmentVariable` → `ReadEnvironmentVariable`); a layering-lint token rule enforces the list | `<windows.h>` (also pulled in by `vulkan.h` with NVRHI's PUBLIC `VK_USE_PLATFORM_WIN32_KHR`) renames such identifiers, a Windows-only build break |
| D63 | `Vendor/Integration/OnyxLuaUser.h` also defines a constant `l_randomizePivot()` | Lua's `table.sort` otherwise mixes `clock()` and `time()` into pivots (`ltablib.c:233-259`), breaking reproducibility |
| D64 | Script import validates size and UTF-8 only; `project.write_file` and `asset.refresh` add `ScriptEngine::InspectScript` diagnostics once a project has a `ScriptEngine` (Phase 9) | Importers stay pure; agents still get syntax diagnostics from the commands they use |
| D65 | Undo covers scene content, `material.set`, `project.set_settings` and `asset.set_import_settings` (a `.meta` file snapshot); commands that create, move or delete files are not undoable (§1) | Explicit scope; re-cooking after an import-settings undo is a cache hit (D6) |
| D66 | `ProjectSettings.Publishing {BundleIdentifier, Version, Build}` feeds the macOS `Info.plist` and the export manifest; `project.validate` warns on an empty or `com.example.` identifier | Real distribution needs a real identifier and version; defaults keep v1's behaviour |
| D67 | Known issues are one file each, `docs/KnownIssues/KI-<WP>-<n>.md`, owned by the WP that creates it; `TODO`s and sanitizer suppressions cite the ID | Parallel WPs never collide on one file or one number |
| D68 | Agent runs need the user's credential (U5: `ANTHROPIC_API_KEY`, or an `apiKeyHelper` passed through `--settings`) and run isolated: `CLAUDE_CONFIG_DIR` and `CLAUDE_CODE_TMPDIR` inside the run directory, `--no-session-persistence`, `--max-budget-usd`, Claude Code ≥ 2.1.286 (`Scripts/ToolVersions.json`); `AgentRun.py run` and `workflow` refuse unless `Scripts/ToolVersions.json` records a U5 grant (D118) and a credential is set (`setup` and `--self-test` need neither), and never log or write the credential (§12.2) | `--bare` never reads the subscription login or the keychain (headless.md); without isolation, user settings come from `~/.claude/` and session and image files go there (hard rule); the documented bare-mode limits hold only from 2.1.286 |
| D69 | Agent runs are numbered attempts; every attempt's transcript and `AgentRunReport` (§12.2 fields) is kept; a gate passes only on the first attempt after the last change to the engine, the agent-facing documents (§12.2 step 9 lists the set) or the prompt; a third failed attempt at one gate stops and asks the user | A nondeterministic run cannot pass by unrecorded retries; spend stays bounded |
| D70 | `OnyxEditor mcp` attaches on demand: when `project.open` in its in-process backend names a project that a live editor of the same build (equal `CommandsHash`) holds, the adapter disposes its engine, attaches to that editor and replays the call there (Design/Automation.md §11.4) | An agent session started anywhere, the repository root included, reaches a running GUI editor |
| D71 | WPs 12.1 (prompts, harness) and 12.5 (runs) add two non-bare **workflow runs** (a fresh local clone of the repository at `HEAD`, never a worktree, and a scaffolded project of its own git root) with `--permission-mode dontAsk` and no `--allowedTools`, every instruction file above the session root excluded (D110); they pass only with no permission denial, and the final demo uses the brief's own request | `--bare` excludes everything the user's real workflow relies on (`CLAUDE.md`, skills, settings, `.mcp.json`, `Games/`); in a worktree Claude Code reads `.claude/settings.local.json` and keys workspace trust at the main checkout's root (settings.md, permissions.md), which would bring the user's own local settings and approvals into the run |
| D72 | `Examples/Trifall/` is the passing Trifall run's project, its trackable files (`AgentRunReport.ProjectFiles`, D96) copied verbatim; `Lint: Trifall provenance` compares its file hashes with the run's `AgentRunReport`, and any fix needs a new run. The prompt fixes an observable contract, from which `T/System/Trifall/**` is written and reviewed before the run, injecting its own input | The example provably is agent-built, and its gameplay is checked independently of the agent's own tests |
| D73 | Recorded `StateHash` expectations are maintained like goldens: `OnyxEditor run --update-expectations` rewrites only those values and the scenario's recorded environment (D94) and always exits 1; any WP may change exactly those lines (`NewWorkPackage.py check` verifies it) and its commit states why | A legitimate simulation change needs neither a new paid agent run nor hand-edited hashes |
| D74 | Commit-gate bootstrap: the Phase 1, WP 2.0 and WP 2.3 commits are reviewed by a fresh-context reviewer and tested with `cmake --workflow`, the verdict recorded in the commit body and `docs/Decisions.md`; each carries its own `Phase:` and `Work-Package:` pair (1 and `1.gate`, 2 and `2.0`, 2 and `2.3`), and they are the only commits without generated trailers. WP 2.3 runs serially after 2.0, and its commit may carry reviewed fixes to 2.0 files that 2.3's lints expose (listed in its body and in `docs/Decisions.md`), because no amendment channel exists before the hooks; the orchestrator then enables the hooks and records a `wp` `GateRecord` on `main` before 2.1, 2.2 and 2.4 start (§17.3) | The gate machinery cannot gate its own creation, and later WPs need `NewWorkPackage.py` and `RunTests.py --gate` to exist |
| D75 | Goldens that a WP's code change produces or changes belong to that WP's squash commit; a separate `Tests: Update <Suite> goldens` commit (`Work-Package: env-<date>`) is only for environment refreshes without code change | A reviewed patch must equal the committed one (D47); neither half of a split change passes alone |
| D76 | `Work-Package:` grammar: `N.k` (WP squash), `N.amend-<k>` (orchestrator amendment), `N.gate` (phase-gate commit), `env-<YYYY-MM-DD>` (environment refresh without code change: goldens after a Mesa or LLVM update, recorded `StateHash` expectations after a compiler or libc update (D94), vendor recompression); `record-review --scope` takes the same value; `PreCommit.py` validates it (§17.5) | Every routine commit has a defined kind, and the tools that parse trailers agree |
| D77 | Soft shadows and GTAO get numeric GPU tests (no acne, no peter-panning, tent-kernel penumbra widths; flat surfaces unoccluded, analytic references, AO off = 1) with widths and tolerances stated in Design/Renderer.md §10–§11 | Goldens judged by eye could bake artifacts in and then protect them |
| D78 | A `Test.Case` that returns without a passing check (`Test.Assert`, `Equal`, `Near`) fails with "no checks"; `AssertedBindings`, the Lua IDs entered inside a passing case with checks, is gated at 100 % from Phase 10 (callbacks are asserted through their recorded effects); the Feature Test runner makes its `Scene.Load` and `Application.Quit` calls inside its own `Runner:` cases (D92), so every binding can be asserted | The Feature Test exercises the entire scripting API *with assertions*, mechanically checked |
| D79 | Every command has a result budget: 45,000 characters of compact result text, or 90,000 for tools that declare `anthropic/maxResultSizeChars` 100,000; paging commands stop at the budget and return a cursor, others truncate with a hint; at most 4 inline images per call; the MCP adapter cuts any overflow to a valid `Truncated` object | Claude Code moves larger text results into a file under `~/.claude/projects/`, which an MCP-only agent cannot read |
| D80 | Linux windowing uses X11 whenever `DISPLAY` is set (XWayland included) and Wayland only without it; `GLFW_FEATURE_UNAVAILABLE` and `GLFW_FEATURE_UNIMPLEMENTED` are one warning per message; a weston-headless smoke in CI (§16.7) covers the Wayland fallback | Wayland cannot run on the dev box, and benign platform limits must not fail a game (exit 1 on any error log) |
| D81 | `ValidationSink` logs at Info exactly the loader notices that the test environment's own loader filters cause (type GENERAL, `pMessageIdName` "Loader Message", text matching the `VK_LOADER_DRIVERS_SELECT` or `VK_LOADER_LAYERS_DISABLE` notice); the patterns are a data table; every other loader warning still fails | Measured on the dev box: the two filters emit three WARNING loader messages that would fail every device-creating test |
| D82 | `doctest_discover_tests` receives scalar properties only; list-valued properties (`ENVIRONMENT_MODIFICATION`) are set by an Onyx CTest include script after discovery, and `RunTests.py` checks every registered test's environment | doctest 2.5.3 flattens `PROPERTIES`, so list values break silently (verified in the pinned scripts) |
| D83 | `Vendor/CMakeLists.txt` adds the missing edge `nvrhi_vk` → PUBLIC `nvrhi`; `OX_USE_LLD=AUTO` enables lld only with Clang; GCC presets link with GNU ld | GNU ld fails on the natural link order; lld cannot link GCC's slim LTO objects (measured with g++ 16.2) |
| D84 | `OnyxPlayer` is a plain executable on every OS, with `libMoltenVK.dylib` beside it on macOS (as beside every dev executable, D100); only the exporter and `Package.py` assemble `.app` bundles | A dev bundle has no `<exeDir>/Resources`, so directory-project runs could not mount `Engine/` |
| D85 | `viewport.screenshot` overlays grow with their producers: `Grid` (WP 6.5), `Colliders` and `PhysicsBodies` (WP 8.4); entity icons are not a parameter (they are ImGui glyphs) | A Phase 6 command cannot depend on Phase 8 and Phase 11 code, and every advertised parameter has an output |
| D86 | One owner per runtime contract: Runtime's `InputPlayback` owns the pending injected-input queue (Core's `InputState` applies events immediately); Runtime's adapter implements `ScriptAudio`; `PhysicsSystem` declares the observer hooks and `CollectPresentationPoses`; `ScriptContactEvent` is per receiver, copied from `EntityContactEvent` in Physics order | Parallel WPs would otherwise build duplicates or amend frozen headers |
| D87 | Acronyms are upper case in every Onyx identifier, reflected name, wire name, file and folder (`GPUError`, `JSONWriter`, `SHA256`, `MCPAdapter`, `Tests/GPU/`); `Scripts/Acronyms.json` is the one list, read by Core's reflected-name assertion (through a generated include) and lint rule F14; third-party names keep their spelling (CodeStyle §1) | Mis-cased reflected names fired Core's own assertion; clang-tidy cannot check acronyms |
| D88 | Platform-specific sources live in `<Module>/<OS>/` directories or `<Name><OS>.cpp` files (`OS` ∈ Linux, Windows, MacOS, Posix), selected by `ox_filter_platform_sources`; a lint rejects other platform-named files; tests may use platform `#if` | Every OS-only file is compiled exactly where it belongs, and a misnamed one fails instead of silently dropping out |
| D89 | `ProjectSettings.Window` sizes are logical pixels; a windowed player maps its framebuffer to the logical viewport by its pixel ratio (the larger of the content scale and framebuffer/window size), so scripts, input and UI see `play.step`'s coordinates on HiDPI displays | One coordinate space in headless, GUI and windowed runs (D50) |
| D90 | Tests run only on request: `OnyxPlayer --tests` (verification mode only), `play.start {RunTests = true}` and `player.run {RunTests = true}` (the automation defaults). Interactive player runs, the export smoke run and the GUI toolbar's Play (`RunTests: false`; an editor preference may turn it on) never run them. Without the switch `Test.Case` checks its arguments and registers nothing (its binding is still entered and counted), `Test.GetSummary()` returns zeros, `Tests` is empty and the exit-1 rule for failed or pending cases does not apply (§15) | A project's harness ships in its start scene (Trifall's `TrifallTests.lua` must pass under `player_run`); without a switch every player of an exported game, and every 3-frame smoke run, would run and fail cases written for recorded input |
| D91 | A failing check (`Test.Assert`, `Equal`, `Near`, `Fail`) raises an error and does not count in `Checks`; a case fails only when an error leaves its body (a `pcall` that catches it lets the case continue), and only then logs its `Script` error line. Re-registering the name of a case that already finished in this play session is ignored with one Info line; a pending or running name raises a Lua error | Lua's error semantics stay intact, so `Test.Fail` can be asserted inside a passing case; a scene reload (Trifall's R) re-runs `OnCreate` without faulting the test script |
| D92 | The Feature Test runner registers one `Runner: <Stage>` case per stage; it waits until it is the only pending case (or the fixed frame 2,899 or 2,999), calls `Scene.Load` or `Application.Quit`, checks the stage and the frame and returns in the same frame, so both bindings are asserted and no case is pending at step 8. The `--gpu none` variant is the same three-process set as the GPU runs (editor main run, player main run, editor error-path session), all with `--gpu none`; coverage is evaluated over the set's dumps (§16.4) | Calls outside a case can never be asserted; `Log.Error` and `OnReload` exist only in the error-path session, so no single process can reach 100 % |
| D93 | Traceability: `docs/Requirements.md` lists every brief sentence and bullet (B1–B34) and every must-have outcome (M1–M11) verbatim with its design sections and proving tests, and every phase gate checks each proof that is due (§16.6, D107); `Tests/FeatureTest/FeatureMatrix.json` names, for every component field, enumerator and boolean value, import format and render pass of the universes the engine reports, the tests that assert its behaviour (a CTest name or glob, `Golden <Suite>/<Name>` or `FeatureTest <case>`), gated from Phase 10 (§16.4, §16.5); `onyx-review` rejects a set-then-get round trip as the only check of a field whose effect is observable | Coverage proves that features are reached; the matrix and the requirement rows prove that each behaves, and every brief sentence leads to a named test |
| D94 | Recorded `StateHash` expectations carry the recording environment `{Platform, Architecture, Compiler, MathLibrary}` (§14), which `OnyxEditor --version --json` prints; `OnyxEditor run` compares them only where the running build's environment is equal (any preset or configuration of that toolchain), elsewhere checks self-consistency (values recorded equal must replay equal; a `player.run` hash takes part only when its run's `Report.Environment` equals the running editor's, D111) and reports the rest as `NotCompared`. Golden comparisons inside `feature` and `export` cases run only where lavapipe's `driverInfo` equals the golden's manifest; the `golden` label always compares, and the `packaging` repeats compare hashes only | §14 promises equal hashes only within one environment (platform, architecture, compiler major, math library), because compiler versions and glibc's correctly rounded float functions change the last bits of Euler conversions and Lua `math`, and a golden holds only for the Mesa that made it; CI on Ubuntu and a rolling dev box would otherwise fail by construction |
| D95 | Scenarios name agent-run inputs through `${InputsDir}`, set by an `{"Inputs": "<dir>"}` directive relative to the scenario file (written only for a run that has inputs); the recorder writes the first project's directory as a `${ProjectDir}` prefix in every recorded string, and `AgentRun.py` rewrites `<Dir>/Inputs/` to `${InputsDir}` when it turns `Recorded.jsonl` into the replay; lint rule F17 rejects an absolute path in a path-typed param and a home-directory prefix anywhere in a committed scenario; before it writes `Result`, `AgentRun.py` replays the new scenario from a detached worktree of `HEAD` with the tested build, and an attempt passes only if that replay passes | A replay naming a file under one machine's `build/` fails everywhere else and commits the user's home path |
| D96 | `AgentRunReport.ProjectFiles` lists the project's trackable files: every file under the project directory that the project's own `.gitignore` does not ignore (never `.onyx/`, `Exports/` or `.claude/settings.local.json`) | Exports, caches and machine paths can never be committed (lint F5), so `Examples/Trifall/` must equal what the project would commit |
| D97 | Every agent run asks for deferred MCP tool loading: `ENABLE_TOOL_SEARCH=true` in its environment and `ToolSearch` the one built-in tool allowed besides `mcp__onyx__*`; the `AgentRunReport` records the mode observed in `system/init` (`Deferred` when `ToolSearch` is listed, else `Upfront`); an MCP test bounds the total compact size of `tools/list` (Design/Automation.md §11.2), so either mode fits | Deferred loading is Claude Code's default, which users and the final demo get and for which the tool descriptions are written (search keywords first); denying `ToolSearch` would silently switch the counted runs to upfront loading of every schema |
| D98 | Every executable of a sanitizer preset links `Vendor/Integration/SanitizerDefaults.cpp` through `ox_configure_executable`: compiled-in default options (`__asan`, `__ubsan`, `__lsan`, `__tsan_default_options`; host tools `detect_leaks=0`; no option set names a `suppressions=` file) and the ASan, LSan and TSan suppressions of `Tests/Sanitizers/*.supp` (`__asan_default_suppressions` for interceptor and allocator reports, `__lsan_default_suppressions`, `__tsan_default_suppressions`); third-party UBSan and ASan instrumentation exemptions are a preset-wide compile-time ignorelist (`-fsanitize-ignorelist`, set with `-fsanitize=` before `add_subdirectory(Vendor)`, entries under `[address]` or `[undefined]` sections), because runtime UBSan suppressions work only for recoverable checks; environment variables still override the defaults | Build-time runs (shader compiler, cooker, POST_BUILD test discovery, docs export) never see CTest's options, so one third-party report would break the sanitizer builds every phase gate needs |
| D99 | `OnyxLua` links PUBLIC the non-SYSTEM INTERFACE target `OnyxLuaHeaders`, whose include directory `<build>/Generated/LuaInclude/` holds generated forwarding headers `lua/{lua.h,lauxlib.h,lualib.h}` (each starts with `#pragma GCC system_header` under `__GNUC__` and MSVC's `#pragma system_header` under `_MSC_VER`, and includes the vendored file by absolute path); it is the one vendor include directory that is not SYSTEM, because `CPATH` directories precede `-isystem` ones. `Script/Internal/ScriptSol.h`, the only engine file that includes `<sol/sol.hpp>`, and the vendor smoke source `Tests/Vendor/VendorSmoke.cpp` `static_assert(LUA_VERSION_RELEASE_NUM == 50409)` | sol2 tries `__has_include(<lua/lua.h>)` first (`sol/compatibility/lua_version.hpp:31-40`), so a host Lua in `/usr/local/include` or Homebrew would otherwise be compiled against while the vendored 5.4.9 is linked; an unguarded GCC pragma is MSVC warning C4068, an error under `/W4` with `COMPILE_WARNING_AS_ERROR` |
| D100 | `ox_copy_moltenvk(<target>)` (`cmake/OnyxMoltenVK.cmake`: 5.0 stub, 5.2) copies the pinned `libMoltenVK.dylib` and `MoltenVK_icd.json` beside `OnyxEditor`, `OnyxPlayer` and every test executable on macOS, and `ox_add_player_packaging` reuses it. Exports copy the dylib unchanged (its install name is already `@rpath/libMoltenVK.dylib` in both slices, verified in the pinned archive) and sign it with `/usr/bin/codesign`; `Package.py` checks `otool -D` | The non-Dist loader fallback, the macOS CI job's `VK_DRIVER_FILES` and the dev player need the dylib long before Phase 10; `install_name_tool` is neither available at export time (E13) nor needed |
| D101 | `CoverageDump` (`Core/CoverageDump.h`) is reflected data `{Kind, Producer, Project, TestCase, BuildID, Pid, Entries, Asserted, UniverseHash}` with Core's `ToDocument`/`FromDocument` only (`ToJSON`/`FromJSON` plus the `FormatVersion`/`Type` envelope; `Entries` and `Asserted` are `JSONObject` members of ID → count); `Asserted` (sorted ID → count, empty for `Commands`) carries D78's marks; files are written by `Tests/Support`'s `CoverageRecorder` through Platform | Core makes no file I/O (D29), and one format frozen in WP 2.0 serves every producer |
| D102 | `play.step` results carry `Tests {Total, Passed, Failed, Pending}`; `play.get_state {IncludeTestCases}` lists the cases, in Edit mode those of the last session (cleared by `play.start`, as `script.get_errors`) | Agents and pass criteria read test results from the call that ran the frames |
| D103 | Editor script hosting (the project's `ScriptEngine` at project open, passed to `PlaySession`, `ValidationContext` and `SceneReadContext`; `.onyx/Types`) is WP 9.4's, together with the script commands that need it (it merges after the VM, 9.1); 9.5 keeps player hosting and the Feature Test; the `ScriptCoverage` counters are 9.0's; the Preferences panel is 11.3's (field drawers); WP 12.4 (agent documents, guides, README) merges before WP 12.5's counted runs and WP 12.6 (known-issue triage, as-built records) last | Every WP's tests pass in its own worktree, and the counted agent runs exercise the documents that ship |
| D104 | CI builds with the oldest toolchains hosted runners offer: `macos-15` with Xcode 16.0 (`DEVELOPER_DIR`), whose Apple Clang 16 is the macOS floor the user approved at the Phase 1 gate (U7), and a `windows-min` job with the MSVC 14.38 toolset (VS 2022 17.8) through `vcvarsall -vcvars_ver=14.38`. IDE use of the presets needs a VS 2022 whose bundled CMake is ≥ 3.28 (17.8 bundles 3.27) or a standalone CMake set as `cmakeExecutable` in the uncommitted `CMakeUserPresets.json` | GitHub retired the macOS 14 images (Apple Clang 15) on 2026-11-02 and its Windows images carry the current VS; a floor that no build uses is unverified |
| D105 | Downloads outside GitHub come only from hosts the user approved at a gate: `www.lua.org` (the Lua pin's only release host) and `dl.polyhaven.org` (the brief names polyhaven.com/hdris), both approved at the Phase 1 gate (U6) | Hard rule 2 names only the GitHub sources of the pins; `Vendor.py` must not download from a host nobody approved |
| D106 | Gate steps are recorded separately: each gate step writes its JUnit and summary to `build/<preset>/TestOutput/Gate-<gate>-<n>/`, and the `GateRecord` lists every step with its preset, labels, counts, result and JUnit path; a selected label with no registered test is allowed only until the WP that first registers a test with it (Design/Testing.md §2.1) has merged or is the WP under test, after which it fails its step, and a step whose labels all have none is `Empty` (passed and listed with `"JUnit": null`, which the requirements check skips; §16.6) | Two steps of one preset overwrote each other's JUnit, and every gate failed on labels that no merged WP had populated yet (`unit` right after WP 2.3, `gpu` before Phase 5) |
| D107 | The requirements check evaluates every proof that is due: its own `(N)`, else its row's `Closes`, is a phase already gated (a `phase-N` tag) or the phase being closed; a CTest proof holds when `ctest --show-only=json-v1` lists it (a glob at least once) and every test it lists has a Passed result in at least one JUnit file that the `phase` `GateRecord` of `HEAD`'s tree lists (whenever Phase 10 is in the due set also the `release` one, D116) and no other result in any; a `Golden` result counts only when its `TestCase` passed in that gate, an `AgentRun` proof reads the run's last attempt (the one its gate counted, D69), and `CI` and `Decision` proofs are read from their result files and headings; a proof that a user-accepted `NotVerified` item covers (D46's container cases, a CI job accepted at its gate, D118's agent-run proofs) holds by that acceptance (§16.6, `docs/Requirements.md` §1) | Arch and Requirements disagreed on due dates, proof kinds and result sources, and a user-swapped Phase 10 and 11 would have demanded unbuilt work; per-step JUnit files hold each test in some steps only, and a stale result file or a later change to the engine must not decide a proof |
| D108 | CI is staged by work package: `.github/workflows/ci.yml` (WP 2.3) checks out full history and runs `RunTests.py --ci-job <job>`, which runs the steps of `Scripts/Ci/Jobs.json` whose `From` WP has merged; from the Phase 2 gate every job except `golden` and `release-linux` builds and runs `unit` (`linux-gcc13` also `lint`), and later steps join with their WPs; `RunTests.py --fetch-ci` reads the job results of the gate-tested `HEAD`, which the orchestrator pushes before the `N.gate` commit (D116), through the GitHub REST API (D117); a failing job is fixed at that gate or recorded in a known-issue file and accepted by the user as `NotVerified`, which also settles whether Ubuntu's validation layer offers `VK_EXT_layer_settings` at the first CI run of `gpu` (the Phase 5 gate, §18); WP 2.3 writes every job but `golden` and every step whose `From` WP is in Phases 2–11, and WP 12.3 adds the `golden` job and its own steps (§16.7) | The prepared jobs ran steps that cannot pass before Phases 9–12, only WPs 2.3 and 12.3 could edit them, and no tool fetched their results |
| D109 | Phase 2 builds before its implementations exist: the `ox_*` target helpers compile a generated placeholder source while a target's glob finds none (an empty translation unit for a library; for an executable a `main` that reports "not built yet" and exits 3), a test executable is created only once it has a test source, and WP 2.0 ships Platform OS-service stubs returning `Unsupported` (a function without a `Result` returns a neutral value, `false`, `nullopt`, `nullptr`, 0 or an empty string, the pure `/` path helpers included, `Process::Pump` returns `true`, and `void` functions do nothing; Design/Core.md §3); the template-bearing Core headers (`Assert.h`, `Result.h`, `Reflection.h`, `Reflection/**`, `Events/Event.h`) keep 2.0's reviewed declarations but transfer to WP 2.2, which completes their code (Roadmap Phase 2) | CMake rejects targets without sources, and template code cannot live in a `.cpp`, so freezing those headers in 2.0 would have frozen untested reflection code |
| D110 | Agent runs and builds keep tool state inside the repository: workflow runs write `claudeMdExcludes` for every `CLAUDE.md`, `CLAUDE.local.md`, `.claude/CLAUDE.md`, `AGENTS.md`, `.claude/AGENTS.md` and `.claude/rules/**` above the session root into the isolated user settings and log the instruction files that an `InstructionsLoaded` hook reports (every `CLAUDE.md` and an `AGENTS.md` that one imports, as both session roots' `CLAUDE.md` do; an `AGENTS.md` read through the Project instructions setting fires no hook), which must include the session root's own `CLAUDE.md` (else the attempt is a `HarnessError`); every child process of an agent run (the replay and the pak rerun included) and every documented demo gets `XDG_CACHE_HOME` and `MESA_SHADER_CACHE_DIR` inside its run or `$TMP` directory and `VK_LOADER_LAYERS_DISABLE=~implicit~`; CTest sets `XDG_CACHE_HOME`, `ONYX_SETTINGS_DIR` and `TMPDIR` for every label and `MESA_SHADER_CACHE_DIR` for every device-creating one inside `TestOutput/`; `OX_USE_CCACHE` defaults to OFF and, when ON, runs ccache only (never sccache: no configure check here can prove which cache and configuration its background server uses) with absolute cache, temporary (`temporary_dir`) and configuration paths inside the repository and without the `CCACHE_*` variables that name other places to write, which configure checks (§3.2, §12.2); the presets set `TMPDIR` to `<repo>/build` (§3.4), so GCC's intermediate assembly and LTO partitions, and the temporary files of every tool that honours `TMPDIR` during configure, build and CTest, stay inside the repository | Without `--bare`, Claude Code loads instruction files from every ancestor directory, also outside the repository, the Mesa and ccache defaults read and write the user's home and `$XDG_RUNTIME_DIR`, and GCC and Python write temporary files to `/tmp` unless `TMPDIR` names an existing directory |
| D111 | Editor and player hashes are compared like with like: `PlayerReport` and both executables' `--version --json` carry `Environment {Platform, Architecture, Compiler, MathLibrary}`; `player.run` returns `HashComparable` (the player's environment equals the editor's); a `player.run` hash is recorded into a scenario, compared, paired for self-consistency and rewritten by `--update-expectations` only when it is; an agent run whose export uses a runtime of another toolchain proves the export by rerunning its pak with the tested build's own `OnyxPlayer` and every hash-relevant argument of the agent's call (`AgentRun.py` from WP 10.4, so the Phase 10 run has it); the exporter's version probe reads `Environment` and never compares it, so such a runtime stays resolvable; cross-toolchain equality is checked only by the release gate's parity against the container runtime (D46, §14) | A bundled GCC 13 runtime compared with a Clang Debug editor lies outside the §14 contract, yet agent-run criteria and replays required it |
| D112 | Agent-facing texts follow the registry: each sentence of the MCP server instructions names the commands it cites and is served only when all of them are registered, so each phase's agents see exactly their tools; `AGENTS.md`, the project template's agent files and the skills may cite a command or script that a later WP adds (`Scripts/AgentDocsRules.json` `PlannedCommands` and `PlannedScripts`, each with its WP) until that WP has merged; WP 12.4 reviews the template's `AGENTS.md` and `CLAUDE.md` against the final tool set (§17.1) | The Phase 4 instructions named Phase 6–10 tools, so `Lint: AgentDocs references` could not pass, and no WP owned the later texts |
| D113 | The commit gate is permanent and clone-verifiable: the `Tests:` and `Reviewed-by:` trailers carry the tested tree hash, the reviewed patch-id and the scope, and `PreCommit.py audit` checks each commit against its own tree and patch in any clone and checks each record the trailers name only where this checkout has it (a missing record is no error); the work-package rules (frozen sets, owned paths, transfers, pending markers, amendments; Roadmap §0) apply in every phase: after Phase 12 the user opens phase N ≥ 13 for each batch of changes, each change a WP `N.k`, an `N.0` only when its WPs run in parallel, and a frozen header, target `CMakeLists.txt` or other shared registration point changes only through an orchestrator amendment `N.amend-<k>` (§17.3, §17.4) | The audit needed records that are never committed, so `--gate phase` could not pass in a fresh clone, and a presence trigger fails in any clone that has run its own gates; nothing defined the flow after v1 or how a single change reaches a shared file |
| D114 | `Examples/Trifall/**` is content-locked: `AgentRunReport.ProjectFiles` and `Lint: Trifall provenance` hash the content git stores for each file under the project's own `.gitattributes` (staged into a temporary index), so line-ending normalization at commit never breaks provenance; lint rules F1–F4 and F19 skip it, in `Lint: files` and in `PreCommit.py check` | It must equal the agent's project as committed (D72, D96); the example's own `.gitattributes` (`* text=auto eol=lf`) outranks any root rule for its subtree, so a root `-text` lock cannot hold, and a final-newline, `TODO` or line-width rule would make the only fix a new paid run |
| D115 | Vendor downloads are checked against data: a `Vendor.json` entry lists one or more `Sources`, each a `URL` or an `Archive`/`Member` pair (a member of another entry's pinned archive) with the `SHA256` of the download or of the member, archives with `Keep`, `Exclude` and `StripComponents`, a `File` with an optional `As`, extracted into one directory with one `TreeSHA256`; its `License` is one kept file, an `Extract` range, an inline `Text` or `Files`, an ordered list of kept files and `{File, Begin, End}` ranges of kept files joined into one `LICENSE` (FontLicenses, VulkanHeaders, NVRHI, Spdlog with its bundled fmt's license, Cereal, and GLFW with the copyright notices of its Wayland protocol files, 3.amend-8; a list may name the kept upstream `LICENSE`, whose text the joined file then carries); `Vendor.json` `ApprovedHosts` lists GitHub's archive hosts plus `www.lua.org` and `dl.polyhaven.org` (U6, D105), and `Vendor.py` refuses any other host; the download cache is the main checkout's `.cache/vendor/downloads/` (the parent of `git rev-parse --git-common-dir`, or `ONYX_VENDOR_CACHE`), shared by every worktree | PolyHaven has two downloads, FontLicenses one download plus a member of the Vulkan-Headers archive, and FontLicenses, VulkanHeaders, NVRHI and Spdlog (whose bundled fmt has its own license) ship their license texts as several files; `Vendor.py` must refuse a host the user did not approve, and a WP worktree would otherwise download every archive again |
| D116 | Phase end runs in a fixed order on the gate-tested `HEAD`: `--gate phase`; whenever Phase 10 is in the due set (Phase 10's own gate and every later one, post-v1 batches included) also `--gate release`; the phase's agent run; the push of that `HEAD` (D117) and `--fetch-ci`, whose job results belong to it; `--check-requirements` over that `HEAD`'s `phase` and, in those gates, `release` `GateRecord`s; then the `N.gate` commit with the gate's records, made through the commit gate like every commit and pushed with the next gate, and the `phase-N` tag on it (§16.6, §17.4) | Proofs whose tests carry only the opt-in `packaging`, `perf` or `fuzz` labels (B2's `Packaging.DistParity: *`, `Fuzz: *` and `Soak: *`, B21's and M4's `Packaging.Export: *`) stay due once due, and only `--gate release` runs them, so the Phase 11 gate and every gate after v1 could not pass; and CI results, records and the tag each need one defined commit (the `N.gate` commit holds the acceptances of its own CI failures) |
| D117 | CI runs on the user's public GitHub repository (`origin`, created by the user at the Phase 1 gate, U4) and costs nothing: `ci.yml` uses only standard GitHub-hosted runners, never larger or self-hosted runners and never paid services; before each push the `pre-push` hook runs `RunTests.py --check-origin`, which refuses the push unless GitHub's REST API shows that the pushed repository is public, and the phase-gate procedure then stops and asks the user; the orchestrator pushes `main` with the user's own git credentials, never with `--no-verify`, never force-pushes and never pushes WP branches; `RunTests.py --fetch-ci` reads the runs and jobs of the public repository without authentication and uses `ONYX_CI_TOKEN` only when it is set (never logged or written), stopping with a message that names `ONYX_CI_TOKEN` on a 401, 403 or 404 response or when the rate limit is reached | The user chose a public repository and declined any further cost (U5); GitHub bills larger runners in every repository and a private repository's runner minutes beyond its free quota; the unauthenticated API limit (60 requests per hour) covers one gate's job results |
| D118 | U5 is declined, so no agent run executes. The user's Phase 1 gate answer is the standing `NotVerified` acceptance of every `AgentRun` proof and of every proof that reads an agent run's output (`Examples/Trifall/**`, `Tests/AgentRuns/<Run>/Attempts/**`, `Tests/Scenarios/AgentRuns/*.jsonl`, `Golden System/Trifall/*`), which WP 2.3 records as one `Scripts/ToolVersions.json` `NotVerified` entry citing the `docs/Decisions.md` heading "2026-12-02 — Phase 1 gate"; the tests that read those outputs are registered only when their input exists, so no `OX_TEST_PENDING` marker waits for a run; every gate report lists the accepted items; if the user grants U5 at a later gate, the entry is removed and every due agent run runs at the next gate | The user declined any further cost; B22 keeps the model-free automation and MCP tests and the Phase 12 final demo, which the user runs with their own Claude Code login |

**User decisions at the Phase 1 gate (answered 2026-12-02).**
- **U1, asio: approved.** asio 1.39.0 (BSL-1.0) joins the locked pins (Dependencies §4): WP 2.1 vendors it and records
  its archive SHA-256, `OnyxEditorLib` links it, and the editor's TCP transport uses it alone (D27, §3.1).
- **U2, engine license: none.** The engine is proprietary, all rights reserved by its owner, and the repository has no
  `LICENSE` file (§2); exports still ship the license texts of every third-party Player entry, so an export's
  `LICENSES/` holds third-party texts only (§15, Design/Export.md §6.3).
- **U3, release containers: approved.** `Scripts/Package.py` builds Linux release runtimes in rootless podman exactly
  as D45 states, from the digest-pinned `docker.io/library/ubuntu:24.04` image and Ubuntu 24.04 packages (`g++ cmake
  ninja-build pkg-config xorg-dev libwayland-dev libxkbcommon-dev`) from `snapshot.ubuntu.com` at a pinned timestamp,
  every container byte under `.cache/containers/`; WP 10.3 records the digest and the timestamp in
  `Scripts/ToolVersions.json`, reports them for the orchestrator's Dependencies §8 and `docs/Decisions.md` entries in
  the `10.gate` commit (Roadmap 10.3) and tests `Package.py` against a fake podman. The user installs rootless podman
  on the dev box before the Phase 10 gate, whose release gate runs the first real container build; a release gate at
  which the container path cannot run follows D46.
- **U4, CI remote: created.** The user created a public GitHub repository and configured it as `origin` (still
  empty); CI runs there at no cost, and from the Phase 2 gate on the orchestrator pushes `main` (the gate-tested
  `HEAD`, D116) with the user's own git credentials, so the Phase 1 commit reaches `origin` with that first push; the
  jobs of §16.7 join every phase report from then on (D108, D117).
- **U5, agent-run credential and budget: declined.** The user wants no further costs: no Console API key, no
  `apiKeyHelper`, no per-token billing and no run with the user's own credential either, so no agent run executes and
  its proofs are user-accepted `NotVerified` items (D118). `AgentRun.py` with its self-tests on fakes, the prompts, the
  agent-facing documents with their lints and the MCP server with its scripted-client tests are still built and gated;
  the Phase 12 final demo is the user's own check with their own Claude Code login, outside the gates.
- **U6, download hosts: approved.** `Vendor.json` `ApprovedHosts` lists `www.lua.org` (the Lua 5.4.9 release archive;
  the pin has no GitHub release archive) and `dl.polyhaven.org` (the two 2k HDRIs of `Builtin/Environments`) besides
  GitHub's archive hosts, and `Vendor.py` refuses any other host (D105, D115).
- **U7, macOS compiler floor: approved.** The floor is Apple Clang 16 (Xcode 16.0), deployment target still macOS 12.0,
  verified by the `macos` CI job on `macos-15` with Xcode 16.0 (§1, D104).
- **Data additions: all accepted** (no pin changes; each from an existing pin or with its source named); WP 2.1
  vendors them, except `stb_vorbis.c`, which comes with WP 2.0's Stb (Dependencies §5), and `Vendor/Cereal`, which
  the user approved at the Phase 2 gate (`docs/Decisions.md`, O-a) and 3.amend-8 vendors:

| Addition | Source | License | Size | Purpose | Status |
|---|---|---|---|---|---|
| `Vendor/MiniaudioTestData` | Pinned miniaudio 0.11.26 archive (`data/`) | Public domain | 2.2 MiB | OGG and FLAC decoder and streaming tests (Design/Audio.md §14) | Accepted at the Phase 1 gate |
| `stb_vorbis.c` | Pinned stb commit `6b5799b` | MIT OR Unlicense | 195 KiB | OGG Vorbis decoding inside miniaudio (D42) | Accepted at the Phase 1 gate |
| `Vendor/GltfSampleAssets` | `github.com/KhronosGroup/glTF-Sample-Assets` at commit `e124e8d8d733`, pinned by WP 2.1 (not a pinned dependency) | CC0-1.0 (the model files of TextureTransformTest and NormalTangentTest), CC-BY-4.0 (the rest) with attribution in `Tests/Data/Notice.md` | 7 models, 53 files, 21.0 MiB (the limit was 30 MiB) | glTF import, golden and fidelity tests; never exported | Accepted at the Phase 1 gate |
| `Vendor/FontLicenses` | Cousine `OFL.txt` from `github.com/google/fonts` at commit `a3ce071dcb9e`, pinned by WP 2.1 (not a pinned dependency); the Apache-2.0 text comes from the pinned Vulkan-Headers `LICENSES/Apache-2.0.txt`, byte-identical to apache.org's (SHA-256 `cfc7749b…`) | OFL-1.1; Apache-2.0 | 4.4 KB + 11 KB | Shipping `Builtin/Fonts/Mono` (Cousine) and `Default` (Roboto) legally | Accepted at the Phase 1 gate |
| `Vendor/Cereal` | cereal's `LICENSE` from `github.com/USCiLab/cereal` at commit `a56bad8bbb77`, the revision that MoltenVK v1.4.2 builds with (its `ExternalRevisions/cereal_repo_revision`), pinned by 3.amend-8 (not a pinned dependency; a MoltenVK bump re-pins it) | BSD-3-Clause | 1.5 KB (1,542 bytes) | Shipping the notice of the cereal code compiled into `libMoltenVK.dylib` in macOS exports (Design/Export.md §6.3) | Accepted at the Phase 2 gate (O-a) |

The user's answers object to nothing, so they approve the design, including Arch §1's non-goals with the undo scope
(D65), WP 2.0's `.claude/settings.json` (it enables the `onyx` MCP server and pre-allows the `mcp__onyx__*` tools, §2)
and WP 2.3's commit hooks (`core.hooksPath=.githooks`, D47).

**Research conflicts reconciled.**

| Topic | Conflict | Resolution |
|---|---|---|
| MSVC CRT | RHI §7 `/MD`; Assets D10 `/MT` | `/MT[d]` (D20); GLFW `USE_MSVC_RUNTIME_LIBRARY_DLL=OFF` |
| Descriptor sets | RHI D9 View/Pass/Material; Rendering §10 View/Material/Lighting | Rendering §10 (D22) |
| macOS Vulkan loading | RHI D15 bundles loader + ICD; Assets D12 bundles MoltenVK only | Assets D12, no new pin. Non-Dist builds: `ONYX_VULKAN_LIBRARY` → `libvulkan.1.dylib` → bundled MoltenVK; Dist builds (every distributable runtime) load only the bundled MoltenVK (`<exe>/../Frameworks/` inside an `.app`, else beside the executable). Portability enumeration is enabled on macOS only (RHI §1.2 enabled it wherever available); elsewhere an adapter advertising `VK_KHR_portability_subset` is unsuitable |
| Jolt debug renderer | Sim §1.1 keys it on configuration names | D21 (Assets §4.6) |
| Lua `os`; string hashing | Sim §3.3 keeps `os.clock/time/date` and the per-state random string seed; Auto §4.1 forbids the wall clock | No `os` table (time comes from `Time`); `LUA_USER_H` (`lua.h:149`) defines a constant `luai_makeseed` (`lstate.c:58`) and a constant `l_randomizePivot()` (`ltablib.c:233`, D63) |
| Editor extras | Assets §1.4 shader watcher; Rendering §8 icon atlas + ID pass; Rendering §9 world text; Assets §2.4 `stb_rect_pack` | No shader hot reload (D8); ImGui draw-list icons with CPU picking (§13.5); world text deferred; Onyx shelf packer, `stb_rect_pack` not vendored |
| Mips, tangents; JSON case; sockets | Assets §2.4 cooks at import; Auto examples use camelCase; Auto D9 asio is not pinned | Cooked (D6); PascalCase (D14); D27 |
| Offline audio streaming | Sim §4: `MA_RESOURCE_MANAGER_FLAG_NO_THREADING` "runs jobs inline" | Only blocking waits run jobs; stream page refills are only queued, so the offline pump drains the job queue before each 480-frame chunk (Design/Audio.md A7) |
| miniaudio listener; decoded sounds | Sim §4: listener setters are atomic; `MA_SOUND_FLAG_DECODE` for effects | `ma_engine_listener_set_world_up` is a plain store and the look-at degenerates looking straight up or down: miniaudio's listener stays fixed and emitters are sent in listener space (A8). The resource manager keys decoded files by a 32-bit name hash: Onyx decodes non-stream clips itself (A5) |
| Shadow bias and PCF | Rendering §5: raster slope bias 2.0, constant 0; 5×5 PCF default | Receiver-side bias (D44); the `High` preset uses 7×7 so the 3×3, 5×5 and 7×7 kernels each map to a preset (Design/Renderer.md §15) |
| Jolt trace level | Sim §1.2 routes `JPH::Trace` to TRACE | WARN: outside compiled-out debug dumps Jolt traces only anomalies (Design/Physics.md §3) |

## 1. Goals, non-goals, platforms

**Goals** are the brief's sentences and bullets B1–B34 and the must-have outcomes M1–M11 derived from them, each quoted
verbatim in `docs/Requirements.md` with the design sections that implement it, the phase that closes it and the named
tests or checks that prove it (D93; Roadmap §0 maps the phases). **Quality goals:** Q1 deterministic simulation (§14);
Q2 no crash or hang on bad files, scripts or RPC input; Q3 every module testable headless; Q4 one implementation per
concept; Q5 every phase ends tested, reviewed and committed.

| Non-goal for v1 | Rationale (revisit after v1) |
|---|---|
| Skinning, morphs, animation playback, particles, terrain, 2D sprites, world-space text | Not in the brief; skinned glTF imports as a bind-pose static mesh (Assets §2.3) |
| Character controller, joints, vehicles, soft bodies; gamepads, input actions, IME, localization | Kinematic bodies, queries, keyboard and mouse cover the target games; each adds a second path |
| Live prefab links, nested-prefab overrides, prefab apply/revert | The most bug-prone editor feature; v1 prefabs are templates |
| Point-light shadows, PCSS, TAA/FXAA/SMAA, OIT, SSR, GI, texture compression, bindless | Rendering §5-§7; MSAA plus specular AA cover v1 |
| User shaders, runtime GLSL, async streaming, multi-scene editing, ImGui multi-viewport, marquee selection | D8, RHI §8.3; one viewport and one open scene |
| Audio buses and effects, edit-mode audio preview, MP3 import, save games, networking, video, cross-platform export | Not in the brief; v1 exports for the host platform; MP3 has no redistributable test fixture (D42) |
| Undo of file-system operations: `asset.import/move/delete/create_folder`, `material.create`, `prefab.create`, `script.create`, `project.write_file` (D65) | They create, move or delete files that other tools and agents also see; each is atomic and explicit, and the user guide states the scope. Undo covers scene content, `material.set`, `project.set_settings` and `asset.set_import_settings` |
| Script text editing inside the editor (an embedded code editor or an "open in external application" action) | A production code editor is a product of its own; the user's editor gets better tooling from the generated LuaLS stubs (`.onyx/Types/onyx.d.lua`, `.luarc.json`), and the GUI hot-reloads saved scripts (§9.3). The Content Browser copies a script's absolute path and the Console its `path:line`; the editor spawns no other program (§12.2). The user guide (WP 12.4) describes the workflow |
| Bit-identical simulation across machines, platforms or toolchains | Promised only within one environment: one platform, architecture, compiler major and math library, whatever the preset or configuration (§14); `libm` and compiler versions differ, so recorded expectations carry their environment (D94) and players of another toolchain are compared only by the release gate (D111) |

| Platform | Minimum | Compilers | Vulkan | Verified here |
|---|---|---|---|---|
| Linux x86-64 | Ubuntu 24.04 (glibc 2.39); x86-64-v2 | GCC 13+, Clang 17+ | System `libvulkan.so.1` | Yes (GCC 16.2, Clang 23.1, RADV, lavapipe) |
| Windows 10/11 x64 | 10 21H2 | MSVC 2022 17.8+ (19.38; command-line builds; IDE use needs a bundled CMake ≥ 3.28, D104) | `System32\vulkan-1.dll`, never shipped | CI only (§16.7, D117) |
| macOS universal (arm64 + x86_64) | 12.0 | Apple Clang 16+ (Xcode 16.0+; U7, D104) | Bundled MoltenVK 1.4.2 | CI only (§16.7, D117) |

- **C++20 subset.** GCC 13 and the libc++ of Apple Clang 16 (deployment target 12.0) lack parts of C++20. Banned:
  `std::format` (use the fmt bundled with spdlog), `std::jthread`/`stop_token`, `<stacktrace>`, chrono time zones,
  modules, coroutines, floating-point `std::to_chars`/`from_chars` (macOS 13.3+), parallel algorithms (`<execution>`),
  `std::source_location` in public APIs, and ordering JSON values with nlohmann's `<`, `<=`, `>`, `>=` or `<=>`, which
  `std::less`, `std::map`, `std::set` and `std::sort` use by default: the libc++ of Xcode 16.0–16.2 compares
  `std::pair`, `std::vector` and `std::map` through `<=>` but lacks `__cpp_lib_three_way_comparison` (P1614R2 arrives
  with libc++ 19 and Xcode 16.3), so nlohmann keeps its pre-C++20 operators, under which the built-in `<=>` of the
  implicit `value_t` conversion orders the elements of arrays and objects by type alone, and in every build it compares
  mixed number types through a lossy cast. `Utils::CompareJSON` (`Core/JSONOrder.h`, a public Core API since 3.amend-5)
  orders JSON values exactly, for every module and the test support. `==` and `!=` stay allowed: they compare values
  with every standard library, but mixed number types through the same lossy cast, so exact equality is
  `CompareJSON(a, b) == 0` (docs/Decisions.md, 2.amend-6, N-b; 3.amend-5, Q-u). CI jobs build with the minimum compilers
  that hosted runners offer (GCC 13 in `linux-gcc13`, Clang 17 in `linux-clang`, MSVC 14.38 in `windows-min`, Xcode
  16.0's Apple Clang 16 in `macos`, D104) and CMake 3.28 (§16.7); locally, lint rule F15 rejects CMake features newer
  than 3.28 (commands and their keywords, variables, properties, policies, generator expressions and the presets schema,
  per `Scripts/CMakeCompat.json`).
- **GPU floor.** Vulkan 1.3 with `timelineSemaphore`, `synchronization2`, `dynamicRendering` (RHI D2) and
  `shaderStorageImageExtendedFormats` (Rendering §1 #12); `D32_SFLOAT` as a sampled depth attachment;
  `R16G16B16A16_UNORM` with `SAMPLED_IMAGE` and `SAMPLED_IMAGE_FILTER_LINEAR` (D41). Optional features
  (`samplerAnisotropy`, `fillModeNonSolid`, `depthBiasClamp`, sample counts) are gated by `GraphicsCapabilities`.

## 2. Repository layout

```
AGENTS.md CLAUDE.md README.md CMakeLists.txt CMakePresets.json .mcp.json .clang-format .clang-tidy .clangd
.editorconfig .gitignore .gitattributes    # .gitattributes adds `/Vendor/** -text` (Assets V1), then `text eol=lf`
                                           # for the Onyx-owned /Vendor/{CMakeLists.txt,Vendor.json,Integration/**};
                                           # Examples/Trifall/ keeps the project's own .gitattributes, which governs
                                           # it (D114); .gitignore also ignores a personal /CLAUDE.local.md (§17.1)
.claude/settings.json            # shared, secret-free: enabledMcpjsonServers ["onyx"], allow "mcp__onyx__*"
.claude/skills/<name>/SKILL.md   # agent skills (§17.2); .claude/worktrees/ is gitignored
.githooks/ .github/workflows/    # pre-commit, commit-msg, post-commit (D47) and pre-push (D117), required in the
                                 # committing checkout; CI on standard GitHub-hosted runners (§16.7, D117)
cmake/                           # OnyxOptions, OnyxCompilerSettings, OnyxWarnings, OnyxShaders, OnyxResources,
                                 # OnyxTesting, OnyxPackaging, OnyxMoltenVK (D100), OnyxBuildId (build-time
                                 # script, D40), OnyxFailingTest (the command of a script test without Python),
                                 # Windows/Onyx.manifest (embedded in every executable)
docs/                            # CodeStyle, Architecture, Requirements (D93), Roadmap, Dependencies, Decisions,
                                 # Performance, Design/, Research/, Guides/, KnownIssues/ (one KI-<WP>-<n>.md
                                 # per issue, D67)
Games/                           # gitignored: game projects that agents create from this repository (§12.2)
Vendor/                          # Vendor.json, CMakeLists.txt, <Name>/ (pristine upstream + LICENSE + VERSION.txt),
                                 # Integration/ (Onyx-owned glue: Stb*Impl.c, CgltfImpl.c, MiniaudioImpl.c,
                                 # DoctestImpl.cpp, ImGuiConfig.h, OnyxLuaUser.h, SanitizerDefaults.cpp (D98))
Onyx/                            # engine: Source/oxpch.{h,cpp}, Source/Onyx/<Module>/ (+ <Module>/Internal/, D28),
                                 # Shaders/{Include,<Area>}/, Shaders/Test/ (test-only shader root OnyxTest)
OnyxShaderTools/ OnyxTools/      # Source/OnyxShaderTools/ (glslang wrapper); Source/OnyxTools/{Import,Cook,Pak,Export}/
OnyxEditor/                      # Source/Main.cpp, Source/OnyxEditor/<Area>/, Shaders/{ImGui,Overlays}/, Resources/ProjectTemplate/
OnyxPlayer/                      # Source/Main.cpp, Source/OnyxPlayer/, Platform/MacOS/Info.plist.in (export bundles, D84)
Tools/                           # OnyxShaderCompiler/, OnyxCooker/ (host build tools)
Tests/                           # Support/, Unit/<Module>/, Unit/Tools/, Editor/, GPU/<Area>/, Golden/<Suite>/
                                 # (+ Images/<Suite>/), Scenarios/, FeatureTest/ (an Onyx project + FeatureMatrix.json,
                                 # D93), System/, Data/,
                                 # Lint/, Vendor/, Coverage/, Packaging/, Perf/<Module>/, Fuzz/, Robustness/, Soak/,
                                 # Sanitizers/ (D98), Tools/ (test-only stand-in executables, §16.1),
                                 # AgentRuns/<Run>/ (prompt, inputs, every attempt's transcript and report, D49, D69)
Examples/Trifall/                # the passing Trifall run's trackable project files, copied verbatim (D72, D96);
                                 # not created while no agent run executes (D118)
Scripts/                         # stdlib-only Python >= 3.12 (§3.5); builds never need Python; OnyxJSON.py = shared
                                 # canonical JSON writer (§8.2) for every document a script writes; OnyxGit.py = the
                                 # git helpers of the commit gate (§17.3); Containers/ (D45); Acronyms.json (D87);
                                 # Ci/Jobs.json (the staged CI steps, D108)
```

- Every third-party file lives under `Vendor/` (including HDRIs, font license texts, glTF test samples and the audio
  test fixtures), each as a `Vendor.json` entry with its license. `Vendor/<Name>/` is never edited by hand;
  `Vendor/Integration/` is Onyx-owned glue (formatted by clang-format, exempt from naming checks because it defines
  third-party macros).
- Sources, test files and shaders are discovered with `file(GLOB_RECURSE … CONFIGURE_DEPENDS)`; extra CTest
  registrations live in `Tests/<Dir>/Tests.cmake` files included by glob. Parallel work packages therefore never edit a
  shared list. Executables and `Resources/` go to `build/<preset>/bin/`.
- **Platform sources** (D88). A file compiled on some operating systems only lives in a `<OS>/` directory
  (`Platform/Linux/`, `Platform/Windows/`, `Platform/MacOS/`, `Platform/Posix/` for Linux and macOS) or carries the
  suffix `<Name><OS>.cpp` (`VulkanLoaderMacOS.cpp`). `cmake/OnyxCompilerSettings.cmake`'s
  `ox_filter_platform_sources(<list>)` is the only place that selects them; every target applies it to its glob, so no
  source wraps its whole content in a platform `#if`. Lint rule F16 (`CheckFiles.py`) fails on a file or directory
  whose name contains an OS word as a whole PascalCase word (`Windows`, `Win32`, `Win`, `MacOS`, `Darwin`, `Apple`,
  `Posix`, `Unix`, `Linux`, followed by an upper-case letter, a digit, `.` or the end, so `Window.h` and
  `WindowEvents.h` pass) outside this convention, and on an `<OS>` that is not one of the four.

## 3. Build

### 3.1 Targets

| Target | Kind | Links / notes |
|---|---|---|
| `OnyxWarnings` | INTERFACE | Assets §5.3 flag set + `COMPILE_WARNING_AS_ERROR`; Onyx targets only, never vendor targets |
| `Onyx` | STATIC | PUBLIC glm, nlohmann_json, spdlog, EnTT, nvrhi; PRIVATE glfw, nvrhi_vk, Vulkan::Headers, Jolt, OnyxLua, OnyxSol2, OnyxMiniaudio, OnyxStbRuntime (stb_image_write + stb_truetype). PCH `oxpch.h` (no vulkan.hpp). `nvrhi_vk` itself links PUBLIC `nvrhi` (added in `Vendor/CMakeLists.txt`, D83), so the order of these lists never matters |
| `OnyxShaderTools` / `OnyxShaderCompiler` | STATIC / host exe | glslang; build tool only (Assets §1.2); no Onyx dependency, so shaders compile in parallel with the engine |
| `OnyxTools` | STATIC | Onyx, OnyxCgltf, OnyxStbImage, OnyxMikkTSpace, OnyxStbRuntime (font validation at import): importers, cookers, pak writer, exporter |
| `OnyxCooker` | host exe | OnyxTools: cooks engine resources at build time; also a developer CLI |
| `OnyxShaders`, `OnyxEditorShaders`, `OnyxTestShaders`, `OnyxResources` | custom | SPIR-V of the `Onyx`, `OnyxEditor` (`OX_BUILD_EDITOR`) and `OnyxTest` (`OX_BUILD_TESTS`) shader roots, cooked engine environments and fonts into `<bin>/Resources/`; license texts are `cmake/OnyxPackaging.cmake`'s alone (`Resources/Licenses/`, Design/Export.md §6.3) |
| `OnyxEditorLib` / `OnyxEditor` | STATIC / exe | Onyx, OnyxTools, OnyxImGui (ImGui + ImGuizmo + imgui_impl_glfw), asio (D27). Console subsystem (Auto §5); a plain executable on every OS, also macOS (no `.app` in v1). Not built with `OX_DIST` |
| `OnyxPlayer` | exe | Onyx only. `WIN32_EXECUTABLE` on Windows; a plain executable on Linux and macOS, with `libMoltenVK.dylib` beside it on macOS; exports and `Package.py` assemble the `.app` from these parts (D84) |
| `OnyxTestSupport` | STATIC | GPU fixture, image compare, temp projects, process spawning, coverage dumps |
| `OnyxUnitTests`, `OnyxEditorTests`, `OnyxGPUTests`, `OnyxGoldenTests`, `OnyxSystemTests` | exe | doctest; one CTest label family each (§16.1) |

**Placeholders** (D109). The target helpers glob each target's sources; while a library's or executable's glob finds
none (Phase 2 defines every target above except the custom ones, which arrive with `OnyxShaders.cmake` in 5.0 and
`OnyxResources.cmake` in 3.0), the helper compiles a generated `<build>/Generated/Placeholders/<Target>.cpp`: an empty
translation unit for a library, and for an executable a `main` that prints "<Target> is not built yet" and exits 3.
A test executable is created only once its glob finds a test source, so nothing links test support before Core exists.
The helpers of `cmake/OnyxCompilerSettings.cmake` create every Onyx target: `ox_add_library(<Target> STATIC|OBJECT
[sources] [INCLUDE_ROOT <dir>] [PRECOMPILED_HEADER])` (the include root PUBLIC), `ox_add_executable(<Target> [HOST_TOOL]
[WIN32] [sources] [INCLUDE_ROOT <dir>] [PRECOMPILED_HEADER])`, where `[sources]` is any of `SOURCE_DIRS` (globbed
recursively), `SOURCE_GLOBS`, `SOURCES` and `EXCLUDE`, filtered by `ox_filter_platform_sources(<list>)` (D88), and
`ox_add_build_info(<Target>)` (the generated `BuildInfo.inc`, D40); the test helpers are `cmake/OnyxTesting.cmake`'s
(Design/Testing.md §2.2). Every Onyx executable is set up by one helper, `ox_configure_executable(<target> [HOST_TOOL])`
(`cmake/OnyxCompilerSettings.cmake`, WP 2.0; `ox_add_test_executable` calls it): it embeds `cmake/Windows/Onyx.manifest`
on Windows (UTF-8 active code page, `longPathAware`, Windows 10/11), links an 8 MiB main-thread stack, because Lua
recursion plus nested script callbacks can exceed Windows' 1 MiB default (`/STACK:8388608` with MSVC and
`LINKER:-stack_size,0x800000` on macOS, where it makes the default explicit; nothing on Linux, whose main-thread stack
is the process's `RLIMIT_STACK`, 8 MiB by default, which no ELF linker option sets), links
`Vendor/Integration/SanitizerDefaults.cpp` in sanitizer presets (D98; `HOST_TOOL` for `OnyxShaderCompiler` and
`OnyxCooker`) and, from WP 5.0's amendment, calls `ox_copy_moltenvk` on macOS (D100). `longPathAware` takes effect
only where the machine-wide `LongPathsEnabled` value is 1 (off by default), so Platform's Windows file system also
converts absolute paths to the `\\?\` extended-length form (Design/Core.md §6).

### 3.2 Options and definitions

| Option | Default | Meaning |
|---|---|---|
| `OX_DIST` | OFF | Shipping build: no asserts, editor, tests, profiling or NVRHI validation; LTO on |
| `OX_BUILD_EDITOR`, `OX_BUILD_TESTS`, `OX_ENABLE_PROFILING` | `NOT OX_DIST` | Toggle each part; `OX_BUILD_TESTS` requires `OX_BUILD_EDITOR` (`OnyxTestSupport` links `OnyxEditorLib`) |
| `OX_SANITIZE` | "" | `Address;Undefined` or `Thread`; vendor code is instrumented too: the `-fsanitize=` flags and the preset-wide `-fsanitize-ignorelist=Tests/Sanitizers/Ignorelist.txt` are global compile and link flags set before `add_subdirectory(Vendor)` (§3.3), so vendor libraries see the ignorelist too; every executable links compiled-in default options and the ASan, LSan and TSan suppression lists (D98), so build-time tool runs and test discovery behave like CTest runs; a suppression or ignorelist entry names only third-party code, sits under its sanitizer's section (`[address]`, `[undefined]`, `[thread]`) and cites a known-issue file (D67); Jolt then gets `JPH_DISABLE_TEMP_ALLOCATOR JPH_DISABLE_CUSTOM_ALLOCATOR`, and `PhysicsEngine` honours the first by using `TempAllocatorMalloc` (Dependencies §5) |
| `OX_BUILD_ID` | "" | Overrides the computed build ID (D40); `Scripts/Package.py` passes the host's ID into its container build |
| `OX_USE_CCACHE` | OFF | ON (developer opt-in) finds ccache (configure fails without it; sccache is not supported, because no configure check here can prove which cache and configuration its background server uses) and launches it through `cmake -E env` with absolute paths inside the repository, since Ninja runs the launcher in `build/<preset>/`: `CCACHE_DIR=${CMAKE_SOURCE_DIR}/.cache/ccache`, `CCACHE_TEMPDIR=${CMAKE_SOURCE_DIR}/.cache/ccache/tmp` (ccache's `temporary_dir`, else `$XDG_RUNTIME_DIR/ccache-tmp`) and `CCACHE_CONFIGPATH=${CMAKE_SOURCE_DIR}/Scripts/Ccache.conf` (the PCH sloppiness of Assets §5.4), with `--unset=` for `CCACHE_REMOTE_STORAGE`, `CCACHE_SECONDARY_STORAGE`, `CCACHE_LOGFILE`, `CCACHE_STATSLOG` and `CCACHE_DEBUGDIR`, plus `-Xclang -fno-pch-timestamp` with Clang, which CMake does not add (Assets §5.4); configure fails when one of those five variables is set or `Ccache.conf` names a location, and checks that `ccache -k cache_dir` and `-k temporary_dir` print those directories and `ccache -k sloppiness` the value `Ccache.conf` sets, so the user's own cache and configuration are never read and ccache writes nothing outside the repository (D110) |
| `OX_USE_LLD`, `OX_GLFW_WAYLAND` | AUTO | Detected at configure time, so lld or Wayland dev packages installed later just work (Assets §5.4, RHI §6); Wayland is ON in release CI and serves only sessions without `DISPLAY` (D80). `OX_USE_LLD=AUTO` enables lld for Clang only: GCC presets keep GNU ld, which links GCC's slim LTO objects (lld cannot) and reports static-library order bugs the way the release container does; configure refuses `OX_USE_LLD=ON` with GCC when IPO is on (D83) |
| `OX_BUILD_FUZZERS` | OFF | libFuzzer targets (Clang only) |

- **Definitions:** `OX_DEBUG|OX_RELEASE|OX_DIST`, `OX_PLATFORM_{WINDOWS,LINUX,MACOS}`, `OX_ENABLE_ASSERTS` (not Dist),
  `OX_ENABLE_PROFILING`; Windows-global `NOMINMAX WIN32_LEAN_AND_MEAN`; PUBLIC `GLM_FORCE_DEPTH_ZERO_TO_ONE
  GLM_ENABLE_EXPERIMENTAL` (glm) and `JSON_USE_IMPLICIT_CONVERSIONS=0` (json); `VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1
  VK_NO_PROTOTYPES` as PRIVATE definitions of `Onyx`, `OnyxUnitTests`, `OnyxGPUTests` and `OnyxVendorSmoke`, so every TU
  that includes Vulkan headers (RHI, Platform's GLFW window TU, the unit tests of both modules, GPU tests, the vendor
  smoke source) agrees; they are inert elsewhere (RHI §1.3). Per-dependency options: `docs/Dependencies.md` §5.
- **Environment variables** use `ONYX_` (`ONYX_GPU`, `ONYX_EDITOR`, `ONYX_VULKAN_LIBRARY`, `ONYX_SETTINGS_DIR`,
  `ONYX_UPDATE_GOLDENS`, `ONYX_VALIDATION_ABORT`, `ONYX_WINDOW_PLATFORM` (`Auto`, `X11`, `Wayland`, `Win32`, `Cocoa` or
  `Null`, replacing `WindowSpecification::Platform = Auto`, so tests run windowed players on GLFW Null; Design/Core.md
  §3.4)); CMake options and macros use `OX_`. **Version:** `OX_VERSION`, the project version
  (`project(Onyx VERSION 0.1.0)` in the root `CMakeLists.txt`), plus a build ID (D40: `cmake/OnyxBuildId.cmake` runs at
  every build and rewrites `<build>/Generated/BuildInfo.inc` only when the ID changes; `OX_BUILD_ID` overrides), exposed
  by Core's `GetBuildInfo()`, printed by `--version` and recorded in reports and manifests.
- **Configure checks** (`cmake/OnyxOptions.cmake`, `cmake/OnyxCompilerSettings.cmake`) refuse, each with a message that
  names the fix, what the design does not build: a multi-configuration generator (§3.4); a `CMAKE_BUILD_TYPE` other
  than Debug, Release or RelWithDebInfo, and `OX_DIST` without Release (D21); `OX_DIST` with `OX_BUILD_EDITOR`,
  `OX_BUILD_TESTS` or `OX_ENABLE_PROFILING` ON; an `OX_SANITIZE` other than "", `Address;Undefined` or `Thread`, a
  sanitizer with another compiler than Clang or Apple Clang (D98's ignorelist is a Clang option; GCC, MSVC and clang-cl
  are refused) and a sanitizer with `OX_DIST`; `OX_BUILD_FUZZERS` without Clang (not Apple Clang or clang-cl) and
  `OX_SANITIZE=Address;Undefined`; an `OX_BUILD_ID` outside D40's grammar (12 lowercase hex digits, optionally
  `-dirty`, or `unknown`); an `OX_USE_LLD` or `OX_GLFW_WAYLAND` other than `AUTO`, `ON` or `OFF`, and `OX_USE_LLD=ON`
  with MSVC or without a working lld; and, with `OX_DIST`, a toolchain without IPO support or, for GCC and LLVM Clang
  (MSVC, clang-cl and Apple Clang excepted), one whose LTO archiver and ranlib CMake does not find (`gcc-ar` and
  `gcc-ranlib`, `llvm-ar` and `llvm-ranlib`; Assets §5.4, Dependencies §8).

### 3.3 Global settings (set before `add_subdirectory(Vendor)`, Assets §5.1)
CMake ≥ 3.28; C++20 without extensions; `CMAKE_CXX_SCAN_FOR_MODULES OFF`; `CMP0077 NEW`; `/MT[d]` + `/Z7`;
`-ffp-contract=off` or `/fp:precise` engine-wide, never fast-math (Sim §5.3); `/utf-8 /permissive- /Zc:__cplusplus
/Zc:preprocessor /EHsc /bigobj` on MSVC (`/bigobj` for sol2 usertype-heavy binding files, error C1128); in sanitizer
presets the `-fsanitize=` flags with the ignorelist (§3.2, D98); with `OX_USE_CCACHE` the compiler launcher.

### 3.4 Presets (`CMakePresets.json` v8, `binaryDir build/${presetName}`, compile commands exported)
`linux-{gcc,clang}-{debug,release,relwithdebinfo,dist}`, `linux-clang-{asan,tsan,fuzz}` (asan = RelWithDebInfo + ASan +
UBSan), `windows-msvc-{debug,release,relwithdebinfo,dist}`, `macos-{debug,release,dist}` (universal, target 12.0),
mirrored build/test presets (the test presets carry no label filter, because ctest ANDs `-L` options and `RunTests.py`
passes its own, and fail when no test is found: `noTestsAction` `error`), workflows `ci-linux-{gcc,clang,asan}`
(configure, build and a test preset of their own: `unit lint vendor`, and for `ci-linux-asan` the phase gate's ASan
labels `unit editor gpu scenario feature`, §16.6; those test presets use `noTestsAction` `ignore`, so a label without
tests passes the bootstrap workflows of D74, while the empty-label rule stays `RunTests.py`'s, D106). The base preset
sets `TMPDIR` to `${sourceDir}/build`, which the build and test presets inherit (an existing directory under every
preset name; GCC and Python ignore a `TMPDIR` that does not exist), so no compiler or test temporary file reaches `/tmp`
(D110). Every preset uses Ninja (single-configuration), so `<bin>/Resources/` sits next to every executable; Visual
Studio 2022 opens the `windows-msvc-*` presets directly when its bundled CMake is ≥ 3.28 (17.8 bundles 3.27, so with
17.8 a standalone CMake ≥ 3.28 is set as `cmakeExecutable` in the uncommitted `CMakeUserPresets.json`; D104), and a
multi-configuration generator is not supported (its per-configuration `bin/<Config>/` would separate executables from
`Resources/`). Default developer preset: `linux-clang-debug` (fastest, Assets §1.1). Asserts stay on in Debug, Release
and RelWithDebInfo. `CMakeUserPresets.json` is never committed.

### 3.5 Vendoring and scripts
`Vendor/Vendor.json` pins, per source, the URL (or a member of another entry's pinned archive), its SHA-256 and the
keep/exclude globs, and per dependency the tree SHA-256 and the license (D115); `Scripts/Vendor.py sync|verify|update`
maintains it (details and the full pin list: `docs/Dependencies.md`). `Vendor/CMakeLists.txt` holds every option
override and adds each dependency `SYSTEM EXCLUDE_FROM_ALL` with warnings silenced; every Onyx-written vendor target
that compiles (WP 2.0's `OnyxStbRuntime`, `OnyxStbImage`, `OnyxSanitizerDefaults` and `OnyxSanitizerDefaultsHostTool`;
WP 2.1's `OnyxMiniaudio`, `OnyxLua`, `OnyxImGui`, `OnyxCgltf` and `OnyxMikkTSpace`) is `EXCLUDE_FROM_ALL` too, so only
what an Onyx target links is built. A lint test fails if `FetchContent`, `ExternalProject` or `file(DOWNLOAD)` is
reachable at configure time. Scripts: `Vendor.py`, `RunTests.py`, `Format.py`, `Tidy.py`, `CheckLayering.py`,
`CheckFiles.py`, `CheckCoverage.py`, `CheckAgentDocs.py` (D48), `PreCommit.py` (hooks and review records, D47),
`NewWorkPackage.py`, `PromoteFixtures.py` (generated test fixtures, Testing.md §3), `Package.py`, `CheckGlibc.py`,
`AgentRun.py` (D49), and the shared module `OnyxJSON.py` (canonical JSON, §8.2); tool pins (the minimum Claude Code
version of D68 included), container pins and accepted `NotVerified` items (D46, D118) in `Scripts/ToolVersions.json`;
the acronym list in `Scripts/Acronyms.json` (D87). `Vendor.json` is written in the canonical layout like every other
document.

## 4. Modules and layering

| Module (`Onyx/Source/Onyx/…`) | Responsibility | May include (besides Core) | Third-party (in `.cpp` unless noted) |
|---|---|---|---|
| `Core` | Base macros, asserts, link-time platform hooks (D29), logging + log ring, `Result`/`Error`, `UUID` and `AssetHandle` (D32), hashing (FNV-1a 64, CRC-32, SHA-256), `Random`, JSON helpers + `JSONWriter`, document migrations (D37), `TypeInfo` reflection + JSON Schema, events, key and mouse codes, render vocabulary enums (D30), exact sRGB conversion, timestep, profiler, `Buffer`, `Image` (+ PNG encode), `DebugDrawList`, `CoverageDump`, build info | — | spdlog, nlohmann_json, glm (headers), stb_image_write |
| `Platform` | All OS-specific code: file system (atomic writes, path rules), VFS + pak reader, executable and user directories, CSPRNG, dynamic libraries, process spawning and liveness, console and termination signals, native error dialog, `Window` (GLFW), `InputState`, the GLFW key mapping, DPI; defines Core's platform hooks | — | GLFW; Vulkan-Headers (`vulkan.h` with `VK_NO_PROTOTYPES`, types only, in the GLFW window TU, which GLFW needs to declare its Vulkan functions) |
| `RHI` | Vulkan loader, `GraphicsDevice`, `Swapchain`, `ShaderLibrary`, `PipelineCache`, readback, GPU timers, validation sink, binding conventions | Platform | NVRHI (also in public headers), Vulkan-Headers |
| `Asset` | Handles, `.meta`, registry, reference resolution, `AssetManager`, CPU asset types, cooked-format readers, cook keys, data sources (project directory, pak), built-in assets | Platform | — |
| `Scene` | `Scene`, `Entity`, components (pure data), component registry, hierarchy, transforms, active state, serializer + migration steps, prefab library and instantiation, model instantiation | Platform, Asset | EnTT (also in `Scene/EnTT.h`) |
| `Renderer` | `SceneRenderer`, `RenderScene`, GPU asset cache, passes, IBL, shadows, GTAO, post, SDF text, screen UI, `DebugRenderer`, overlay hook | Platform, RHI, Asset | stb_truetype |
| `Physics` | Jolt process init, `PhysicsWorld` (bodies, shapes, sync primitives, contacts, queries), layers | Asset | Jolt |
| `Audio` | `AudioEngine` (process-wide), `AudioWorld` (voices, listener, one-shots, audio clock), VFS bridge, offline mode, `ProbeAudioClip` (import validation) | Platform, Asset | miniaudio |
| `Script` | `ScriptEngine`, `ScriptRuntime` (one Lua state per runtime scene), sandbox, `ScriptAPIBuilder`/registry (in `Script/Internal/`), bindings, `ScriptHost` interfaces, API export, Test API | Platform, Asset, Scene | Lua, sol2 |
| `Runtime` | `Application` (main loop), `SceneRuntime`, `FixedStepper`, `Session`, state hash, `Systems/` bridges (physics, audio, scripts), `RenderSceneBuilder`, `ProjectSettings`, `GameBootstrap` | all modules | — |

Above the engine: `OnyxTools` may include any `Onyx` header; `OnyxEditorLib` includes Onyx, OnyxTools and ImGui;
`OnyxPlayer` includes only `Onyx` (Runtime and below).
- **Enforcement.** `Scripts/CheckLayering.py` (label `lint`, rules as data in `Scripts/LayeringRules.json`) fails on: an
  include edge not in the table; an `Onyx/` include of editor or tools code; `<entt/…>` outside `Scene/EnTT.h` and
  `<sol/…>` outside `Script/Internal/ScriptSol.h` (D99), the vendor smoke source `Tests/Vendor/VendorSmoke.cpp` excepted
  (it includes every vendored public header); an `#if`
  on a platform macro outside `Platform/`, `RHI/VulkanLoader*`, the editor's `Automation/Transport/` and `Tests/`
  (tests check OS behaviour with OS APIs, D88); the identifiers `near` and `far`, which `<minwindef.h>` defines as empty
  macros in every TU that includes `<windows.h>`, also through `vulkan.h`; a third-party
  include in a public engine header (any `Onyx/Source/Onyx/` header outside `<Module>/Internal/`) other than glm,
  nlohmann (`Core/JSON.h`), spdlog/fmt (`Core/Log.h`), EnTT (Scene) and NVRHI (RHI, Renderer), or in an
  `OnyxEditor/Source/` or `OnyxTools/Source/` header other than those plus ImGui and ImGuizmo (editor only: the GUI and
  its renderer glue never reach the player); an `Internal/` header included from outside its
  module (its unit tests excepted, D28); NVRHI calls that can throw outside `O/RHI/` (D34); sol2 binding calls outside
  `Script/Internal/ScriptAPIBuilder`; an identifier equal to a Win32 A/W function-like macro (`GetEnvironmentVariable`,
  `CreateDirectory`, `LoadImage`, `DrawText`, `GetObject`, `MessageBox`, … the list is data, D62); `std::filesystem`
  outside `Platform/FileSystem*`, `OnyxShaderTools/` and `Tools/OnyxShaderCompiler/` (those two have no Onyx
  dependency, §3.1). Vulkan, GLFW, Jolt, Lua, sol2, miniaudio, glslang, cgltf and stb types never
  appear in public headers, which state their contract (CodeStyle §5).
- **Link-time hooks.** Core declares `Core/PlatformHooks.h` (debugger detection and break, UTF-8 append-file open,
  which also performs the log's 16 MiB rollover);
  `Platform/<OS>/PlatformHooks*.cpp` defines it (D29). It is a link edge, not an include edge, so the table holds.
- **Calls up the graph use interfaces.** `Script` defines `ScriptHost` (structural changes with flush semantics, scene
  switch, quit, time, session store, RNG, input, physics, audio, debug draw and camera services; Design/Scripting.md
  §11.1), implemented by `SceneRuntime`. Scene declares `ScriptFieldTypeResolver`, which Script supplies so prefab
  instantiation can remap entity references in script fields. Editor overlays plug into the renderer through
  `IOverlayPass`.

## 5. Main loop and frame order

```
Application::Run()   // OnyxEditor and OnyxPlayer derive from Application; no LayerStack
  loop:
    frameDelta = deterministic ? FixedTimestep : clock delta clamped to 0.25 s
    window.PollEvents()            (windowed)   // events → InputState + OnEvent()
    gui.DrainCommands()            (GUI editor) // commands the GUI submitted while it built the previous ImGui frame
    automation.Pump(4 ms)          (editor)     // agent commands (headless: unbounded)
    OnUpdate(frameDelta)                        // editor upkeep, or SceneRuntime::Update while playing
    OnRender()                                  // device.BeginFrame() → RenderSceneBuilder → SceneRenderer →
                                                // (editor) ImGui → present → device.EndFrame()
    input.EndFrame(); profiler.EndFrame()
```
Commands run only at the frame boundary: the GUI queue first (the human keeps priority), then automation; never while
ImGui builds a frame. `GraphicsDevice::BeginFrame()` waits for the frame slot and `EndFrame()` sets its event query and
makes the frame's only `runGarbageCollection()` call (Design/RHI.md §4.1); an idle headless iteration calls neither.
The headless editor has no window and blocks in `AutomationServer::WaitForWork()`; it renders only when a command asks
(screenshot, pick). `play.step` runs N frames synchronously with `frameDelta = FixedTimestep`.

**`SceneRuntime::Update` — the single definition of runtime order** (Sim §5):

| # | Step | Rules |
|---|---|---|
| 1 | Input | `DebugDrawList::Advance(previous frame's scaled delta)` expires debug draws (D57); `Log::SetFrame(F)` (D51); Runtime's `InputPlayback` applies the injected events due at F to `InputState` (D86), after the OS events of `PollEvents`; edges valid all frame |
| 2 | `OnUpdate(dt)` | Scripts in creation order (start: scene order; then spawn order), then `Test` cases in registration order → flush |
| 3 | Transforms | `UpdateWorldTransforms()`, depth-first in scene order |
| 4 | Fixed loop × N | N = `FixedStepper::Advance(dt × TimeScale)`; per step: `OnFixedUpdate` → flush → physics pre-sync (refresh world transforms edited since the last refresh; re-derive owners of changed entities; create new bodies in creation order and apply their pending script calls; then per body in creation order: changed `RigidBody` fields, shape rebuild, pose: kinematic `MoveKinematic`, moved statics, teleports of user-moved dynamics) → `PhysicsSystem::Update` → post-sync parents first (+ world transforms of affected subtrees) → sorted contact dispatch → flush |
| 5 | `OnLateUpdate(dt)` | Creation order → flush |
| 6 | Transforms | World transforms + presentation poses of dynamic bodies (`PhysicsSystem::CollectPresentationPoses(alpha)`, interpolated, never written to the ECS, Sim §5.1) |
| 7 | Audio | Listener and emitters from presentation poses; queued plays, stops and one-shots in call order; the Onyx audio clock advances by the unscaled frame delta (D36); end flags report audible completion only; Offline mode renders the matching PCM |
| 8 | Switch | A pending `Application.Quit` takes effect, else a pending `Scene.Load` (§10.5); then the frame index becomes F + 1 and `Log::SetFrame(F + 1)` (D51) |

- **Flush points** apply deferred structural changes in request order: `Destroy` (per subtree in phases: every
  `OnDestroy`, children first; then `End` contact events to partners outside the subtree while it is still valid; then
  body and voice removal and entity destruction, children first; no callback reaches an instance after its
  `OnDestroy`), `RemoveComponent`, `SetActive`, `ReplaceComponent` (a `Script.Script` write: removal hooks and
  `OnDestroy`, then the component is re-added with its new data and the new instance gets `OnCreate`). All four share
  Scene's one FIFO (Design/Scene.md §5.3). `CreateEntity`, `AddComponent`, `Instantiate` and `SetParent` take
  effect at once; a spawned script gets `OnCreate` before the spawning call returns and its first `OnUpdate` next frame.
  Callback nesting (spawning from `OnCreate`) is capped at 16.
- **Frame indices** (D51): frame F is the `Update` during which `Time.GetFrameCount()` returns F (0-based); results,
  checkpoints and reports count completed frames, so "after N frames" is the state at the end of frame N − 1.
- **Time.** Fixed step 1/60 s, at most 8 steps per frame (a larger backlog is dropped and reported), project-adjustable.
  `Time.SetTimeScale` scales the delta fed to the stepper and to `OnUpdate`/`OnLateUpdate` from the next frame; audio
  always advances by the unscaled delta. Deterministic mode never reads the wall clock, so the script time budget is
  armed only on wall-clock frames (§11.1).

## 6. Threading

| Thread | Owns or does | Rule |
|---|---|---|
| Main | ECS, Lua, ImGui, GLFW, NVRHI recording and submission, every Jolt API call, `ma_sound` init/uninit, asset import and loading, command execution | The single writer of engine state |
| Jolt workers (cores − 1) | Jobs inside `PhysicsSystem::Update` only | Contact callbacks only append to a mutex-guarded buffer (Sim D6) |
| miniaudio device + resource-manager threads | Mixing; stream decoding, which reads clips through the VFS (Device and Null modes only) | Main thread uses atomic `ma_sound_set_*`; end callbacks set atomics; headless processes use Offline mode (`noDevice` + `NO_THREADING`, pumped in step 7); the GUI editor keeps its device engine while stepping (D36) |
| Automation I/O (stdin reader, stdio writer, TCP I/O thread) | Framing, parsing, write queues and 1 s progress heartbeats; answers `rpc.hello` (its `SceneRevision` from the published mirror below), `rpc.cancel`, MCP discovery and `tools/list` from the frozen registry | `AutomationServer::Submit` into a mutex + condvar FIFO drained by `Pump()` |

There is no engine job system. Thread-safe types say so in their header and use `std::scoped_lock`: the loggers and
the log ring, the validation sink, `AutomationServer::Submit`/`Cancel`/`Connect`/`Disconnect`, transport `Send`/`Close`,
the published `SceneRevision` mirror (a `std::atomic<uint64_t>` that `CommandExecutor` stores after every command),
the contact buffer, `Window::PostEmptyEvent`, `SecureRandom`, the `FileSystem` functions, `File::ReadAt`, `PakFile` and
`VirtualFileSystem` reads (miniaudio's job thread streams clips through the VFS; mounts change on the main thread while
no reader is active), and immutable-after-construction objects (`TypeInfo`, the frozen `CommandRegistry`,
`PhysicsLayers`). Imports run synchronously on the main thread; the GUI shows a progress overlay first (an import
worker is a v1.x option behind the same importer interface, because importers are pure functions).

## 7. Ownership and error handling

- **Ownership** follows CodeStyle §4: `Scope`/`Ref` own; raw pointers and references never own. NVRHI handles rely on
  deferred destruction with one `runGarbageCollection()` per frame (RHI §3.4). `Entity` is non-owning; anything that
  outlives a frame (scripts, RPC, undo, selection) stores the `UUID`; script and RPC handles carry `{entt::entity,
  UUID}` and are valid only if both match (Sim D8).
- **Programmer errors** assert (compiled out only in Dist). **Bad data or environment** (files, scripts, RPC input,
  missing GPU, device limits) returns `Result<T>` plus one log line naming the file, field or JSON Pointer, and never
  aborts; broken assets render as built-in fallbacks; a faulted script instance is isolated (§11.4). Validation
  failures carry the caller's code (D33): `InvalidArgument` for command params and Lua arguments, `ParseError` for file
  content.
- **Logging** is synchronous spdlog: loggers `Onyx` (`OX_CORE_*`), `App` (`OX_*`), `Script`; sinks stderr (stdout is
  reserved for protocols), one log file, and a 10,000-entry ring `{Seq, TimeMs, Frame, Level, Logger, Message,
  Context}` that feeds `log.read` and the console; identical script errors are rate-limited by count, never by time.
  **Log file** (D38): `<project>/.onyx/Logs/<ExeStem>.log` for the editor (once a project is open) and for players
  running a project directory; `<OS config dir>/<GameName>/Logs/<ExeStem>.log` for interactive pak runs; none for
  headless players (stderr and the report); `--log-file` overrides. **UUIDs:** 64-bit, 0 = null; edit-time values come
  from xoshiro256** seeded by the OS CSPRNG, runtime values from the seeded session generator.
- **Exceptions** exist only at third-party boundaries and are caught there: sol2/Lua; vulkan.hpp and NVRHI (device
  creation → `GPUError`; afterwards the wrapped calls of D34 → device loss); `std::filesystem` in `Platform`. JSON
  parsing is non-throwing after a depth and duplicate-key pre-scan (Auto §8); callbacks from Jolt and miniaudio threads
  are `noexcept`. **Device loss** is fatal in v1: the editor writes `.onyx/Recovery/<scene project
  path>.recovery.oxscene` for each dirty scene (outside `Assets/`, so the registry never scans it) and exits with code
  3.

```cpp
namespace Onyx {

	// Wire codes in §12.2. InvalidArgument = 1, NotFound, WrongMode, Conflict, Busy, ScriptError, IOError, Cancelled,
	// Unsupported, Unauthorized, PathOutsideProject, ParseError, VersionTooNew, GPUError, Internal.
	enum class ErrorCode : uint16_t;

	// Every member has a default member initializer, so callers may omit any (CodeStyle §4)
	struct Error
	{
		ErrorCode Code = ErrorCode::Internal;
		std::string Message = {}; // One sentence naming the offending file, field or entity
		std::string Pointer = {}; // Optional RFC 6901 JSON Pointer into the input that caused it
		std::string Hint = {};    // Optional: how to fix it
	};

	// Value-or-error (std::variant<T, Error>) for failures caused by data or environment, never for programmer errors.
	// IsOk(), GetValue() and GetError() assert the matching state. Result<void> is a specialization.
	template<typename T>
	class [[nodiscard]] Result;

}
```
`OX_TRY(expression)` propagates an error and is the only control-flow macro.

## 8. Files, paths and JSON

### 8.1 Paths and the virtual file system
- **Project paths** are UTF-8, `/`-separated, relative and normalized (`Assets/Scripts/Player.lua`). One function,
  `ValidateProjectPath()`, rejects `..`, absolute paths, `\`, empty segments and case-insensitive collisions, of a
  path's directories too. Platform calls the OS directly and never builds a `std::filesystem::path` (Design/Core.md
  §3.1). Never `setlocale` (Assets A1).
- **Writes are atomic:** temp file in the same directory, flush, rename; on Windows a write-through rename by handle
  with POSIX semantics (`SetFileInformationByHandle(FileRenameInfoEx)`), so a reader that holds the old file keeps
  reading it, as on POSIX, and `MoveFileExW(REPLACE_EXISTING | WRITE_THROUGH)` on volumes without POSIX semantics
  (Design/Core.md §3.1). Onyx writes LF line endings.
- **VFS mounts:** `Assets/` (project directory or pak), `Builtin/` (generated assets and engine resources), `Engine/`
  (`<exeDir>/Resources`, which exists beside every dev and runtime executable on every OS because no dev executable is
  a bundle (D84), or the pak's `Engine/`: SPIR-V of the `Onyx` shader root, cooked engine environments, fonts;
  license texts ship as `LICENSES/` beside the game, never through the VFS). Reads return `Result<Buffer>` and are
  thread-safe (§6).
- **OS directories.** The executable path is looked up explicitly, never from the CWD (Assets §6.1). `<OS config dir>`
  is `$XDG_CONFIG_HOME` (else `~/.config`), `%APPDATA%` or `~/Library/Application Support`; tests set
  `ONYX_SETTINGS_DIR`, which replaces it. The editor and tools use `<OS config dir>/Onyx/`; OnyxPlayer uses
  `<OS config dir>/<GameName>/` (`Settings.json`; `Logs/` for pak runs), `<GameName>` being the project `Name` (D38).
  Headless modes never read or write user config. Project scratch data lives in `<project>/.onyx/` (gitignored).

### 8.2 JSON conventions (every Onyx document)
- **Root:** `"FormatVersion": <int>` and `"Type": "<DocumentType>"`. Project and runtime documents: `Scene`, `Prefab`,
  `Material`, `Project`, `AssetMeta`, `Model`, `AssetRegistry`, `InputScript`, `PlayerReport`, `ExportManifest`,
  `RuntimeManifest`, `UserSettings`, `EditorSession` (`.onyx/EditorSession.json`; `Session` names only the runtime
  store, D16), `EditorPreferences`, `EditorState`, `ScriptAPI` (generated `api.json`); build and test documents:
  `ShaderVariants`, `VendorManifest`, `CoverageDump`, `CoverageReport`, `TestSummary`, `GateRecord`, `ReviewRecord`
  (D47), `GoldenManifest`, `LayeringRules`, `AgentDocsRules` (D48), `ToolVersions`, `PerfReport`, `WorkPackage`,
  `AgentRunReport` (D49, §12.2), `Acronyms` (D87), `FeatureMatrix`, `FeatureUniverse`, `ComponentTypes` and
  `TestCaseRecord` (D93, §16.5), `GoldenResult` (§16.6), `TestLabels` (D106), `CiJobs` and `CiJobResult` (D108),
  `CiJobAnnotations` (`--fetch-ci`, §16.7), `StandardHeaders` (`Scripts/StandardHeaders.json`, Dependencies §7.2),
  `CookReport` (`OnyxCooker`'s report, Design/Assets.md §8), `PendingMarkers` (`CheckFiles.py pending --json`,
  Design/Testing.md §9.5) and `TestWarning` (a test process's warning for the run summary, Design/Testing.md §3).
  Scenario files are JSON-RPC lines and have no root (their directive lines are Design/Automation.md §13's); test-only
  types under `Tests/Data/` (such as `MigrationTest`) are not listed.
- **Keys** are PascalCase and equal the C++ field names (§10.1). **Values:** UUIDs and asset handles are 16 lowercase
  hex characters (Auto D11), `null` = none; vectors are arrays; enums are names; colors are sRGB arrays in 0–1 (readers
  also accept `"#RRGGBB[AA]"`); angles in degrees, distances in metres, time in seconds, mass in kilograms; string
  lengths count Unicode code points (D39).
- **Writing is canonical:** `JSONWriter` emits sorted keys, every field including defaults, tabs, LF, one-line scalar
  arrays, multi-line non-empty objects, and numbers exactly representable as float32 with the shortest digits that
  round-trip the float32 (fmt `{}`: `0.1f` → `0.1`, not nlohmann's `0.10000000149011612`), other numbers with the
  shortest digits of the double. Both forms use fmt's notation for a double, fixed for decimal exponents −4 to 15
  (`1e7f` → `10000000` and `123456792f` → `123456790`, not fmt's float forms `1e+07` and `1.2345679e+08`), so
  canonical text that is read and written again keeps its bytes. `-0` is written as `0` (nlohmann reads `-0` as the
  integer 0); the one float32 magnitude whose shortest form fails decimal → double → float (`0x15AE43FD`,
  7.038531e-26, found by an exhaustive sweep) is written with 9 significant digits. The same data always gives the same
  bytes. Python tools write the same layout through `Scripts/OnyxJSON.py`.
- **Reading is strict about names, lenient about presence:** an unknown key is an error with a JSON Pointer and a
  suggestion drawn from the field names and each field's suggestion-only `Synonyms` (`Transform has no field 'Postion';
  did you mean 'Translation'?`, through the synonym `Position`); a repeated key in one object is an error (nlohmann
  would keep the last); a missing key takes its default, except identity keys (an entity's `ID`) and fields marked
  `Required`; wrong types, out-of-range values and non-finite numbers are errors. Unknown script `Fields` are kept and
  warned about. `ShaderVariants` sidecars are read by CMake at configure time with the same strictness but without
  suggestions (Design/RHI.md §8.3).
- **Versioning.** Each document type has an integer `FormatVersion`. Newer than supported → `VersionTooNew`. Older →
  pure `JSON → JSON` migrations N→N+1 in sequence through Core's runner (D37), logged; the next save writes the current
  version. Renaming or removing a field or changing its meaning or units needs a bump (adding a defaulted field does
  not), and each production migration ships a fixture pair `Tests/Data/Migrations/<Type>/V<N>.json → V<N+1>.json`
  (PascalCase, lint rule F6), kept forever. Every v1 document type starts at `FormatVersion` 1 with no steps.

### 8.3 File types

| Extension | Content | Notes |
|---|---|---|
| `Project.oxproj` | `ProjectSettings`: name, start scene, window, simulation, physics layers, rendering quality, audio, UI reference height, scripting limits, publishing (D66) | One per project root |
| `.oxscene`, `.oxprefab` | Scene entity schema (§10.2); a prefab has exactly one root | Text, committed |
| `.oxmat` | `MaterialAsset` (§9.4) | Text, committed |
| `<file>.meta` | `AssetMeta`: handle, asset type, importer settings, sub-assets | Committed next to every file under `Assets/` except ignored names: dot-files (atomic-write temporaries included), `*.meta`, `Thumbs.db`, `desktop.ini` |
| `.oxmesh`, `.oxtex`, `.oxenv`, `.oxmodel`, `.oxclip` | Cooked mesh, texture (with mips and its color space), equirect RGBA16F environment, model node tree (JSON), audio clip info (length in 48 kHz frames, source channels and rate; D59) | Cache and pak only; header with magic, type, format version, size, CRC-32; little-endian; no timestamps or paths. glTF materials cook to canonical `.oxmat` JSON without a header |
| `.oxpak` | Packaged game data (Assets §6.1): sorted TOC, 16-byte alignment, CRC-32, byte-identical for identical input | Export output |
| `.oxinput` | `InputScript`: `InputEvent`s with frames relative to the attach frame (D31) | Shared by `play.step` and `OnyxPlayer --input` |

## 9. Assets

### 9.1 Identity and references
- **`AssetHandle`** is a 64-bit handle type distinct from `UUID` (D32), drawn from the edit-time generator when the
  `.meta` is written. Built-ins use fixed handles `0x01`–`0xff` (values below `0x10000` are reserved) and virtual paths
  `Builtin/{Meshes,Materials,Textures,Environments,Fonts}/<Name>` (plural folders). **Sub-assets** (glTF meshes,
  materials and textures) get `FNV-1a 64(parent handle, kind, name or #index)` on first import, recorded in the `.meta`;
  re-import matches `(Kind, Name)`, then `(Kind, Index)`, keeping recorded handles and reporting vanished entries. The
  node tree (`.oxmodel`) is the Model file's own product under the file's handle. **Asset types:** Texture, Environment,
  Model, Mesh, Material, Prefab, Scene, Script, AudioClip, Font and `Other` (files Onyx cannot load, such as a glTF
  `.bin` or an MP3: registered, never loaded, never packed).
- **Registry.** Built in memory by scanning `Assets/**.meta` (project open, `asset.refresh`): new files get a `.meta`;
  an orphan `.meta` warns; a duplicated handle stays with the byte-smaller path and every other path is re-keyed with a
  warning (deterministic in every clone; file times never decide); paths that collide under Platform's `ProjectPathSet`
  folding (ASCII, Latin-1, Greek, Cyrillic; Design/Core.md §3.1) are rejected. The pak carries `AssetRegistry.json`.
- **Reference rule** (one function for every reader, command and Lua binding): a string matching `^[0-9a-f]{16}$` is a
  handle; anything else must be a path under `Assets/` or `Builtin/`, including the read-only sub-asset paths
  `Assets/<file>/{Mesh,Material,Texture}/<Name>` and `Assets/<file>/{Mesh,Material,Texture}/#<Index>` (singular kinds,
  unlike the plural built-in folders). The resolver's hint suggests the other form when one fails.
  Writers always emit handles.

### 9.2 Import and cooking (D6)
- **Importers** (OnyxTools) are pure functions `(source bytes, settings) → CPU asset data + diagnostics`: glTF via cgltf
  (Assets §2; lights, cameras and the Model `Scale` converted to Onyx conventions, D35), images via stb_image
  (sRGB/linear, 16-bit PNG, CPU mips filtered in linear space), `.hdr` (clamped to 65,504), MikkTSpace tangents on
  `(u, 1−v)` with re-welding (Rendering §3); audio (WAV, OGG Vorbis, FLAC; D42) is decoded in full by Audio's
  `ProbeAudioClip`, which validates it and yields the clip-info product (D59); fonts are validated; scripts are checked
  for size and UTF-8 only (syntax diagnostics come from `InspectScript`, D64).
- **Cooked data** is the only runtime form of meshes, textures, environments, model trees, glTF materials and audio clip
  info (the encoded audio file itself loads as-is): cache entries `<project>/.onyx/Cache/Cooked/<key>.<ext>`, immutable,
  always safe to delete (`asset.clear_cache`); cooking is deterministic (tested by cooking twice). `key` = SHA-256 over
  a versioned byte sequence of the product type and index, the importer and cooked-format versions, the canonical
  importer settings, the canonical `.meta` sub-asset table (`.oxmodel` and cooked materials embed sibling handles) and
  the SHA-256 digests of the source and of its glTF dependencies (`.bin`, image files, found by Onyx's own bounded scan
  so the player can compute keys without cgltf; Design/Assets.md §5). JSON assets, Lua scripts, encoded audio files
  (decoded by miniaudio; their `.oxclip` info is cooked) and fonts (SDF atlas at runtime) load as-is. The engine HDRIs
  are cooked at build time by `OnyxCooker`; engine fonts are copied.

### 9.3 `AssetManager`
Main thread only; synchronous loading on first request; no streaming in v1. It reads through one data source:
`ProjectDirectorySource` (`.meta` + cooked cache; the editor installs an importer callback that cooks on a cache miss;
the player has none and reports "not imported") or `PakSource`. `Get<T>(handle)` returns `Result<Ref<const T>>`:
loaded assets are immutable and a reload replaces the cached object. Callers substitute fallbacks (checker texture,
default material, empty mesh), so a broken asset never stops a frame. Scene and prefab documents are read uncached with
`ReadRuntimeData`; Scene's `PrefabLibrary` caches validated prefabs and failures per handle. Hot reload (GUI editor
only): the data source polls modification times round-robin within 1 ms per frame, re-hashing racily clean files
(Design/Assets.md §6), and only detects; the first change latches until the next `Refresh`, and the GUI then submits one
`asset.refresh` (origin `GUI`) through its command queue once no interaction is open, so every re-cook, reload and
`SceneRevision` change goes through `CommandExecutor` (D11); headless never polls, agents call `asset.refresh`, which
notifies the same listeners, and every command that writes files under `Assets/` ends with a `Refresh`.

### 9.4 Materials and built-ins
- **`MaterialAsset`** (`.oxmat`; also the read-only cooked form of glTF materials): `ShadingModel` {Lit, Unlit} = Lit,
  glTF metal-rough factors (`BaseColor`, `Metallic` = 0, `Roughness` = 0.5, `Emissive`, `EmissiveStrength`,
  `NormalScale`, `OcclusionStrength`, `AlphaMode` {Opaque, Mask, Blend}, `AlphaCutoff` = 0.5, `DoubleSided`) and five
  texture slots, each `{Texture, TexCoord, Offset, Rotation (deg), Scale, WrapU, WrapV, Filter}`: per-slot
  `KHR_texture_transform`, texCoord and sampler (Assets §2.3). Field list and defaults: `docs/Design/Assets.md`. A null
  BaseColor, MetallicRoughness, Occlusion or Emissive slot samples white (glTF samples an undefined emissive texture
  as 1.0); a null Normal slot leaves the normal unperturbed (normal mapping is skipped).
- **Built-ins** (enough for a block game with no authoring): meshes `Builtin/Meshes/{Cube (1 m), Sphere (r 0.5),
  Plane (1×1 m, +Y), Capsule (r 0.5, height 2), Cylinder (r 0.5, height 1)}` with tangents, CCW outward winding and
  collider defaults that match; materials `Builtin/Materials/{Default, White, Black, Gray, Red, Green, Blue, Yellow,
  Orange, Purple}` (roughness 0.5); textures `Builtin/Textures/{White, Black, FlatNormal, Checker}` (`Checker` = error
  fallback); environments `Builtin/Environments/{Studio, Outdoor}` (Poly Haven `studio_small_09`,
  `kloofendal_48d_partly_cloudy_puresky`, 2k); fonts `Builtin/Fonts/{Default, Mono}` (Roboto-Medium, Cousine-Regular).

## 10. Scene model and components

### 10.1 Naming rules (one name, everywhere)

| Concept | C++ | JSON | Lua | Inspector | Automation |
|---|---|---|---|---|---|
| Component type | `RigidBodyComponent` | `"RigidBody"` under `Components` | `entity.RigidBody`; `entity:AddComponent("RigidBody")` | header "Rigid Body" | `Components: {RigidBody: {…}}`, `WithComponents: ["RigidBody"]` |
| Field | `RigidBodyComponent::Mass` | `"Mass"` | `body.Mass` | "Mass (kg)" | JSON Pointer `/Components/RigidBody/Mass` |
| Enum value | `BodyType::Kinematic` | `"Kinematic"` | `"Kinematic"` (string) | combo entry | `"Kinematic"` |
| Asset / entity reference | `AssetHandle` / `UUID` | 16-hex (assets also accept paths) | handle, path or `Asset` value / `Entity` | picker | as JSON |

Rules: names are PascalCase; the JSON/Lua/automation component name is the C++ type name minus `Component`; field
names equal C++ member names exactly; acronyms stay upper case (`UIText`, `EV100`, `ID`); the inspector label splits
words before capitals (keeping acronyms) and appends the unit. `TypeInfo` asserts the rules it can check at registration
(PascalCase, uniqueness, the component name against `entt::type_name`); `Scripts/CheckFiles.py` (rule F8) checks that
every `.Field("X", &T::Y` has X = Y, which C++20 cannot check at run time. A member named like its enum type is declared
with the qualified type, `Onyx::BodyType BodyType = Onyx::BodyType::Dynamic;` (GCC rejects the unqualified form;
CodeStyle §1). Fields may list suggestion-only `Synonyms` (`Translation`: `Position`, `Location`) for did-you-mean
messages; a synonym is never accepted as a key.

```cpp
template<>
void DescribeType(TypeBuilder<RigidBodyComponent>& type) // Next to the registration; one line per field
{
	type.Name("RigidBody").Documentation("Simulated body; colliders on this entity and its children give it a shape.");
	type.Field("Mass", &RigidBodyComponent::Mass, "Mass of a dynamic body.").Units("kg").Range(0.001, 1.0e6);
	type.Field("Layer", &RigidBodyComponent::Layer, "Physics layer name from ProjectSettings.").Length(1, 32);
	// A unit test asserts that every data member is described exactly once.
}
```

### 10.2 Entities, hierarchy, scene order
- **Entity-level keys** (core components, always present): `ID` (`IDComponent::ID`, immutable, required in files),
  `Name` (`NameComponent::Name` = "Entity", 1–256 code points, not unique), `Parent`
  (`RelationshipComponent::Parent`, UUID or null; `Children` is
  derived, its order is file order), `Active` (bool = true; `DisabledComponent` exists iff false). Scene file: root
  `{Entities[], FormatVersion, Name, Type: "Scene"}`, each entity `{Active, Components {…}, ID, Name, Parent}`.
- **Scene order** = depth-first pre-order from the roots, siblings in `Children` order: the order of files, body
  creation at start, queries and hashing. `Scene::SetParent` is the only relationship mutator; it rejects cycles and can
  keep the world transform.
- **Active state.** An inactive entity or descendant (runtime marker `InactiveInHierarchyComponent`) gets no rendering,
  UI, physics body, audio or script update/collision callbacks; `OnCreate` still runs. Changes apply at the next flush.
- **EnTT** only through `Onyx/Scene/EnTT.h` (`ENTT_USE_ATOMIC`, `ENTT_ASSERT` → `OX_CORE_ASSERT`), the only engine path
  (the vendor smoke source, a separate executable, is lint L4's one exemption, §4); views, never groups; never `get` on
  unchecked data (Sim §2). **Runtime-only data** is never serialized: `WorldTransformComponent`,
  `InactiveInHierarchyComponent` and subsystem side tables keyed by entity (bodies, script instances, voices).

### 10.3 Components (complete v1 list; all fields serialized; colors sRGB; `+ layout` = the UI layout fields)

| Component | Fields: type = default (units, range) | Rules |
|---|---|---|
| `Transform` | `Translation` vec3 = 0 (m); `Rotation` vec3 = 0 (deg; Euler, R = Rz·Ry·Rx = `glm::quat(glm::radians(Rotation))`); `Scale` vec3 = 1 (\|s\| ≥ 1e-6; negative mirrors) | Always present; local to parent; Euler stored as authored |
| `Camera` | `Projection` {Perspective, Orthographic} = Perspective; `VerticalFieldOfView` = 60 (deg, 1–179); `OrthographicSize` = 10 (m, full height, > 0); `NearClip` = 0.1 (m, > 0); `FarClip` = 1000 (m, > NearClip); `Primary` bool = true | Aspect from the viewport; the first `Primary` in scene order is the game camera |
| `MeshRenderer` | `Mesh` AssetRef = null; `Materials` AssetRef[] = []; `Tint` color4 = (1,1,1,1); `CastShadows` = true; `ReceiveShadows` = true; `Visible` = true | `Materials[i]` overrides submesh i; fallback is the mesh's material, then `Builtin/Materials/Default`; `Tint` multiplies base color and alpha per instance |
| `DirectionalLight` | `Color` color3 = 1; `Intensity` = 100000 (lux, 0–1e6); `CastShadows` = true; `ShadowDistance` = 100 (m, 1–2000); `ShadowDepthBias` = 2.0 (slope-scaled, 0–10); `ShadowNormalBias` = 1.0 (shadow texels, 0–10) | Shines along −Z; ≤ 4 per view; the first with `CastShadows` gets the cascades |
| `PointLight` | `Color` color3 = 1; `Intensity` = 1000 (cd, 0–1e7); `Range` = 10 (m, > 0) | No shadows in v1 |
| `SpotLight` | `Color` color3 = 1; `Intensity` = 1000 (cd, 0–1e7); `Range` = 10 (m, > 0); `InnerConeAngle` = 30, `OuterConeAngle` = 45 (deg half-angles, 0 ≤ inner < outer ≤ 89); `CastShadows` = false; `ShadowDepthBias` = 2.0 (slope-scaled, 0–10); `ShadowNormalBias` = 1.0 (shadow texels, 0–10) | Shines along −Z; ≤ 16 shadowed per view |
| `Environment` | `EnvironmentMap` AssetRef = `Builtin/Environments/Studio`; `Intensity` = 30000 (cd/m², 0–1e6); `Rotation` = 0 (deg about +Y); `ShowSkybox` = true; `BackgroundColor` color3 = 0.05 (shown when the skybox is hidden; exposure-independent); `AmbientColor` color3 = 0.5 (constant ambient when `EnvironmentMap` is null) | The first in scene order wins; absent = defaults |
| `PostProcess` | `ExposureMode` {Manual, Automatic} = Manual; `EV100` = 15 (−10–25); `ExposureCompensation` = 0 (EV, ±10); `AutoExposureMinEV100` = 5, `AutoExposureMaxEV100` = 17 (−10–25, min ≤ max); `Tonemapper` {None, PBRNeutral, AgX} = PBRNeutral; `BloomIntensity` = 0.04 (0–1); `AmbientOcclusion` = true; `AmbientOcclusionRadius` = 0.5 (m, 0.05–5) | The first in scene order wins; absent = defaults; applies to every view |
| `UIText` | `Text` string = ""; `Font` AssetRef = `Builtin/Fonts/Default`; `FontSize` = 32 (ref px, 1–1000); `Color` color4 = 1; `Alignment` {Left, Center, Right} = Left; `OutlineWidth` = 0 (em, 0–0.12); `OutlineColor` color4 = (0,0,0,1); + layout | Screen space; `Transform` ignored; `\n` breaks lines |
| `UIImage` | `Texture` AssetRef = null (solid color); `Color` color4 = 1; `Size` vec2 = (100,100) (ref px, ≥ 0); + layout | Shares the UI batcher |
| (UI layout) | `Anchor` vec2 = 0 (viewport fraction, origin top-left); `Pivot` vec2 = 0 (fraction of own rect); `Position` vec2 = 0 (ref px, +x right, +y down); `SortOrder` int = 0; `Visible` = true | px = ref px × viewport height / `UI.ReferenceHeight` (1080); sorted by (SortOrder, scene order) |
| `RigidBody` | `BodyType` {Static, Dynamic, Kinematic} = Dynamic; `Mass` = 1 (kg, 0.001–1e6); `Friction` = 0.5 (0–10); `Restitution` = 0 (0–1); `LinearDamping` = 0.05, `AngularDamping` = 0.05 (0–100); `GravityFactor` = 1 (±100); `Layer` string = "Default"; `LockTranslation`, `LockRotation` bvec3 = false (world axes, Dynamic only); `ContinuousCollision` = false; `AllowSleeping` = true | A Dynamic body with all six axes locked is a load error; an unknown layer name is a load error |
| `BoxCollider` | `HalfExtents` vec3 = 0.5 (m, > 0); `Offset` vec3 = 0 (m); `IsTrigger` = false | At most one collider component per entity |
| `SphereCollider` | `Radius` = 0.5 (m, > 0); `Offset`; `IsTrigger` | Uniform scale only (non-uniform warns once, Sim §1.4) |
| `CapsuleCollider` | `Radius` = 0.5 (m, > 0); `HalfHeight` = 0.5 (m, ≥ 0, cylindrical half-height along local Y; 0 = sphere); `Offset`; `IsTrigger` | Uniform scale only |
| `CylinderCollider` | `Radius` = 0.5 (m, > 0); `HalfHeight` = 0.5 (m, > 0, local Y); `Offset`; `IsTrigger` | XZ scale must be uniform |
| `MeshCollider` | `Mesh` AssetRef = null (null = the `MeshRenderer` mesh); `Convex` = false; `IsTrigger` = false (requires `Convex`) | A non-convex collider in a Dynamic body is treated as convex with a warning; hulls ≤ 256 points |
| `Script` | `Script` AssetRef = null; `Fields` object = {} (names and types from the script's `Properties`) | One script per entity; unknown fields kept and warned |
| `AudioSource` | `Clip` AssetRef = null; `Volume` = 1 (linear gain, 0–4); `Pitch` = 1 (0.1–4); `Loop` = false; `PlayOnStart` = false; `Spatial` = true; `MinDistance` = 1 (m, > 0); `MaxDistance` = 50 (m, ≥ Min); `Rolloff` = 1 (0–10) | Inverse-distance-clamped attenuation; streaming is an import setting of the clip |
| `AudioListener` | — | The first active one in scene order; none = the primary camera listens |
| `Tag` | `Tags` string[] = [] (1–64 code points each, unique per entity) | Queried by `scene.query`, `Scene.FindAllWithTag` |

Unlisted numeric fields (`Translation`, both `Rotation`s, `Offset`, `Anchor`, `Pivot`, `Position`, `SortOrder`) take
any finite value. Strings are UTF-8 without control characters (`UIText.Text` allows `\n`). Several active `Primary`
cameras, `Environment`s, `PostProcess`es or `AudioListener`s load with one warning naming the first in scene order.
**Every data entry path** (files, merge patches, commands, Lua writes) validates the whole component, cross-field rules
included, before it stores anything; a single-field Lua write that breaks a rule (`NearClip` above `FarClip`) raises an
error naming the fields and the order to write them in. Engine C++ writes fields directly and keeps the rules.

### 10.4 Bodies from colliders (D18)
A **body owner** is an entity with a `RigidBody`, or with a solid collider and no `RigidBody` on itself or any ancestor
(an implied Static body with `RigidBody` defaults). Every solid collider joins the body of its nearest ancestor-or-self
`RigidBody` (else it is its own static body owner). One collider at the owner's origin uses its shape directly; any
other arrangement uses `RotatedTranslatedShape` (one child) or `StaticCompoundShape` (two or more), rebuilt with
`SetShape` when a child collider's local pose or scale changes. World scale is baked with `ScaleShape`. A `RigidBody`
without any solid collider gets an empty shape: it simulates and takes forces but collides with nothing. A collider with
`IsTrigger` always gets its own kinematic, non-sleeping sensor body that follows its entity (Sim D7); its layer is the
owning `RigidBody`'s `Layer`, else "Default". Friction, restitution and layer are per body (on `RigidBody`).
**Contact rules** (Design/Physics.md §5.5): solid contacts need a Dynamic body; triggers detect Dynamic, Kinematic and
trigger bodies, never Static ones; sleeping does not end a contact (End fires when the bodies separate or one is
removed or deactivated); removing or teleporting a body and changing gravity wake the bodies they affect; a ray that
starts inside a collider ignores it.

### 10.5 Modes, play copy, prefabs, models, scene switching
- **Modes:** Edit (nothing simulates; undoable); Play (scripts, physics, audio; game camera); Simulate (physics and
  audio, no scripts; editor camera); Paused (`play.step` advances). **Edit → Play (D5):** the edit scene is serialized
  to in-memory JSON and loaded by `SceneRuntime::Create(json, spec, services)`, the player's start-scene call. Stop
  destroys the runtime; the edit scene is never touched (tested: byte-identical edit scene, unchanged `SceneRevision`,
  undo stacks and dirty flag after play, script, physics and agent changes); play-mode edits are not undoable and are
  discarded.
- **Prefabs:** `prefab.create` writes a subtree as `.oxprefab`; `Scene::Instantiate` deserializes it with fresh UUIDs
  (from the session generator during play) and remaps entity references inside the subtree, script `Fields` included
  through the `ScriptFieldTypeResolver` that Script supplies; no live link. **Models:** `Scene::InstantiateModel`
  creates one root entity (identity transform) named by the caller's `Name` (`scene.instantiate {Name}`; Lua's
  `Scene.Instantiate`, which accepts a Prefab or a Model asset, and drag and drop pass none), else the model file's
  stem (`Ship.glb` → `Ship`); `ModelData.Name`, the glTF scene name, is
  metadata only (`asset.get`, the inspector). One entity per glTF node goes beneath the root (TRS, `MeshRenderer`,
  lights, cameras with `Primary = false`) from the converted `.oxmodel` records (D35).
- **Scene switching** (step 8, §5): the target's saved file is read and validated first, so a broken target logs an
  error and keeps the current scene; then `OnDestroy` in scene order (structural, switch, physics and audio requests
  made during teardown are ignored with one warning each), teardown of physics, audio and the Lua state, and the target
  loads; `Session`, the RNG states, the frame counter and the master volume carry over.

## 11. Scripting conventions (Lua 5.4.9 + sol2 v3.5.0)

### 11.1 VM and sandbox
Lua is compiled as C++ with sol2 safeties on (Sim D10–D11; defines in `docs/Dependencies.md` §5). One `sol::state` per
`SceneRuntime`; the project's `ScriptEngine` (one per open project or running game, D55) keeps a metadata-only state
that evaluates chunks to read `Properties` (never in OnyxPlayer). Scripts load through
`AssetManager` (`ScriptAsset`: BOM stripped, text chunks named `@Assets/…`), the one path for directory and pak data
and for reload notifications. Each script asset gets its own environment without `_G` fallback: base (whitelisted),
`math`, `string`, `table`, `utf8`, `coroutine`; **no** `io`, `os`, `debug`, `package`, `load*`, `dofile`, `require`,
`collectgarbage`, `warn`, `string.dump`, `math.randomseed`; `getmetatable` sees tables only and `setmetatable`
rejects metatables with `__gc`, so no script finalizer ever runs; `math.random` keeps Lua's signatures but draws from
the session RNG; `print` → `Log.Info`. Limits (`ScriptLimits`, the project's `Scripting` settings): 256 MiB per state,
10⁸ instructions per top-level call (count hook every 1,000, every instruction after a trip), 1,000 ms per call on
wall-clock frames only (0 = off): deterministic runs (`play.step`, verification runs, tests) never read the clock and
rely on the instruction budget. Binding-side caps bound engine memory the Lua allocator cannot see (entities, string
sizes, log lines, debug primitives, test cases, error records; callback nesting ≤ 16; Design/Scripting.md §4.3).

### 11.2 Script shape and callbacks
A script returns a class table; `Properties` declares fields: short form `Speed = 90.0` (type inferred) or table form
`{Type, Default, Min, Max, Description, AssetType}`. Types: `Number Integer Boolean String Vec2 Vec3 Vec4 Color Entity
Asset`. Instances get `self.Entity` and their field values. Callbacks: `OnCreate`, `OnUpdate(dt)`, `OnFixedUpdate(dt)`,
`OnLateUpdate(dt)`, `OnDestroy`, `OnCollisionBegin(other, contact)`, `OnCollisionEnd(other)`, `OnTriggerBegin(other)`,
`OnTriggerEnd(other)`, `OnReload`; order per §5; contact events are per receiver, sorted by (smaller UUID, larger UUID,
Collision before Trigger, emission order) with the smaller UUID's side first, so both sides (body owners, §10.4)
receive them (D86); `contact = {Point, Normal}` with the normal pointing toward the receiver; sleeping does not end a
contact. During teardown (stop, quit, scene switch) instances get `OnDestroy` once, in scene order.

### 11.3 API naming and surface
- PascalCase for tables, types, functions, methods, fields; `.` for statics, `:` for methods; vector components stay
  `x y z w`; component properties use the JSON names (§10.1). Units: degrees, metres, seconds; colors are sRGB `Vec4`.
- Component enum fields are strings (`body.BodyType = "Kinematic"`); input enums are constant tables (`Key.Left`).
- Values have copy semantics: `local p = t.Translation; p.x = 5; t.Translation = p`. A field write validates the whole
  component (§10.3).
- Asset arguments take a handle, a path or an `Asset` property value. Results are in scene order or sorted. Raycast
  hits name the body owner (`Entity`, like collision callbacks) and the hit collider's entity (`Collider`);
  `OverlapSphere` returns body owners.
- `Time` reports scaled and unscaled delta and time and `GetFrameCount()` (the 0-based running frame, D51);
  `Time.SetTimeScale` takes [0, 100]; `Session` holds plain data within the runtime's limits (Design/Runtime.md §5).
- Physics calls follow D56: Static or Kinematic targets raise, inactive entities are ignored, pending bodies queue;
  angular velocities are deg/s.
- Tables: `Vec2 Vec3 Vec4 Quat Color Entity Scene Input Physics Audio Time Random Session Log Application Debug Test`
  plus component proxies with methods (Transform, RigidBody, Camera, AudioSource, Script). The complete member list is
  `docs/Design/Scripting.md`; anything not registered through `ScriptAPIBuilder` does not exist.

### 11.4 Errors, hot reload, description, coverage
Every C++→Lua call is a cached `sol::protected_function` with a `luaL_traceback` handler. An error logs once (file:line,
traceback, entity UUID and name, callback) and faults only that **instance**; the game keeps running. Bindings throw
`std::exception` subclasses, never `luaL_error`; a stale entity handle raises a Lua error. Hot reload compiles in a
fresh environment and swaps metatables only on success (Sim §3.5). `ScriptAPIBuilder` records every binding's metadata
and wraps it in a call counter that counts on entry after argument conversion (the coverage kinds of D53, §16.5) and
marks the IDs entered while a `Test.Case` runs (`AssertedBindings`, D78); a case that returns without a passing check
fails with "no checks"; cases register only in sessions that run tests (D90), and a failing check is a Lua error that
fails its case only when it leaves the body (D91); `docs.export` writes `api.json` (Type `ScriptAPI`), `onyx.d.lua`
(LuaLS `---@meta`, whose annotation grammar a unit test checks) and Markdown; projects get `.onyx/Types/onyx.d.lua` and
a `.luarc.json`. Hot
reload runs during play in any editor mode when the `AssetManager` reports a changed script (`asset.refresh`, submitted
by GUI polling or an agent), never in OnyxPlayer; it is outside the determinism contract.

## 12. Automation conventions

### 12.1 Commands
- **Names** are `domain.verb_object` in lowercase snake case (`scene.create_entity`); the MCP tool name replaces `.`
  with `_`. Params and results are reflected structs (D4): one artifact validates input and generates JSON Schema
  2020-12 (object root, no root combinators, Auto §2.2). Keys are PascalCase. Every result also carries `State: {Mode,
  SceneRevision, Frame, LogCursor, NewErrorCount}`.
- **Semantics** (Auto §4.1): each Write/Destructive command is one undo transaction, except commands declaring
  `Undoable: false` (the scope is D65): file-system commands other than `asset.set_import_settings` (which snapshots its
  `.meta`), export, play-mode and job commands, view state (`editor.select`, `viewport.set_camera`, `viewport.focus`,
  `renderer.set_debug_view`), documents (`scene.new/open/save/save_as`, `project.create/open`) and `editor.shutdown`.
  `scene.batch` is all-or-nothing (`error.data.FailedIndex`) with symbolic `Ref: "$name"` entities; in Play, script side
  effects of created instances (`OnCreate`) are not rolled back. `scene.set_components` is an RFC 7396 merge patch
  (`null` removes); creates accept a caller-chosen `ID` (same content = no-op, different = `Conflict`);
  `ExpectedRevision` is an optional precondition; during a human drag, agent mutations wait ≤ 2 s (an injectable clock
  in tests), then fail with `Busy`. Long-running commands take `WaitMs` (default 90,000), report progress at least every
  second and may return `{Status: "Running", JobID}` for `job.wait`; jobs are cancelled before `project.open` or
  `project.create` replaces the project and at exit.
- **Result budgets** (D79): every result's compact JSON text stays within `ResultBudgetChars` (45,000, or 90,000 for
  the tools that declare `anthropic/maxResultSizeChars` 100,000: `docs_get`, `schema_get`, `scene_query`,
  `component_list_types`). Paging commands stop adding items at the budget and return `NextCursor` (`Limit` is an
  upper bound); single-value results truncate (`Truncated: true`, a size and a continuation hint); `play.step` and
  `viewport.screenshot` inline at most 4 images per call. The MCP adapter cuts any result that still exceeds its
  tool's threshold to `{Truncated: true, Size, Hint, State}` and logs a warning; the budget law test (§16.5) runs
  every command's examples on a large fixture project and fails if that ever happens.

```cpp
namespace Onyx {

	enum class CommandAccess { Read = 0, Write, Destructive, Execute }; // → MCP readOnlyHint / destructiveHint
	enum class CommandMode { Any = 0, Edit, Play };
	enum class CommandOrigin { GUI = 0, RPC, MCP, CLI, Test };

	struct CommandSpec
	{
		std::string Name;                     // "scene.create_entity"
		std::string Title;                    // "Create entity"; also the undo label
		std::string Description;              // First sentence carries the search keywords
		const TypeInfo* Params = nullptr;     // Reflected struct: validation + JSON Schema
		const TypeInfo* Result = nullptr;
		CommandAccess Access = CommandAccess::Write;
		CommandMode Mode = CommandMode::Any;
		bool Idempotent = false;
		bool Undoable = true;
		bool LongRunning = false;             // Result wrapped in the job envelope
		bool RequiresProject = true;          // WrongMode without an open project
		bool WritesProjectFiles = false;      // Busy while an export job locks the project files
		bool AlwaysLoad = false;              // MCP _meta "anthropic/alwaysLoad"
		bool LargeResults = false;            // MCP _meta "anthropic/maxResultSizeChars": 100000 (D79)
		uint32_t ResultBudgetChars = 45000;   // Compact result text; 90000 with LargeResults; pagers stop here
		std::vector<PayloadField> Payloads;   // Component, settings and material payloads (Design/Automation.md §2.2)
		std::vector<CommandExample> Examples; // At least one: docs, law tests and GUI exemplars share them
	};

	struct CommandInvocation
	{
		CommandOrigin Origin = CommandOrigin::GUI;
		uint32_t Client = 0; // ClientID; 0 = in-process (GUI queue, scenario runner, tests)
		JSON ProgressToken;  // null = no progress notifications
	};

}
```
`CommandExecutor::Execute(name, params, invocation) → Result<JSON>` is the only way to change editor state (main
thread; validates, runs the handler inside a transaction, never throws or asserts on params); `Start` is its form for
deferred results (`play.step`, jobs). `BeginInteraction(label)` /
`EndInteraction(commit)` turn a drag into one undo entry: gizmo drags start and end on the edges of
`ImGuizmo::IsUsing()` (ImGuizmo registers no ImGui item), inspector drags on `IsItemActivated()`/`IsItemDeactivated()`.

| Domain | Commands (v1 catalog; parameters in `docs/Design/Automation.md`) |
|---|---|
| `editor` | `get_status get_stats undo redo get_history get_journal select get_selection shutdown` |
| `project` | `create open get_settings set_settings read_file write_file list_files validate export` |
| `asset` | `import refresh list get move delete create_folder find_references set_import_settings clear_cache` |
| `material` / `prefab` / `component` | `create get set` / `create` / `list_types` |
| `scene` | `new open save save_as query get_entity get_hierarchy create_entity destroy_entity set_components set_parent duplicate instantiate batch` |
| `script` | `create check eval get_properties get_errors get_api get_api_coverage` |
| `play` / `input` | `start stop pause resume step load_scene get_state` / `inject` |
| `viewport` / `renderer` | `screenshot set_camera get_camera focus pick` / `get_stats set_debug_view` |
| `physics` / `audio` / `log` / `job` / `player` | `get_body` / `get_state` / `read` / `wait cancel list` / `run` |
| `docs` / `schema` | `get export` / `get` |

Every registered command has at least one automated test (§16.5) in an in-process producer executable, and a
command enters the registry together with its handler and tests (D43). `play.start` fixes the session's logical
viewport size (`ViewportWidth/Height`, default `ProjectSettings.Window`, D50) and whether its `Test.Case`s run
(`RunTests = true`; the GUI toolbar passes `false`, D90). `play.step` runs exactly N frames with frame-stamped input and
returns `{Frame, StateHash, StopReason (Completed|Error|Quit), NewErrorCount, Errors[≤ 5], Tests {Total, Passed,
Failed, Pending}, Screenshots}` (D102); a quit the game requests ends the call after that frame has rendered its
screenshots, then stops the session. Injected input is `InputEvent` (D31): `{Frame, Device: Keyboard|Mouse,
Action: Press|Release|Tap|Move|Scroll, Key | Button, HoldFrames (Tap only, ≥ 1, default 1), Position (game-viewport
pixels, top-left origin; Move, optional with button actions), Scroll (wheel steps)}`, with `Frame` a 0-based offset
from the frame the events attach at (the call's first stepped frame, the next frame for `input.inject`, frame 0 for
`--input`); a Tap presses at F and releases at F + HoldFrames. An input script attaches once: attaching another while
one still has pending events is `Conflict` (D52). Runtime's `InputPlayback` holds the pending events and applies each
at its frame to the same `InputState` that GLFW feeds (D86). `ScreenshotFrames:
[k]` and `--screenshot k` capture after the k-th stepped frame, 1 ≤ k ≤ Frames (D51); `play.step` screenshots default to
the session viewport size. `viewport.screenshot` renders Game/Editor views offscreen at any size; the Editor source
takes `Overlays`, whose members arrive with their producers (D85): `Grid` (WP 6.5), `Colliders: None|Selected|All`
and `PhysicsBodies` (WP 8.4, from `CollectColliderLeaves` and `PhysicsWorld::DrawDebug`); entity icons are ImGui
glyphs of the GUI scene view and never part of a command result. `Source: Window` (GUI) re-records the frame's ImGui
draw data into an offscreen target at frame end, because the swapchain has no `TRANSFER_SRC` usage. PNGs go atomically
to `Path` (a project path ending `.png`) or `.onyx/Screenshots/<Seq>.png`.

### 12.2 Protocol, transports, modes, security
- **Wire:** JSON-RPC 2.0 as NDJSON (lines ≤ 16 MiB, nesting ≤ 64, non-throwing parse); native `rpc.hello {Token}`,
  `rpc.discover` (OpenRPC-like; `CommandsHash` = FNV-1a 64 of the canonical spec list), `rpc.cancel`. Errors: `-32602`
  InvalidArgument, `-32603` Internal, application codes 1001 NotFound, 1002 WrongMode, 1003 Conflict, 1004 Busy,
  1005 ScriptError, 1006 IOError, 1007 Cancelled, 1008 Unsupported, 1009 Unauthorized, 1010 PathOutsideProject,
  1011 ParseError, 1012 VersionTooNew, 1013 GPUError; `error.data = {Kind, Pointer, Hint, State}`, plus `FailedIndex`
  for `scene.batch`.
- **Modes** (`OnyxEditor`; grammar exactly as Design/Automation.md §12, where a flag of another mode exits 2): GUI
  (TCP + session file) and `--headless --rpc-stdio`, each `[--project P] [common] [--record F.jsonl]`; `serve [--project
  P] [common] [--record F.jsonl]`; `run --commands F.jsonl… [--keep-going] [--uuid-seed N] [--update-expectations]
  [--project P] [common]` (scenario lines: requests, `Expect`, `Comment` and the directives `Fixture`, `Inputs` (D95)
  and `Environment` (D94); recorded `StateHash` expectations compare only in an equal environment;
  `--update-expectations` rewrites them and the `Environment` directive and always exits 1, D73); `call <method>
  [json|@file|-] [--project P] [--pretty] [--timeout-ms N]`; `mcp [--attach auto|never] [--project P] [common] [--record
  F.jsonl]`; `docs export --out DIR`; `--version [--json]` (the JSON form adds `Environment`, D94, D111), `--help`.
  `serve`, `run`, `mcp` and `docs export` are always headless
  and take no `--headless`. `common` = `--gpu auto|discrete|integrated|cpu|none|<index>|<name> --log-file F --log-level
  trace|info|warning|error|critical|off --validation` (`<name>`: a case-insensitive substring of the adapter name; the
  `--log-level` names are Core's `LogLevel` names plus `off`, the same grammar as OnyxPlayer's, and set only the stderr
  and file threshold). Exit codes: 0 ok, 1 command or script error (also any validation message under `run
  --validation`), 2 usage (any unknown flag), 3 startup (GPU or project), 4 connection or auth. **Headless** is the same
  `OnyxEditorLib` without window or ImGui; a GPU device is created lazily on the first rendering request
  (`editor.get_status` reports `GPU.State: Lazy` until then and never creates one; `--gpu none` answers `Unsupported`);
  play advances only through `play.step` (`play.resume` only clears `Paused`). **stdio hygiene:** the protocol uses a
  duplicated fd, stdout goes to stderr, binary mode on Windows, SIGPIPE ignored, exit on stdin EOF (Auto §5).
- **Editor session file:** every editor process with an open project owns `<project>/.onyx/EditorSession.json`
  (Type `EditorSession`), a one-writer lock and endpoint (`Port` 0 when it does not listen: `--rpc-stdio`, `run`); GUI,
  `serve` and the MCP in-process engine listen on TCP. A live session of another process makes `project.open` fail
  with `Conflict`, except where the MCP adapter attaches instead (D70). `project.create` and `project.open` take an
  absolute `Path` or one relative to the editor's launch directory (`CLAUDE_PROJECT_DIR` for `mcp`, else the working
  directory), so agents never need to know absolute paths.
- **MCP** (`OnyxEditor mcp`): dual-era, stateless `2026-07-28` plus legacy `initialize` for `2025-11-25`/`2025-06-18`;
  discovery and `tools/list` are served from the static registry before engine or GPU init; at the first call it
  attaches to a live editor via `.onyx/EditorSession.json` of the launch project (matching `CommandsHash`) or starts an
  in-process headless engine, which also listens on TCP so `call` and other agents can attach. When that in-process
  engine's `project.open` names a project held by a live editor of the same build, the adapter disposes the engine,
  attaches to that editor and replays the call there (D70); a live editor of another build keeps `Conflict`. `-32602`
  and 1xxx errors become `isError` results; `editor_get_status` is `alwaysLoad`; results follow the budgets of §12.1.
- **Security** (Auto §4.1): loopback only; a 32-byte CSPRNG token in `.onyx/EditorSession.json` (0600 on POSIX,
  owner-only DACL on Windows) checked by `rpc.hello` within 5 s; HTTP or non-JSON first lines are dropped; ≤ 8
  connections; project-sandboxed paths; `script.eval` only in Play, inside the sandbox; the editor spawns only
  `OnyxPlayer` and, for macOS exports, `/usr/bin/codesign` (fixed path and arguments, no shell); OnyxPlayer never opens
  a socket.
- **Claude Code:** the repo and every scaffolded project get `.mcp.json` (`onyx` stdio server, command
  `${ONYX_EDITOR:-OnyxEditor}`, args `["mcp"]`; `ONYX_EDITOR` in the untracked `.claude/settings.local.json`, written
  for the repository by `Scripts/AgentRun.py setup --preset P`) and a `.claude/settings.json` with
  `enabledMcpjsonServers: ["onyx"]` and `permissions.allow: ["mcp__onyx__*"]`, so a session started there needs no
  server or tool approval once the folder is trusted: an interactive session asks for workspace trust once, and until
  then `claude -p` connects the `.mcp.json` server but ignores project allow rules (permissions.md, "What runs before
  you trust a folder"). `project.create` scaffolds `Project.oxproj`, a starter `Assets/Scenes/Main.oxscene` (the start
  scene), `.gitignore`, `.gitattributes` (LF text, `binary` for glTF, images, audio and fonts, so `autocrlf` never
  forces re-cooks), `.luarc.json` (LuaLS tooling, also rewritten at project open when absent) and the **agent files**,
  exactly `AGENTS.md`, `CLAUDE.md`, `.mcp.json`, `.claude/settings.json`, the generated `.claude/settings.local.json`
  and `.claude/skills/onyx-make-game/SKILL.md`, which `AgentFiles: false` omits as a set and nothing recreates. The
  scaffolded skill is the repository skill itself, copied by the build into the editor's `Resources/ProjectTemplate/`,
  so the two never differ. A user's "build me a game" in this repository creates the project under `Games/<Name>/`
  (gitignored).
- **Agent runs** (D49, D68, D69; `Scripts/AgentRun.py`, owned by WP 4.6, extended by WP 10.4 with step 7's pak rerun and
  finished by WP 12.1 with the workflow runs) prove that the MCP surface alone suffices, with no human input and nothing
  outside the repository. The user declined U5, so no agent run executes (D118): `AgentRun.py` with its self-tests on
  fakes, the prompts and the inputs are still built and gated, each run's proofs are user-accepted `NotVerified` items,
  and the steps below stay the design that D118 keeps. Each `AgentRun.py run <Run>` is one numbered attempt:
  1. **Preconditions** (nothing runs unless all three hold; the first two are checked before any `claude` process
     starts, whatever credential the environment holds): a U5 grant (`Scripts/ToolVersions.json` holds no `NotVerified`
     entry that accepts `AgentRun` proofs, since the grant removes D118's, and records the per-run cost caps that the
     user set with it as `AgentRunGrant.MaxBudgetUSD`, this run's included, Design/Testing.md §10.4), else exit 3 with
     the reason; a U5 credential, `ANTHROPIC_API_KEY` or
     `ONYX_AGENT_API_KEY_HELPER` (written as `apiKeyHelper` into the generated `<Dir>/Settings.json` passed with
     `--settings`, the only place bare mode reads it), else exit 3 with the reason; the credential is never logged,
     recorded or written to a file (only the helper's command is written); `claude --version` ≥
     `Tools.ClaudeCode.Minimum` in `Scripts/ToolVersions.json` (2.1.286, from which bare mode connects only
     `--mcp-config` servers and sends no system reminders, headless.md), else exit 4, the scripts' wrong-tool code
     (Design/Testing.md §10.1).
  2. **Directory:** `<Dir>` = `build/<preset>/AgentRuns/<Run>/<Attempt>/`, created empty, then `git init` (a git root
     of its own, so no engine settings or skills apply; Claude Code searches skills only up to the repository root).
     The run's inputs (`Tests/AgentRuns/<Run>/Inputs/`, when present) are copied to `<Dir>/Inputs/`, and their
     absolute path replaces `{{InputsDir}}` in the prompt.
  3. **Isolation:** every `claude` process runs in `<Dir>` with `CLAUDE_CONFIG_DIR=<Dir>/Config` and
     `CLAUDE_CODE_TMPDIR` = `TMPDIR` = `<Dir>/Tmp`, so no user settings, credentials, memory or history are read and
     nothing is written under `~/.claude/` or `/tmp`; with `ENABLE_TOOL_SEARCH=true` (MCP tools load deferred, as in a
     user's session, D97), `--no-session-persistence` (no session or image files), `--max-budget-usd <cap>` (the run's
     recorded cap, step 1) and `--output-format stream-json --verbose`. Every child process of the attempt
     (`claude` and the editor it starts, whose screenshots create a GPU device, the replay's `OnyxEditor run` and the
     pak rerun's `OnyxPlayer`) gets `XDG_CACHE_HOME=<Dir>/Cache`, `MESA_SHADER_CACHE_DIR=<Dir>/Cache/Mesa` and
     `VK_LOADER_LAYERS_DISABLE=~implicit~`, so no cache lands under `~/.cache/` and no user-installed implicit Vulkan
     layer joins it (D110); the replay also gets the rest of the `scenario` label's environment (Design/Testing.md
     §2.3). Managed settings, if the machine has any, cannot be excluded; the precheck's tool list exposes their effect.
  4. **Server:** a generated `<Dir>/.mcp.json` whose `onyx` command is the absolute path of
     `build/<preset>/bin/OnyxEditor` with args `["mcp", "--record", "<Dir>/Recorded.jsonl"]`, so no `ONYX_EDITOR` and
     no `PATH` lookup is involved; `--preset` defaults to the reference preset `linux-clang-debug`, whose environment
     the replay's recorded hashes carry (§14).
  5. **Precheck:** `claude --bare -p --mcp-config .mcp.json --allowedTools mcp__onyx__editor_get_status "<call
     editor_get_status once>"` must report `onyx` as `connected` in `system/init`, no `mcp_server_errors`, every
     registry tool, and a successful call. Every tool in that `system/init` whose name neither starts with
     `mcp__onyx__` nor is `ToolSearch` goes into the run's `--disallowedTools` list.
  6. **Run:** `claude --bare -p "<prompt file>" --mcp-config .mcp.json --allowedTools "mcp__onyx__*,ToolSearch"
     --disallowedTools <list> --permission-mode dontAsk`. `--bare` loads no `CLAUDE.md`, skill, hook, plugin, auto
     memory or `.mcp.json` from any directory (headless.md), so the engine's agent files are excluded by construction;
     `-p` shows no trust or server prompt. `ToolSearch` only loads the deferred `mcp__onyx__*` definitions (mcp.md,
     "Configure tool search"); denying it would switch the run to upfront loading of every schema (D97).
  7. **Checks:** the run's `system/init` lists only `mcp__onyx__*` tools and `ToolSearch`; the transcript holds no other
     `tool_use` and no `permission_denials`; the final result is a success; the run's own pass criteria (Roadmap) hold.
     A criterion that compares a `player_run` `StateHash` with the editor's is like with like (D111): it applies
     directly where the result says `HashComparable: true`, and where the export carries a runtime of another toolchain
     (a bundled `Package.py` runtime) `AgentRun.py` (from WP 10.4) reruns the export's pak with the tested build's own
     `OnyxPlayer`: `--project <pak>` plus every hash-relevant argument that `player.run` built for the agent's call
     (Design/Export.md §8: `--headless --frames --seed`, `--width`/`--height` when set, `--input`, `--fixed-dt` when
     `FixedTimestep` is not 0, `--tests` when `RunTests` is true; never `--screenshot`), and compares that hash instead.
  8. **Records** (`--output DIR`, default `Tests/AgentRuns/<Run>/`): `Attempts/Attempt<n>/Transcript.jsonl` (repository
     root replaced by `<repo>`; never the credential or the config directory) and `Attempts/Attempt<n>/Report.json`
     (PascalCase folders, lint F6), an `AgentRunReport` with the fields `Attempt`, `BuildID`, `ClaudeCodeVersion`,
     `Criteria[{Detail, Name, Passed}]`, `EstimatedCost` (US dollars, Claude Code's own `total_cost_usd` estimate),
     `FormatVersion`, `InstructionFiles` (workflow runs, D110), `Model`, `PermissionDenials`, `Preset`,
     `ProjectFiles[{Path, SHA256}]` (the project's trackable files, D96: every file under the project directory that the
     project's own `.gitignore` does not ignore, listed with `git --git-dir=<Dir>/Tmp/ProjectFiles.git
     --work-tree=<project> ls-files --others --exclude-per-directory=.gitignore` against an empty repository, so only
     the project's ignore rules apply; each `SHA256` is that of the content `git add` stores for the file in that
     repository's index under the project's own `.gitattributes`, so line endings are normalized exactly as a commit
     normalizes them, D114), `PromptSHA256`, `Result` (`Passed`, `Failed` or `HarnessError`), `Run`, `ToolCalls {ByTool,
     Errors, Total}`, `ToolLoading` (`Deferred` when the run's `system/init` lists `ToolSearch`, else `Upfront`; D97)
     and `Type`. The editor's `--record` output, whose strings already name the first project as `${ProjectDir}`
     (Design/Automation.md §13), becomes the replay scenario `Tests/Scenarios/AgentRuns/<Run>.jsonl` (label `scenario`):
     `AgentRun.py` rewrites every path under `<Dir>/Inputs/` to `${InputsDir}` and, only when the run has inputs, writes
     the `{"Inputs": "../../AgentRuns/<Run>/Inputs"}` directive (D95), so the replay reads the committed inputs; any
     other path under `<Dir>/` becomes `${TempDir}/…`, and a string that still holds an absolute path fails rule F17 and
     the attempt. Its `StateHash` expectations carry the recording environment (D94) and D73 maintains them. Before it
     writes `Result`, `AgentRun.py` checks the replay from a clean tree: it adds a detached `git worktree` of `HEAD` at
     `<Dir>/Replay`, copies the new scenario into it and runs it with the tested build's `OnyxEditor run` exactly as the
     `scenario` label does; the attempt passes only if that replay passes, and the worktree is removed afterwards.
  9. **Attempts** (D69): a gate passes only on the first attempt after the last change to the engine, the
     agent-facing documents (`AGENTS.md`, `CLAUDE.md`, `.claude/**`, `.mcp.json`, `README.md`, `docs/Guides/**`, the
     project template) or the prompt. Each failed attempt is triaged into such a fix or into a known-issue file, which
     also counts as a change; known-issue files and `docs/Decisions.md` entries written after the counted attempt only
     record its outcome and do not void it (WP 12.6). The counted attempt is therefore always the run's last one, and
     no attempt is added after its gate, so later gates' requirements checks read that last attempt (D107). Every
     attempt stays recorded and the phase report lists all of them; a third failed attempt at one gate stops and asks
     the user.
- **Workflow runs** (D71; WPs 12.1 and 12.5, `AgentRun.py workflow repository|project`): the preconditions, isolation,
  budget, attempts and records above, but no `--bare`, `--mcp-config`, `--allowedTools` or `--disallowedTools`: `claude
  -p "Build me a game like Tetris." --permission-mode dontAsk`, so any call that would prompt is denied and recorded.
  `repository` runs in a fresh local clone of the repository (`git clone --local`, checked out at the tested commit) at
  `<Dir>/Checkout`, never a worktree: in a worktree Claude Code reads `.claude/settings.local.json` and keys workspace
  trust at the main checkout's root (settings.md, permissions.md), which would bring the user's own local settings and
  approvals into the run. The clone's own untracked `.claude/settings.local.json`, written by `AgentRun.py` as `setup`
  writes it for a user, holds `ONYX_EDITOR` = the tested build's editor, so the session loads `CLAUDE.md`, `AGENTS.md`,
  the skills, `.claude/settings.json` and `.mcp.json` as a user's does. `project` runs in a project scaffolded by
  `OnyxEditor run` (`project.create` with agent files) and made its own git root. In both, `<Dir>/Config/.claude.json`
  records workspace trust for the session's repository root (`projects["<root>"].hasTrustDialogAccepted`,
  permissions.md), standing in for the user's one interactive trust acceptance. Because these runs load memory files,
  the isolated user settings `<Dir>/Config/settings.json` list in `claudeMdExcludes` the absolute paths of `CLAUDE.md`,
  `CLAUDE.local.md`, `.claude/CLAUDE.md`, `AGENTS.md`, `.claude/AGENTS.md` and `.claude/rules/**` in every directory
  above the session root up to `/` (the main checkout's own files for `repository`, the engine's for `project`, and
  anything above the repository), and register an `InstructionsLoaded` hook that appends each loaded instruction file to
  `<Dir>/InstructionFiles.jsonl`. The hook fires for every `CLAUDE.md` and for an `AGENTS.md` that a `CLAUDE.md`
  imports, as both session roots' `CLAUDE.md` do, but not for an `AGENTS.md` read through the Project instructions
  setting (memory.md). The report lists the files with the repository root written as `<repo>`, as in the transcript;
  the session root's own `CLAUDE.md` must be among them, else the attempt is a `HarnessError` (a hook that never ran,
  under a managed `allowManagedHooksOnly` or `disableAllHooks`, cannot pass with an empty list), and a run fails if one
  lies outside the session root, except a managed policy `CLAUDE.md`, which no setting can exclude (memory.md; D110). A
  run passes with no `permission_denials`, the project created (under `Games/<Name>/` for `repository`), its
  `Test.Case`s passing in `play_step` (`Tests.Total` > 0, `Failed` = 0), and an export whose `player_run` passes.

## 13. Rendering conventions

### 13.1 Coordinates and units
Right-handed, +Y up, −Z forward (cameras, lights, `GetForward()`), metres; glTF needs no conversion. NVRHI's viewport is
Y-up, so projections have no Y flip; `GLM_FORCE_DEPTH_ZERO_TO_ONE`; CCW front faces (`frontCounterClockwise = true`).
The main camera uses reverse-Z (clear 0, GREATER), shadows standard Z (clear 1, LESS; NVRHI's comparison samplers are
fixed to LESS); `depthClipEnable = true` always and `VK_EXT_depth_clip_enable` is never enabled (RHI D7). ImGuizmo
receives a standard-Z twin of the reverse-Z projection (same x, y and w rows), because its behind-camera test assumes
standard Z (Design/Editor.md §6.2). Lights are photometric: directional in lux, point and spot in candela,
environments in cd/m²; exposure is EV100 with pre-exposure.

### 13.2 Colors (D15)
Authored colors are sRGB-encoded 0–1 values; intensities carry magnitude. The renderer converts with the exact piecewise
sRGB EOTF when filling GPU constants; `MeshRenderer.Tint` is packed as sRGB RGBA8 into `ObjectData`. Unlit, emissive
and background colors are exposure-independent and are tonemapped with the frame (PBR Neutral shifts linear values above
0.08 down by up to 0.04; `None` reproduces them exactly). Output: `ViewportColor` RGBA8_UNORM holding sRGB-encoded
values with TPDF dither; the swapchain is `B8G8R8A8_UNORM` or `R8G8B8A8_UNORM` + `SRGB_NONLINEAR`; never `copyTexture`
RGBA into BGRA.

### 13.3 Binding and descriptor-set convention (final)

| Set | Name | Bound by | Contents |
|---|---|---|---|
| 0 | View | shadow, prepass, lit, sky, transparent, debug lines, debug views, overlays (picking, selection mask, collider lines) | 0 `ViewConstants` (volatile CB), 1 `ObjectData[]`, 2 `InstanceIndices[]` (SSBOs) |
| 1 | Material | lit, transparent, debug views; depth passes, picking and the selection mask for Mask items only (alpha-tested like the prepass) | 0 `MaterialConstants` (static CB), 1–5 textures, 6–10 their samplers |
| 2 | Lighting | lit, transparent, sky, debug views | 0 `LightingConstants` (volatile), 1 punctual lights, 2 cluster masks, 3 CSM array, 4 spot atlas, 5 irradiance cube, 6 prefiltered cube, 7 DFG LUT, 8 AO, 9 exposure, 10 shadow-compare sampler, 11 linear-clamp sampler |
| 3 | Reserved | — | Future bindless table |
| 0–1 | Pass-local | fullscreen, compute, UI, ImGui, debug lines, overlays | Own resources in set 0, or in set 1 when the pipeline also binds View and no Material set (debug lines, grid); ImGui: texture in set 0, sampler in set 1 (RHI §8.2). The sky binds View + Lighting (prefiltered mip 0 is the source) |

Rules: `registerSpaceIsDescriptorSet = true` everywhere with zero `VulkanBindingOffsets`, so GLSL `set`/`binding` equal
NVRHI `registerSpace`/slot; slots are unique per set across resource types (asserted; NVRHI checks only per type); at
most one push-constant item (≤ 128 B, NVRHI slot `b15`) and only in pass-local pipelines; scene passes index per-draw
data through `startInstanceLocation`. Binding sets are created at load or resize, never per draw, and every binding-set
cache evicts. A GPU test reflects every compiled shader (glslang) against the C++ layout tables: each statically used
binding must exist in its pipeline's layout with the same kind, array size and a covering stage visibility, and one
probe shader per shared set include, using every binding, must equal its layout table (Design/RHI.md §15).

```cpp
namespace Onyx {

	enum class DescriptorSet : uint32_t { View = 0, Material = 1, Lighting = 2, Reserved = 3 };
	constexpr uint32_t MaxPushConstantSize = 128; // NVRHI c_MaxPushConstantSize
	constexpr uint32_t PushConstantSlot = 15;     // NVRHI b# register; never used by a constant buffer
	constexpr uint32_t MaxFramesInFlight = 2;

	// std430 mirror of ObjectData in Onyx/Shaders/Include/Scene.glslh; one per visible renderable per frame.
	struct ObjectData
	{
		glm::mat4 World;
		glm::mat3x4 NormalWorld; // Inverse-transpose of World's 3x3, columns padded to vec4
		uint32_t EntityID = 0;   // Picking and debug views: EnTT entity index + 1 (Scene::GetEntityIndex); 0 = none
		uint32_t Flags = 0;      // Mirrored (det < 0), CastsShadows, ReceivesShadows
		uint32_t Tint = 0;       // MeshRenderer.Tint as sRGB RGBA8
		uint32_t Padding = 0;
	};
	static_assert(sizeof(ObjectData) == 128);

}
```

### 13.4 Shaders
GLSL 460 in `Onyx/Shaders/<Area>/<Name>.{vert,frag,comp}` and `OnyxEditor/Shaders/<Area>/`; includes are `.glslh` with
`#ifndef` guards (glslang ignores `#pragma once`, Assets G3) under virtual roots (`#include "Onyx/Include/Scene.glslh"`;
roots `Onyx` = `Onyx/Shaders/`, `OnyxEditor` = `OnyxEditor/Shaders/`, `OnyxTest` = `Onyx/Shaders/Test/`).
`ox_add_shader_directory(TARGET ROOT DIR [EXCLUDE <subdirectory>…])` globs the stage files (no shared shader list); an
optional sidecar `<Name>.<stage>.variants.json` (Type `ShaderVariants`) declares variants and defines, ≤ 8 per shader
(lit {Opaque, Mask, Blend} × {Lit, Unlit}; depth {Opaque, Mask}). Output:
`<bin>/Resources/Shaders/<Root>/<Area>/<Name>[.<Variant>].<stage>.spv`; depfiles go to `<build>/ShaderDeps/`, never into
`Resources/`. Only the `Onyx` root ships in exports. Lighting features live in include files (`IBL`, `Shadows`,
`AmbientOcclusion` `.glslh`) that start as neutral stubs, so adding a feature never edits the lit shader. Explicit
`layout(set, binding)` always; std140 for uniform blocks, std430 for buffers and push constants; every C++ mirror struct
has size/offset `static_assert`s; prefixes `a_ v_ u_ o_` (CodeStyle §6), enforced by tools: the binding-reflection test
asserts the prefix of every reflected input, output, uniform block, sampler and texture, and `CheckFiles.py` rule F12
checks PascalCase function names; prepass and lit shaders declare `invariant gl_Position`. NaN and Inf tests use bit
patterns (`floatBitsToUint`), never `isnan`/`isinf`, which MoltenVK's default fast math may remove.

### 13.5 Pipeline summary and rules
Clustered forward+ with depth prepass, MSAA 4x, RGBA16F HDR, GTAO, stable CSM with tent PCF, CoD:AW bloom, PBR
Neutral/AgX/None (Rendering §0-§11; pass list in `docs/Design/Renderer.md`). Presets `Low`, `Medium`, `High` (default),
`Test` (lavapipe goldens); MSAA requests clamp to the highest count the device's masks report at or below the request
(lavapipe: 1/4/8 in Mesa main, 1/4 in older releases), and prewarming skips unsupported counts. Every NVRHI resource has
a `debugName`, every pass a `beginMarker`. One `Renderer` per device holds the shared resources (GPU asset cache, IBL
cache, fonts and glyph pages, samplers, pipelines); one `SceneRenderer` per output (player window, editor scene view,
game view, screenshot) owns its targets and per-view history (clusters, cascades, exposure): views share memory, not
results. GPU timers come from the one device-wide `GPUTimerPool` (D60): each `SceneRenderer` names its scopes
`<Output>/<Pass>`. Shadow bias is applied at the receiver (D44). Editor overlays (grid, outline, picking, collider
lines) live in `OnyxEditorLib` behind `IOverlayPass`; entity icons are ImGui draw-list glyphs drawn on top, CPU-picked
first. Debug views: Lit, BaseColor, Normals, Roughness, Metallic, AmbientOcclusion, ShadowCascades, LightClusters,
Wireframe (if `fillModeNonSolid`).

## 14. Determinism

- **Contract.** For builds of one environment (D94: the same platform, architecture, compiler ID and major version and
  math library, whatever their preset or configuration), the same project, seed, `FixedTimestep`, session viewport size
  (D50) and input script, the `StateHash` after every frame is identical in the headless editor (`play.step`), the GUI
  editor (`play.step`, whose game view renders the logical size letterboxed and reports it to scripts) and `OnyxPlayer
  --headless` (project directory or pak), and `play.step(100)` equals 100 × `play.step(1)`. Editor and player of the
  same preset on the same machine must match (tested every runtime phase), and recorded expectations rely on the rest of
  this promise (they compare across presets of the reference toolchain). Across environments exactly one equality is
  required: the release gate's Release editor against the container's GCC 13 Dist runtime (D45), where a mismatch
  blocks the gate (D46): the only exits are a fix or a user-approved `Decisions.md` entry that narrows this contract,
  never a known-issue file alone. The release gate's other Dist parity, the native `linux-gcc-dist` runtime (the host
  compiler with LTO and `OX_DIST`, the same compiler major and glibc as the gate's `linux-gcc-release` editor), is an
  in-environment check that blocks the same way. No other comparison across environments is promised: recorded
  expectations then check self-consistency, and `player.run` reports `HashComparable: false`, so agents and harnesses
  compare like with like (D111).
- **Recorded expectations** (D94). A hash written into a committed file (a scenario's `StateHash` `Expect`) is compared
  only where the running build's environment equals the recorded one: `Platform`, `Architecture`, `Compiler` (ID and
  major version, from `GetBuildInfo()`) and `MathLibrary` (Platform's `GetMathLibraryVersion()`: `glibc 2.44` on the dev
  box, the macOS version, or `UCRT <Windows SDK version>`, because with `/MT` the math functions come from the static
  UCRT of the Windows SDK the build used, Design/Core.md §3.3); `OnyxEditor --version --json` prints them. Elsewhere (CI
  on Ubuntu, another compiler preset, the dev box after a libc update) the scenario runner checks self-consistency, that
  expectations recorded with equal values replay to equal values, and lists the others as `NotCompared`. A recorded
  `player.run` hash takes part (written by the recorder, compared, paired for self-consistency, rewritten by
  `--update-expectations`) only when its run's `Report.Environment` equals the running editor's (D111); otherwise it is
  `NotCompared` and never rewritten. Recording and refreshing use the reference preset `linux-clang-debug`; `--gate
  phase` fails while a committed scenario's environment differs from that preset's on the gate machine (as
  `build/linux-clang-debug/bin/OnyxEditor --version --json` prints it), so a toolchain or libc update forces an
  `env-<date>` refresh with `--update-expectations` (D76) before a phase closes. Live comparisons (editor against a
  player of the same environment, GUI against headless, chunked against unchunked, and the release gate's Dist parity
  above) compare two runs on one machine and always apply.
- **`StateHash`** = FNV-1a 64 (16 hex chars) over a versioned, length-prefixed byte stream (Design/Runtime.md §6):
  canonical runtime-scene JSON; per solid body (owner scene order) the owner UUID, linear and angular velocity and sleep
  state (sensor bodies are excluded: their state follows from transforms the scene JSON already covers); session and
  UUID RNG states; `Session` JSON; frame index and fixed-step count.
- **Rules.** No wall clock in simulation (outside it, Platform's directory mounts read the wall clock only to decide
  whether a cached listing may be reused, and the asset scan of a project directory only to decide which files to
  re-hash, neither of which changes a result, Design/Core.md §3.2, Design/Assets.md §6); one session `Random`
  (xoshiro256**, Onyx-written distributions, never `std::*_distribution`) seeded per play, also behind Lua
  `math.random`; runtime UUIDs from a seeded generator; constant Lua string-hash seed and sort pivot (D63; `pairs()` is
  reproducible over string, number and boolean keys, unspecified over table keys); iteration in scene or creation order,
  never over `unordered_map`; Jolt `CROSS_PLATFORM_DETERMINISTIC`, events and multi-hit results sorted;
  `-ffp-contract=off`/`/fp:precise`; script-visible audio state from the Onyx audio clock in every mode (D36), with
  offline PCM in headless runs; asset loads follow first use, which follows scene order. Hot reload, `script.eval` and
  play-mode edits are outside the contract.

## 15. Player and export

- **`OnyxPlayer`** finds its data without the CWD: `--project <dir|.oxpak>`, else `<exeDir>/<ExeStem>.oxpak`, else, in
  a macOS bundle, `<exeDir>/../Resources/Game.oxpak` (a literal file name; a project directory must already be cooked:
  the player never imports). It reads `Project.oxproj` plus user overrides from `<OS config
  dir>/<GameName>/Settings.json` (interactive only: resolution, fullscreen, VSync, quality, and `OutputVolume`, which
  only scales the output and never replaces `Audio.MasterVolume`, D58) and runs the start scene with `--seed`, else seed
  0 when headless, else a logged OS CSPRNG seed; a headless run's viewport is `--width`/`--height`, else
  `ProjectSettings.Window` (D50); a windowed run's logical viewport is its framebuffer divided by its pixel ratio, which
  equals `Window` until the user resizes (D89); `Application.Quit(code)` exits with `code` (0–255) after the frame that
  requested it has rendered. A startup failure exits 3 with a stderr line; before a device exists an interactive player
  also shows a native error dialog (Platform `ShowErrorDialog`: `MessageBoxW` on Windows, `CFUserNotification` on macOS,
  nothing on Linux), and once a device exists an error screen. **Verification mode** (also in Dist; no sockets, no
  editing): `--headless --frames N --fixed-dt S --seed N --input F.oxinput --screenshot N:path --report R.json
  --checkpoint-interval N --coverage --tests --gpu cpu|none|…` (`none`: headless only, no screenshots) writes a
  `PlayerReport` `{BuildID, EngineVersion, Environment, Frames, Seed, StateHash, Checkpoints, ExitCode, ErrorCount,
  Errors, ScriptErrors, Tests, Screenshots, ValidationMessages, Performance?, Coverage?}` (`Tests` = the Test API
  report; `Environment` = D94's four fields, which `player.run` compares with the editor's to report `HashComparable`,
  D111). `--tests` (verification mode only) runs the project's `Test.Case`s (D90); without it they register nothing and
  `Tests` is empty, so an interactive run of an exported game never runs its developer's harness. `--version [--json]`
  (adds `BuildID`, `Configuration`, `Environment`, `Platform`, `FormatVersions`) and `--help` print and exit 0. **Exit
  codes**, in precedence: 2 usage; 3 startup (no data, corrupt pak, bad `Project.oxproj`, start scene, device, window);
  1 any error-level log entry or, with `--tests`, a failed or still-pending test case; then the `Application.Quit` code;
  else 0.
- **`project.export {OutputDirectory, PlayerRuntime?, Overwrite, SaveFirst}`** resolves the runtime first, refreshes and
  validates (start scene set, every scene loads, every script compiles, no missing reference; any error refuses; an
  unsaved scene refuses unless `SaveFirst`), cooks every asset under `Assets/` (no closure pruning: scripts load by
  path), writes the deterministic pak (`Project.oxproj`, `AssetRegistry.json`, project files, cooked products as
  `Cooked/<SHA-256 of the bytes>.<ext>`, and the runtime's `Engine/` resources: `Shaders/Onyx/**`, environments, fonts),
  copies the resolved runtime renamed to the game name, collects `LICENSES/`, writes `ExportManifest.json` beside the
  distributable (engine version, build ID, runtime config, game version and build from `ProjectSettings.Publishing`
  (D66, also the macOS `Info.plist`), `Distributable` with `Reasons`, files with SHA-256), smoke-runs the export
  headless for 3 frames without `--tests` (it proves the game starts; `player.run` runs the tests) and publishes by
  rename (a failure keeps the previous export).
- **Runtime resolution:** `PlayerRuntime` param or editor preference → `<editorDir>/Runtimes/<Platform>/` (Dist,
  produced by `Scripts/Package.py`; on Linux inside a digest-pinned `ubuntu:24.04` podman container whose storage stays
  in `.cache/containers/` (D45, U3), glibc ≤ 2.39 checked by `CheckGlibc.py`; holds the plain `OnyxPlayer[.exe]` (plus
  `libMoltenVK.dylib` on macOS, D84), `Resources/` and `RuntimeManifest.json`) → the dev build's sibling `OnyxPlayer`
  with a warning and `Distributable: false`. Engine version, build ID and format versions must match (`--version
  --json`; its `Environment` is read and never compared, so a runtime of another toolchain stays resolvable, D111).
  `AgentRun.py setup --preset P` runs `Package.py --install-to build/P/bin` whenever `Package.py` can produce a runtime
  (on Linux in the release container, D45; natively on Windows and macOS), so agent-built exports resolve the bundled
  runtime and are distributable (Roadmap 12.5); the agent guide and the final demo run it with a preset that no gate
  builds (the final demo's `linux-clang-release`, Roadmap 12.4, Phase 12), because every gate removes `bin/Runtimes/`
  from the build directory of each preset it runs (§16.6); where the container path cannot run (D46), Linux exports say
  `Distributable: false` and the container cases are user-accepted `NotVerified` items.
- **Layouts** (Assets §6): Linux `<Name>/{<Name>, <Name>.oxpak, LICENSES/}`; Windows `<Name>/{<Name>.exe, <Name>.oxpak,
  LICENSES/}` (UTF-8, long-path manifest), no loader; macOS `<Name>.app/Contents/{MacOS/<Name>,
  Frameworks/libMoltenVK.dylib, Resources/{Game.oxpak, LICENSES/}}`, assembled by the exporter from the runtime's plain
  player and dylib (D84; the dylib is copied unchanged, D100) and ad-hoc signed with `/usr/bin/codesign`, dylib first.

## 16. Testing conventions

### 16.1 Executables and labels

| Label | Runner | Contents | Device |
|---|---|---|---|
| `unit` | `OnyxUnitTests` | CPU tests of every engine module and OnyxTools; Physics hashes, offline audio PCM hashes, Lua VM and bindings | none |
| `editor` | `OnyxEditorTests` | Every command in-process (success, validation, errors, undo law); undo property test; transports, MCP, CLI against a child `OnyxEditor` | none |
| `gpu` | `OnyxGPUTests` | Device, swapchain (GLFW Null), readback, timers, binding reflection, numeric renderer tests, ImGui backend, picking, GUI smoke test and GUI-editor parity | lavapipe |
| `golden` | `OnyxGoldenTests` | Image tests (Rendering §12) incl. editor overlays and UI | lavapipe |
| `scenario` | `OnyxEditor run` per `Tests/Scenarios/**/*.jsonl` | End-to-end agent workflows with `Expect` ops | lavapipe for screenshot steps |
| `feature`, `export` | `OnyxSystemTests` | Feature Test via editor and player, export, parity, packaging layout, Trifall regression | lavapipe |
| `coverage` | `Scripts/CheckCoverage.py` (CTest fixture cleanup, runs last) | The four gated kinds and the feature matrix of §16.5 | none |
| `lint`, `vendor` | Scripts | Format, tidy, layering, file hygiene, agent documents (D48), pre-commit and review-record self-tests (D47), no `FetchContent`, `Vendor.py verify` | none |
| `packaging`, `perf`, `fuzz` (opt-in) | Scripts, `OnyxPlayer`, libFuzzer | Dist parity, symbol scan and licenses with the native Dist runtime; the container runtime's glibc ceiling and distributable export (D45; `NotVerified` where the container path cannot run, D46); RX 9070 XT budgets; fuzz corpora | varies |

Tests register per case with `doctest_discover_tests` (never `ADD_LABELS`; scalar properties only, the list-valued
environment and sanitizer options through an Onyx CTest script after discovery, D82). Files mirror their sources
(`Tests/Unit/<Module>/<Type>Tests.cpp`, `TEST_SUITE("<Module>")`, cases `"<Type>: <behaviour>"`); a
`Runtime/Systems/<X>System` bridge is tested with its module (`Tests/Unit/{Physics,Audio,Script}/`). Tests use fixed
seeds, never the wall clock, and write only to `build/<preset>/TestOutput/`. Outside Dist, Platform enforces that for
test processes and the Onyx children that inherit their environment (docs/Decisions.md, "2026-12-14 — Test write
guard and root refusal (2.amend-4)"): CTest sets `ONYX_TEST_WRITE_ROOTS` to `TestOutput/` (TestMain sets it when it
is unset or empty, and a parent may only narrow it), and the test write guard ends the process with one Critical line
and `std::abort()` before a Platform call creates, changes or removes anything outside that directory, the path resolved
as the OS call will resolve it (Design/Testing.md §2.3). `FileSystem::Remove`, `RemoveAll` and `Move` refuse, with
`InvalidArgument` and by the text rules of every OS at once, a path that names the root of a file system or a drive's
working directory, or that lies in the Windows device or NT namespace (Design/Core.md §3.1), and tests follow the
safety rules S1–S4 of Design/Testing.md §3. Any Error or Critical log entry that no `LogCapture` expects fails the
test, so error paths are tested on purpose. Child processes of a test executable run
`<executable> --onyx-helper <name>` (helpers registered by test files, dispatched by `Tests/Support/TestMain.cpp`). The
exceptions are two test-only executables under `Tests/Tools/`, a root no test executable globs: `OnyxFakePlayer`
(`Tests/Tools/FakePlayer/`, WP 10.1), a stand-in that the code under test finds and spawns by file name, plays
`OnyxPlayer` in the exporter's and `player.run`'s in-process tests; `OnyxSanitizerProbe` (`Tests/Tools/SanitizerProbe/`,
WP 2.4) is configured as a `HOST_TOOL`, which no test executable is, so the sanitizer self-test can observe the
host-tool defaults of D98.

### 16.2 GPU tests and validation
CTest sets `VK_LOADER_DRIVERS_SELECT=*lvp*`, `VK_LOADER_LAYERS_DISABLE=~implicit~` and `LP_NUM_THREADS=4`; the fixture
selects `driverID` 13 with the Khronos layer, sync validation and the NVRHI wrapper, snapshots the counters per case,
and fails the case on **any** warning or error. The two loader filters make the loader report each ignored driver and
each disabled implicit layer as a WARNING (type GENERAL, `pMessageIdName` "Loader Message"; three on the dev box,
measured with the swapchain probe): `ValidationSink` logs exactly these notices at Info through a data table of
patterns, and every other loader warning still fails (D81; the RHI §15 meta-tests prove both halves). A missing
validation layer fails; a missing lavapipe returns 77 (SKIP), which `--ci` and every gate turn into a failure.
`ONYX_VALIDATION_ABORT=1` aborts on the first message.

### 16.3 Golden images
Rendering §12: 256² per feature, 640×360 for scenes, MSAA 4x, `Test` preset; a pixel is bad above 4 (8-bit display
space); fail if bad pixels > 0.2 % or mean error > 0.5; failures write `.actual.png` and `.diff.png`.
`ONYX_UPDATE_GOLDENS=1` rewrites goldens and still fails (an update run is never green). Goldens that a WP's code
change produces or changes belong to that WP's squash commit, whose body names the suites, the reason and the Mesa
version, and whose reviewer opens every `.diff.png`; a separate `Tests: Update <Suite> goldens` commit
(`Work-Package: env-<date>`, its own review record) exists only for environment refreshes (Mesa or LLVM updates) with
no code change (D75). Each golden image has a manifest sidecar (`<Name>.json`, Type `GoldenManifest`, so parallel
updates never share a file) recording lavapipe's `driverInfo` (a mismatch warns); CI runs goldens only in a container
whose Mesa matches it. A golden comparison inside a `feature` or `export` case (the Feature Test's final frame) runs
only where lavapipe's `driverInfo` equals the golden's manifest; elsewhere it writes the image, records
`GoldenNotCompared` in `Summary.json` and the case decides on its other criteria (D94). The `packaging` repeats of the
parity procedure (Dist and container runtimes) compare checkpoints and the final hash only, never the image. The
`golden` label always
compares, so a Mesa update on the dev box shows there (a warning, and a failure where pixels moved) until an
`env-<date>` refresh updates the manifests.

### 16.4 Feature Test
`Tests/FeatureTest/` is a real Onyx project (`Window` 640×360, so the session viewport matches the scene goldens,
D50): `Second.oxscene` is the scene-switch target, and one script per API area (`Assets/Tests/<Area>Tests.lua`)
registers `Test.Case`s that run as coroutines across frames (`Test.WaitFrames`). Every case records at least one
passing check (D78), and every binding call in a case is followed by a check of its observable effect (skills
`onyx-add-script-api`, `onyx-review`).
- **Presence** (D54) in `FeatureTest.oxscene`, per (component, field): every registered component appears on at least
  one entity active in the hierarchy; every field holds a non-default value on at least one instance; every enumerator
  of every enum field appears on some instance. Inactive entities may carry the extra non-default copies, so they never
  take over: the primary camera keeps `Primary = true`, the first `Environment` keeps `ShowSkybox`, the first
  `PostProcess` keeps `AmbientOcclusion` and bloom, the first `AudioListener` stays active, and the visible meshes and
  lights keep shadows on.
- **Behaviour** (D93). Presence and coverage prove that a feature is reached; `Tests/FeatureTest/FeatureMatrix.json`
  (Type `FeatureMatrix`, `Rows[{Feature, Tests[]}]`) names, per feature, the tests that assert its behaviour. Its
  universe comes from the engine, never from the matrix: every `<Component>.<Field>` of `component.list_types`, every
  `<Component>.<Field>=<Enumerator>`, both `<Component>.<Field>=true` and `=false` of a boolean field, `<Component>` for
  field-less components, `Import:<extension>` for every source extension of the asset-type table (Design/Assets.md §2.1)
  and `Render:<Pass>` for every pass of the frame pass list (Design/Renderer.md §5), the last two read in-process by the
  Feature Test harness, which writes them as `Coverage/FeatureUniverse.json` (WP 10.4, Design/Testing.md §6.3). An entry
  is one of three kinds: a CTest name or glob (a unit, numeric GPU, golden-label or system test), `Golden
  <Suite>/<Name>`, or `FeatureTest <case name>` (a Lua `Test.Case` that must end `Passed` in the editor and player main
  runs). A field or value whose effect is observable (`ExposureMode=Automatic`, `Projection=Orthographic`,
  `ContinuousCollision=true`, `Spatial=false`) must name a test that observes the effect; a set-then-get round trip is
  not one (`onyx-review`).
- **Final frame** (the screenshot after 3,000 frames, golden `System/Feature/Final`, 640×360) shows: an instantiated
  `Tiny.glb` node hierarchy (parent and child nodes, embedded texture) on a floor; a shadowed directional light and a
  shadowed spot light, both casting visible shadows; a point light; the IBL skybox; GTAO and bloom on; a `UIText` and a
  `UIImage`.
- **Runner** (frame indices of D51, `Time.GetFrameCount()`; D92): in each stage the runner registers exactly one case.
  `Runner: Main` waits until it is the only pending case, then calls `Scene.Load(Second)`; `Runner: Second` waits until
  the fixed frame 2,899, then calls `Scene.Load(FeatureTest)`; `Runner: Final` waits until the fixed frame 2,999, the
  last of a 3,000-frame run (which still renders), then calls `Application.Quit(0)`. Each checks
  `Session["FeatureTest.Stage"]` and `Time.GetFrameCount()` and returns in the same frame, so it has ended `Passed`
  before its call takes effect at step 8, and no case is pending then. The effects are checked by the next stage's
  cases (`Session`, RNG states and the frame counter survive the switch) and by the harness (`StopReason: Quit`, exit
  code 0). A runner case that reaches frame 2,899 while another case is pending calls `Application.Quit(1)` and fails.
  The Final stage registers only its runner case. Checkpoints and the golden never move when cases change length.
- **Runs** (all with tests on: `play.start {RunTests: true}`, `OnyxPlayer --tests`, D90). The main runs (seed 1234,
  headless, viewport 640×360, through editor `play.step` and `OnyxPlayer`, directory and exported pak) pass only with no
  error logged, every case passed, the screenshot after 3,000 frames matching its golden (where §16.3's driver rule
  allows the comparison), one `StateHash` at every checkpoint, and (editor run) `audio.get_state.Listener.Entity` naming
  the scene's first active `AudioListener`, which Lua cannot observe. The editor run reads its counts from the final
  `play.step` result and its case statuses from `play.get_state {IncludeTestCases}` after the game's quit has stopped
  the session (D102), so `Runner: Final`, still pending at frame 2,900, is read as `Passed`. A separate editor-only
  error-path session covers what the main runs cannot contain: `Log.Error` (one expected error, called inside a passing
  case whose effect the harness checks) and hot reload with `OnReload`. The **`--gpu none` variant** (D92) is the same
  three-process set with `--gpu none` and no screenshot: the editor main run, the player main run and the error-path
  session. It runs on every platform, including the Windows and macOS CI jobs, and passes with every case passed, no
  error in the main runs and exactly the one expected error in the error-path session, equal checkpoint hashes, and 100
  % of the three Lua coverage kinds and `AssertedBindings` over the set's dumps; only the final golden needs a GPU. An
  interactive run of the exported Feature Test (windowed on GLFW Null, 300 frames, no `--tests`) logs no error and exits
  0 (D90).

### 16.5 Coverage gates (no allowlist)
Coverage dumps (Core's `CoverageDump`, one file per kind and counting process, each embedding its ID universe) come
from two sources: `Commands` from the in-process test executables (OnyxEditorTests, OnyxGPUTests, OnyxSystemTests:
successful handler runs), and the three Lua kinds from the Feature Test runs, recorded by their harness (editor
`script.get_api_coverage`, player `PlayerReport.Coverage`). `CheckCoverage.py` (a CTest fixture cleanup) merges them
and requires every ID of every gated kind (D53) at least once, counted on entry after argument conversion:

| Kind | IDs |
|---|---|
| `Commands` | Every registered command (a successful handler run in an in-process producer; every command-implementing WP owns such a test path, Roadmap §0) |
| `LuaBindings` | Every function, method, constructor and operator overload; every non-component usertype field `@Get`/`@Set`; every constant as `<Table>.<Name>@Get` (`Vec3.Up`, `Quat.Identity`; enum tables such as `Key` are data, not bindings); every callback dispatch |
| `ComponentFields` | `<Component>.<Field>@Get` and `@Set` for every `TypeInfo` field of every registered component |
| `Components` | `<Component>@Add`, `@Remove`, `@Has` and `@Access` for every registered component, counted per component name inside `Entity:AddComponent`, `:RemoveComponent`, `:HasComponent` and the `entity.<Component>` accessors |
| `AssertedBindings` (gated from Phase 10, D78) | Every ID of the three Lua kinds except `Callback.*`, counted only when entered inside a `Test.Case` that ended `Passed` with at least one check (each Lua dump's `Asserted` map, D101); callbacks are asserted through the effects their cases check |

**Feature matrix** (gated from Phase 10, D93): `CheckCoverage.py` also fails when a universe ID has no row, a row names
no entry, a CTest entry is absent from `ctest --show-only=json-v1` (a glob matches nothing), a `Golden` entry has no
image, or a `FeatureTest` entry names a case absent from the main-run records; `RunTests.py` then fails the gate when an
entry did not pass in that gate: a CTest entry in the gate's JUnit files (a Passed result in at least one and no other
result in any), a `Golden` entry in a `CheckGolden` result (`Compared` and `Passed`) written by a case that passed in
that gate, a `FeatureTest` entry in every main-run record. The main-run records are the
`Coverage/TestCases.<Producer>.<pid>.json` files (Type `TestCaseRecord`: `{MainRun, Pid, Producer, TestCase, Tests}`)
whose `MainRun` is true: the harness writes one for each editor and player main run of `FeatureTest: editor play.step
run passes`, `FeatureTest: OnyxPlayer --project run passes` and `FeatureTest: --gpu none run passes`, while the
error-path sessions record theirs with `MainRun: false`, so they never decide a `FeatureTest` entry (Design/Testing.md
§3, §6.3). Whatever cannot run headless gets a headless implementation (headless `play.resume` clears `Paused`; frames
still advance only through `play.step`). **Law tests:** component law (non-default field values survive JSON, play copy,
schema validation and Lua get/set), undo law (per undoable command), undo property test (1,000 seeded sequences), budget
law (every command's examples on a large generated fixture project fit their result budget, D79).

### 16.6 Static checks and runner
clang-format and clang-tidy run at the major version pinned in `Scripts/ToolVersions.json` (others are refused):
`readability-identifier-naming` from CodeStyle §1 as errors, plus `bugprone-*` (without
`bugprone-easily-swappable-parameters`), `performance-*` (without `performance-enum-size`), `modernize-use-override`,
`cppcoreguidelines-pro-type-cstyle-cast` and `misc-use-internal-linkage` (file-local helpers); clang-tidy classifies
file-scope statics as globals, so namespace-scope variables accept `s_` or `g_` and review checks the meaning;
`Tests/Lint/NamingSamples/{Good,Bad}.cpp` prove the config. `Scripts/RunTests.py` has two run forms (Design/Testing.md
§10.1): `[--preset P] [--labels …] [--tests …] [--ci]` (preset `linux-clang-debug` by default) builds, runs CTest
(JUnit) and writes `TestOutput/{JUnit.xml,Summary.json}`; `--gate wp|phase|release [--keep-going]` takes no `--preset`,
`--labels` or `--tests` (a usage error, exit 2), implies `--ci` and runs the steps below, each writing them to its own
`TestOutput/Gate-<gate>-<n>/` (n = the step's index), so two steps of one preset never overwrite each other (D106).
Gates: `wp` = `linux-clang-debug` all default labels + `linux-gcc-debug` `unit`; `phase` = `wp` + `linux-gcc-release`
all default labels + `linux-clang-asan` (`unit editor` with LeakSanitizer; `gpu scenario feature` with `detect_leaks=0`,
D61) + `linux-clang-tsan` (`unit editor`), the two sanitizer presets configured in fresh build directories
(`build/linux-clang-{asan,tsan}` emptied first but for the other gate's step directories, whose JUnit files that gate's
record lists), so every phase gate proves that they build from clean, build-time tool runs and test discovery included
(D98); `release` = `phase` + `linux-gcc-dist`, then, with `build/Runtimes/Linux/`
removed first, `python3 Scripts/Package.py --platform linux --container podman --no-install` (D45: it builds the tested
tree's container runtime there, which the container cases check and export with, and installs it beside no editor, so
an export that names no `PlayerRuntime` still resolves the editor's sibling `OnyxPlayer`, §15), then `packaging` (whose
Dist/Release parity cases block on any `StateHash` mismatch, D46), `perf`, 10-minute fuzz runs, run at every phase gate
whose due set holds Phase 10 (D116).
A selected label with no registered test is allowed only until the WP that first registers a test with
it (Design/Testing.md §2.1) appears in a `Work-Package:` trailer on `main` or is the WP under test; after that it fails
its step, so a label can never empty silently, and a step whose labels all have none is recorded as `Empty`, with
`"JUnit": null` and no CTest run (D106). Every gate implies `--ci` (skips fail; the only exception: when that
`Package.py` step exits 3 because rootless podman is unavailable or the pinned image or snapshot is unobtainable,
`--gate release` records each container case that then skips as `NotVerified` with that reason, D46; any other
`Package.py` failure fails the gate, as does a container case that skips after the runtime was built). Every gate first
checks that the checkout's `core.hooksPath` is `.githooks` and removes `bin/Runtimes/` from the build directory of each
preset it runs (a runtime that `Package.py`'s default install or `AgentRun.py setup` left beside an editor would be
resolved before the tested build's own player in the `export` cases, Design/Export.md §5, §17), and records
`{Gate, NotVerified, Result, TreeHash, Steps}` (Type `GateRecord`; each step with its preset, labels, counts, result,
`Empty` flag and JUnit path; `NotVerified` lists the container cases a release gate could not run, each with its
reason) under `$(git rev-parse --git-common-dir)/onyx/gates/`; `TreeHash` is `git write-tree` of the working tree
staged into a temporary index (`GIT_INDEX_FILE`), so the real index is untouched and the record names exactly the
tested content (D47). Every GCC step links with GNU ld (D83), so static-library order errors surface on the
dev box, and before running tests `RunTests.py` checks over `ctest --show-only=json-v1` that every registered test of
each label carries the environment list and sanitizer option set that its generated `<Target>-<Label>-Properties.cmake`
assigns (D82). After the CTest steps a gate fails when an entry of `Tests/FeatureTest/FeatureMatrix.json` did not pass
in that gate (§16.5; from Phase 10, D93), and `--gate phase` also fails while a committed scenario's recorded
environment differs from the reference preset's, which `build/linux-clang-debug/bin/OnyxEditor --version --json` prints
(D94). **Requirements check** (D93, D107): `python3 Scripts/RunTests.py --check-requirements [--phase N]` runs after the
phase's agent run and `--fetch-ci`, before the `N.gate` commit (D116, Roadmap §0), and fails unless every due proof of
`docs/Requirements.md` holds. A proof is due when its own `(N)`, or else its row's `Closes`, is a phase in the due set:
the phases with a `phase-<k>` tag plus the phase being closed (`--phase`, default the `Phase:` trailer of `HEAD`), so a
phase order the user changed (Roadmap §0) never demands unbuilt work, and once due a proof stays due. The records read
are the `phase` `GateRecord` of `HEAD`'s tree and, whenever Phase 10 is in the due set, its `release` one (D116); a
record that is missing, failed or names another gate or tree than its file name, or a JUnit file it lists that is
missing, fails the check. The proof kinds: a CTest name, or a glob in `fnmatch` syntax (case-sensitive; a `*` or `?`
anywhere makes a glob), holds when `ctest --show-only=json-v1` of the presets of the records' steps lists it (a glob
at least once) and every test it lists has a Passed result in at least one JUnit file that the records list and no
other result in any (an `Empty` step lists `"JUnit": null` and is skipped); `Golden <Suite>/<Name>` when its image
exists and a `GoldenResult` `TestOutput/Golden/Results/<Suite>/<Name>.json` of a preset of those steps records
`Compared` and `Passed` and names a `TestCase` that passed in that preset's step, so a stale result file never counts;
`AgentRun <Run>` when the run's last attempt says `Passed` (the attempt its gate counted: every failed attempt is
followed by a change, D69, and no attempt is added after that gate); `CI <job>` when `TestOutput/CI/<job>.json`
(`RunTests.py --fetch-ci`, D108) shows the job passed for `HEAD`; `Decision <text>` when a `docs/Decisions.md` heading
contains the text. **Acceptances** (D46): from the working tree that the `N.gate` commit then records (§17.4), the
check reads the user's `NotVerified` acceptances, the `Scripts/ToolVersions.json` `NotVerified` entries, each citing
the `docs/Decisions.md` heading of the user's acceptance (read, like a CI job's `KI-N-<n>` file, from the working tree;
an entry whose heading is missing fails the check, an accepted CI job also needs a result for `HEAD` that is no
success, and an acceptance of container cases counts only while `HEAD`'s `docs/Decisions.md` lacks its heading, so
each release gate that cannot run the container path asks the user again); it fails unless every `NotVerified` item
that the records report is accepted, and an accepted item satisfies the proofs it covers: the container cases of a
release `GateRecord` (D46), a CI job that failed at the gate and has its known-issue file (D108), and every `AgentRun`
proof and every proof that reads an agent run's output (D118; `docs/Requirements.md` §1). Its table joins the phase
report.

### 16.7 CI (on the user's public GitHub repository from the Phase 2 gate, D117)
**Staging** (D108). `.github/workflows/ci.yml` (WP 2.3, final form WP 12.3) runs only on pushes to `main` (no `schedule`
or other trigger, so D117's public-origin check precedes every run), checks out the full history (`fetch-depth: 0`, so
`Work-Package:` trailers are visible to `Lint: AgentDocs` and to the staging) and runs, on standard
GitHub-hosted runners only (never larger or self-hosted ones, D117), one `python3 Scripts/RunTests.py --ci-job <job>`
per job (in the Windows jobs `python Scripts\RunTests.py` in `cmd` after `vcvarsall.bat`, since the `windows-2022`
image has no `python3` command), which runs exactly the steps that `Scripts/Ci/Jobs.json` lists for that job whose
`From` WP has merged (`Design/Testing.md` §12; WP 2.3 writes every job but `golden`, whose container WP 12.3 chooses,
and every step whose `From` WP is in Phases 2–11; WP 12.3 adds the `golden` job and its own steps: the golden
run, the macOS LunarG SDK with its RHI case list and the Wayland smoke). From the Phase 2 gate every job but `golden`
and `release-linux` builds and runs `unit` (`linux-gcc13` also `lint`, the two Linux GPU jobs every populated default
label but `golden`), and each later step joins with its WP. `RunTests.py --fetch-ci` (stdlib `urllib`, the GitHub REST
API's workflow runs and jobs of the gate-tested `HEAD`, which the orchestrator pushes before the `N.gate` commit, D116;
unauthenticated, since the repository is public, and with `ONYX_CI_TOKEN` only when it is set, D117) writes each job's
result to `build/linux-clang-debug/TestOutput/CI/<job>.json` (Type `CiJobResult`) for the phase report and the
requirements check. For each job that did not succeed it also reads the annotations of the job's check run (one
unauthenticated request each: GitHub serves annotations without a token, unlike job logs and artifacts), prints them
and writes them to `CI/<job>.Annotations.json` (Type `CiJobAnnotations`). Those annotations carry the cause: under
`--ci-job` each configure, build and `Command` step also writes its whole output to a log in its step directory, which
the job uploads for the user, and on GitHub every failed check becomes an `::error` workflow command with the excerpt
that explains it (Design/Testing.md §10.1; 2.amend-5). A job that fails at a gate is fixed at that gate
(the orchestrator may push `main` again there, and the fix is gated and fetched like the first push) or recorded in a
`KI-N-<n>` file and accepted by the user as `NotVerified` (D46's mechanism); WP 12.3 fixes the causes of the files still
open (changes outside its paths through orchestrator amendments) and WP 12.6 closes them by transfer (Roadmap §0). The
first CI run of `gpu` (the Phase 5 gate) settles whether Ubuntu 24.04's validation layer offers `VK_EXT_layer_settings`
(§18): if not, the Linux GPU jobs fail there and the orchestrator lands a CI amendment that installs the LunarG layers
at a version the user approves at that gate (pinned in `Scripts/ToolVersions.json`), or the user accepts the failure as
above. The jobs, in final form: `linux-gcc13` (minimum GCC and CMake 3.28: build, `unit lint`); `linux-clang` (Clang 17,
the minimum, from Ubuntu's `clang-17`) and `linux-asan` (Clang 18), each with Mesa lavapipe + layers and all labels but
`golden` (their scenario hashes and in-case goldens compare only where D94 allows, so they check self-consistency
there); `golden` (container pinned to the manifest's Mesa, chosen in CI by measuring cross-Mesa diffs, never on the dev
box); `windows-min` (`windows-2022` with the MSVC 14.38 toolset of VS 2022 17.8, pinned in `Scripts/ToolVersions.json`
and selected with `vcvarsall -vcvars_ver=14.38`: build, `unit`; D104); `windows` (the image's current MSVC, Ninja) and
`macos` (`macos-15`, Xcode 16.0 through `DEVELOPER_DIR`, the oldest installed and pinned in `ToolVersions.json`,
universal; U7): build, `unit` (Phase 2 on; it includes the ported research probes, which are the module WPs' own `unit`
cases, each ported by the WP that owns the probed code, so WP 12.3 ports none) and `editor` (from WP 4.1), the Feature
Test's `--gpu none` variant with its Lua coverage (§16.4; from WP 10.4), `Package.py` natively and a `--gpu
none` export smoke of a minimal project (bundle assembly, codesign, manifests and platform checks; from WP 10.3); the
`macos` job also installs the LunarG Vulkan SDK pinned in `Scripts/ToolVersions.json` for its loader and validation
layer and runs an explicit list of RHI cases, each as its own process, against the bundled MoltenVK with validation
(Design/Testing.md §12; from WP 12.3); `release-linux` (`ubuntu:24.04` container, by tag until WP 12.3 pins the
digest that WP 10.3 records, from WP 10.3: Dist runtime with `OX_GLFW_WAYLAND=ON`, Release editor, export with
`PlayerRuntime`, `packaging` except `Packaging.Storage: *`
(the dev box's podman storage check; the container has no podman), and the Wayland smoke of D80 under a headless
weston, from WP 12.3).
Every Linux job installs the GLFW X11 build headers (`libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev
libxext-dev`, plus `libwayland-dev libxkbcommon-dev pkg-config` where Wayland is on; Dependencies §8). Every phase
report and the README state each platform's status: compiled, unit-tested, Feature Test (`--gpu none`, from Phase 10),
GPU-tested (yes or no), and whether the minimum toolchains were verified (§1).

## 17. Process

### 17.1 Agent documents
`AGENTS.md` (canonical, ≤ 200 lines): **hard rules** first, each sentence verbatim from `Scripts/AgentDocsRules.json`:
1. Never look outside the repository root on this machine: no other folders or projects, no `~/` dotfiles, no system
   headers or sources as reference.
2. Use the internet only for official documentation and specifications, the GitHub sources of the pinned dependencies,
   the Hazel repository for style, the download hosts the user approved at a gate (Dependencies §1) and the CI remote
   the user created (U4); anything downloaded goes under `.cache/` inside the repository.
3. Pins are locked: adding or changing a dependency, pin or third-party data file needs the user's approval at a gate.
4. `Vendor/` changes only through `Vendor.py`.
5. Edit only owned paths and leave unrelated code alone (the Hazel code-ownership rule).
6. WP agents never commit or change git state; only the orchestrator commits, through the hooks (D47), never with
   `--no-verify`.
7. No `TODO` without a known-issue file (D67).
8. Stop at phase gates until the user says to continue.
9. Code style matches Hazel; docs/CodeStyle.md is authoritative.
10. Production-grade only: no hacks, no shortcuts; every change is tested.

Then repository map, commands, style digest, layering, error/threading/determinism rules, testing and coverage policy,
automation entry points, git workflow, review checklist, Definition of Done, docs index. `CLAUDE.md` = `@AGENTS.md` +
Claude-only notes (skills, the `onyx` MCP server, `ONYX_EDITOR`, permissions, worktrees); a personal `CLAUDE.local.md`
must not replace it (Auto §3.2). **`Lint: AgentDocs`** (D48; `Scripts/CheckAgentDocs.py`, `--self-test` seeds each
violation) fails unless: `AGENTS.md` exists, has ≤ 200 lines, every required section heading and every hard-rule
sentence above; `CLAUDE.md` contains the line `@AGENTS.md`; every `.claude/skills/<name>/SKILL.md` has < 150 lines and
YAML frontmatter whose `name` equals `<name>` and whose `description` is non-empty (`paths:` and
`disable-model-invocation` as §17.2 lists them); each §17.2 skill exists once its owning WP appears in a
`Work-Package:` trailer on `main` (an `N.k` value, D76); the project template's `AGENTS.md` has ≤ 120 lines and its own
required headings (listed separately in `AgentDocsRules.json`; the engine's hard-rule sentences and headings do not
apply to a game project) and its `CLAUDE.md` contains `@AGENTS.md`; every `Scripts/<Name>.py` path cited in a code
span exists, or is listed in `AgentDocsRules.json` `PlannedScripts` with a WP that has not merged yet (D112), and
every flag cited with an existing script appears in its `--help`; and
`OnyxEditor/Resources/ProjectTemplate/` holds no copy of `onyx-make-game`, which the build copies from the repository
skill (§12.2). **`Lint: AgentDocs references`** (WP 4.3, once the editor exists) checks the same documents, the
template's and the MCP server instructions (Design/Automation.md §11.3) against the built tools: every MCP tool name
and `domain.verb` command name in a code span against the `commands.json` of `OnyxEditor docs export` (a name listed in
`PlannedCommands` with a WP that has not merged yet passes, D112), and every `OnyxEditor` or `OnyxPlayer` flag against
that executable's `--help`, so a renamed command or flag fails a test instead of misleading an agent. The instructions
are checked as the build under test serves them: each sentence names the commands it cites and is served only when all
of them are registered, so every phase's agents read exactly their tools.

### 17.2 Skills
`.claude/skills/<name>/SKILL.md`, each < 150 lines with critical rules first, added by the WP that introduces its
subject: `onyx-work-package` (worktree, owned paths, frozen interfaces, amendments, pending markers, handoff report),
`onyx-review` (checklist, verdict format, `PreCommit.py record-review`; every binding call in a Feature Test case is
followed by a check of its observable effect, D78; a set-then-get round trip is never the only check of a field whose
effect is observable, and a new field, enumerator, format or render feature lands with its `FeatureMatrix` row, D93),
`onyx-phase-gate` (phase-end checklist in D116's order: `--gate release` from Phase 10, the agent run and its attempts,
the push after checking that `origin` is still public (D117), `RunTests.py --fetch-ci`, the requirements check, the
`N.gate` commit and tag; user report template, the pause),
`onyx-build-test` (presets, labels, gates; Visual Studio needs a bundled CMake ≥ 3.28, D104), `onyx-code-style`
(`paths:` on sources), `onyx-vendor-update` (`disable-model-invocation: true`), `onyx-add-component`, `onyx-add-command`
(result budgets, D79), `onyx-add-script-api` (the D78 check rule), `onyx-gpu-testing` (lavapipe, validation, golden
updates, expectation updates of D73 and D94), `onyx-render-feature` (pass, binding, shader conventions), `onyx-debug`
(logs, validation triage, sanitizers, `StateHash` bisection), `onyx-make-game` (building a game through MCP only;
`Test.Case`s run only in harness sessions, D90; the build copies it into scaffolded game projects).

### 17.3 Code review gate (before every commit)
(1) The author runs `RunTests.py --gate wp` green. (2) A fresh-context reviewer applies `onyx-review` to the diff and
the WP scope: correctness, contracts, threading, data-versus-programmer errors, tests present (GPU or golden for visual
changes), test safety (Design/Testing.md §3), coverage, naming semantics beyond tidy, layering, determinism, portability
(Windows and macOS by inspection), docs, no unowned path touched. (3) Blocking findings are fixed and re-reviewed.
(4) Only the orchestrator commits.

**Enforcement (D47).** The reviewer ends with `python3 Scripts/PreCommit.py record-review --verdict approve|changes
--reviewer <name> --scope <Work-Package value>` (D76), which writes a `ReviewRecord` `{Verdict, Reviewer, Scope,
PatchId, TreeHash}` under `$(git rev-parse --git-common-dir)/onyx/reviews/`. `PatchId` is `git patch-id --stable` of the
diff between the merge base and the worktree staged into a temporary index (`GIT_INDEX_FILE` = a copy of the real index,
then `git add -A`, exactly as for the `GateRecord`), computed with the fixed diff options below, so untracked new files
count as they will in the commit; it survives a conflict-free rebase that leaves the three context lines of each hunk
alone (whitespace and line numbers ignored) and changes when a rebase needed edits. After rebasing, the orchestrator
reruns `--gate wp` and squash-commits; when the rebase voided the review, a fresh-context reviewer records it again
first (the merge order keeps parallel WPs on disjoint files, so that is rare). The `commit-msg` hook (`PreCommit.py
commit-msg`) refuses the commit unless a passed `wp` `GateRecord` exists for the staged tree (`git write-tree`), with no
failed run of that tree after it (a failed run is stored beside the passed record and never replaces it), and an
`approve` `ReviewRecord` exists whose `Scope` equals the `Work-Package:` trailer and whose `PatchId` equals that of `git
diff --cached HEAD`, with no `changes` verdict of that patch after it; it then writes the `Tests:` (gate, counts, tree
hash) and `Reviewed-by:` (reviewer, record, patch-id, scope) trailers itself into the message it judged, so an amended
commit that keeps its message, which already carries them, is refused, and the `post-commit` hook reports a commit that
breaks the audit's rules, such as an amend with a fresh message. Gates refuse to run in a checkout whose
`core.hooksPath` is not `.githooks`, and `--no-verify` is forbidden by `AGENTS.md`. The records stay uncommitted under
the git directory; the trailers carry what any clone needs to check them (D113).

**Bootstrap (D74).** The gate machinery is WP 2.3's own product, so three commits precede it: the Phase 1 documents
(`Work-Package: 1.gate`), WP 2.0 and WP 2.3. Each is reviewed by a fresh-context reviewer applying the same checklist,
whose verdict goes into the commit body ("Bootstrap review: approve by <reviewer>") and into `docs/Decisions.md`; the
code commits are tested with `cmake --workflow --preset ci-linux-clang` and `ci-linux-gcc` (WP 2.3 also with its own
lint self-tests). They carry author trailers but no generated ones, and they are the only such commits: `PreCommit.py
audit` (run by `--gate phase`) requires valid generated trailers on every commit of `main` after the one that added
`.githooks/commit-msg`, and that commit and its ancestors must be exactly these three, in order, each with its own
`Phase:` and `Work-Package:` pair and its "Bootstrap review" line. **Valid** means, per commit and in any clone (D113):
a single-parent commit (a merge commit fails) with a `Phase:` and `Work-Package:` pair of D76; the `Tests:` tree hash
equals `git rev-parse <commit>^{tree}`; the `Reviewed-by:` patch-id equals `git show <commit> | git patch-id --stable`
(with the fixed diff options of `Scripts/OnyxGit.py`: full blob names, the commit tree's own attributes alone, and git's
defaults for prefixes, algorithm, context, renames, binary files, empty context lines and gitlinks, whatever a user's
configuration, `GIT_DIFF_OPTS` or replacement refs say) and its scope equals the commit's `Work-Package:` trailer.
Each record the trailers name is also checked where this checkout has it (`$(git rev-parse --git-common-dir)/onyx/`): a
named `GateRecord` must be a passed `wp` record of the commit's tree with the trailer's counts, and a named
`ReviewRecord` must say `approve` by the trailer's reviewer with the commit's patch-id and scope; a missing record is no
error, so a fresh clone, or a clone that has since run its own gates or committed its own work packages, audits every
other commit by its trailers alone. Trailers copied from another commit or a commit whose tree was changed after its
gate therefore fail the audit in every clone (its self-test seeds both, in a fresh clone without records, in a clone
that has run `--gate phase` and `--gate release`, and in a clone that committed its own WP after cloning). WPs 2.0 and
2.3 use worktrees made with plain `git worktree add` (no `NewWorkPackage.py` yet), and 2.3 runs serially after 2.0; its
commit may also carry reviewed fixes to 2.0 files that 2.3's lints expose, listed in its body and in `docs/Decisions.md`
(D74). Right after 2.3 merges, the orchestrator sets `core.hooksPath` to `.githooks`, runs `--gate wp` on `main` and
keeps its `GateRecord`; only then do WPs 2.1 and 2.2 start (2.4 once 2.2 has merged, Roadmap Phase 2), created with
`NewWorkPackage.py` and committed through the hooks.

### 17.4 Git workflow
`main` holds a linear history of reviewed commits, each made through §17.3's gate, which is the permanent rule for every
change (D113). **v1 development** (Phases 2–12) runs work packages in parallel under Roadmap §0's rules, which bind
every later phase too (D113). Each v1 phase opens with WP `N.0` (lead: frozen headers with contract comments, compiling
stubs returning `Unsupported`, test skeletons, registration stubs that register nothing (D43); never `Internal/` headers
(D28)), merged first. WP `N.k` works on `wp/N.k-<slug>` in `.claude/worktrees/wp-N.k` (`Scripts/NewWorkPackage.py`),
edits only owned paths, runs `--gate wp` and reports changes, tests and risks; the orchestrator reviews, rebases, reruns
the gate, squash-commits and fast-forwards `main`; integration WPs merge last. A WP needing a non-owned or frozen file
stops and asks; the orchestrator lands a reviewed amendment. **Phase end** (D116), in this order on the gate-tested
`HEAD`: `--gate phase`; whenever Phase 10 is in the due set (§16.6), `--gate release`; the phase's agent run where
Roadmap names one (D49; none executes under D118), whose `AgentRun.py` replays the new recording from a detached
worktree of `HEAD` before it writes `Result` (§12.2 step 8); the push of that `HEAD` to `origin`, after checking that
the repository is still public (D117), and `RunTests.py --fetch-ci`, whose job results belong to it (D108);
`RunTests.py --check-requirements` (D107), which reads that `HEAD`'s `GateRecord`s and, from the working tree, the
agent-run reports and the acceptances that the `N.gate` commit then records (`Scripts/ToolVersions.json` `NotVerified`
entries, each citing the `docs/Decisions.md` heading of the user's acceptance), and fails unless every `NotVerified`
item that the records report is accepted, so no gate step needs an acceptance (D46); the `N.gate` commit (agent-run
attempts and replays, `KI-N-<n>` files, `docs/Performance.md` rows, `NotVerified` acceptances; §17.5), made through
§17.3's gate like every commit and pushed with the next gate; tag `phase-N` on it; report; **pause until the user says
to continue**.

Ownership mechanics (Roadmap §0, binding in every phase; `NewWorkPackage.py check` enforces the path rules inside the
worktrees it creates, and `RunTests.py` checks pending markers in any checkout): the frozen set of an `N.0` is the
explicit header list its handoff records, passed to `NewWorkPackage.py --frozen-list`, never a glob; every implementing
WP owns `<Module>/Internal/<Area>/**` for its private headers and helpers; an `N.0` may make additive amendments to
files of earlier phases (accessors, registration functions, `include()` lines with stub CMake modules); a test that
needs a later-merging WP's code carries `OX_TEST_PENDING("N.k")`, is not registered, and moves to WP N.k, which enables
it (gates fail on a marker naming a merged WP, and `--gate phase` on any marker).

**After v1** (D113): the user opens phase N ≥ 13 for each batch of changes. Each change is a WP `N.k` on its own branch
and worktree (`NewWorkPackage.py create` with its owned globs), tested with `--gate wp`, reviewed and committed through
the hooks exactly as above; an `N.0` with frozen headers exists only when WPs of that phase run in parallel (otherwise
the frozen list of the earlier phases stays in force); a change to a frozen header, a target `CMakeLists.txt` or another
shared registration point lands first as an orchestrator amendment `N.amend-<k>` (Roadmap §0); and `N.gate` closes the
batch by the phase-end order above, `--gate release` included (D116), with the requirements check, whose rows all closed
by Phase 12.

### 17.5 Commits and Definition of Done
Commits: `<Area>: <imperative summary ≤ 72 chars>`, blank line, why and what, trailers (the message's last paragraph,
`Key: value` lines only) `Phase:`, `Work-Package:` (by the author), `Tests:`, `Reviewed-by:` (written by the
`commit-msg` hook from the gate and review records, §17.3) plus any harness attribution; `Area` is a module name or
Editor, Automation, Player, Tools, Build, Vendor, Tests, Docs. `Work-Package:` has exactly four forms (D76), validated
by `PreCommit.py commit-msg` together with `Phase:` (the `N` of the value, or for `env-` the current phase: the phase
of the newest work-package commit while it has no `phase-N` tag, else the lowest untagged phase, 10 or 11 while both
are open):

| Value | Commit | Typical content |
|---|---|---|
| `N.k` | The squash of work package N.k | Its owned paths, goldens and expectation updates (D73, D75) |
| `N.amend-<k>` | The k-th orchestrator amendment of phase N | A frozen or shared file a WP asked for (Roadmap §0) |
| `N.gate` | The phase-N gate commit | Agent-run attempts and replays, `KI-N-<n>` files, `docs/Performance.md` rows, `NotVerified` acceptances in `docs/Decisions.md` and `Scripts/ToolVersions.json` (which `--check-requirements` reads from the working tree before this commit; no gate step needs them, D46), the phase report's decisions |
| `env-<YYYY-MM-DD>` | An environment refresh without code change | Goldens after a Mesa or LLVM update; recorded `StateHash` expectations and their `Environment` directives after a compiler or libc update (D94); acceptance of a recompressed vendor archive (Dependencies §7.2) |

`record-review --scope` takes the same value, and the `Lint: PreCommit self-test` accepts one and rejects one commit of
each form.

**Done:** warning-free with GCC and Clang; format, tidy and layering clean; new behaviour tested, affected labels green
on lavapipe with zero validation messages; coverage gates green; contracts stated; portability checklist answered;
docs and known-issue files (D67) updated; review verdict "approve".

### 17.6 Decision log
Any deviation from this document or a design document gets an entry in `docs/Decisions.md` (date, context, decision,
consequences, affected docs) and the affected documents are updated in the same commit. The log starts with the user's
pre-Phase-1 decisions (engine name and naming scheme, Lua 5.4 with sol2, the locked pins, the hard rules and the pause
rule), then the Phase 1 consistency review (WP 1.5), whose decisions are integrated here (D28–D44 and the sections they
name), followed by design revision rounds 1 (D45–D67), 2 (D68–D89) and 3 (D90–D105), verification fix rounds 1
(D106–D115) and 2 (D116), the user's Phase 1 gate answers (D117, D118), the WP 2.0 bootstrap entry (no new Arch
decision: D109, D110, D115, §2, §3 and §7 refined as building and reviewing the skeleton required; orchestrator
decisions D-a–D-e), the WP 2.3 bootstrap entry (no new Arch decision: D47, D74, §1, §2, §8.2, §16.6, §16.7, §17.3
and §17.5 refined as building the tooling required; orchestrator decisions E-a–E-d), the WP 2.2 entry (no new Arch
decision: D39 and §8.2 refined as building Core required; orchestrator decisions F-a and F-b), the entry of
orchestrator amendment 2.amend-2 (no new Arch decision: the three code notes of the WP 2.3 review and lint rule F18,
which rejects a `;` in a test-case name), the WP 2.1 entry, which 2.amend-2 commits (no new Arch decision: the §0
data additions, §3.2 and §3.5 refined as vendoring required), the WP 2.4 entry, which 2.amend-3 commits (no new Arch
decision: §8.1 and §14 refined as building Platform required; orchestrator decisions G-a, H-a and H-b), the entry of
orchestrator amendment 2.amend-4 (no new Arch decision: §16.1 and §17.3 refined after a test's removal reached the
root of the file system; orchestrator decisions I-a, I-b and I-c), the entry of orchestrator amendment 2.amend-5 (no
new Arch decision: §2, §8.2 and §16.7 refined after the first CI run; orchestrator decisions J-a–J-g), the entry of
orchestrator amendment 2.amend-6 (no new Arch decision: §1 refined after the second CI run; orchestrator decisions
N-a–N-e), the entry of orchestrator amendment 3.amend-2 (no new Arch decision: Windows deletes by handle with POSIX
semantics, as H-a renames, which settles `KI-2.4-7`, and both fall back on one refusal set; orchestrator decision K-a),
the entry of orchestrator amendment 3.amend-1 (no new Arch decision: D114 extended to lint rule F19, which holds C, C++
and GLSL lines to 120 columns, and Phase 3 ownership recorded; orchestrator decisions P-a–P-j), the entry of
orchestrator amendment 3.amend-3 (no new Arch decision: §9.3 refined as WP 3.0's Phase 3 interfaces required: the data
source detects changes with the racy-clean rule and latches them until the next `Refresh`, every command that writes
under `Assets/` ends with one, and `PrefabLibrary` caches failures; the test names that the documents cite for Phase 3
and later made ASCII; orchestrator decisions L-a–L-y), the WP 3.0 entry (no new Arch decision: a cook publishes only
after an import without an error, and its publishing stops at its first error and keeps the entries already committed;
orchestrator decision R-a), the entry of orchestrator amendment 3.amend-4 (no new Arch decision: §3.5's list of scripts
names `PromoteFixtures.py`, the one reviewed route by which a binary test fixture, generated by a committed test case,
enters the tree; orchestrator decisions M-a–M-d), and the entry of orchestrator amendment 3.amend-5 (no new Arch
decision: the Phase 3 plan decisions; §14 lets the asset scan read the wall clock only to choose what to re-hash, §8.2
names the `CookReport` document and §1 the public `Core/JSONOrder.h`; orchestrator decisions Q-a–Q-u).

## 18. Risks and open items

| Risk or open item | Mitigation or resolution |
|---|---|
| Windows and macOS cannot be built here; their Platform code first compiles at the Phase 2 push | Portability rules (§1, §4, §8), review checklist, the Win32 macro-name lint (D62), CI on the user's public repository from the Phase 2 gate (D117), staged so that every job can pass in every phase (D108), research probes ported as the module WPs' `unit` cases (§16.7); a failing job is fixed at its gate or becomes a known-issue file the user accepts as `NotVerified`; every phase report and the README state each platform's status (compiled, unit-tested, GPU-tested) |
| Local compilers are newer than the minimums | Banned-feature list (§1); lint rule F15 (no CMake feature newer than 3.28); the `linux-gcc13` (GCC 13, CMake 3.28), `linux-clang` (Clang 17), `windows-min` (MSVC 14.38) and `macos` (Xcode 16.0) CI jobs and the Ubuntu 24.04 container build (GCC 13), D104 |
| Hosted CI images drop old toolchains (macOS 14 retired 2026-11-02; Windows images carry the current VS) | The macOS floor is Apple Clang 16 (Xcode 16.0, U7), which `macos-15` provides; `windows-min` installs the pinned 14.38 toolset component; if a hosted image can no longer provide a pinned toolchain, that floor becomes a user-accepted `NotVerified` item at the next gate (D46's mechanism) and `Scripts/ToolVersions.json` records it |
| Recorded hashes and in-case goldens compare only in their recording environment (D94) | Self-consistency checks everywhere else; `--gate phase` forces an `env-<date>` refresh after a dev-box toolchain or libc update; live parity tests (editor, player, GUI, Dist) are unaffected |
| NVRHI pinned to a `main` commit; not vendor-tested on MoltenVK | Bump only after probes + full suite; macOS bring-up reruns RHI probes. MoltenVK 1.4.2's first `HOST_CACHED` type is also coherent (verified in `mvk_datatypes.h`/`MVKDevice.mm`), confirmed at the first macOS run |
| Golden churn when Mesa/LLVM changes (Tumbleweed is rolling) | Tolerances, `driverInfo` warning, fail-even-on-update workflow, Mesa-pinned CI container (image chosen in CI in Phase 12, WP 12.3) |
| Renderer performance unmeasured | Per-pass timers from Phase 5; Rendering §13 budgets checked on the RX 9070 XT at the Phase 7 gate (`docs/Performance.md`) |
| Lua count hook costs ~2× on tight loops (Sim §3.4); synchronous import freezes the GUI on a cache miss | Measured in Phase 9, player opt-out setting; progress overlay, cached thereafter |
| The release container cannot run at a release gate (podman unavailable, or the pinned image or snapshot unobtainable); no agent run executes (U5 declined); no software Vulkan on Windows CI | D46: the native Dist runtime is still checked, the container cases are recorded `NotVerified` and must be accepted by the user before `--check-requirements` passes, and the `release-linux` CI job still builds distributable runtimes; D118: the agent-run proofs are user-accepted `NotVerified` items that every gate report lists, while the model-free automation and MCP tests and the user's Phase 12 final demo remain; GPU labels on Linux, Phase 12 evaluates lavapipe for Windows |
| Rootless podman is not yet installed on the dev box, and its storage inside the repository (D45) is unverified | The user installs rootless podman before the Phase 10 gate (U3); WP 10.3's own tests use a fake podman, and at the release gate its `packaging` case runs `podman info` with Package.py's flags and environment and asserts `graphRoot`, `runRoot` and the image-copy temporary directory under `.cache/containers/`; Package.py refuses to run otherwise; a release gate without podman follows D46 |
| `${ONYX_EDITOR}` expansion in `.mcp.json` | Verified in Phase 4 with `claude mcp get onyx`; fallback: `OnyxEditor` on `PATH`; the user's Phase 12 final demo exercises it end to end (no workflow run executes, D118) |
| Agent runs depend on Claude Code behaviour that changes between releases (bare-mode scope, result-size thresholds, trust rules, tool-search defaults) | Minimum version checked by `AgentRun.py` (D68); `ENABLE_TOOL_SEARCH=true` set explicitly and the loading mode recorded (D97); every fact cited from the cached documentation (`.cache/research/claude-code-docs/`); the precheck, the budget law (D79) and the `tools/list` size bound fail loudly when behaviour drifts; the version is recorded per attempt |
| The Wayland backend cannot run on the dev box | X11 preferred whenever `DISPLAY` is set (D80); the Wayland smoke of the `release-linux` CI job (from WP 12.3, §16.7) |
| Ubuntu 24.04's distro validation layer may lack `VK_EXT_layer_settings`, which the GPU fixture needs for sync validation (Design/RHI.md §5.1) | Settled at the first CI run of the `gpu` label, the Phase 5 gate (D108): if the layer lacks the extension, the Linux GPU jobs fail there, and the orchestrator lands a CI amendment that installs the LunarG layers at a version the user approves at that gate (pinned in `Scripts/ToolVersions.json`), or the user accepts the failing jobs as a `NotVerified` known issue, whose cause WP 12.3 fixes |
| A game shipped with the example bundle identifier | Resolved by D66: `ProjectSettings.Publishing` (WP 3.0/3.4); an empty identifier still exports as `com.example.<Name>` with a `project.validate` warning; Windows version resources stay a non-goal (Design/Export.md §1) |
| Determinism regressions; parallel WPs collide; scope creep | `StateHash` parity and chunking tests every runtime phase; frozen `N.0` interfaces, owned paths, globbed sources, uncommitted generated files; non-goals, additions only at a gate |
