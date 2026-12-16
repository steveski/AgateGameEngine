# Onyx Design: Automation and Command Layer

Status: Phase 1 design (WP 1.4), 2026-12-01. Refines `docs/Architecture.md` (authoritative, cited Arch §x) and
`docs/Roadmap.md` Phase 4 (4.0 frozen headers, 4.1 command core and undo, 4.2 transports, 4.3 MCP and CLI, 4.4 domains
A, 4.5 domains B, 4.6 scenarios and gates) plus the domains of later phases, and never contradicts them; the changes it
needed were settled by the WP 1.5 review (§21, `docs/Decisions.md`). Research: Auto §x (`docs/Research/Automation.md`);
MCP and Claude Code facts from `.cache/research/{mcp-spec,claude-code-docs}/`. Companions: Editor.md, Scene.md,
Assets.md, Core.md, Runtime.md (play session, `InputScript`), Scripting.md (`script.*`), Export.md (`project.export`,
`player.run`), Testing.md (scenarios, coverage dumps). `OE/` = `OnyxEditor/Source/OnyxEditor/`.

## 0. Decisions

| # | Decision | Rationale |
|---|---|---|
| A1 | The command layer lives only in `OnyxEditorLib`: `OE/{Commands,Undo,Core,Automation,CLI}`, transports in `OE/Automation/Transport/` | The player symbol scan forbids `CommandExecutor`/`EditorContext` (Roadmap 10) |
| A2 | Handlers are typed, `CommandResult(const TParams&, CommandContext&)`; the registry reads params into `TParams` first | Validation cannot be skipped; handlers never parse raw JSON |
| A3 | Component, settings, material and import-settings payloads are declared `PayloadField`s; schema and validator come from the descriptors that read the files | One artifact for schema, validation and file format (D4) without root combinators |
| A4 | Framework fields: `ExpectedRevision` on every non-Read command, `State` on every result and error | Uniform preconditions and piggybacked state; no handler forgets them |
| A5 | Params may hold `std::optional` scalars (`null` or absent = unchanged) | Partial updates (`Name`, `Active`, camera) without sentinels (Core.md §2.6 `Optional` kind) |
| A6 | One transaction mechanism: Edit records undo entries, Play only rolls back | Atomic `scene.batch` and failed commands in every mode |
| A7 | Undo snapshots each touched entity (JSON + sibling index); restore = create, detach, place by target depth and index, replace data | Exact sibling order without hand-written inverses (D12) |
| A8 | `SceneRevision` is process-monotonic and changes iff edit content changes | `ExpectedRevision` never aliases across scene switches |
| A9 | Replacing the edit scene clears history; an undo target changed outside the history fails with `Conflict` and clears it | An entry never applies to a document it was not recorded on |
| A10 | One FIFO; per-client order; one exclusive deferral (`play.step`) at a time; GUI commands run first | Agents get sequential semantics; the human keeps priority |
| A11 | Long-running work runs as main-thread jobs in bounded units; a request waits ≤ `WaitMs`, then returns a job envelope | No worker threads (D3); calls stay under Claude Code's 2-minute backgrounding (Auto §2.2) |
| A12 | Each transport owns a writer queue and sends progress heartbeats every second from the I/O side | Progress flows during a long unit; a slow client never blocks the main thread |
| A13 | Every editor process with an open project owns `<project>/.onyx/EditorSession.json` (`Port` 0 when it does not listen) | One writer per project; lock and discovery in one file |
| A14 | TCP listens in GUI, `serve` and `mcp` (in-process engine) modes; never in `run`, `--rpc-stdio`, `docs export` or the player | The CLI and other agents reach every interactive engine; tests stay socket-free |
| A15 | The MCP adapter answers discovery and `tools/list` from the frozen registry on its reader thread | Startup under 1 s without engine or GPU init (Auto §2.2) |
| A16 | `tools/list` has no `outputSchema`; component field descriptions in command schemas carry units and rules only | Small tool definitions in agent context; `rpc.discover` and docs keep the full text |
| A17 | `run` seeds the edit-time UUID generator (`--uuid-seed`, default 1) | Scenario outputs are byte-identical |
| A18 | `--record F.jsonl` writes executed requests in scenario format | Agent sessions replay as regression tests |
| A19 | Every command registers ≥ 1 example; the coverage gate counts successful handler runs | Docs, law tests, GUI action tests and coverage share one source |
| A20 | `project.export` refuses unsaved scene changes (unless `SaveFirst`); its job holds a project-files lock (`Busy`) | An export always equals the files on disk |
| A21 | A play session's logical viewport size comes from `play.start {ViewportWidth, ViewportHeight}` (default `ProjectSettings.Window`); `play.step` screenshots default to it (Arch D50) | Scripts, input positions and screenshots see one size in every host |
| A22 | `ScreenshotFrames: [k]` means after the k-th stepped frame of the call (1 ≤ k ≤ `Frames`), like `--screenshot k`; a second `InputFile` while an earlier script has pending events is `Conflict` (Arch D51, D52) | Editor and player procedures reach the same frames and input |
| A23 | `rpc.hello` reads `SceneRevision` from an atomic mirror that `CommandExecutor` publishes after every command (Arch §6) | The I/O thread never reads main-thread state |
| A24 | `serve`, `run`, `mcp` and `docs export` are always headless and take no `--headless` | One meaning per mode; an unknown flag exits 2 |
| A25 | The MCP adapter attaches on demand: an in-process `project.open` of a project that a live editor of the same build holds disposes the engine, attaches and replays the call (Arch D70, §11.4) | An agent started anywhere reaches a running GUI editor |
| A26 | Every command has a result budget (`ResultBudgetChars`: 45,000, or 90,000 with `LargeResults`); pagers stop at it and return a cursor, single values truncate with a hint, ≤ 4 inline images per call; the MCP adapter cuts any overflow (Arch D79) | Claude Code persists larger text results to `~/.claude/projects/`, unreadable for MCP-only agents |
| A27 | `run --update-expectations` rewrites only recorded `StateHash` expectations and the scenario's `Environment` directive (Arch D73, D94) and always exits 1; toolchain or libc refreshes are `env-<date>` commits (Arch D76) | Simulation changes keep recorded agent sessions green without a new agent run or hand edits |
| A28 | The scaffolded agent files are exactly `AGENTS.md`, `CLAUDE.md`, `.mcp.json`, `.claude/settings.json`, `.claude/settings.local.json` and the `onyx-make-game` skill, copied by the build from the repository skill; `.luarc.json` is tooling and always present (Arch §12.2) | One opt-out set; the template skill cannot drift from the repository's |
| A29 | `play.start {RunTests = true}` and `player.run {RunTests = true}` run the project's `Test.Case`s; the GUI toolbar passes `false` (Arch D90); `play.step` results carry `Tests` counts (Arch D102) | Harness sessions run the tests by default; a person playing never runs them; agents read results from the call that ran the frames |
| A30 | Scenario directives `{"Inputs": "<dir>"}` (sets `${InputsDir}`) and `{"Environment": {…}}` (the recording environment of its `StateHash` expectations); `run` compares recorded hashes only in an equal environment, else checks self-consistency (Arch D94, D95) | Committed replays never name machine paths, and recorded hashes never fail by construction on another toolchain |
| A31 | MCP tools are written for deferred loading (search keywords first) and the total compact `tools/list` stays within a measured bound (§11.2, Arch D97) | Claude Code defers MCP tools by default; clients without tool search still get a bounded definition set |
| A32 | The MCP instructions are sentence units, each naming the commands it cites; the adapter serves a unit only when all of them are registered (§11.3, Arch D112) | Every phase's agents read exactly the tools they have, and no WP edits the text when a domain lands |
| A33 | `player.run` reports `HashComparable` (the player's `Report.Environment` equals the editor's); the recorder writes a `player.run` hash expectation only then, and the scenario runner compares it, pairs it for self-consistency and lets `--update-expectations` rewrite it only when the replayed run's `Report.Environment` equals the running editor's (§13, Arch D111) | Hashes are compared like with like: a runtime of another toolchain is outside Arch §14's contract |
| A34 | The recorder writes the first project's absolute directory as a `${ProjectDir}` prefix in every recorded string (§13, Arch D95) | An agent may pass back the absolute paths that results contain (`OutputDirectory`) without breaking its replay |

## 1. Scope

**Owns** every section below: command model and executor, undo, batch, `EditorContext`, jobs, journal, the 79-command
catalog (handlers belong to the domain WPs of §8), wire protocol, transports, security, MCP, CLI, scenarios, templates.

| Non-goal (v1) | Rationale |
|---|---|
| MCP resources, prompts, logging, sampling, the tasks extension | Tools cover every workflow; logs via `log.read` (Auto §1.5, §9) |
| HTTP, WebSocket, named pipes, remote access, TLS | NDJSON over stdio and loopback TCP serves every client (Auto D1–D2) |
| Undo of file operations (write, import, move, delete, create) | Explicit atomic commands; undo covers scene, `material.set`, settings and `asset.set_import_settings` content (Arch D65, §1) |
| Push notifications of scene changes; Lua access to commands | `State` is piggybacked on every result; scripts stay sandboxed (Arch §11.1) |

WP 4.0 freezes `OE/Commands/{CommandSpec,CommandRegistry,CommandContext,CommandResult,CommandExecutor}.h` (+
`CommandDomains.cpp`), `OE/Undo/*.h`, `OE/Core/{EditorContext,JobManager,Journal}.h`, `OE/Automation/**/*.h` and
`OE/CLI/*.h`; 4.1 (core, undo), 4.2 (transports), 4.3 (MCP, CLI, runner) implement them; domains follow §8.

## 2. Command model

### 2.1 Names, registration, hash
- **Names** match `^[a-z]+\.[a-z]+(_[a-z]+)*$` (Arch §12.1), ≤ 64 chars; the MCP tool name replaces `.` with `_`
  (`mcp__onyx__<tool>` ≤ 128 chars, Auto §2.2), an injective mapping (asserted). `Title` is the undo label and MCP
  `title`; `Description` starts with the search keywords, ≤ 1,024 chars.
- **Registration:** `OE/Commands/<Domain>Commands.cpp` defines `Register<Domain>Commands(registry)`, called from
  `CommandDomains.cpp`, which only `N.0` WPs edit (Roadmap §0). An `N.0` registration stub registers nothing: a command
  enters the registry together with its handler and tests in the implementing WP (Arch D43), so the success-counting
  coverage gate (A19) stays green in between. `Freeze()` sorts by
  name, generates schemas and computes `CommandsHash` = FNV-1a 64 (16 hex) of `WriteJSONCompact` of `rpc.discover`'s
  `Commands` without examples (Core.md §2.4–§2.5); MCP attach requires equal hashes (§11.4).

### 2.2 Schemas (JSON Schema 2020-12 subset, Auto §4.1 and Arch D39, Core.md C9)
`SchemaGenerator` builds each schema with Core's `GenerateJSONSchema` (keywords `type` (a name or an array with
`"null"`), `properties`, `required`, `additionalProperties: false`, `enum`, `minimum`, `maximum`, `exclusiveMinimum`,
`items`, `minItems`, `maxItems`, `minLength`, `maxLength`, `uniqueItems`, `description`, `default`; object root, no
`$ref`, no combinators), then substitutes payload fields:

| `PayloadKind` | Used by | Schema | Validator |
|---|---|---|---|
| `ComponentsFull` | `scene.create_entity`, batch `Create` | Object, one property per component (name order) with its schema and defaults | Descriptor `FromJSON` on a scratch entity (Scene.md §4) |
| `ComponentsPatch` | `scene.set_components`, batch `Set` | Same properties as `["object","null"]`, nullable fields, no defaults | `ApplyComponentsPatch` on a scratch copy (all-or-nothing) |
| `SettingsPatch` | `project.set_settings` | `ProjectSettings`, nullable | `ProjectSettings` reader on the patched copy (Scene.md §9) |
| `MaterialFull`, `MaterialPatch` | `material.create`, `material.set` | `MaterialAsset`, full or nullable | `MaterialAsset` reader (Assets.md §7.1) |
| `ImportSettingsPatch` | `asset.import`, `asset.set_import_settings` | Union of every importer's fields, all optional | Fields checked against the asset's type ("Texture has no 'Scale'") |

Nullable fields add `"null"` to `type` and `enum`; `Script.Fields` is `{"type":"object"}` (typed by `Properties` from
Phase 9); asset fields are `["string","null"]`. A component field's `description` holds only units and rules the subset
cannot express (`Must be > NearClip.`, A16). The framework adds `ExpectedRevision` (integer ≥ 1, optional) to non-Read
params, `State` to results and the job envelope (§6) around long-running results.

### 2.3 Validation (first failure returned, "(and N more)" appended)
1. Unknown method → `-32601` with a did-you-mean hint (Core.md `FindClosestName`).
2. `Mode` (Edit = no play session; Play = Play, Simulate or Paused) and `RequiresProject` → `WrongMode` ("No project
   is open", hint `project.create or project.open`).
3. `params` must be an object (absent = `{}`); `ExpectedRevision` ≠ `SceneRevision` → `Conflict`.
4. `FromJSON` into `TParams` (Core.md §2.6) and then the payload validators → `InvalidArgument` with `Pointer`
   (`/Components/Transform/Postion`) and `Hint`; handler checks (references, layers, cycles, files) also name a pointer.
   Scene readers report content errors with `SceneReadContext::Code` set to `InvalidArgument`, and an asset reference
   that the params supply and that names no registered asset is `NotFound` (Scene.md §4).

### 2.4 Results and `State`
Results are objects (legacy MCP needs object `structuredContent`, Auto §1.3): `ToJSON` of `TResult` plus `State`,
compact and canonical (Arch §8.2). Debug builds assert that a result matches its schema (programmer error).

`State` has five fields: `Mode` (`Edit`, `Play`, `Simulate` or `Paused`; Arch §10.5), `SceneRevision` (§4.3),
`Frame` (frames since play start; 0 in Edit), `LogCursor` (`LogRing::GetNextSeq()`; as `log.read Since` it skips
everything older) and `NewErrorCount` (Error and Critical entries since this client's previous response, or since
`rpc.hello`):

`{"ID":"5a1d7c3e9b2f4d60","State":{"Frame":0,"LogCursor":41,"Mode":"Edit","NewErrorCount":0,"SceneRevision":7}}`

### 2.5 Interfaces
```cpp
namespace Onyx {

	enum class CommandAccess : uint8_t { Read = 0, Write, Destructive, Execute }; // MCP readOnly/destructive hints
	enum class CommandMode : uint8_t { Any = 0, Edit, Play };
	enum class CommandOrigin : uint8_t { GUI = 0, RPC, MCP, CLI, Test };
	enum class PayloadKind : uint8_t
	{
		ComponentsFull = 0, ComponentsPatch, SettingsPatch, MaterialFull, MaterialPatch, ImportSettingsPatch
	};

	struct PayloadField { std::string Pointer; PayloadKind Kind = PayloadKind::ComponentsFull; }; // "*" = any index
	struct CommandExample { std::string Title, Params, Fixture; }; // Params: compact JSON; Fixture: Empty|Scene|Play

	// Arch §12.1 CommandSpec plus the refinements marked (A). Immutable after CommandRegistry::Freeze().
	struct CommandSpec
	{
		std::string Name;                     // "scene.create_entity"
		std::string Title;                    // "Create entity": undo label, MCP title
		std::string Description;              // First sentence carries the search keywords
		const TypeInfo* Params = nullptr;     // Set by Register<TParams, TResult>
		const TypeInfo* Result = nullptr;     // Without State (the framework adds it)
		CommandAccess Access = CommandAccess::Write;
		CommandMode Mode = CommandMode::Any;
		bool Idempotent = false;
		bool Undoable = true;
		bool LongRunning = false;             // Result wrapped in the job envelope (§6)
		bool RequiresProject = true;          // (A) WrongMode without an open project
		bool WritesProjectFiles = false;      // (A) Busy while an export job locks the project
		bool AlwaysLoad = false;              // (A) MCP _meta "anthropic/alwaysLoad"
		bool LargeResults = false;            // (A) MCP _meta "anthropic/maxResultSizeChars": 100000 (A26)
		uint32_t ResultBudgetChars = 45000;   // (A) Compact result text; 90000 with LargeResults (§11.2)
		std::vector<PayloadField> Payloads;   // (A) §2.2
		std::vector<CommandExample> Examples; // (A) At least one (asserted)
	};

	// play.step, waits for jobs, Window capture: advanced once per Pump until it yields a result.
	class IDeferredCommand
	{
	public:
		virtual ~IDeferredCommand() = default;
		virtual std::optional<Result<JSON>> Advance(CommandContext& context, std::chrono::microseconds budget) = 0;
		virtual bool IsExclusive() const = 0; // True while it mutates per step (play.step)
	};

	// A handler's outcome: a reflected value (ToJSON of T), an error or a deferral. Move-only.
	class CommandResult
	{
	public:
		template<typename T>
		static CommandResult Ok(const T& value);
		static CommandResult Fail(Error error);
		static CommandResult Defer(Scope<IDeferredCommand> deferred);
	};
	template<typename TParams>
	using CommandHandler = std::function<CommandResult(const TParams& params, CommandContext& context)>;

	// Every command (Arch D4, D11). Immutable after Freeze(), then readable from any thread. Asserts bad specs.
	class CommandRegistry
	{
	public:
		template<typename TParams, typename TResult>
		void Register(CommandSpec spec, CommandHandler<TParams> handler);
		void Freeze();
		const RegisteredCommand* Find(std::string_view nameOrToolName) const;
		std::span<const RegisteredCommand> GetCommands() const; // Name order; rpc.discover via GetDiscovery()
		const JSON& GetDiscovery() const;
		const std::string& GetCommandsHash() const;
	};

	// One execution's view: the only mutable path to EditorContext (Arch D11). Main thread; valid during the call.
	class CommandContext
	{
	public:
		EditorContext& GetEditor();
		Scene& GetTargetScene();             // Runtime scene while playing, else the edit scene
		EditorTransaction& GetTransaction(); // Undoable commands only (asserted); rollback-only in Play
		CommandOrigin GetOrigin() const;
		bool IsCancelled() const;
		void ReportProgress(uint32_t done, uint32_t total, std::string_view message);
		uint32_t GetResultBudget() const;    // Characters left for items: pagers stop here and return a cursor (A26)
		Result<std::string> ResolveProjectPath(std::string_view path, PathAccess access,
			std::string_view pointer) const; // Arch §8.1 sandbox (§10.4)
		Result<AssetHandle> ResolveAsset(std::string_view reference, AssetType expected,
			std::string_view pointer) const; // Assets.md §2.4 reference rule
		Result<Entity> FindEntity(UUID id, std::string_view pointer) const; // NotFound with the pointer
	};

}
```

## 3. Execution

### 3.1 Executor
Commands run on the main thread at the frame boundary: GUI `GUICommandQueue::Drain()` (Editor.md §2.2), then
`AutomationServer::Pump(4 ms)`; headless `WaitForWork()` then an unbounded `Pump` (Arch §5). `Execute`: validation
(§2.3) → a transaction if `Undoable` → handler → commit (Edit: push a non-empty entry, bump the revision) or rollback →
headless asset notifications (Assets.md §6) → the runtime's post-command flush in Play (Scene.md §5.3, Runtime.md §3.3)
→ journal, coverage counter, `State`. It never throws and never asserts on params (CodeStyle §4).

```cpp
namespace Onyx {

	struct CommandInvocation { CommandOrigin Origin = CommandOrigin::GUI; ClientID Client = 0; JSON ProgressToken; };
	using CompletionCallback = std::function<void(Result<JSON> result)>; // The result object carries State

	// Runs commands (Arch §12.1). Main thread; never throws; never asserts on params.
	class CommandExecutor
	{
	public:
		CommandExecutor(const CommandRegistry& registry, EditorContext& context);
		// Runs to completion, advancing a deferral in place (headless, tests; GUI actions never defer)
		Result<JSON> Execute(std::string_view name, const JSON& params, const CommandInvocation& invocation);
		// AutomationServer path: onComplete runs now or during a later Advance.
		RequestHandle Start(std::string_view name, const JSON& params, const CommandInvocation& invocation,
			CompletionCallback onComplete);
		void Advance(std::chrono::microseconds budget); // Deferrals, then at least one unit per running job
		void Cancel(RequestHandle request);
		bool HasExclusiveDeferral() const;
		void BeginInteraction(std::string label);       // GUI only; asserts that none is open (Editor.md §3.2)
		void EndInteraction(bool commit);
		bool IsInteractionOpen() const;
	};

}
```

### 3.2 Scheduling (`AutomationServer::Pump`)
| # | Rule |
|---|---|
| S1 | One FIFO of agent requests; GUI commands bypass it and run first each frame (Editor.md §3.1) |
| S2 | A request waits while an earlier request of its client is queued or deferred (per-client order) |
| S3 | While an exclusive deferral (`play.step`) runs, other non-Read requests wait; Reads of other clients run |
| S4 | While a GUI interaction is open, non-Read agent requests wait ≤ 2 s (injectable clock), then fail with `Busy` (Arch §12.1); Reads and `job.cancel` run |
| S5 | While an export job holds the project lock, `WritesProjectFiles` commands fail at once with `Busy` (hint `job.wait`) |
| S6 | Held requests stay queued and later runnable ones pass them; each `Pump` completes at least one runnable request |

### 3.3 Deferrals and cancellation
Deferrals: `play.step` (frames until the Pump budget is spent; headless: all), `WaitForJob` (long-running commands and
`job.wait`; ends with the job or after `WaitMs`) and GUI `viewport.screenshot {Source: Window}` (after the frame's
capture, Arch §12.1). A deferral never holds an open transaction (asserted; only interactions span frames).

| Source | Queued request | Deferred request | Running synchronous request |
|---|---|---|---|
| `rpc.cancel {ID}` | Removed; `Cancelled` (1007) | Ends `Cancelled` at its next `Advance` | No effect (it completes) |
| MCP `notifications/cancelled` | Removed; no response (MCP rule) | Same, no response | No effect |
| Client disconnect | Removed | Cancelled | Completes; the response is dropped |
| GUI `play.stop` / `play.pause` | — | A running `play.step` ends `Cancelled` first (Auto §4.1) | — |
| `job.cancel {JobID}` | — | Its `WaitForJob` ends `Cancelled`; the job stops at a unit boundary, `OnCancel` kills children and removes staging files | — |

### 3.4 Interactions (Editor.md §3.2)
`BeginInteraction(label)` opens one transaction; GUI commands inside it must be `Undoable` (asserted) and touch into
it; `EndInteraction(true)` commits one entry titled `label` (none if the diff is empty); `EndInteraction(false)` rolls
back to the pre-drag state. In Play the brackets restore on cancel and record nothing. Each applied change inside a
drag bumps `SceneRevision`, so reads during a drag see current values.

## 4. Transactions, undo and revisions (Arch D12)

### 4.1 Targets
| Target | Snapshot (lazy, at the first touch) | Restored by |
|---|---|---|
| Entity (UUID) | `{Exists, JSON, SiblingIndex}`, `JSON` = `SceneSerializer::SerializeEntity` compact text | §4.2 |
| File (`.oxmat` via `material.set`; the source's `.meta` via `asset.set_import_settings`) | Bytes or absent | `WriteFileAtomic` or removal, then `AssetManager::Refresh` (a `.meta` restore re-cooks, a cache hit for previously cooked settings, Arch D6) |
| `ProjectSettings` | Canonical JSON | Atomic `Project.oxproj` rewrite, then reapplied |

Handlers call `Touch(uuid)` before changing an entity, `TouchSubtree(root)` before destroying or moving a subtree,
`RecordCreated(uuid)` after creating one (before = absent), `TouchFile`/`TouchProjectSettings` before writing; the
law and property tests (§22) catch a missing touch. Commit captures after-states and drops unchanged targets; an empty
entry is not pushed. Non-GUI entries are titled `"Agent: <Title>"` (Auto §4.1), so the Edit menu says "Undo Agent:
Create entity".

### 4.2 Restore (target = before-states for undo and rollback, after-states for redo)
1. **Check** (undo and redo only) every target against the entry's other side. An entity mismatch is an `Internal`
   bug (logged Critical); a file or settings mismatch is an outside change: `Conflict` naming the file, both stacks
   cleared (A9). Nothing is applied in either case.
2. **Create** missing target-existing entities as roots with their ID and name.
3. **Detach** every touched target-existing entity: `SetParent(e, root, keepWorld = false, AppendSibling)`.
4. **Destroy** touched entities whose target is absent (their surviving children were detached in step 3; any other
   child was created or destroyed in the same transaction and is absent in the target too).
5. **Place** touched target-existing entities ordered by (target depth, target sibling index) with `SetParent(e,
   target parent, false, index)`: parents first avoids cycles, and ascending indices inserted into lists holding only
   untouched siblings in their unchanged relative order reproduce the exact order.
6. **Replace data**: name, active flag, components (remove those absent from the target, descriptor `FromJSON` for the
   rest) with a restore `SceneReadContext` (handles only, no script-field typing, current layers).
7. **Files and settings**: write the target bytes, then `AssetManager::Refresh` for files and reapply `ProjectSettings`
   (§4.1); then `UpdateWorldTransforms()`.

### 4.3 Stack rules
| Rule | Value |
|---|---|
| Caps | 512 entries and 256 MiB of snapshot text; the oldest are evicted |
| Clearing | A new commit clears redo; `scene.new/open`, `project.create/open`, a step-1 conflict and an `Internal` restore failure clear both |
| Not recorded | Play-mode changes, non-undoable commands, empty diffs |
| `editor.undo` / `redo` | Edit only; `ExpectedRevision` (the GUI passes the revision it displayed, Editor.md §4.2) |
| `SceneRevision` | Starts at 1 per process, never resets (A8); +1 whenever edit content visible at a frame boundary changes: a successful command, undo, redo, interaction cancel or scene replacement; covers the edit scene, `material.set` files and `ProjectSettings` |
| Dirty | Set by any entity change; cleared by `scene.save/open/new` and when undo or redo returns to the save point |

```cpp
namespace Onyx {

	struct EntityState { bool Exists = false; std::string JSON; uint32_t SiblingIndex = 0; };
	struct EntityChange { UUID ID; EntityState Before, After; };
	struct FileChange { std::string Path; std::optional<std::string> Before, After; }; // nullopt = absent

	struct UndoEntry
	{
		std::string Title;                  // Spec Title or interaction label; "Agent: " for non-GUI origins
		CommandOrigin Origin = CommandOrigin::GUI;
		std::vector<EntityChange> Entities; // First-touch order
		std::vector<FileChange> Files;
		std::optional<std::pair<std::string, std::string>> Settings; // Canonical ProjectSettings before, after
		uint64_t Bytes = 0;
	};

	// Lazy before-snapshots of one command or interaction; created only by CommandExecutor. Main thread.
	class EditorTransaction
	{
	public:
		void Touch(UUID entity);         // Before any change; only the first call snapshots
		void TouchSubtree(Entity root);  // The root and every descendant
		void RecordCreated(UUID entity); // Before = absent; asserts the UUID was not touched
		void TouchFile(std::string_view path);
		void TouchProjectSettings();
	};

}
```
`UndoStack` (`MaxEntries` 512, `MaxBytes` 256 MiB) is mutated only by `CommandExecutor`; panels read
`GetUndoEntries()`/`GetRedoEntries()` (oldest first) through `const EditorContext&`.

## 5. Batch, idempotency, merge patches

### 5.1 `scene.batch`
`Ops` (1–10,000) run in order in one transaction: one undo entry, all-or-nothing. Phase 1 validates every op (allowed
fields, ref definitions and uses, payloads on scratch entities); phase 2 applies; a failure rolls back and returns the
error with `error.data.FailedIndex` and a pointer such as `/Ops/3/Components/RigidBody/Mass`. Result `{Count, Refs}`.
In Play, scripts of created entities get `OnCreate` during the call (Runtime.md §3.4), so a phase-2 failure (only
resource exhaustion passes phase 1) restores the data but not script side effects.

| `Op` | Allowed fields (others fail with a pointer) |
|---|---|
| `Create` | `Ref`, `ID`, `Name`, `Parent`, `SiblingIndex`, `Active`, `Components` (full) |
| `Instantiate` | `Ref`, `ID`, `Asset`, `Name`, `Parent`, `SiblingIndex`, `Translation`, `Rotation` |
| `Set` | `Entity`, `Name`, `Active`, `Components` (patch) |
| `SetParent`, `Destroy` | `Entity`, `Parent`, `SiblingIndex`, `KeepWorldTransform`; `Entity`, `IfExists` |

**Refs** match `^\$[A-Za-z_][A-Za-z0-9_]{0,63}$`, are defined once by an earlier `Create` or `Instantiate`, and are
accepted wherever an entity UUID is (`Entity`, `Parent`, entity fields via Core.md's `ResolveEntityReference`); in
`Script.Fields` a string equal to a defined ref becomes its UUID. `Refs` in the result maps each name to its UUID.

```json
{"Ops": [{"Op": "Create", "Ref": "$board", "Name": "Board"}, {"Op": "Create", "Name": "Wall", "Parent": "$board",
	"Components": {"MeshRenderer": {"Mesh": "Builtin/Meshes/Cube"}, "Transform": {"Scale": [1, 17, 1]}}},
	{"Op": "Instantiate", "Ref": "$cell", "Asset": "Assets/Prefabs/Cell.oxprefab", "Parent": "$board"},
	{"Op": "Set", "Entity": "$cell", "Active": false}, {"Op": "Destroy", "Entity": "0a9b8c7d6e5f4a3b", "IfExists": true}]}
```

### 5.2 Idempotency (Arch §12.1, Auto §4.1)
| Command | Idempotent when | Same key, other content |
|---|---|---|
| `scene.create_entity`, batch `Create` | Caller-chosen `ID` whose would-be `SerializeEntity` JSON equals the existing entity: no-op, revision unchanged | `Conflict` |
| `scene.instantiate`, batch `Instantiate` | Caller-chosen root `ID`; descendants' UUIDs come from a generator seeded with SplitMix64(ID), so the subtree is reproducible and compared; the would-be subtree counts the existing subtree's UUIDs as free (Scene.md §7's redraw rule), so a repeat with equal content is a no-op | `Conflict` |
| `scene.destroy_entity`, `asset.delete` | `IfExists: true` (missing targets are listed, not errors) | — |
| `set_components`, `set_parent`, `project.set_settings`, `material.set`, `project.write_file`, `asset.create_folder` | Always (absolute values and merge patches) | — |

### 5.3 Merge patches (RFC 7396; Scene.md §4)
| Value | At | Effect |
|---|---|---|
| `null` | `Components.<Name>` | Removes the component; `Transform` → `InvalidArgument` |
| object | absent component | Added with defaults, then patched (a second collider → `InvalidArgument`) |
| object | present component, settings, material | Recursive merge; the merged value is validated in full before storing |
| `null` / array | field | Resets to the default / replaces the whole array |
| key or `null` | `Script.Fields` | Sets or removes that entry (merge by key) |

## 6. Jobs and journal

### 6.1 Jobs (A11, A12)
- A long-running command starts a `Job` and defers on it; the request completes with the envelope `{JobID, Status:
  Running|Succeeded, Progress: {Done, Total, Message}, Result: TResult|null}` when the job ends or `WaitMs` (default
  90,000, 0–600,000) passes; `job.wait` defers the same way. A failed or cancelled job fails the waiting request with
  its error (`Cancelled` for a cancel). IDs `"job-<n>"` are never reused; the last 64 finished jobs stay queryable.
- **Units:** one source cook, the whole pak write (Core's `PakWriter::Write` is one call in v1; heartbeats cover it,
  A12), 16 MiB of hashing, one child-process poll (which may block ≤ 10 ms when nothing else is runnable, because
  headless `WaitForWork` returns at once while jobs run); every Pump gives each running job at least one unit.
  `LocksProjectFiles()` jobs (export) enable rule S5. Running jobs are cancelled before `project.open`/`project.create`
  replace the project and at exit.
- **Progress:** units call `ReportProgress(Done, Total, Message)`. Once per second each transport writer sends a
  notification for every in-flight request with a token whose last one is ≥ 1 s old: `progress = Done + min(ticks,
  999) / 1000` (ticks = heartbeats since `Done` changed), so the value strictly increases (MCP progress rule).

### 6.2 Journal
A ring of the last 1,000 completed requests of every origin, appended when the response is sent; it feeds
`editor.get_journal`, the Automation panel and "Agent: <Title>" toasts (Editor.md §5).

```cpp
namespace Onyx {

	// A long-running operation in bounded units on the main thread (Arch D3: no worker threads).
	class Job
	{
	public:
		virtual ~Job() = default;
		virtual std::optional<Result<JSON>> Step(JobContext& context) = 0; // One unit; a value when finished
		virtual void OnCancel() = 0;                                       // Kill children, remove staging files
		virtual bool LocksProjectFiles() const = 0;                        // Export: rule S5
	};
	// Owned by EditorContext, advanced by CommandExecutor; keeps the last 64 finished jobs. Main thread.
	class JobManager
	{
	public:
		std::string Start(std::string command, CommandOrigin origin, Scope<Job> job); // "job-<n>"
		Result<void> Cancel(std::string_view jobID);
		const JobRecord* Find(std::string_view jobID) const; // Status, progress, result or error, duration
		std::span<const JobRecord> GetJobs() const;
	};

	struct JournalEntry // Reflected (editor.get_journal)
	{
		uint64_t Seq = 0;
		CommandOrigin Origin = CommandOrigin::GUI;
		std::string Command, Title;
		uint32_t DurationMs = 0;    // Wall clock; diagnostics only (Arch §14)
		std::string Outcome;        // "Ok", "Running" or an ErrorCode name
		uint64_t SceneRevision = 0; // After the command
	};
	class Journal { public: JournalPage Read(const JournalQuery& query) const; }; // Ring of the last 1,000 entries

}
```

## 7. `EditorContext` (the headless core, Arch D13)
`EditorContext` holds `EditorProject {Directory, Settings, AssetManager}`, the edit scene (path or untitled, dirty
flag), the selection (ordered UUIDs, last = active, pruned when entities vanish, never undone, not in `StateHash`),
undo, revision (with its published atomic mirror, A23), interaction, the play-session slot (Phase 8), jobs, journal,
the client list (mirrored from `AutomationServer` each Pump), the viewport camera and debug view (Phase 6), the prefab
library (Scene.md §7) and the services that later `N.0` WPs add by amendment (Roadmap §0): the GPU service
`GetGPU()` (5.0: a lazy device in headless hosts, Arch §12.2, that also accepts an injected `GraphicsDevice`, so
in-process GPU and golden tests share the fixture's device, one device per process, RHI.md R3),
`EditorProject::GetScripts()` (9.0: the project's `ScriptEngine`, created by 9.4 at project open, Arch D55, D103) and
`SetWindowCapture`/`GetWindowCapture()` (11.0: the GUI's `IWindowCapture`, null headless). In an in-process host (`mcp`
engine, `EditorFixture`) `editor.shutdown` disposes the context instead of exiting the process.

```cpp
namespace Onyx {

	enum class EditorMode : uint8_t { Edit = 0, Play, Simulate, Paused };
	enum class EditorHost : uint8_t { GUI = 0, Headless };

	struct ViewportCamera // Reflected; Editor.md's EditorCameraState adds the GUI-local OrbitDistance
	{
		glm::vec3 Position = { 0.0f, 4.0f, 8.0f };   // m
		glm::vec3 Rotation = { -25.0f, 0.0f, 0.0f }; // deg
		float VerticalFieldOfView = 60.0f;           // deg, 1–179
	};

	// Headless editor core; main thread; const for panels, mutable via CommandContext. N.0 WPs add services.
	class EditorContext
	{
	public:
		explicit EditorContext(const EditorContextSpecification& specification); // Host, UUID generator, clock
		bool HasProject() const;
		const EditorProject& GetProject() const;    // Asserts HasProject()
		const Scene& GetEditScene() const;
		const Scene& GetActiveScene() const;        // Runtime scene while playing
		const std::string& GetScenePath() const;    // "" = untitled
		bool IsSceneDirty() const;
		EditorMode GetMode() const;
		EditorHost GetHost() const;
		uint64_t GetSceneRevision() const;
		uint64_t GetFrame() const;
		std::span<const UUID> GetSelection() const;
		const UndoStack& GetUndoStack() const;
		const JobManager& GetJobs() const;
		const Journal& GetJournal() const;
		const ViewportCamera& GetCamera() const;
		std::span<const AutomationClientInfo> GetClients() const;
		const PlaySession* GetPlaySession() const;  // Null in Edit (Phase 8)
	private:
		friend class CommandContext;
		friend class CommandExecutor;
	};

}
```

## 8. Command catalog (Arch §12.1; 79 commands)
**Legend.** Every result also has `State`. Types: `UUID` = 16-hex string, `Asset` = handle or path (Arch §9.1), `Path` =
project path (Arch §8.1), `Abs` = absolute path, `T?` = optional or null; a param without `= default` is required.
Flags: access `R`/`W`/`D`/`X`; mode `E` (Edit) or `P` (Play), else Any; `I` idempotent, `U` undoable, `L` long-running
(job envelope, `WaitMs = 90000`), `F` writes project files, `0` needs no project. **Any command may also fail with**
`InvalidArgument`, `WrongMode`, `Conflict` (`ExpectedRevision`), `Busy` (S4, S5), `Unsupported` (stub, `--gpu none`) and
`Internal`. In Play, scene writes act on the runtime scene, roll back on failure and are never recorded (Arch §10.5).
Every command that writes, moves or deletes files under `Assets/` (`asset.import`, `asset.move`, `asset.delete`,
`asset.set_import_settings`, `material.create`, `material.set` at commit, `prefab.create`, `script.create`, and
`scene.save`, `scene.save_as` and `project.write_file` when they write there, with the undo and redo of their file
snapshots) ends with `AssetManager::Refresh` and returns that report's entries for its own paths (Assets.md §6) in the
result's `Changes[]`, `Diagnostics[]`, `SubAssetChanges[]` and `Truncated`, shaped and capped as `asset.refresh`'s; a
result that already lists `Diagnostics[]` holds them there (`asset.import` per asset, in each `Assets[]` entry's
`Diagnostics[]`, with no top-level list; `asset.set_import_settings`; `project.write_file`). **Result budgets** (A26,
§11.2): every result fits its `ResultBudgetChars`; a `Limit` is an upper bound, and paging commands (`Cursor` in,
`NextCursor` out) stop earlier when the next item would exceed the budget; `+` after the flags marks the `LargeResults`
tools (budget 90,000). **Handlers:** `editor`, `project` (`export`: 10.1), `component`, `log`, `job`, `docs`, `schema`
4.4; `scene`, `asset`, `material`, `prefab` 4.5; `viewport`, `renderer` 6.5 (`set_debug_view` 7.4, the `Colliders` and
`PhysicsBodies` overlays 8.4, `pick` 11.2, `Source: Window`: 11.1 implements the `IWindowCapture` that 11.0 freezes and
11.2's handler calls); `play`, `input`, `physics`, `audio` 8.4 (Runtime.md, Physics.md §9, Audio.md §8); `script` 9.4
(Scripting.md); `player.run` 10.3 (Export.md).

| Command | Params (`= default`, range) | Result | Flags | Errors |
|---|---|---|---|---|
| `editor.get_status` | — | `Server {Name, Version, BuildID}`, `Host`, `Client {Origin, Transport}`, `Protocol`, `CommandsHash`, `Project {Directory, Name, StartScene}?`, `Scene {Path?, Name, Dirty, EntityCount}?`, `Undo {CanUndo, CanRedo, UndoTitle, RedoTitle}`, `Interaction {Open, Label}`, `Jobs[] {JobID, Command, Status}`, `GPU {State Lazy\|Ready\|Disabled\|Failed, Adapter?, Validation}` (never creates the device: `Lazy` until the first rendering request, `Disabled` with `--gpu none`), `ErrorCount` | R I 0, alwaysLoad | — |
| `editor.get_stats` | — | `Profiler[] {Path, MeanMs, MaxMs}` (60 frames), `Renderer?` (RendererStats; the field arrives with WP 6.0's amendment, its case pending on 6.5, and is null without a device), `EntityCount`, `LoadedAssets` (`AssetManager::GetLoadedCount`: load-cache entries, remembered failures excluded), `UndoBytes` | R I 0 | — |
| `editor.undo`, `editor.redo` | `Steps = 1` (1–512) | `Titles[]`, `CanUndo`, `CanRedo` | D E | `Conflict` (§4.2 step 1) |
| `editor.get_history` | `Limit = 50` (1–512) | `Undo[]`, `Redo[]` `{Title, Origin, Bytes}` newest first, `TotalBytes` | R I | — |
| `editor.get_journal` | `Since = 0`, `Limit = 100` (1–500), `Origins[] = []` | `Entries[]` (JournalEntry), `NextCursor`, `Dropped` | R I 0 | — |
| `editor.select` | `Entities: UUID[]` (≤ 10,000; empty clears), `Mode = Replace` (`Replace\|Add\|Toggle`) | `Selection[]` | W | `NotFound` |
| `editor.get_selection` | — | `Selection[]`, `Active: UUID?` | R I | — |
| `editor.shutdown` | `Discard = false` | `{}`, then exit 0 (in-process hosts: the MCP engine is disposed and recreated on the next call; `EditorFixture` disposes its context) | X 0 | `Conflict` (unsaved changes) |
| `project.create` | `Path` (absolute, or relative to the launch directory: `CLAUDE_PROJECT_DIR` for `mcp`, else the working directory; Arch §12.2), `Name = <last segment>`, `AgentFiles = true`, `Open = true` | `Directory`, `Files[]`, `StartScene` | W E 0 | `Conflict` (non-empty directory), `IOError` |
| `project.open` | `Path` (directory or `Project.oxproj`; absolute or launch-relative like `create`), `Discard = false` | `Directory`, `Name`, `StartScene`, `Scene`, `AssetCount` (registered files under `Assets/`, without sub-assets or built-ins), `Warnings[]` (≤ 50: the Error, then the Warning, diagnostics of `AssetManager::GetInitialScanReport`, in report order) | W E I 0 | `NotFound`, `ParseError`, `VersionTooNew`, `Conflict` (unsaved; live session of another process, except where `mcp` attaches instead, §11.4) |
| `project.get_settings` | — | `Settings` (canonical `ProjectSettings`) | R I | — |
| `project.set_settings` | `Patch` (SettingsPatch) | `Settings`; `Project.oxproj` written at commit | W E I U F | `Conflict` (a removed layer is used by the open scene) |
| `project.read_file` | `Path`, `Offset = 0` (bytes), `MaxBytes = 32768` (1 B–16 MiB; the budget cuts earlier at a UTF-8 boundary) | `Path`, `Content`, `Offset`, `Size`, `Truncated`, `NextOffset?`, `Handle?` | R I | `NotFound`, `InvalidArgument` (not UTF-8; use `asset.get`) |
| `project.write_file` | `Path`, `Content` (≤ 16 MiB UTF-8), `CreateDirectories = true` | `Path`, `Bytes`, `Created`, `Handle?`, `AssetType`, `Diagnostics[]` (import diagnostics; for `.lua`, `ScriptEngine::InspectScript` diagnostics once the project has a `ScriptEngine`, Phase 9, Arch D64); under `Assets/` the closing `Refresh` registers and reloads the asset | D I F | `PathOutsideProject` (also `.onyx/`, `.git/`, `*.meta`, `Project.oxproj`), `Conflict` (the open scene's file with unsaved changes; otherwise the scene reloads) |
| `project.list_files` | `Directory = "Assets"`, `Recursive = true`, `Pattern = ""` (name glob), `IncludeMeta = false`, `Limit = 500` (1–5,000), `Cursor = ""` | `Files[] {Path, Type File\|Directory, Size, AssetType?, Handle?}`, `NextCursor` | R I | `NotFound` |
| `project.validate` | — | `Valid`, `ErrorCount`, `WarningCount`, `Errors[]`, `Warnings[]` `{Code, Path, Pointer, Message, Hint}` (≤ 200 each; Export.md §3) | R I | — |
| `project.export` | `OutputDirectory = "Exports/<Name>"` (Path or Abs), `PlayerRuntime = ""`, `Overwrite = false`, `SaveFirst = false`, `WaitMs = 90000` | `Result {OutputDirectory, Executable, Pak, Manifest, Distributable, Reasons[], FileCount, Warnings[]}` (Export.md §2) | X E L F | `Conflict` (unsaved scene without `SaveFirst`; existing export without `Overwrite`; foreign directory), `NotFound` (runtime), the first validation error's code, `IOError` |
| `asset.import` | `Sources[]` (1–256; Abs, or Path outside `Assets/`), `Destination = "Assets"`, `Overwrite = false`, `Settings = {}` (ImportSettingsPatch) | `Assets[] {Source, Path, Handle, AssetType, SubAssets[] {Kind, Index, Name, Handle, Path}, Diagnostics[]}`. All-or-nothing: files staged under dot-names, every source cooked, then renamed and `.meta` written; `.gltf` dependencies copied with their relative layout | W E F | `NotFound`, `Conflict`, `ParseError` (`/Sources/i`), `PathOutsideProject` (dependency `..`) |
| `asset.refresh` | — | `Changes[] {Path, Handle, AssetType, Kind Added\|Modified\|Removed}` (each handle at most once, a move as one `Modified` with its new `Path`; `AssetType` is `AssetChange::Type`; sorted by `Path`, then `Handle`), `Diagnostics[]` (incl. `InspectScript` diagnostics of changed scripts from Phase 9), `SubAssetChanges[]` (≤ 1,000 each), `Truncated`; writes missing `.meta` files and notifies asset listeners (scripts hot-reload during play). The GUI submits it (origin `GUI`) while `AssetManager::HasDetectedChanges` holds a change that its polling detected, no interaction is open and none is queued (Editor.md §2.2), so polling never mutates state outside commands | W I F | — |
| `asset.list` | `Folder = "Assets"` (or `Builtin`), `Recursive = true`, `Type = None`, `IncludeSubAssets = false`, `NameGlob = ""`, `Limit = 200` (1–1,000), `Cursor = ""` | `Assets[] {Handle, Path, AssetType, Name, Parent?}`, `NextCursor` | R I | — |
| `asset.get` | `Asset` | `Handle`, `Path`, `AssetType`, `Name`, `Parent?`, `Settings`, `SubAssets[]`, `Diagnostics[]` (`AssetManager::GetCookDiagnostics`: this process's last cook, empty after a cache hit), `Size` | R I | `NotFound` |
| `asset.move` | `From`, `To` (file or folder under `Assets/`) | `Moved`, `Warnings[]` (glTF dependencies left behind); the open scene's path follows | D E F | `NotFound`, `Conflict` |
| `asset.delete` | `Paths[]` (1–1,000), `IfExists = false`, `Recursive = false` | `Deleted[]`, `Missing[]` | D E F | `NotFound`, `Conflict` (open scene; non-empty folder) |
| `asset.create_folder` | `Path` (under `Assets/`) | `Path`, `Created` | W E I F | `Conflict` (a file is there) |
| `asset.find_references` | `Asset`, `Limit = 200` (1–1,000) | `References[] {Path, Pointer, Entity?}` over the open scene and every scene, prefab and material file; `Truncated` | R I | `NotFound` |
| `asset.set_import_settings` | `Asset` (a source file), `Settings` (ImportSettingsPatch) | As `asset.get`, plus `Diagnostics[]`; ends with `Refresh`, and an Error for the source in its report restores the `.meta` and refreshes again; undo restores the previous `.meta` through a file snapshot (Arch D65) | W E I U F | `ParseError` |
| `asset.clear_cache` | — | `DeletedFiles`, `FreedBytes` | W E I | — |
| `material.create` | `Path` (`.oxmat` under `Assets/`), `Material = {}` (MaterialFull), `Overwrite = false` | `Handle`, `Path`, `Material` | W E F | `Conflict` |
| `material.get` | `Asset` | `Handle`, `Path`, `ReadOnly` (glTF or built-in), `Material` | R I | `NotFound` |
| `material.set` | `Asset` (an `.oxmat`), `Patch` (MaterialPatch) | `Handle`, `Path`, `Material`; written at commit, then `Refresh` | W I U F | `InvalidArgument` (read-only: copy it with `material.create`) |
| `prefab.create` | `Entity`, `Path` (`.oxprefab` under `Assets/`), `Overwrite = false` | `Handle`, `Path`, `EntityCount`, `Warnings[]` (script fields pointing outside) | W F | `NotFound`, `Conflict` |
| `component.list_types` | `Names[] = []`, `IncludeSchema = false` | `Components[] {Name, DisplayName, Documentation, Removable, IsCollider, FirstActiveWins, Fields[] {Name, Kind, Units, Minimum?, Maximum?, EnumNames[], AssetType, Default, Documentation}, Schema?}` | R I 0 + | `NotFound` (with suggestion) |
| `scene.new` | `Path = ""` (untitled), `Template = Default` (`Default` = camera, sun, environment; `Empty`), `Discard = false` | `Path?`, `Name`; nothing is written until a save | W E | `Conflict` (unsaved; `Path` exists) |
| `scene.open` | `Path` (Scene path or handle), `Discard = false` | `Path`, `Name`, `EntityCount`, `Warnings[]` | W E I | `NotFound`, `ParseError`, `VersionTooNew`, `Conflict` |
| `scene.save` | — | `Path`, `Handle`, `Bytes` (canonical, atomic; `.meta` on first save) | W I F | `InvalidArgument` (untitled: use `save_as`) |
| `scene.save_as` | `Path` (`.oxscene` under `Assets/`), `Overwrite = false` | As `save` | W F | `Conflict` |
| `scene.query` | `Scene = Active` (`Active\|Edit`), `Filter {IDs[], Name, NamePrefix, Tag, WithComponents[], WithoutComponents[], Under: UUID?}` (ANDed; `Name` is a glob with `*` and `?`), `Include[] = []` (component names or `"*"`), `IncludeWorld = false`, `Limit = 100` (1–1,000), `Cursor = ""` | `Entities[]` in scene order: the file-format entity (Scene.md §6.1) with only the included components, plus `ComponentNames[]` and optional `World {Translation, Rotation, Scale}`; `Total`; `NextCursor` (UUID of the last entity) | R I + | `NotFound` (`Under`), `Conflict` (cursor entity gone) |
| `scene.get_entity` | `Entity`, `Scene = Active`, `Include[] = ["*"]`, `IncludeWorld = false` | `Entity` (as in `query`), `Children[]` | R I | `NotFound` |
| `scene.get_hierarchy` | `Scene = Active`, `Root: UUID? = null`, `MaxDepth = 64` (1–64), `Limit = 300` (1–10,000), `Cursor = ""` | `Nodes[] {ID, Name, Parent, Depth, Active, ChildCount}` in scene order, `NextCursor` (UUID of the last node) | R I | `NotFound`, `Conflict` (cursor entity gone) |
| `scene.create_entity` | `ID: UUID?`, `Name = "Entity"`, `Parent: UUID?`, `SiblingIndex = -1` (append), `Active = true`, `Components = {}` (ComponentsFull) | `ID`, `Created` (false = idempotent repeat) | W U (I with `ID`) | `NotFound` (parent), `Conflict` (`ID`) |
| `scene.destroy_entity` | `Entities[]` (1–10,000), `IfExists = false` | `Destroyed[]`, `Missing[]`, `Count` (with descendants) | D U | `NotFound` |
| `scene.set_components` | `Entity`, `Name: string?`, `Active: bool?`, `Components = {}` (ComponentsPatch) | `ID`, `Changed` | D I U | `NotFound`, `InvalidArgument` (Transform removal, second collider, cross-field rule) |
| `scene.set_parent` | `Entities[]` (1–10,000; placed consecutively), `Parent: UUID?` (null = root), `SiblingIndex = -1`, `KeepWorldTransform = true` | `Moved[]` | W I U | `NotFound`, `InvalidArgument` (cycle at `/Parent`) |
| `scene.duplicate` | `Entities[]` (1–10,000) | `Created[]` (new roots, each right after its source), `Count` | W U | `NotFound` |
| `scene.instantiate` | `Asset` (Prefab or Model), `ID: UUID?`, `Name = ""`, `Parent: UUID?`, `SiblingIndex = -1`, `Translation: vec3?`, `Rotation: vec3?` | `ID`, `Count`, `Created` | W U (I with `ID`) | `NotFound`, `InvalidArgument` (type; a malformed `ID`, checked before instantiation), `ParseError`, `Conflict` |
| `scene.batch` | `Ops[]` (§5.1) | `Count`, `Refs {}` | D U | Those above, with `error.data.FailedIndex` |
| `script.create` | `Path` (`.lua` under `Assets/`, stem = class name), `Template = Behaviour` (`Behaviour\|Test`) | `Path`, `Handle` (same content = no-op) | W I F | `Conflict` (different content) |
| `script.check` | `Path = ""` (path or handle) or `Code = ""` (exactly one) | `Diagnostics[] {Line, Message, Severity}`; script problems are diagnostics, never command errors | R I | `NotFound` |
| `script.eval` | `Code` (≤ 64 KiB), `Entity: UUID?` (runs in that instance's environment with `self`) | `Value` (Lua→JSON per Scripting.md §14), or `Value: null`, `Truncated: true` and `Size` when it exceeds the budget (hint: return a smaller value) | X P | `ScriptError` (message and traceback; nothing logged or faulted), `WrongMode` (Simulate), `NotFound` |
| `script.get_properties` | `Path` (path or handle) | `Script`, `Path`, `Properties[]`, `Callbacks[]`, `Diagnostics[]` | R I | `NotFound` |
| `script.get_errors` | — | `Errors[]`, `Dropped` (this session's records; in Edit the last session's, cleared by `play.start`) | R I | — |
| `script.get_api` | `Table = ""` | Empty: the index `Tables[] {Name, Summary, MemberCount}`; else that table's `api.json` record (Scripting.md §13); the whole `api.json` comes only from `docs.export` | R I 0 | `NotFound` |
| `script.get_api_coverage` | `OnlyMissing = true` | `Bindings`, `Callbacks`, `ComponentFields`, `Components` (each `{Total, Covered, Uncovered[]}`; this process's counters); with `OnlyMissing: false` also `Dumps[]`, the `LuaBindings`, `ComponentFields` and `Components` `CoverageDump`s with their universes (Testing.md §6.2, Arch D53) | R I 0 | — |
| `play.start` | `Mode = Play` (`Play\|Simulate`), `Seed: uint64? = null` (null = drawn from the OS CSPRNG and reported; ≤ 2^53 − 1), `FixedTimestep = 0` (0 = project, else 0.001–0.1 s: overrides `Simulation.FixedTimestep` exactly like the player's `--fixed-dt`, Runtime.md §11.4), `ViewportWidth = 0`, `ViewportHeight = 0` (0 = `ProjectSettings.Window`, else 64–16,384 px: the session's logical viewport, what `Application.GetViewportSize`, input positions and UI layout use, like the player's `--width/--height`; the GUI game view letterboxes it, A21), `Paused = true` (headless: frames advance only through `play.step` either way), `RunTests = true` (the project's `Test.Case`s run in this session; without it they register nothing and `Tests` stays empty; the GUI toolbar passes `false`, A29, Arch D90) | `Mode`, `Seed`, `FixedTimestep`, `ViewportWidth`, `ViewportHeight`, `Frame` (0), `Paused`, `RunTests`, `EntityCount` | W E | — |
| `play.stop` | — | `Stopped` (false in Edit), `Frame`, `StateHash?` | W I | — |
| `play.pause`, `play.resume` | — | `Paused`, `Frame` (headless `resume` clears `Paused`; frames still advance only through `play.step`, Arch §16.5) | W P I | — |
| `play.step` | `Frames = 1` (1–100,000), `Input[]` (`InputEvent`s, Core.md §3.4, Arch D31, ≤ 10,000; `Frame` a 0-based offset from the first stepped frame), `InputFile = ""` (`.oxinput`, attached at the first stepped frame, so its frames are relative to it; later events stay pending across calls, Runtime.md §9; pass it once: attaching while an earlier script still has pending events is `Conflict`, A22), `StopOn = Error` (`Error\|Never`), `ScreenshotFrames[]` (≤ 16; `k` = after the k-th stepped frame of this call, 1 ≤ k ≤ `Frames`), `ScreenshotWidth = 0`, `ScreenshotHeight = 0` (0 = the session viewport, A21), `Inline = false` (with `Inline`, at most 4 `ScreenshotFrames`, A26) | `Frame` (completed frames since play start), `Time`, `FramesRun`, `StopReason` (`Completed\|Error\|Quit`; `Quit`: the game called `Application.Quit`, the frame rendered its screenshots, then the session stopped), `StateHash`, `NewErrorCount`, `Errors[≤ 5] {Seq, Frame, File, Line, Entity, Callback, Message}`, `Tests {Total, Passed, Failed, Pending}` (session counts after the call, zeros without `RunTests`; cases through `play.get_state {IncludeTestCases}`, A29), `Spawned`, `Destroyed`, `Screenshots[] {Frame, Path, Width, Height, PNG?}`; a running session is paused first | W P | `Cancelled`, `NotFound` (`InputFile`), `ParseError` (`InputFile`), `Conflict` (`InputFile` while events are pending), `InvalidArgument` (a `ScreenshotFrames` entry outside 1–`Frames`; more than 4 with `Inline`), `GPUError` |
| `play.load_scene` | `Path` (Scene path or handle) | `Path`, `Frame`; `RequestLoadScene`: the saved file loads at step 8 of the next frame; a load failure is logged and keeps the scene (Runtime.md §3.6) | W P | `NotFound`, `InvalidArgument` (not a Scene) |
| `play.get_state` | `IncludeSession = false`, `IncludeTestCases = false` | `Mode`, `Paused`, `Frame`, `Time`, `FixedTimestep`, `Seed`, `TimeScale`, `StateHash?`, `Scene?`, `EntityCount`, `Session?` (JSON, with `IncludeSession`; `SessionTruncated` when over the budget: read keys with `script.eval`), `FaultedScripts`, `Tests?` (Test API counts; `Cases[]` with `IncludeTestCases`, budget-paged, Scripting.md §14; in Edit the last session's, cleared by `play.start`, as `script.get_errors`, so a harness reads final statuses after a game's quit stopped the session, Arch D102) | R I | — |
| `input.inject` | `Events[]` (`InputEvent`s, 1–1,000; `Frame` relative to the next frame) | `Queued`, `FirstFrame`, `LastFrame` | W P | — |
| `physics.get_body` | `Entity` | `Entity`, `Solid?`, `Trigger?` (Physics.md §9) | R P I | `NotFound` |
| `audio.get_state` | — | Audio.md §8 report | R I | — |
| `viewport.screenshot` | `Source = Game` (`Game\|Editor\|Window`), `Width = 1280` (16–7,680), `Height = 720` (16–4,320), `Overlays = {}` (Editor source only, members added with their producers, Arch D85: `Grid = true` (WP 6.5); `Colliders = None\|Selected\|All (= Selected)` and `PhysicsBodies = false` (WP 8.4; physics bodies need a play or Simulate session); entity icons are GUI glyphs, never a parameter; the GUI's view-only toggles never change a command result, Editor.md §4.3), `Inline = false`, `Path = ""` (`.png`; default `.onyx/Screenshots/<Seq>.png`) | `Path`, `Width`, `Height`, `Source`, `Frame`, `PNG?` (base64 with `Inline`) | W | `NotFound` (no primary camera), `Unsupported` (`--gpu none`; `Window` headless), `GPUError` |
| `viewport.set_camera` | `Position: vec3?`, `Rotation: vec3?`, `VerticalFieldOfView: float?` (1–179) | `ViewportCamera` | W I | — |
| `viewport.get_camera` | — | `ViewportCamera` | R I | — |
| `viewport.focus` | `Entities[]` (1–10,000) | `ViewportCamera` (framing their world bounds) | W I | `NotFound` |
| `viewport.pick` | `X`, `Y` (pixels, top-left origin), `Width = 1280`, `Height = 720` | `Entity: UUID?`, `FromIcon` (Editor.md §6.3) | R I | `WrongMode` (Play) |
| `renderer.get_stats` | — | `RendererStats` (Renderer.md §15) | R I | `Unsupported` (no device) |
| `renderer.set_debug_view` | `View = Lit` (Arch §13.5 list) | `View` | W I | `Unsupported` (`Wireframe` without `fillModeNonSolid`) |
| `log.read` | `Since = 0`, `MinLevel = Info` (`Trace\|Info\|Warning\|Error\|Critical`), `Logger = All` (`All\|Onyx\|App\|Script`), `Limit = 100` (1–500) | `Entries[]` (Core.md `LogEntry`), `NextCursor` (also where the budget stopped the page), `Dropped` | R I 0 | — |
| `job.wait` | `JobID`, `WaitMs = 90000` | The job's envelope | R I 0 | `NotFound`, the job's error, `Cancelled` |
| `job.cancel` | `JobID` | `JobID`, `Status` | W I 0 | `NotFound` |
| `job.list` | — | `Jobs[] {JobID, Command, Origin, Status, Progress, DurationMs}` | R I 0 | — |
| `player.run` | `Directory` (an export's `OutputDirectory`; Path or Abs), `Frames` (1–1,000,000), `Seed`, `FixedTimestep = 0`, `ViewportWidth = 0`, `ViewportHeight = 0` (0 = the game's `ProjectSettings.Window`; `--width/--height`), `InputFile = ""`, `ScreenshotFrames[]` (≤ 16; `k` = after k frames, `--screenshot k`), `CheckpointInterval = 60` (0–1,000,000; `--checkpoint-interval`), `RunTests = true` (`--tests`: the game's `Test.Case`s run and count toward the exit code, A29), `GPU = "auto"`, `TimeoutMs = 600000`, `WaitMs = 90000` | `Result {Outcome (Passed\|Failed\|StartupFailed\|Crashed\|TimedOut), ExitCode, Report (PlayerReport, with its `Environment`), HashComparable (the report's `Environment` equals the editor's, so its hashes must equal `play.step`'s; A33, Arch D111), StderrTail[] (≤ 50 lines)}` (Export.md §8) | X L | `NotFound` (no `ExportManifest.json`), `Unsupported` (other platform), `Internal` (usage exit or no report), `IOError`, `Cancelled` |
| `docs.get` | `Topic` (`Workflow\|Components\|Commands\|FileFormats\|ProjectLayout\|ScriptingAPI`), `Section = ""` | `Topic`, `Section`, `Markdown`, `Sections[]`; a topic over 40,000 chars without `Section` returns its overview and section list | R I 0 + | `NotFound` (section), `Unsupported` (`ScriptingAPI` before Phase 9) |
| `docs.export` | `OutputDirectory` (Path or Abs) | `Files[]`: `api.json` and `onyx.d.lua` (Phase 9), `commands.json` (`rpc.discover`), `MCPInstructions.md` (the §11.3 server instructions), one Markdown file per topic | W I 0 | `IOError` |
| `schema.get` | `Format` (`Scene\|Prefab\|Material\|Project\|AssetMeta\|InputScript\|PlayerReport\|ExportManifest\|UserSettings\|EditorSession`) | `Format`, `Schema` | R I 0 + | Every `Schema` describes the whole document, its required root `FormatVersion` and `Type` included (Core.md §2.5: `GenerateDocumentSchema` for a reflected document, and a module-assembled schema such as the entity schema adds the same two keys), so a real file validates against it (Arch D39). `Unsupported` for a format whose row has not landed: 4.4 ships `Scene`, `Prefab`, `Material`, `Project`, `AssetMeta` and `EditorSession`; the `N.0` that freezes a later type adds its row with a case pending on the implementing WP (5.0 `PlayerReport` → 5.6, 8.0 `InputScript` → 8.1, 10.0 `ExportManifest` → 10.1 and `UserSettings` → 10.2) |

## 9. Wire protocol (JSON-RPC 2.0 over NDJSON; Arch §12.2, Auto §5)
| Rule | Behaviour |
|---|---|
| Framing | One UTF-8 JSON value per `\n`-terminated line; one trailing `\r` stripped; empty lines ignored; writers emit `WriteJSONCompact` |
| Limits | Line ≤ 16 MiB (the rest of an overlong line is discarded, then `-32700`); nesting ≤ 64 by pre-scan (Core.md `ParseJSON`); batch ≤ 1,000 |
| Requests | `"jsonrpc": "2.0"`, `method`, `id` (string, or integer within ±(2^53 − 1); `null` → `-32600`); `params` an object or absent; a duplicate in-flight `id` per client → `-32600` |
| Notifications | No `id`; never answered, even on error; unknown notification methods are ignored |
| Batches | Executed in order, not atomically (atomicity is `scene.batch`); one response array; none if all were notifications; `[]` → one `-32600` |
| Rejected framing | `Content-Length:` headers are not JSON: `-32700` on stdio; a first TCP line closes the connection (§10.2) |
| Keys | The JSON-RPC envelope keeps its lowercase keys; Onyx payloads are PascalCase (D14) |

| Native method | Params → result |
|---|---|
| `rpc.hello` | `{Token, Client: {Name, Version}, Protocol: 1, Origin = RPC}` (`RPC\|MCP\|CLI`) → `{Server: {Name, Version, BuildID}, Protocol: 1, CommandsHash, SceneRevision}`; answered on the I/O side, `SceneRevision` from the published atomic mirror (A23); required first on TCP, optional on stdio (no token there); another `Protocol` → `Unsupported` listing `[1]` |
| `rpc.discover` | `{}` → `{Protocol, Server, CommandsHash, Commands[] {Name, Title, Description, Access, Mode, Idempotent, Undoable, LongRunning, RequiresProject, Params, Result, Examples}}` (OpenRPC-like, Auto §4.1) |
| `rpc.cancel` | `{ID}` as a request (→ `{Cancelled: bool}`) or a notification (§3.3) |
| `rpc.progress` | Server notification `{ID, Progress, Total?, Message}` for in-flight long-running commands and `play.step` (§6) |

| Code | `Kind` | Typical cause | | Code | `Kind` | Typical cause |
|---|---|---|---|---|---|---|
| −32700 | `InvalidJSON` | Malformed protocol line, depth, size | | 1005 | `ScriptError` | Lua compile or runtime error |
| −32600 | `InvalidRequest` | Not a JSON-RPC request | | 1006 | `IOError` | OS read, write or spawn failure |
| −32601 | `MethodNotFound` | Unknown method (suggestion) | | 1007 | `Cancelled` | `rpc.cancel`, Stop, `job.cancel` |
| −32602 | `InvalidArgument` | Params fail validation | | 1008 | `Unsupported` | Stub, `--gpu none`, headless limits |
| −32603 | `Internal` | Bug caught at a boundary | | 1009 | `Unauthorized` | Missing or wrong token |
| 1001 | `NotFound` | Entity, asset, file, job | | 1010 | `PathOutsideProject` | Sandbox violation (§10.4) |
| 1002 | `WrongMode` | Mode, no project | | 1011 | `ParseError` | Bad document, corrupt file |
| 1003 | `Conflict` | ID, revision, existing file, lock | | 1012 | `VersionTooNew` | `FormatVersion` too new |
| 1004 | `Busy` | Human drag, export lock | | 1013 | `GPUError` | Device or feature failure |

`error.data = {Kind, Pointer, Hint, State}` (Arch §12.2), plus `FailedIndex` for `scene.batch`; protocol errors use the
kinds above. The three protocol kinds (`InvalidJSON`, `InvalidRequest`, `MethodNotFound`) are framing errors, not
`ErrorCode` enumerators; `ParseError` (1011) always means a bad document or file, never a malformed request line. The
`message` is one sentence naming the offending field, file or entity (Arch §7).

## 10. `AutomationServer`, transports, session file, security

### 10.1 Server and transports
```cpp
namespace Onyx {

	using ClientID = uint32_t; // 0 = in-process

	struct AutomationRequest // Parsed on an I/O thread, executed on the main thread
	{
		ClientID Client = 0;
		std::string Method;
		JSON ID, Params, ProgressToken; // ID null for notifications; ProgressToken null = no progress
		uint32_t BatchID = 0, BatchIndex = 0;
	};

	// NDJSON byte transport that owns its threads. Send and Close are thread-safe and never block.
	class ITransport
	{
	public:
		virtual ~ITransport() = default;
		virtual Result<void> Start(ILineSink& sink) = 0;          // AutomationServer, or MCPAdapter in mcp mode
		virtual void Stop() = 0;                                  // Closes everything, joins threads; idempotent
		virtual void Send(ClientID client, std::string line) = 0; // Queued; appends '\n'
		virtual void Close(ClientID client) = 0;
	};

	// §9 framing and envelope checks. Pure and thread-safe.
	class JSONRPCCodec
	{
	public:
		static constexpr size_t MaxLineBytes = 16 * 1024 * 1024;
		static constexpr uint32_t MaxDepth = 64, MaxBatch = 1000;
		static DecodedLine Decode(std::string_view line); // Requests, or the error responses to send
		static std::string EncodeResult(const JSON& id, const JSON& result);
		static std::string EncodeError(const JSON& id, const Error& error, const JSON& state);
		static std::string EncodeNotification(std::string_view method, const JSON& params);
	};

	// Schedules requests (§3.2). Connect, Disconnect, Submit, Cancel: any thread; Pump, WaitForWork: main thread.
	class AutomationServer
	{
	public:
		AutomationServer(CommandExecutor& executor, EditorContext& context, const AutomationServerSpecification& spec);
		Result<void> AddTransport(Scope<ITransport> transport);
		ClientID Connect(std::string transport);
		void Disconnect(ClientID client);                    // Cancels its queued and deferred requests
		void Submit(AutomationRequest request);              // Wakes the GUI with Window::PostEmptyEvent (Auto §5)
		void Cancel(ClientID client, const JSON& requestID);
		uint32_t Pump(std::chrono::microseconds budget);     // Returns the number of completed requests
		bool WaitForWork(std::chrono::milliseconds timeout); // Returns at once while deferrals or jobs run
	};

}
```

| Transport | Threads | Rules |
|---|---|---|
| `StdioTransport` (`--rpc-stdio`, `mcp`) | Reader (blocking reads of fd 0), writer (queue + 1 s heartbeat) | Hygiene (§19) before any output; stdin EOF → shutdown request; one client |
| `TCPTransport` (GUI, `serve`, `mcp`) | One I/O thread: asio `io_context` (Arch D27) | `127.0.0.1`, OS-assigned port; ≤ 8 connections; per-connection write queue ≤ 64 MiB (overflow closes); 1 s timer for heartbeats and the hello deadline |
| In-process | None | `ClientID` 0: GUI queue, scenario runner, tests; the MCP in-process engine is a client |

`--rpc-stdio` and `run` write a lock-only session file (`Port` 0); `docs export` writes none (A13).

### 10.2 TCP connection lifecycle
1. Accept; a 9th concurrent connection is closed at once. The first byte must be `{`: anything else (HTTP methods,
   `Content-Length`, TLS, a batch) closes the connection without a reply, which blocks browser requests.
2. The first message must be one `rpc.hello` within 5 s of accept, else the connection closes. A missing or wrong
   `Token` (constant-time compare of the 64 hex chars) or another first method → `1009 Unauthorized`, then close.
3. Afterwards requests go to `Submit`; `rpc.cancel` is handled on the I/O thread; responses and progress use the
   connection's write queue. A closed connection cancels its queued and deferred requests (§3.3).

### 10.3 Editor session file (`<project>/.onyx/EditorSession.json`, Type `EditorSession`)
`{"CommandsHash": "9c1f0e7a3b2d4c55", "EngineVersion": "0.1.0+3f2a9c0", "FormatVersion": 1, "Pid": 41237, "Port":
45811, "Project": "<repo>/build/linux-gcc-release/AgentRuns/Trifall/Trifall", "Protocol": 1, "StartedAt":
"2026-12-01T14:03:22Z", "Token": "<64 hex>", "Type": "EditorSession"}` (canonical multi-line on disk; `Token` is `""`
when `Port` is 0).
- Written by `WriteFileAtomic(OwnerOnly)` (0600 / owner-only DACL, Core.md §3.1) after `listen` and after a project
  opens; rewritten on project switch; removed on clean exit or project close only if it still names this `Pid`.
- **Token:** 32 bytes of `SecureRandom::Fill`, hex, one per process; never logged, journaled, recorded or returned (the
  Automation panel shows port and path only, Editor.md §5).
- **Liveness:** `Pid` not running (Platform's `IsProcessAlive`, Core.md §3.3), or `Port` ≠ 0 and the connection or
  `rpc.hello` fails → stale, replaced. A live file of another process makes `project.open` fail with `Conflict` naming
  its pid (hint: close it, attach, or delete the file if no editor runs; Editor.md §12), except in the MCP adapter's
  in-process backend, which attaches to a live editor of the same build instead (§11.4).

### 10.4 Security (Arch §12.2; threat model Auto §4.1)
| Threat | Control |
|---|---|
| Remote or browser access | Loopback only; first byte `{`; token in `rpc.hello` within 5 s |
| Other local users | Owner-only `EditorSession.json`; 256-bit token |
| Resource exhaustion | Line, depth, batch, op, frame and connection limits; write-queue caps; `Busy` instead of unbounded waits |
| Path traversal | Every path param passes `ValidateProjectPath` (no `..`, absolute or `\`, no symlink escape) → `PathOutsideProject`. Exceptions: `project.create/open Path`, `asset.import Sources` (read-only), `project.export OutputDirectory` and `PlayerRuntime`, `player.run Directory`, `docs.export OutputDirectory` |
| Engine-owned files | `project.write_file` refuses `.onyx/`, `.git/`, `*.meta`, `Project.oxproj`; deletes outside `Assets/` are impossible |
| Arbitrary code | `script.eval` only in Play, inside the game sandbox and limits (Arch §11.1); the only spawned processes are `OnyxPlayer` (`player.run`, export smoke run) and, for macOS exports, `/usr/bin/codesign` (Export.md) |
| Shipped games | `OnyxPlayer` opens no socket and links no transport (A1, symbol scan) |

## 11. MCP adapter (`OnyxEditor mcp`; Auto §1–§2)

### 11.1 Eras and methods
The reader thread picks the era per message (`basic/versioning.mdx`): `params._meta` with
`io.modelcontextprotocol/protocolVersion` → modern stateless service; `initialize` → legacy service for the rest of the
process; another request without modern `_meta` before `initialize` → `-32602`. Bad input never exits the process
(a server that exits when probed is skipped for 7 days, Auto §2.2).

| Method | Modern `2026-07-28` | Legacy `2025-11-25`, `2025-06-18` |
|---|---|---|
| `_meta` | `protocolVersion` and `clientCapabilities` required, else `-32602`; another version → `-32022` `{supported: ["2026-07-28","2025-11-25","2025-06-18"], requested}` | — |
| `server/discover` | `{resultType: "complete", supportedVersions: ["2026-07-28"], capabilities: {tools: {listChanged: false}}, instructions, ttlMs: 3600000, cacheScope: "public"}` | `-32601` |
| `initialize` | — | Echoes `2025-11-25` or `2025-06-18`, else `2025-11-25`: `{protocolVersion, capabilities: {tools: {listChanged: false}}, serverInfo, instructions}`; `notifications/initialized` ignored; `ping` → `{}` |
| `tools/list` | All tools in name order, one page, `ttlMs: 3600000`, `cacheScope: "public"` | Same tools; no `resultType`, `ttlMs`, `cacheScope` |
| `tools/call` | §11.2 | §11.2 without `resultType` |
| `subscriptions/listen` | `notifications/subscriptions/acknowledged` with `_meta["io.modelcontextprotocol/subscriptionId"]` = the request id and `notifications: {}` (tools never change within a process); open until cancelled | `-32601` |
| Notifications | `notifications/cancelled {requestId}` (§3.3); `notifications/progress` for `_meta.progressToken` | Same |
| Others | `-32601` | `-32601` |

Modern results carry `_meta["io.modelcontextprotocol/serverInfo"] = {name: "onyx", version}`; the only capability is
`tools` (Auto §1.5).

### 11.2 Tools
- **Definition:** `name` (command name with `_`), `title`, `description`, `inputSchema` (§2.2; no params →
  `{"type":"object","additionalProperties":false}`), `annotations {readOnlyHint: Access = Read, destructiveHint:
  Access ∈ {Destructive, Execute}, idempotentHint, openWorldHint: false}`; `_meta {"anthropic/alwaysLoad": true}` on
  `editor_get_status` only and `{"anthropic/maxResultSizeChars": 100000}` on the `LargeResults` tools `docs_get`,
  `schema_get`, `scene_query` and `component_list_types` (claude-code-docs `mcp.md`); no `outputSchema` (A16). A test
  caps each tool at 32 KiB and the whole compact `tools/list` result at a total bound (A31): WP 4.3 measures the
  Phase 4 total, sets the bound to that size rounded up to the next 16 KiB plus 25 % headroom, records it here in its
  commit, and every later phase's added tools must fit it or raise it through a `docs/Decisions.md` entry. The bound
  matters to clients that load tools upfront (`ENABLE_TOOL_SEARCH=false`, other MCP clients); Claude Code defers them
  by default, which the agent runs use (Arch D97), so each description's first sentence carries the search keywords.
- **Success:** `{content: [{type: "text", text: <compact result>}], structuredContent: <result>, isError: false}`; a
  `PNG` field leaves both and becomes `{type: "image", data, mimeType: "image/png"}` (shown inline, Auto §2.2).
- **Errors:** unknown tool → JSON-RPC `-32602` "Unknown tool: x"; `-32602` and 1xxx command errors → `isError: true`,
  text `"<Kind>: <Message> (at <Pointer>). Hint: <Hint>"` (≤ 2,000 chars, under the 11,000-char truncation),
  `structuredContent {Error: {Code, Kind, Message, Pointer, Hint}, State}`; `-32603` stays a JSON-RPC error; a request
  cancelled by `notifications/cancelled` gets no response.
- **Result budgets** (A26). Claude Code moves a successful text result above 50,000 characters (above the declared
  `maxResultSizeChars` for the `LargeResults` tools) into a file under `~/.claude/projects/` and shows the model only
  the path; image results count against `MAX_MCP_OUTPUT_TOKENS` (25,000 by default; claude-code-docs `mcp.md`, "MCP
  output limits and warnings"). Every command therefore keeps its compact result text within `ResultBudgetChars`
  (45,000; 90,000 for `LargeResults`): pagers stop at the budget and return `NextCursor`, single values truncate with
  `Truncated: true` and a hint, and `play.step`/`viewport.screenshot` inline at most 4 PNGs per call. As a guard, the
  adapter replaces any text above its tool's threshold with `{Truncated: true, Size, Hint, State}` (the hint names the
  command's paging parameter) and logs a warning; the budget law (§22) fails if the guard ever fires on an example.

### 11.3 Instructions (≤ 4,096 chars, tested)
The instructions are sentence units in this order (A32, Arch D112). `MCPAdapter` serves, joined by single spaces, the
units whose commands are all registered in the frozen registry, so the Phase 4 text has no play, screenshot, export or
player unit and later phases need no edit; `docs export` writes the served text as `MCPInstructions.md`, which
`Lint: AgentDocs references` checks. A test compares the served text with this table for the Phase 4 registry and the
full registry, and the full text stays within 4,096 characters.

| # | Commands that must be registered | Text |
|---|---|---|
| 1 | `editor.get_status`, `project.create` | Onyx game editor. Start with editor_get_status. No project: project_create {Path, Name} (Path may be relative to your working directory; opens it and scaffolds Assets/Scenes/Main.oxscene with a camera, sun and environment). |
| 2 | `docs.get`, `component.list_types` | Read docs_get {Topic: "Workflow"} once; component_list_types gives the components. |
| 3 | `docs.get`, `script.get_api` | docs_get {Topic: "ScriptingAPI"} gives the Lua API. |
| 4 | `project.write_file`, `material.create` | Write scripts and data with project_write_file (returns diagnostics), materials with material_create. |
| 5 | `scene.batch`, `scene.create_entity`, `scene.set_components`, `scene.save` | Author scenes with scene_batch (atomic, "$name" refs) or scene_create_entity and scene_set_components (merge patch; null removes); scene_save writes the scene. |
| 6 | `scene.query`, `log.read` | Inspect with scene_query and log_read. |
| 7 | `play.start`, `play.step` | Test with play_start {Seed} (paused) and play_step {Frames, Input}: deterministic, returns StateHash, Tests and Errors; pass an InputFile once, and ScreenshotFrames [k] means after the k-th stepped frame. |
| 8 | `play.stop` | play_stop discards play changes. |
| 9 | `viewport.screenshot` | See the game with viewport_screenshot {Inline: true}. |
| 10 | `project.export`, `job.wait`, `player.run`, `play.step` | Ship with project_export, job_wait and player_run; its StateHash equals play_step's when it reports HashComparable. |
| 11 | — | Prefer project paths (Assets/…, Exports/…) to absolute ones. IDs are 16-hex strings; colors sRGB 0-1; degrees, metres, seconds; assets accept paths such as Builtin/Meshes/Cube. |
| 12 | `log.read` | Every result has State {Mode, SceneRevision, Frame, LogCursor, NewErrorCount}: if NewErrorCount > 0, call log_read {Since}. Errors carry Kind, Pointer and Hint. |
| 13 | `editor.undo` | editor_undo reverts. |
| 14 | `project.read_file` | Large results come in pages: pass NextCursor back as Cursor (NextOffset as Offset for project_read_file). |
| 15 | `project.open` | If a GUI editor already has the project open, project_open attaches to it and your edits appear there live. |

### 11.4 Backends
| Step | Rule |
|---|---|
| Startup | Stdio hygiene; flags; register and freeze the registry. No engine, project, log file or GPU work, so `tools/list` answers in < 1 s |
| Project | `--project` → `CLAUDE_PROJECT_DIR` → cwd (Auto §2.1), used only if it contains `Project.oxproj` |
| First `tools/call` | `--attach auto` (default): a live session of the launch project with `Port` ≠ 0 and equal `CommandsHash` → **Attached** (TCP, `rpc.hello {Origin: MCP}`). Otherwise **InProcess**: a headless engine on the main thread (TCP and session file, A13, A14) that opens the launch project, if any, unless a live editor holds it; if an editor of another build holds it, project calls fail with `Conflict` naming its pid. `--attach never` skips attaching |
| Attach on open (A25, Arch D70) | With `--attach auto`, an InProcess `project.open` whose target holds a live session (`Port` ≠ 0, equal `CommandsHash`) is not executed in-process: the adapter first applies the in-process preconditions (unsaved changes without `Discard` → `Conflict`, as `project.open` would), then disposes the engine (its session file removed, its jobs cancelled), attaches to that editor and forwards the same request there, where opening the already open project is idempotent; the response is the attached editor's. A live session of another build keeps `Conflict`. `project.create` never attaches: its target must be empty, so a held directory is `Conflict` |
| Lifetime | A backend serves until it ends (the attached editor disconnects, or `editor.shutdown`); the next call selects again |
| Forwarding | In-process `Submit`, or TCP with remapped ids; `rpc.progress` → `notifications/progress` with the client's token; MCP cancellation → `rpc.cancel` |

## 12. CLI (`OnyxEditor`)
```
OnyxEditor [--project P] [common]                          GUI (TCP and session file)
OnyxEditor --headless --rpc-stdio [--project P] [common]   JSON-RPC on stdio; exits on stdin EOF
OnyxEditor serve [--project P] [common]                    headless TCP server (always headless)
OnyxEditor run --commands F.jsonl [--commands G.jsonl …] [--keep-going] [--uuid-seed N]
               [--update-expectations] [--project P] [common]   always headless
OnyxEditor call <method> [<json> | @<file> | -] [--project P] [--pretty] [--timeout-ms N]
OnyxEditor mcp [--attach auto|never] [--project P] [common]
OnyxEditor docs export --out DIR
OnyxEditor --version [--json] | --help
common: --gpu auto|discrete|integrated|cpu|none|<index>|<name>   --validation   --log-file F
        --log-level trace|info|warning|error|critical|off   --record F.jsonl (GUI, serve, mcp, --rpc-stdio)
```
- Options take `--name value` or `--name=value`. An unknown option, mode or positional, an option of another mode or a
  bad value exits 2 with a did-you-mean line on stderr (Auto §8 #14); `--headless` exists only with `--rpc-stdio`
  (A24). `--log-level` takes Core's `LogLevel` names plus `off` (stderr and file threshold only), the grammar
  OnyxPlayer shares (Runtime.md §11.4). Arguments are UTF-8 on every OS. `--version --json` prints `{BuildID,
  Configuration, EngineVersion, Environment {Architecture, Compiler, MathLibrary, Platform}, Platform}` from
  `GetBuildInfo()` and `GetMathLibraryVersion()`; `RunTests.py` reads the reference preset's environment from it (Arch
  D94).
- **`call`** resolves the project like `mcp`, reads its live session (none or stale → exit 4 with a `serve` hint),
  sends `rpc.hello {Origin: CLI}` and the request (params default `{}`; `@file`; `-` = stdin), prints the result to
  stdout (compact; `--pretty` = canonical tabs), an error object and `rpc.progress` lines to stderr.
- **`run`** executes scenario files (§13) in-process with origin `CLI`; `--project` may name a missing directory, which
  becomes `${ProjectDir}` for `project.create`. Recorded `StateHash` expectations compare only when the scenario's
  `Environment` directive equals this build's environment (§13, A30). `--update-expectations` (A27) runs every request
  and rewrites, in place and atomically, the `Equals` value of each `Expect` whose `Path` is `/result/StateHash` or
  `/result/Result/Report/StateHash` with the value the run produced (except a `player.run` hash whose run reports
  another environment than this editor's, `HashComparable: false`, which stays unchanged and is reported `NotCompared`,
  A33), and the `Environment` directive with this build's (inserting it before the first request when absent); every
  other byte stays; it prints each change and always exits 1, so an update run is never green (as `ONYX_UPDATE_GOLDENS`,
  Testing.md §4.2). Refreshes run in the reference preset `linux-clang-debug` (Arch §14).

| Exit | Meaning (every mode) |
|---|---|
| 0 | Success; `mcp` and `--rpc-stdio` after stdin EOF; `serve` and GUI after `editor.shutdown` |
| 1 | Command or script error: `call` got an error response; `run` had a failed request, expectation or malformed line, or logged any validation message under `--validation` (Arch D23, the `scenario` label) |
| 2 | Usage: unknown flag or mode, missing or invalid value, unreadable scenario file |
| 3 | Startup: project failed to open, TCP listen failed, GPU initialization failed, device loss |
| 4 | Connection or auth: no live session, refused connection, `1009`, `call` timeout |

```cpp
namespace Onyx {

	enum class EditorRunMode : uint8_t { GUI = 0, HeadlessStdio, Serve, Run, Call, MCP, DocsExport, Version, Help };

	// Parsed argv (Editor.md's EditorApplication takes it): Mode plus one field per §12 option (Project, GPU,
	// Validation, LogFile, StderrLevel, Record, Commands, KeepGoing, UUIDSeed, UpdateExpectations, Method, ParamsSource,
	// Pretty, TimeoutMs, Attach, OutputDirectory, VersionJSON). ParseCommandLine fails with the stderr text (exit 2).
	struct EditorLaunchOptions;
	Result<EditorLaunchOptions> ParseCommandLine(std::span<const std::string_view> arguments);

	struct EditorSessionInfo // Reflected; Type "EditorSession", FormatVersion 1 (§10.3)
	{
		uint32_t Pid = 0, Port = 0, Protocol = 1; // Port 0: this process does not listen
		std::string Token, EngineVersion, CommandsHash, Project, StartedAt;
	};

	namespace EditorSessionFile { // Thread-safe; FileSystem underneath

		Result<void> Write(std::string_view projectDirectory, const EditorSessionInfo& info); // OwnerOnly, atomic
		Result<std::optional<EditorSessionInfo>> Read(std::string_view projectDirectory);
		bool IsLive(const EditorSessionInfo& info); // Pid running; with a Port, rpc.hello must succeed
		void RemoveIfOwned(std::string_view projectDirectory, uint32_t pid);

	}

	// MCP stdio server (§11) on the reader thread; never exits on bad input; tools/call goes to the backend.
	class MCPAdapter
	{
	public:
		MCPAdapter(const CommandRegistry& registry, ITransport& stdio, const MCPAdapterSpecification& specification);
		void HandleMessage(const JSON& message);
		void SetBackend(Scope<IMCPBackend> backend);
	};

	struct ScenarioRunOptions
	{
		bool KeepGoing = false;          // --keep-going
		bool UpdateExpectations = false; // --update-expectations: rewrite recorded hashes and Environment (A27)
	};

	// ScenarioFailure {Line, Pointer, Expected, Actual, Message}; ScenarioRewrite {Line, Pointer, Old, New}.
	struct ScenarioReport
	{
		std::vector<ScenarioFailure> Failures;  // Failed requests, expectations and malformed lines, in file order
		uint32_t NotCompared = 0;               // Recorded hashes of another environment (§13 environment rule)
		std::vector<ScenarioRewrite> Rewritten; // With UpdateExpectations: each changed Equals value
		bool EnvironmentRewritten = false;      // With UpdateExpectations: the directive was replaced or inserted
		int ExitCode = 0;                       // What `run` exits with: 0, or 1 on any failure and always with updates
	};

	// Executes scenario files (§13) through CommandExecutor with origin CLI or Test; the Phase 4 test drives it over a
	// test-only registry (Roadmap Phase 4), which never reaches a Commands coverage dump. Main thread.
	class ScenarioRunner
	{
	public:
		ScenarioRunner(CommandExecutor& executor, const ScenarioVariables& variables);
		Result<ScenarioReport> Run(std::string_view file, const ScenarioRunOptions& options);
	};

}
```

## 13. Scenarios and recording
| Line of `Tests/Scenarios/**/*.jsonl` (no document root, Arch §8.2) | Meaning |
|---|---|
| `{"jsonrpc":"2.0","id":N,"method":"<command>","params":{…}}` | A native request; `id` unique in the file |
| `{"Expect":{"Id":N,"Path":"<pointer>","Equals":<json>}}` | Deep equality at an RFC 6901 pointer into the response (`/result/StateHash`, `/error/data/Kind`); numbers by value |
| `{"Expect":{"Id":N,"Path":"…","Matches":"<regex>"}}` / `{"Expect":{…,"Exists":true}}` | ECMAScript full match on a string / presence (`false` = absence) |
| `{"Fixture":"<dir>"}` (directive) | Copies the directory (relative to the file) to `${ProjectDir}` and opens it |
| `{"Inputs":"<dir>"}` (directive, A30) | Sets `${InputsDir}` to the absolute path of the directory (relative to the file), so committed replays read committed inputs (agent-run replays: `../../AgentRuns/<Run>/Inputs`) |
| `{"Environment":{"Architecture":"x86-64","Compiler":"Clang 23","MathLibrary":"glibc 2.44","Platform":"Linux"}}` (directive, A30) | The environment in which the file's `StateHash` expectations were recorded: `Platform`, `Architecture` and `Compiler` (ID and major version, `_MSC_VER` for MSVC) from `GetBuildInfo()`, `MathLibrary` from Platform's `GetMathLibraryVersion()` (Core.md §2.7, §3.3); required in every file with a `StateHash` `Expect` |
| `{"Comment":"…"}` | Ignored |

- Directives come before the first request, at most one of each. Variables `${ProjectDir}`, `${ScenarioDir}`,
  `${TempDir}` and `${InputsDir}` are substituted in strings. Lines run in order; each request completes (deferrals
  advanced in place, jobs waited for) before the next line.
- `Expect` lines follow their request. An error response fails the scenario unless one of its `Expect` lines tests a
  `/error/…` path. A failure prints `file:line: <pointer>: expected <a>, got <b>`; without `--keep-going` the run stops.
- **Environment rule** (A30, Arch D94). A `StateHash` `Expect` (`/result/StateHash`, `/result/Result/Report/StateHash`)
  is compared only when the `Environment` directive equals the running build's environment. Otherwise the runner checks
  self-consistency, that expectations recorded with equal values produce equal values in this run, prints `NotCompared:
  <n> recorded hashes of <environment>` and reports them to `Summary.json` (Testing.md §10.2); every other `Expect`
  still applies. A `player.run` hash (`/result/Result/Report/StateHash`) takes part only when this run's
  `Report.Environment` equals the running editor's environment (A33, Arch D111): it is compared when the directive
  equals that environment too, joins the self-consistency pairs only then, and `--update-expectations` rewrites it only
  then; a runtime of another toolchain makes it `NotCompared` and leaves it unchanged. `--gate phase` fails while a
  committed directive differs from the reference preset's environment on the gate machine (Testing.md §10.1).
- `run` seeds the edit-time UUID generator (A17), so entities, assets and saved files are byte-identical. CTest
  registers one test per file (`Tests/Scenarios/Tests.cmake`, label `scenario`, `--gpu cpu`, project under
  `build/<preset>/TestOutput/Scenarios/<name>`). Lint rule F17 rejects an absolute path in a committed scenario
  (Testing.md §9.5).
- **Recording** (`--record F.jsonl`): the `Environment` directive first, then each completed request of every origin as
  a native request line (MCP calls converted, ids renumbered), followed by `Expect` lines for an error's
  `/error/data/Kind`, `play.step`'s `/result/StateHash` and, when its result says `HashComparable: true`, `player.run`'s
  `/result/Result/Report/StateHash` (A33). The first project created or opened becomes `${ProjectDir}`, and the recorder
  writes its absolute directory as a `${ProjectDir}` prefix in every recorded string (A34): an agent that passes back
  the absolute `OutputDirectory` of `project.export` records `player.run {Directory: "${ProjectDir}/Exports/Game"}`.
  Tokens, durations and timestamps are never written. When `Scripts/AgentRun.py` turns an agent run's
  `Recorded.jsonl` into `Tests/Scenarios/AgentRuns/<Run>.jsonl`, it rewrites every path under the run's `<Dir>/Inputs/`
  to `${InputsDir}` and adds the `Inputs` directive only when the run has inputs, maps any other path under `<Dir>/`
  to `${TempDir}`, and fails the attempt if a string still holds an absolute path (F17); it then replays the file from
  a detached worktree of `HEAD` before it writes the attempt's `Result` (Arch §12.2 step 8, D95). `OnyxEditor run`
  replays the file in CTest (Roadmap §0, 12.5).
- **Expectation updates** (A27, Arch D73): a change that legitimately alters the simulation or the canonical
  runtime-scene JSON (a defaulted field added by an `N.0` amendment, a physics fix) changes recorded hashes. The WP
  reruns the affected scenarios with `--update-expectations` in the reference preset, reviews the diff, and commits it
  with its change and its reason; `NewWorkPackage.py check` admits such a diff in scenario files it does not own only
  when every changed line is a recorded `StateHash` `Expect` or the `Environment` directive (Roadmap §0). The reviewer
  confirms that the hash change is the intended one. A toolchain or libc update without code change is refreshed the
  same way in an `env-<date>` commit (Arch D76).

## 14. Project scaffolding and Claude Code (Arch §12.2, Auto §2–§3)
| File (`OnyxEditor/Resources/ProjectTemplate/`; `{{ProjectName}}`, `{{EditorPath}}` substituted) | Content | `AgentFiles: false` |
|---|---|---|
| `Project.oxproj` | `ProjectSettings` defaults, `Name`, `StartScene` = `Main.oxscene` | Kept |
| `Assets/Scenes/Main.oxscene` | `Camera` (Primary, (0, 5, 12), Rotation (−20, 0, 0)), `Sun` (`DirectionalLight`, Rotation (−50, −30, 0)), `Environment` (Studio) | Kept |
| `.gitignore`, `.gitattributes` | `.onyx/`, `Exports/`, `.claude/settings.local.json`; `* text=auto eol=lf` plus `binary` for glTF, `.bin`, images, `.hdr`, audio, fonts (Assets.md §11) | Kept |
| `AGENTS.md` (≤ 120 lines; its own headings `Purpose`, `Workflow`, `Conventions`, `Project layout` and `Verification`, which `Scripts/AgentDocsRules.json` lists and `Lint: AgentDocs` checks, never the engine's hard rules) | Purpose; MCP-only workflow (§11.3); conventions (PascalCase, sRGB, units, IDs); layout; never hand-edit `.meta` or `.onyx/`; verify with `play_step` and `player_run`; `Test.Case`s run only in harness sessions (`play_start`, `player_run`), never when a person plays (Arch D90) | Omitted |
| `CLAUDE.md` | `@AGENTS.md` + the `onyx` server, `/onyx-make-game`, the `ONYX_EDITOR` fallback | Omitted |
| `.mcp.json` | `{"mcpServers": {"onyx": {"type": "stdio", "command": "${ONYX_EDITOR:-OnyxEditor}", "args": ["mcp"]}}}` | Omitted |
| `.claude/settings.json` | `{"enabledMcpjsonServers": ["onyx"], "permissions": {"allow": ["mcp__onyx__*"]}}` | Omitted |
| `.claude/settings.local.json` (generated, untracked) | `{"env": {"ONYX_EDITOR": "{{EditorPath}}"}}`, the running editor's absolute path (Auto §2.1) | Omitted |
| `.luarc.json` | LuaLS: Lua 5.4, `workspace.library` = `.onyx/Types` (written at project open from Phase 9), sandbox-removed builtins disabled; tooling, not an agent file, so project open rewrites it when absent | Kept |
| `.claude/skills/onyx-make-game/SKILL.md` | The repository skill itself (Arch §17.2, WP 4.3), copied by the build into `<bin>/Resources/ProjectTemplate/` (`cmake/OnyxProjectTemplate.cmake`), never a second copy in `OnyxEditor/Resources/`: critical rules first (status first, batch scenes, save, paused play + `play_step`, read logs on `NewErrorCount`, fixed seeds, page large results, export + `player_run`, test cases run only in harness sessions (exploratory play with `RunTests: false`, the recorded-input run with the default `true`) and re-register under new names after a restart, Arch D90, D91), then the §15 recipe | Omitted |

The "Omitted" rows are exactly the agent files of Arch §12.2: `AgentFiles: false` omits them as a set and no later
step recreates any of them. The engine repository has its own `.mcp.json` and `.claude/settings.json` (Arch §2);
`ONYX_EDITOR` then points at the developer's build (written by `Scripts/AgentRun.py setup`, documented in
`CLAUDE.md`). An interactive session asks for workspace trust once; until a folder is trusted, `claude -p` connects the
`.mcp.json` server but ignores the `permissions.allow` rule (claude-code-docs `permissions.md`), which is why the
workflow runs of Arch D71 record the trust in their isolated configuration. Arch §18's `${ONYX_EDITOR}`
expansion is checked in Phase 4 with `claude mcp get onyx`; the fallback is `OnyxEditor` on `PATH` (known issue
`KI-4-1` if needed). Agent runs (Arch §12.2, D49) bypass both: their generated `.mcp.json` names the absolute
`OnyxEditor` path.

## 15. Trifall reference session (Auto §7 with final names; Roadmap 12.1, 12.5)
`Scripts/AgentRun.py run Trifall` runs it in `build/<preset>/AgentRuns/Trifall/<Attempt>/` (Arch §12.2: its own git
root, a generated `.mcp.json`, `claude --bare -p`, only `mcp__onyx__*` tools); U5 is declined, so the session runs only
if the user grants U5 at a later gate (Arch D118). Tools are `mcp__onyx__<name>`; Lua names are illustrative
(Scripting.md). *Trifall* is an original falling-block puzzle: the two trominoes (I and L) on an
8×16 well, with every mechanic of "a game like Tetris" (gravity, moves, rotation, drops, row clears, score, top-out,
restart); `docs/Decisions.md` records why it does not copy Tetris's seven tetrominoes on a 10×20 well.

**Observable contract** (part of `Tests/AgentRuns/Trifall/Prompt.md`, WP 12.1; `Tests/System/Trifall/` checks exactly
this, with its own input, Arch D72):

| Item | Contract |
|---|---|
| Well | 8 columns × 16 rows; cell (c, r) with c = 0–7 left to right and r = 0–15 bottom to top; a cell's entity has `Transform.Translation` = (c, r, 0); walls outside columns 0–7 and below row 0 |
| Cells | Every occupied cell is an entity tagged `Cell`; the falling piece's cells are also tagged `Falling`; settled cells lose `Falling` |
| Pieces | I = (−1, 0), (0, 0), (1, 0); L = (0, 1), (0, 0), (1, 0); offsets from the pivot (0, 0); each new piece is I or L by `Random.Integer(0, 1)` (0 = I); its pivot spawns at (3, 14) |
| Gravity | One row down every 30 fixed steps (0.5 s at 1/60 s); while Down is held, every 2 fixed steps |
| Keys | Left and Right move one column per press, refused at a wall or a settled cell; Up rotates 90° clockwise about the pivot, refused if a turned cell would leave the well or overlap a settled cell; Space drops to the lowest free position and settles at once; R reloads the start scene |
| Settling, rows | A piece that cannot move down at a gravity tick settles; full rows are removed and the rows above fall by the number of removed rows below them; the next piece spawns at the next fixed step |
| Score | `UIText` on the entity named `Score`, text `Score <n>` in decimal, starting at `Score 0`; +100 per removed row |
| Top-out | When a new piece's spawn cells overlap settled cells, nothing spawns or moves any more, and the entity named `GameOver` (a `UIText` with text `Game Over`, `Visible` false until then) becomes visible; R still restarts |

| # | Calls | Checks |
|---|---|---|
| 1 | `editor_get_status {}` | `Project: null`, `Client.Origin: "MCP"` |
| 2 | `project_create {"Path": "Trifall", "Name": "Trifall"}` (relative to the run directory) | `Directory` is `<run>/Trifall`; `Files` lists the template; project open |
| 3 | `docs_get {"Topic": "Workflow"}`, `component_list_types {}`, `docs_get {"Topic": "ScriptingAPI", "Section": "Input"}` | Vocabulary |
| 4 | `material_create {"Path": "Assets/Materials/Wall.oxmat", "Material": {"BaseColor": [0.25, 0.25, 0.3, 1], "Roughness": 0.8}}` | `Handle` |
| 5 | `project_write_file {"Path": "Assets/Scripts/Trifall.lua", "Content": "<the observable contract above: 8×16 well, I and L trominoes drawn from Random, gravity every 30 fixed steps, Left/Right, Up rotation, Down soft drop, Space hard drop, row clears, Score <n>, GameOver, R restart>"}` | `Diagnostics: []` |
| 6 | `project_write_file {"Path": "Assets/Tests/TrifallTests.lua", "Content": "<Test.Cases, each waiting for the frames the recorded input acts on: spawn and gravity; Left/Right stop at the walls; a rotation against a wall is refused; a hard drop lands at once; a cleared row raises the score; a top-out shows game over and, before the input's R frame, sets Session 'TrifallTests.Restarted' and returns. OnCreate registers 'R resets the score' only when that flag is set, so the check after the reload has a new name; the reload's re-registration of finished names is ignored (Arch D91)>"}` | `Diagnostics: []` |
| 7 | `scene_create_entity {"ID": "7f00000000000001", "Name": "Cell", "Components": {"MeshRenderer": {"Mesh": "Builtin/Meshes/Cube", "Materials": ["Builtin/Materials/Orange"]}, "Tag": {"Tags": ["Cell"]}}}`; `prefab_create {"Entity": "7f00000000000001", "Path": "Assets/Prefabs/Cell.oxprefab"}`; `scene_destroy_entity {"Entities": ["7f00000000000001"]}` | Prefab exists |
| 8 | `scene_query {"Filter": {"WithComponents": ["Camera"]}}`; `scene_batch {"Ops": [{"Op": "Set", "Entity": "<camera>", "Components": {"Transform": {"Translation": [3.5, 7.5, 20]}}}, {"Op": "Create", "Ref": "$board", "Name": "Board"}, three wall `Create`s (Cube, `Wall.oxmat`, scaled `Transform`), {"Op": "Create", "Ref": "$score", "Name": "Score", "Components": {"UIText": {"Text": "Score 0", "FontSize": 48, "Anchor": [0.5, 0], "Pivot": [0.5, 0], "Position": [0, 24], "Alignment": "Center"}}}, a `GameOver` `UIText` (`Visible: false`), {"Op": "Create", "Name": "GameManager", "Components": {"Script": {"Script": "Assets/Scripts/Trifall.lua", "Fields": {"Width": 8, "Height": 16, "Cell": "Assets/Prefabs/Cell.oxprefab", "ScoreText": "$score"}}}}, {"Op": "Create", "Name": "Tests", "Components": {"Script": {"Script": "Assets/Tests/TrifallTests.lua"}}}]}` | `Refs`; one undo entry |
| 9 | `scene_save {}` | `Assets/Scenes/Main.oxscene` (already the start scene) |
| 10 | `play_start {"Seed": 1234, "ViewportWidth": 640, "ViewportHeight": 360, "RunTests": false}` (exploratory play without the recorded input, so the cases written for it stay off, A29); `play_step {"Frames": 60}`; `scene_query {"Filter": {"Tag": "Falling"}, "Include": ["Transform"]}` | 3 falling cells; `NewErrorCount: 0` |
| 11 | `play_step {"Frames": 2, "Input": [{"Frame": 0, "Device": "Keyboard", "Key": "Left", "Action": "Tap"}]}`; `scene_query` | Cells moved −1 in x |
| 12 | `play_step {"Frames": 1500, "ScreenshotFrames": [1500], "Inline": true}` | `StopReason: "Error"`; `Errors[0]` = `Trifall.lua:88 attempt to index a nil value` |
| 13 | `log_read {"Since": <LogCursor>, "MinLevel": "Error"}`; fix via `project_write_file`; `play_stop {}` | Traceback; `Diagnostics: []` |
| 14 | `project_write_file {"Path": "Tests/Drop.oxinput", "Content": "<InputScript: moves, rotations and drops that clear rows, then a top-out and R>"}`; `play_start {"Seed": 1234, "ViewportWidth": 640, "ViewportHeight": 360}`; `play_step {"Frames": 1200, "InputFile": "Tests/Drop.oxinput", "ScreenshotFrames": [1200], "Inline": true}`; `script_eval {"Code": "return Scene.FindEntityByName('Score').UIText.Text"}`; `play_step {"Frames": 600}`; `play_get_state {}` | `"Score 300"`; the image shows it (the agent's own visual check); after 1,800 frames the `play_step` result's `StateHash` H and `Tests` `{Total > 0, Failed: 0, Pending: 0}` (A29), confirmed by `play_get_state` |
| 15 | `play_stop {}`; step 14's `play_start` and both `play_step` calls again (`InputFile` on the first only) | H again (determinism) |
| 16 | `viewport_screenshot {"Source": "Game", "Inline": true}`; `play_stop {}`; `project_validate {}` | Image; `Valid: true` |
| 17 | `project_export {"OutputDirectory": "Exports/Trifall"}` → `{"Status": "Running", "JobID": "job-1"}`; `job_wait {"JobID": "job-1"}` | `Succeeded`, `Executable` |
| 18 | `player_run {"Directory": "Exports/Trifall", "Frames": 1800, "Seed": 1234, "InputFile": "Tests/Drop.oxinput", "ViewportWidth": 640, "ViewportHeight": 360, "ScreenshotFrames": [1200]}` | `ExitCode: 0` (`RunTests` defaults to true, so the cases ran and passed); `Report.StateHash` = H when `HashComparable` is true (with a bundled runtime of another toolchain it is false, and the harness checks the pak with the tested build's own player instead, Arch §12.2 step 7, D111); `Report.Tests` `{Total > 0, Failed: 0}`; `Report.Screenshots` lists the frame-1,200 PNG (pixels are compared only by `T/System/Trifall`'s `System/Trifall/Score` golden, never in this session, since goldens hold only on lavapipe, Testing.md T7); with a bundled runtime (built in the podman container on Linux, Arch D45, or natively on Windows and macOS) the step 17 result says `Distributable: true` |

## 16. Invariants
1. Editor state changes only through `CommandExecutor` on the main thread (D11); automation threads never touch it.
2. Every response carries `State`; `SceneRevision` strictly increases and changes iff edit content changed (§4.3).
3. **Undo law:** an undoable command taking S0 to S1 undoes to S0 and redoes to S1 byte for byte (canonical scene JSON,
   touched files, settings); a failed command leaves S0.
4. `tools/list`, `rpc.discover`, CLI help, `docs.get Commands` and `CommandsHash` derive from one frozen registry.
5. Requests of one client run in submission order, each at most once.
6. No input (bytes, JSON, params, scenario lines) crashes or exits a server; only stdin EOF, `editor.shutdown` and
   signals end it. Tokens appear only in `EditorSession.json` and `rpc.hello`.
7. No wall-clock value reaches project files or `StateHash` (`DurationMs`, `StartedAt` and heartbeats are diagnostics,
   Arch §14); `play.step(100)` equals 100 × `play.step(1)`.

## 17. Threading (Arch §6)
The main thread is the single writer: executor, registry, `EditorContext`, transactions, jobs, journal, scenario
runner and the MCP in-process engine. Automation threads (§10.1: stdio reader and writer, TCP I/O) only frame, parse,
answer `rpc.hello`/`rpc.cancel` and MCP discovery from the frozen registry, queue writes and send heartbeats.
Thread-safe members (`Submit`, `Cancel`, `Connect`, `Disconnect`, `ITransport::Send/Close`, progress publication) say so
in their headers; the rest asserts the main thread outside Dist. TSan runs the `editor` label (Arch §16.6).

## 18. Error handling
Data errors follow Arch §7 (`Result`, one sentence, pointer, hint; nothing changes, §2.3, §4.2); handlers never throw
(CodeStyle §4); asio is used only with `error_code` overloads inside `TCPTransport.cpp`.

| Condition | Behaviour |
|---|---|
| Framing or envelope error | §9 codes; stdio continues; TCP closes only on pre-hello violations and queue overflow |
| Connection I/O failure | Close it, cancel its requests, one Warning |
| Job failure | The waiting request or a later `job.wait` gets the job's error; one log line |
| Engine startup failure under `mcp` | Each `tools/call` returns `isError` with the startup error; the adapter stays alive |
| Device loss | Arch §7: recovery files, exit 3; in-flight requests get no response |

## 19. Platform notes
| Topic | Linux | Windows | macOS |
|---|---|---|---|
| stdio hygiene (Auto §5) | Protocol fd = `dup(1)` (`FD_CLOEXEC`), `dup2(2, 1)`; `SIGPIPE` ignored | `_setmode(_O_BINARY)` on stdin and stdout; protocol handle from `_dup(1)`; `_dup2(2, 1)` + `SetStdHandle(STD_OUTPUT_HANDLE, …)` | As Linux |
| Termination | `Termination::Install` (Core.md §3.3): SIGINT/SIGTERM/SIGHUP remove the session file and exit at once, no other shutdown work (Claude Code escalates after 100 + 400 ms, Auto §2.2) | The same through the console control handler; stdin closes, the tree dies after 300 ms | As Linux |
| Console | — | Console-subsystem `OnyxEditor`; GUI mode calls `Console::DetachIfSoleOwner()` (Core.md §3.3, Auto §5) | A plain executable in v1 (Arch §3.1), started from a terminal, an agent or MCP |
| Session file, pid | 0600; `IsProcessAlive` = `kill(pid, 0)` (`EPERM` = alive) | Owner-only DACL; `OpenProcess` + `STILL_ACTIVE` | As Linux |
| Sockets (asio 1.39.0, Arch D27) | `MSG_NOSIGNAL` | `ASIO_NO_DEFAULT_LINKED_LIBS`, link `ws2_32 mswsock`, `_WIN32_WINNT=0x0A00` (Auto §8 #15) | `SO_NOSIGPIPE` |

Platform `#if`s stay in `OE/Automation/Transport/` (the Arch §4 lint exception) and `Platform/`; writers emit LF.

## 20. Exposure
- **Editor GUI:** every panel action is an `EditorAction` mapped to a command (Editor.md §4), run with origin `GUI`
  through `GUICommandQueue`; panels, toasts and the status bar read journal, clients, jobs and revision from
  `const EditorContext&`. **Lua:** none (`script.eval` is the opposite direction). **Player:** none (A1).
- **Docs:** `docs.get`/`docs.export` generate `Commands` from the registry, `Components` from descriptors and
  `FileFormats` from schemas plus fragments in `OE/Docs/` (topic registration edited only by `N.0` WPs).

## 21. Risks and requests
| Risk | Mitigation |
|---|---|
| Windows and macOS stdio, console, DACL and socket behaviour untested here | The `editor` label's transport, stdio and session-file tests run in the `windows` and `macos` CI jobs from the Phase 4 gate, when WP 4.1's `editor` step joins (Arch §16.7, D108); a failure is fixed at that gate or recorded in a `KI-4-<n>` file that the user accepts as `NotVerified`, whose cause WP 12.3 fixes |
| Component schemas inflate tool definitions | A16 descriptions; the 32 KiB cap test; sizes measured in Phase 4 |
| MCP revisions keep changing | Adapter isolated from the engine; transcript goldens per era |
| One long unit (a big cook) | Heartbeats keep progress increasing; `WaitMs` bounds the call |
| Pid reuse makes a stale session look live | The `Conflict` hint names the file to delete |
| A GUI started after an agent's in-process engine cannot open that project (one writer) | Start the GUI first: an agent's `project_open` of that project then attaches to it from any working directory, the repository root included (A25); otherwise `editor_shutdown` releases the project. Documented in `onyx-make-game`, `AGENTS.md` and the server instructions |
| Claude Code's result-size thresholds change between releases | The budgets leave a 10 % margin (A26); the budget law runs every example on a large project; `AgentRun.py` records the Claude Code version per attempt (Arch D68) |

| Request | Resolution (WP 1.5, `docs/Decisions.md`) |
|---|---|
| `TypeInfo` supports `std::optional<T>` scalars (`null`/absent = nullopt; schema `[T, "null"]`) | Core.md §2.6 `Optional` kind |
| `LogRing::Read` gains a logger filter; one cursor name | Core.md §2.2: `Read(since, minimumLevel, logger, limit)`; the param is `Since` everywhere |
| Platform liveness, termination and console functions, so `Main.cpp` and `EditorSessionFile` have no platform `#if` | Core.md §3.3: `IsProcessAlive`, `Termination::Install`, `Console::DetachIfSoleOwner` |
| One injected-event type | Arch D31: Core.md `InputEvent` (`Move`/`Scroll` actions, Tap-only `HoldFrames` ≥ 1, `Frame` relative to the attach frame) for `.oxinput`, `play.step` and `input.inject`; `InputScriptEvent` is gone |
| `Session` document type; `error.data.FailedIndex`; the `CommandSpec` fields and `CommandInvocation`; the `Undoable: false` categories; the automation threads | Arch §8.2, §12.1, §12.2, §6 |
| Session files from every editor process with a project, TCP in `mcp`, the CLI flags, scenario `Fixture`/`Comment` lines, the template files | Arch §12.2; Roadmap 4.4 |
| Transports live in `OE/Automation/Transport/` | Arch §4 lint; Roadmap 4.2 owned paths |
| `ViewportCamera` in `EditorContext.h`; journal columns; Play passes `Paused: false`; Export Game passes `SaveFirst` | Editor.md §4.2, §5, §9.2 |
| `asset.refresh` writes `.meta` files; `project.export` carries `SaveFirst`, `Reasons[]` and `WritesProjectFiles`; `player.run` returns `Outcome`; validation entries carry `Code`; macOS exports may run `/usr/bin/codesign`; jobs cancel before project replacement; a pak write is one job unit | §6.1, §8, §10.4 (from Export.md) |
| `play.resume` works headless; `script.get_api_coverage` returns dumps; `run --validation` fails on validation messages; in-process `editor.shutdown`; injected `GraphicsDevice` | §7, §8, §12 (from Testing.md) |

## 22. Tests
Labels (Arch §16.1): `editor` (OnyxEditorTests: in-process `EditorFixture` and child `OnyxEditor` processes),
`scenario`, `coverage`. `TEST_SUITE("Editor")`, cases `"<Type>: <behaviour>"`, fixtures `Tests/Data/Projects/{Empty,
Scene,Play}`, injected clocks; the only wall-clock assertion is the `tools/list` latency cap.

| Area (WP) | Cases |
|---|---|
| Registry (4.1) | "CommandRegistry: names, tool mapping and description limits are enforced" · "every schema is object-rooted, uses only the subset and passes the 2020-12 meta-schema" · "every example passes the validator and an independent subset validator (`T/Support`)" (`JSONSchemaValidator`, Testing.md §3) · "CommandsHash is equal in two processes and changes with a spec" |
| Executor (4.1) | "CommandExecutor: an unknown command is -32601 with a suggestion" · "WrongMode for mode and missing project" · "Postion fails at /Components/Transform/Postion with a suggestion" · "a stale ExpectedRevision is Conflict and changes nothing" · "a failing handler rolls back" · "every result and error carries State" · "NewErrorCount counts errors since the client's previous response" · "debug builds reject a result outside its schema" |
| Scheduling, jobs (4.1, 4.2) | "Scheduling: per-client order holds" · "reads of another client run during play.step" · "Busy after 2 s of an open interaction (injected clock), while reads and job.cancel pass" · "GUI commands run first" · "the export lock gives Busy" · "Cancel: queued -> Cancelled, deferred -> Cancelled at the next Advance, and disconnect cancels" · "Jobs: WaitMs 0 returns Running, job.wait returns the result, job.cancel stops at a unit boundary, progress strictly increases with heartbeats, and the 65th finished job expires" |
| Undo (4.1, 4.6) | "Restore: every placement of 0-4 touched among 4 siblings, under roots and parents, reproduces the order" · "UndoStack: count and byte caps evict the oldest, a commit clears redo, empty diffs are dropped, and the save point clears Dirty" · "a file changed outside history makes undo Conflict and clears it" · "Interaction: one entry per drag, cancel restores, no net change records nothing, and Play records nothing" · **Undo law** (`T/Editor/Laws/`): every undoable command's examples; undo = before-JSON, redo = after-JSON, revision +1 each · **Undo property test**: 1,000 seeded sequences of 1–30 commands (create, patch, destroy, reparent with indices, duplicate, instantiate, batch, `material.set`, `project.set_settings`) with random undo/redo walks: undo-all = initial, redo-all = final, `Scene::CheckInvariants` after every step |
| Batch, patches (4.1) | "Batch: refs resolve, forward use and redefinition fail, a failure at op 3 rolls back ops 0-2 with FailedIndex 3 and the pointer, and Script.Fields refs" · "Idempotency: same ID and content is a no-op at the same revision, other content Conflict, instantiate with ID twice, and IfExists" · "MergePatch: null removes, Transform is kept, absent components are added then patched, null resets fields, arrays replace, and Fields merge by key" |
| Codec, transports (4.2) | "JSONRPC: -32700 (Kind `InvalidJSON`) on garbage, -32600 on a non-request and on a null id, -32601 on an unknown method, and the process stays alive" · "a 16 MiB + 1 line and depth 65 are rejected and the stream resyncs" · "batches run in order, notifications get no response, and [] is -32600" · "Content-Length framing is rejected" · "Stdio: printf, std::cout, fwrite(stdout) and a child writing to stdout during a command leave the stream valid" (helper child) · "Stdio: EOF exits 0" · "TCP: an HTTP first line closes, a missing token gives 1009, no hello in 5 s closes, the 9th connection is refused, rpc.cancel works, and a slow reader overflows and is closed" · "EditorSessionFile: mode 0600, written after listen, removed on exit, a stale pid and a refused port are ignored, and another pid's file is never removed" |
| MCP (4.3) | Transcript goldens `Tests/Editor/MCP/{Modern,Legacy}/*.jsonl` against a child `OnyxEditor mcp`: `server/discover`; `initialize` for `2025-11-25`, `2025-06-18` and an unknown version; `tools/list` (stable order, `ttlMs`, `alwaysLoad` on `editor_get_status`, annotations); `tools/call` success with structured content and an inline image; `isError` for `−32602` and a 1xxx code; unknown tool `−32602`; missing `_meta` `−32602`; `−32022`; the `subscriptions/listen` acknowledgement; cancellation without a response · "tools/list answers in under 1 s and creates no engine" · "instructions <= 4,096 chars, each tool <= 32 KiB, and the whole compact tools/list within the section 11.2 bound" (A31) · "Instructions: the served text is exactly the section 11.3 units whose commands are registered: units 1, 2, 4-6 and 11-15 for the Phase 4 registry, every unit for the full one" (A32, over test-only registries) · "Instructions: every tool name a unit's text cites is a command its row lists" (A32) · "an equal CommandsHash attaches, while another build gives Conflict on project calls" · "Attach on open: an in-process project.open of a project a serve editor of the same build holds attaches and replays the call, unsaved in-process changes without Discard give Conflict first, and another build gives Conflict" (A25) · "a result over its tool's threshold is cut to a valid Truncated object and a warning" (A26) |
| CLI, scenarios (4.3, 4.6) | "CLI: exit codes 0, 1, 2, 3 and 4 each occur" · "CLI: --version --json parses and carries Environment {Architecture, Compiler, MathLibrary, Platform}" (Arch D94; `RunTests.py` reads it, Testing.md §10.1) · "an unknown flag exits 2 with a suggestion, and `serve --headless` and `run --headless` exit 2 (A24)" · "--log-level accepts exactly trace, info, warning, error, critical and off" · "call prints the result to stdout and errors to stderr" · "ScenarioRunner: Equals, Matches, Exists, expected errors, keep-going, variables, fixtures, and the Inputs directive sets ${InputsDir} relative to the file" · "ScenarioRunner: hashes recorded in another Environment are NotCompared, and equal recorded values must replay equal" (A30) · "ScenarioRunner: a player.run hash whose run reports another Report.Environment than the editor's is NotCompared, joins no self-consistency pair and stays unchanged under UpdateExpectations" (A30, A33; a test-only registry whose `player.run` stub returns such a report) · "Recorder: a recorded session replays green and starts with the Environment directive" · "Recorder: an absolute path under the first project becomes a ${ProjectDir} prefix in every recorded string, e.g. player.run {Directory: <project>/Exports/X}" (A34) · "Recorder: a player.run hash Expect is written only when HashComparable is true" (A33; WP 10.3 in `T/Editor/Commands/Player/`, with `OnyxFakePlayer` reporting another `Environment`) · "UpdateExpectations: only recorded StateHash values and the Environment directive change, every other byte stays, ScenarioReport lists each rewrite and ExitCode is 1" (A27; `ScenarioRunner` with `ScenarioRunOptions {UpdateExpectations: true}` in-process over a test-only registry whose command returns a `StateHash`, never the production registry and never a `Commands` dump; the end-to-end `OnyxEditor run --update-expectations` case is 8.4's `Scenario: --update-expectations rewrites the seeded hash`) · `Tests/Scenarios/{ProjectCreation,AssetImport,SceneAuthoring,BatchRefs,UndoRedo,Errors}.jsonl` |
| Domains (4.4, 4.5, later) | `"<Domain>Commands: <behaviour>"`, at least one per command: success, each listed error, idempotency; each in the implementing WP's in-process producer path (Testing.md §6.1: 6.5 `T/GPU/Commands/{Viewport,Renderer}/`, 7.4 `T/GPU/Commands/Renderer/DebugView*`, 8.4 `T/Editor/Commands/{Play,Input,Physics,Audio}/`, 9.4 `T/Editor/Commands/Script/`, 10.1 `T/Editor/Commands/Export/`, 10.3 `T/Editor/Commands/Player/`, 11.2 `T/GPU/Editor/`) · "ProjectCommands: create and open accept launch-relative paths" · "AssetCommands: set_import_settings undoes to the previous .meta and re-cooks from the cache" · "PlayCommands: ViewportWidth/Height reach Application.GetViewportSize and default screenshots (A21), ScreenshotFrames [Frames] captures after the last frame and [0] is InvalidArgument, a second InputFile with events pending is Conflict (A22), a game quit ends the call with StopReason Quit after its screenshots, play.step reports Tests counts, and with RunTests false no case registers and the counts are zero (A29)" · "SchemaCommands: each landed format's schema validates its fixture document, while a format whose row has not landed is Unsupported" · "ViewportCommands: the Editor-source grid draws only when requested" (6.5) · "ViewportCommands: colliders and physics bodies draw only when requested, at the CollectColliderLeaves placement" (8.4) · "Hello: SceneRevision comes from the mirror under TSan" · "ProjectTemplate: a scaffolded project opens and validates, its JSON files parse, AgentFiles false omits exactly the six agent files and keeps .luarc.json, and project open never recreates an agent file" (4.4) · "ProjectTemplate: the scaffolded onyx-make-game skill equals the repository skill byte for byte" (4.3) · "Docs: every topic and section <= 40,000 chars, and Commands lists every registered command" |
| Budget law (4.6) | `T/Editor/Laws/ResultBudget*` (Arch D79): every registered command's examples run on `T/Support/LargeProject` (generated: 10,000 entities with deep and wide hierarchies, 2,000 assets, long script fields, 10,000 log entries, a 1 MiB `Session`) and through the MCP adapter; each compact result fits `ResultBudgetChars`, the guard never fires, and every cursor walks its whole set |
| Coverage (4.6) | Each in-process test executable writes one `Commands` `CoverageDump` at exit (successful runs per command, the registry's whole universe embedded; Testing.md §6.2); `CheckCoverage.py` fails unless every ID ran |

| Roadmap Phase 4 acceptance | Proven by |
|---|---|
| `ctest -L "editor\|scenario\|coverage"` green; 100 % of registered commands covered | All rows; coverage gate |
| Undo law; undo property test with 1,000 sequences | Undo row |
| −32700, −32600, −32601; 16 MiB and depth 64; HTTP close; 1009; 9th connection; `rpc.cancel`; ordered batches; stdout immunity | Codec and transports row |
| MCP transcript goldens for both eras; `tools/list` < 1 s without engine init | MCP row |
| `OnyxEditor run --project $TMP/p4 --commands Tests/Scenarios/SceneAuthoring.jsonl` exits 0 and the saved scene equals `Tests/Scenarios/Expected/SceneAuthoring.oxscene` byte for byte | `SceneAuthoring.jsonl` with the fixed UUID seed (A17) |
| CLI exit codes 0–4; an unknown flag exits 2 | CLI row |
