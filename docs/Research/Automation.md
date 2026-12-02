# Automation Research: MCP, JSON-RPC, CLI, Headless, Agent Docs

Phase 1 research for Onyx, 2026-12-01. Sources were downloaded under `.cache/research/`, and every path below is
relative to that folder. Each decision is a recommendation for the Phase 2 architecture and carries a one-line
rationale.

## 0. Decisions at a glance

| # | Decision | Rationale |
|---|---|---|
| D1 | Native protocol: JSON-RPC 2.0 with one message per line (NDJSON, UTF-8, `\n`) on every channel | MCP mandates this framing for stdio and recommends it for custom stream transports. It is easy to drive from shells and tests. |
| D2 | Channels: TCP `127.0.0.1:<ephemeral>` (live editor), stdio (headless editor, player automation), MCP stdio adapter, CLI client | One dispatcher serves GUI co-editing, CI, Claude Code, and shell use |
| D3 | MCP is an adapter (`OnyxEditor mcp`) over the native command registry. It is dual-era: modern `2026-07-28` plus legacy `2025-11-25`/`2025-06-18`. | Claude Code runs both MCP client runtimes today, and MCP churn stays out of the engine |
| D4 | One `CommandRegistry` is the single source of truth: name, description, generated JSON Schema (params/result), access, idempotency, mode, undo | `tools/list`, `rpc.discover`, CLI help, docs, and validation can't drift apart |
| D5 | Commands execute only on the main thread, at one point per frame. Transports only frame and parse. | Matches the single-writer rules of the ECS, ImGui, and Jolt. Unreal MCP and Bevy BRP work the same way. |
| D6 | Every mutating call is one undo transaction, and `scene.batch` is atomic. Play-mode edits are never undoable. | Humans can undo agent work, and agents get all-or-nothing multi-edits |
| D7 | Deterministic stepping: fixed dt, explicit seed (engine RNG + Lua `math.randomseed`), frame-stamped input, sorted physics callbacks | Same inputs produce the same state hash in editor play and in the exported player |
| D8 | Loopback only, a 256-bit session token in a user-only discovery file, `rpc.hello` first, reject HTTP, path sandbox, no TCP in OnyxPlayer | "Binding to 127.0.0.1 is not an authentication boundary" (MCP local-server guide) |
| D9 | Sockets: vendor standalone **asio 1.39.0** (BSL-1.0), used in one `.cpp` behind Onyx types | IOCP/kqueue/epoll, SIGPIPE, partial writes and wakeups are battle-tested. Windows/macOS cannot be tested here. |
| D10 | No third executable. `OnyxEditor` gets modes (`--headless`, `serve`, `run`, `call`, `mcp`), and OnyxPlayer gets headless verification flags. | Keeps the two-executable rule |
| D11 | 64-bit IDs (UUIDs) are JSON **strings** in every payload | The MCP TS SDK `JSON.parse`s lines, which corrupts integers above 2^53 |
| D12 | `AGENTS.md` is canonical. `CLAUDE.md` contains `@AGENTS.md` plus Claude notes. Skills go in `.claude/skills/`. | Works for every agent, and Claude loads the file exactly once |

## 1. MCP: latest spec revision `2026-07-28`

Source: `mcp-spec/` (modelcontextprotocol repo @ `d0a2822`, 2026-11-30). `docs/docs.json` labels it "(latest)", and
`schema/2026-07-28/schema.ts` has `LATEST_PROTOCOL_VERSION = "2026-07-28"`. Paths below are under
`mcp-spec/docs/specification/2026-07-28/`.

### 1.1 Changes since 2025-11-25 (`changelog.mdx`)
- **Stateless.** The `initialize`/`notifications/initialized` handshake is gone. Every request carries
  `params._meta["io.modelcontextprotocol/protocolVersion"]` and `["io.modelcontextprotocol/clientCapabilities"]`
  (required) and `["io.modelcontextprotocol/clientInfo"]` (SHOULD). A missing required key gets `-32602`
  (`basic/index.mdx` §_meta). Servers SHOULD put `_meta["io.modelcontextprotocol/serverInfo"]` in results.
- **`server/discover` is a MUST.** It returns `supportedVersions[]`, `capabilities`, `instructions`, `serverInfo`, `ttlMs`, and
  `cacheScope` (`server/discover.mdx`).
- Every result carries `resultType` (`"complete"`, or `"input_required"` for multi-round-trip requests). List and discover results
  also carry `ttlMs` (≥ 0) and `cacheScope` (`"public"|"private"`) (`schema.ts` `CacheableResult`).
- Removed: `ping`, `logging/setLevel`, server-to-client requests. Deprecated: Logging, Roots, Sampling; the
  migration is to log to stderr (`deprecated.mdx`). `list_changed` notifications now flow only on a `subscriptions/listen`
  stream. Tasks moved to the extension `io.modelcontextprotocol/tasks`.
- `tools/list` MUST NOT vary per connection and SHOULD have a deterministic order (`server/tools.mdx` §Capabilities).
- Error codes (`basic/index.mdx` §Error Codes): standard `-32700/-32600/-32601/-32602/-32603`.
  `-32022` UnsupportedProtocolVersion carries `data: {supported[], requested}`. Also `-32021` MissingRequiredClientCapability
  and `-32020` HeaderMismatch. Codes `-32000..-32019` are legacy. **Application codes SHOULD lie outside
  `-32768..-32000`.**

### 1.2 stdio framing and lifecycle (`basic/transports/stdio.mdx`)
- One JSON-RPC message per line with no embedded newlines. stdout carries **only** MCP messages, and stderr carries free-form
  logs. The server MUST NOT send requests.
- Shutdown: the client closes stdin, and the server SHOULD exit promptly. After that the client sends SIGTERM/SIGKILL (POSIX) or uses
  TerminateProcess / Job Objects (Windows).
- Cancel: `notifications/cancelled {requestId, reason?}`. After it, send nothing more for that request.
- Progress: a request's `_meta.progressToken` enables `notifications/progress {progressToken, progress, total?, message?}`.
  `progress` MUST increase (`basic/patterns/progress.mdx`).
- Era detection (`basic/versioning.mdx`): a dual-era client probes `server/discover` first, and any non-modern error or timeout
  makes it fall back to `initialize`. A dual-era server picks the era per request: modern `_meta` means stateless service, and
  `initialize` means legacy service for the rest of the stdio process.

### 1.3 Legacy handshake (`../2025-11-25/basic/lifecycle.mdx`, `schema/2025-11-25/schema.ts`)
The client sends `initialize {protocolVersion, capabilities, clientInfo}`. The server replies
`{protocolVersion, capabilities, serverInfo, instructions?}`, echoing the version if supported and otherwise answering
with its latest. The client then sends `notifications/initialized`. `ping` returns `{}`. In 2025-11-25, `structuredContent` must be an **object**, and
`outputSchema` has `type: "object"`, so Onyx uses object results everywhere.

### 1.4 Tools (`server/tools.mdx`, `schema.ts` `Tool`, `ToolAnnotations`, `CallToolResult`)
- `Tool`: `name` (1–128 chars `[A-Za-z0-9_.-]`, unique), `title`, `description`, `icons`, `inputSchema`
  (JSON Schema 2020-12 by default, root `type: "object"`, no-arg tool = `{"type":"object","additionalProperties":false}`),
  `outputSchema` (optional; if present, `structuredContent` MUST conform), `annotations`, `_meta`.
- `annotations` (hints only): `readOnlyHint` (default false), `destructiveHint` (default true),
  `idempotentHint` (default false), `openWorldHint` (default true).
- `tools/call {name, arguments}` returns `{resultType, content[], structuredContent?, isError?}`. Content blocks are
  `{type:"text",text}` and `{type:"image",data:<base64>,mimeType:"image/png"}`, plus `audio`, `resource_link`, and `resource`.
  With `structuredContent`, also send the serialized JSON as a text block (SHOULD).
- Errors: an unknown tool or a malformed request gets a JSON-RPC error (`-32602 "Unknown tool: x"`). Anything the model can fix (bad
  values, business rules) gets a **result with `isError: true`**. Cross-call state uses explicit handles passed as arguments ("Stateful
  Tools"; for example, a job ID).

### 1.5 Minimum compliant dual-era stdio server (Onyx checklist)
1. Read lines. Parse failure gets `-32700` (id `null`); a non-request object gets `-32600`; an unknown method gets `-32601`. **Never exit** on bad input.
2. Modern request: validate `_meta`. If the version is not `2026-07-28`, return `-32022` with
   `supported: ["2026-07-28","2025-11-25","2025-06-18"]`.
3. Implement `server/discover`, `tools/list` (`ttlMs: 3600000`, `cacheScope: "public"`), `tools/call`, and `subscriptions/listen`.
   For `subscriptions/listen`, send `notifications/subscriptions/acknowledged` with an empty honored set, because the tool list is static per build. Also handle `notifications/cancelled`
   and progress.
4. Legacy: `initialize` echoes `2025-11-25` or `2025-06-18` and otherwise answers `2025-11-25`. Also handle `notifications/initialized`, `ping`,
   `tools/list`, and `tools/call`. Omit `resultType`/`ttlMs` on legacy responses.
5. Capabilities: `{"tools":{"listChanged":false}}` only. No resources, prompts, or logging in v1. Logs go to stderr plus `log.read`.
6. Expect concurrent in-flight requests. Responses may be out of order.

## 2. Claude Code integration (`claude-code-docs/*.md`, fetched 2026-12-01)

### 2.1 Project `.mcp.json` (repo root, committed; `mcp.md` §Project scope)
```json
{ "mcpServers": { "onyx": { "type": "stdio", "command": "${ONYX_EDITOR:-OnyxEditor}", "args": ["mcp"], "env": {} } } }
```
- Entry fields: `type` (`stdio|http|sse|ws`; **no `type` means stdio**), `command`, `args`, `env`, `timeout` (per-call wall-clock
  limit in ms), and `alwaysLoad`. `${VAR}` and `${VAR:-default}` expand in `command/args/env/url/headers`. An unset variable without a
  default stays literal and produces a warning.
- Claude Code sets `CLAUDE_PROJECT_DIR` in the **server's** environment, not its own, so `${CLAUDE_PROJECT_DIR}` in
  `.mcp.json` needs a default. Onyx resolves the project as `--project`, then `CLAUDE_PROJECT_DIR`, then cwd.
- Binary path: `ONYX_EDITOR` holds a per-machine absolute path, set in an untracked `.claude/settings.local.json` `env` block. Per `settings-reference.md`
  §env, that block applies to Claude Code's subprocesses after workspace trust. As a fallback, put the editor on `PATH`.
- Approval: interactive sessions prompt once per `.mcp.json` server (`claude mcp reset-project-choices`). `claude -p` and SDK
  sessions load it without a prompt. Committed `enabledMcpjsonServers`, `enableAllProjectMcpServers`, and `permissions.allow` apply only
  after workspace trust (`permissions.md` §Project allow rules). The allow rule for all Onyx tools is `mcp__onyx__*`.
- Reserved server names include `workspace`, `claude-in-chrome`, and `computer-use`. `onyx` is free.

### 2.2 Client behaviour that constrains the server
| Fact (source) | Onyx consequence |
|---|---|
| v1 runtime = TS SDK 1.x (`LATEST_PROTOCOL_VERSION = '2025-11-25'`, `prior-art/mcp-ts-sdk/v1-types.ts`). The v2 runtime = TS SDK 2.0 probes stdio servers for `2026-07-28` (`mcp.md` §MCP client runtimes). | Dual-era is mandatory |
| If a stdio server exits when probed, Claude Code may skip probing it for 7 days (`mcp.md`) | Unknown methods return `-32601` and never exit |
| Stop sequence: SIGINT, then SIGTERM after 100 ms, then SIGKILL 400 ms later. On Windows, stdin closes and the process tree is killed after 300 ms (`mcp.md` §How Claude Code stops a stdio server). | No shutdown work. Saves are explicit and atomic (temp file + rename). |
| Startup timeout `MCP_TIMEOUT` = 30 s (`env-vars.md`) | Answer `initialize`/`server/discover`/`tools/list` from the static registry before any engine or GPU init |
| Main-conversation calls longer than 2 min move to the background. The stdio idle timeout is 30 min without a response or progress. `-p` runs never background (`mcp.md` §Time limits). | Long operations send progress at least every 1 s, use a bounded wait, and fall back to a job handle |
| Text results over 50,000 chars are written to a file. The per-tool raise is `_meta["anthropic/maxResultSizeChars"]`, up to 500,000. The output limit is 25,000 tokens. `isError` text over about 11,000 chars keeps only the first and last 5,000 (`mcp.md` §Output limits). | Paginate, use compact JSON, keep errors short |
| PNG/JPEG/GIF/WebP results show inline (possibly downscaled), and the original is saved to a file (`mcp.md` §Images) | Screenshots return an inline PNG plus a project path |
| Tool search is on by default, so only names and server `instructions` load upfront. Instructions and upfront descriptions are cut at 4,096 chars, deferred descriptions at 16,384 (`mcp.md` §Tool search). | Put keywords in the first sentence. Write concise `instructions`. Set `_meta["anthropic/alwaysLoad"]` only on `editor_status`. |
| `readOnlyHint` calls run in parallel with other read-only calls. Over HTTP, `idempotentHint`/`readOnlyHint` calls may be repeated once on a new connection (`mcp.md` §Mark tools that are safe to call twice). | Annotations must be accurate. The server accepts overlapping requests and executes them FIFO. |
| Schemas must validate against the 2020-12 meta-schema, with top-level property names of 1–64 chars `[A-Za-z0-9_.-]`. Root `anyOf/oneOf/allOf` is flattened into the description (`mcp.md`). | Generated schemas are plain objects with no root combinators |
| The full name `mcp__<server>__<tool>` must be ≤ 128 chars. For plugin servers, characters outside `[A-Za-z0-9_-]` become `_` (`errors.md`, `mcp.md`). | MCP tool name = command name with `.` replaced by `_` (§4.1) |

## 3. Skills and AGENTS.md

### 3.1 Skills (`claude-code-docs/skills.md`)
- Layout: `.claude/skills/<name>/SKILL.md` plus supporting files that `SKILL.md` links (`reference.md`, `scripts/*`). Commit
  them to share. `<dir>/.claude/skills/` loads for sessions started in or below `<dir>`. Keep `SKILL.md` under 500 lines.
- Frontmatter: every field is optional, and **unknown keys are ignored silently**. `name` defaults to the directory name and becomes
  `/name`. `description` is recommended because it drives auto-invocation; put the use case first. `description` plus `when_to_use`
  is truncated at 1,536 chars in the listing. Other fields: `when_to_use`, `argument-hint`, `arguments`,
  `disable-model-invocation` (manual only; description kept out of context), `user-invocable: false` (Claude only),
  `allowed-tools` (pre-approved for that turn), `disallowed-tools`, `model`, `effort`, `context: fork`, `agent`,
  `background`, `hooks`, `paths` (activation globs), `shell`, `metadata`, `license`, `compatibility`. The portable (Agent
  Skills) subset is `name, description, license, compatibility, metadata, allowed-tools`.
- Lifecycle: descriptions always sit in context, within a budget of 1% of the window; the least-used are dropped first. The body loads on
  invocation and stays. After compaction, only the first 5,000 tokens of each skill are re-attached, so put the critical rules
  first and write them as standing instructions. Rules that must always hold belong in hooks.
- Substitutions: `$ARGUMENTS`, `$0..$N`, `${CLAUDE_SKILL_DIR}`, `${CLAUDE_PROJECT_DIR}`. `` !`cmd` `` injects command
  output.

### 3.2 AGENTS.md (`agents-md/repo/components/*.tsx`, agents.md)
- Plain Markdown with no required fields. Common sections: overview, build/test commands, code style, testing, and
  security. For nested files, the AGENTS.md closest to the edited file wins, and the user's chat prompt overrides all of them.
- Claude Code ≥ v2.1.277 reads `AGENTS.md` **only if** no `CLAUDE.md`, `.claude/CLAUDE.md`, or `CLAUDE.local.md` exists in
  cwd or above it. A personal `CLAUDE.local.md` therefore silently disables it (`memory.md` §When Claude Code reads AGENTS.md).
- `@path` imports resolve relative to the importing file, recurse at most 4 hops, and are skipped inside code spans and fences. A `CLAUDE.md` that
  imports `@AGENTS.md` never loads it twice.

### 3.3 Onyx recommendation
- `AGENTS.md` (under 200 lines, canonical): purpose, layout, build/test commands, hard rules (scope discipline, `Vendor/`
  untouched), pointer to the style guide, test policy, review/commit policy, and automation entry points.
- `CLAUDE.md` = `@AGENTS.md` plus Claude-only notes: the MCP server `onyx`, the skill list, and permissions. Directory guidance pairs `<dir>/AGENTS.md`
  with a sibling `CLAUDE.md` containing `@AGENTS.md`, because a nested `AGENTS.md` alone is skipped when a root `CLAUDE.md` exists.
- Skills, each under about 150 lines with a description that says what and when: `onyx-build-test`, `onyx-code-style` (`paths:` on engine
  sources), `onyx-add-component`, `onyx-add-command`, `onyx-make-game`, `onyx-review`, and `onyx-vendor-update`
  (`disable-model-invocation: true`, because it touches the network).
- `project.create` scaffolds `AGENTS.md`, `CLAUDE.md`, `.mcp.json`, and `.claude/skills/onyx-make-game/` into each new game
  project, with an opt-out flag. A fresh agent session in a game project then has both the tools and the workflow.

## 4. Prior art and adopted patterns

| System (local copy) | Verified automation surface | Lesson for Onyx |
|---|---|---|
| Godot 4.7 (`prior-art/godot-cli.html`) | `--headless`, `-s/--script`, `--check-only`, `--quit-after N`, `--fixed-fps`, `--write-movie`, `--export-release/--export-debug <preset> <path>`, `--import`, LSP/DAP ports. **Unknown args are silently ignored.** `EditorUndoRedoManager.create_action / add_do_* / add_undo_* / commit_action` | Fixed fps, headless scripts, explicit undo actions. Onyx rejects unknown flags. |
| Unity (`prior-art/unity-cli.html`) | `-batchmode -nographics -quit -projectPath -executeMethod C.M -logFile -`. An exception gives exit 1; `EditorApplication.Exit(n)`. Dialogs are suppressed, and only one instance per project is allowed. `Undo.RecordObject/IncrementCurrentGroup/CollapseUndoOperations`. `Time.captureDeltaTime` | Exit codes. Snapshot-style undo grouping. Fixed capture dt. |
| Unity MCP, AI Assistant 2.0 beta (`prior-art/unity-mcp-overview.html`) | The client spawns a relay (`--mcp`, stdio), which connects to the editor bridge over named pipes or Unix sockets. Each new client needs approval. `McpToolRegistry` | A thin stdio relay to a live editor is the proven shape |
| Unreal MCP, experimental (`prior-art/unreal-mcp.html`) | In-editor Streamable HTTP at `127.0.0.1:8000/mcp` with an Origin allow-list and **no auth**. Calls run **one at a time on the game thread**. Progress heartbeats; `AIAccessMode` maps to `readOnlyHint`. Search meta-tools. | Serial main-thread execution. Access level maps to annotations. Onyx adds a token. |
| Unreal Remote Control (Beta, dev.epicgames.com) | HTTP on 30010: `PUT /remote/object/call {objectPath, functionName, parameters, generateTransaction}`, `/remote/batch`. WebSocket on 30020. A transaction becomes an undo entry. Loopback by default. | Per-call transaction semantics. A batch endpoint. |
| Blender (`prior-art/blender-args.html`, `blender-mcp-README.md`) | `-b/--background`, `-P/--python`, `--python-expr`, `--factory-startup`. Arguments run **in order**. Python exceptions **exit 0** unless `--python-exit-code N`. blender-mcp: an addon TCP server on `localhost:9876` taking `{type, params}` and returning `{status, result\|message}`, with `execute_blender_code` and no auth | Failure must mean a non-zero exit by default. An arbitrary-code tool needs a sandbox. |
| Bevy 0.20 BRP (`prior-art/bevy/*.rs`) | JSON-RPC 2.0 over HTTP on `127.0.0.1:15702`. Methods `world.query`, `world.get_components`, `world.spawn_entity`, `world.insert_components`, `world.mutate_components`, `world.despawn_entity`, `registry.schema`, `rpc.discover` (OpenRPC), and `+watch` streams. Application error codes are `-23401`…`-23502`. Requests go through a channel and drain in the `RemoteLast` schedule. | The closest model for Onyx: JSON-RPC plus a main-thread mailbox plus schema discovery |

### 4.1 Patterns (decisions)
- **Command registry.** A `CommandSpec` carries `Name` (`domain.verb_object`, e.g. `scene.create_entity`; the MCP name replaces
  `.` with `_`), a description whose first sentence holds the search keywords, and a `ParamsSchema`/`ResultSchema` **generated from C++ descriptors**
  (a JSON Schema 2020-12 subset: `type, properties, required, additionalProperties:false, enum, minimum, maximum, items,
  minItems, maxItems, description, default`). Validation uses the same descriptors, so schema and validator are one artifact.
  Component payload schemas come from the component descriptor table that also drives serialization. They are expressed as
  `components: {properties: {Transform: {...}, Camera: {...}}}`, which needs no combinators. Order is sorted by name.
  `commandsHash` is a 64-bit FNV-1a hash of the canonical JSON, written as hex. It is used only for equality, so it needs no crypto and no new dependency.
- **Undo and transactions.** A mutating command runs inside one RAII `EditorTransaction` labelled `"Agent: <title>"`. Entries
  store before/after JSON of the touched entities and components, produced by the scene serializer. This is snapshot-style like
  Unity's `RecordObject`; Onyx does not write hand-coded inverse operations. `scene.batch {ops[]}` is all-or-nothing: on the first failure it rolls back and reports `failedIndex`. Play mode
  edits the runtime scene copy, is never undoable, and is discarded on stop.
- **Revisions.** `sceneRevision` increments on every commit, undo, and redo, whether the human or the agent made the change. Every mutating result returns it, and
  `expectedRevision` is an optional precondition that fails with `Conflict`. `editor.undo {expectedRevision}` refuses to undo a human's
  newer edit.
- **Idempotency.** A `set` operation is idempotent by construction (`scene.set_components` uses RFC 7396 merge-patch via
  `json::merge_patch`, and `null` removes a component). Create commands accept an optional caller-supplied `id`: the same id with the same content returns
  the existing entity, while the same id with different content returns `Conflict`. `destroy {ifExists:true}`. Annotations are set to match.
- **Error model.** Protocol errors use standard JSON-RPC codes. Application codes are positive (outside the reserved range):
  `1001 NotFound, 1002 WrongMode, 1003 Conflict, 1004 Busy, 1005 ScriptError, 1006 IoError, 1007 Cancelled,
  1008 Unsupported, 1009 Unauthorized, 1010 PathOutsideProject`. `error.data = {kind, pointer (JSON Pointer into params),
  hint, sceneRevision, diagnostics?[]}`. The MCP adapter maps `-32602` and all 1xxx codes to `isError: true` results, whose text is
  `"<kind>: <message> Hint: <hint>"` and whose `structuredContent.error` holds the error. Unknown tools, `-32603`, and `-32600` stay JSON-RPC errors.
- **Discoverability.** `rpc.discover` returns `{protocol, engineVersion, commandsHash, commands[]}` in an OpenRPC-like shape, following Bevy. `docs.get
  {topic}` serves generated Markdown: `workflow`, `scripting-api`, `components`, `project-layout`. `component.list_types` returns
  component schemas. Every result piggybacks `{sceneRevision, logCursor, newErrorCount}`, so agents notice errors without polling.
- **Deterministic stepping.** `play.start {seed, fixedDt=1/60, paused:true}` seeds the engine PRNG and calls Lua
  `math.randomseed(seed)`. Lua 5.4 otherwise seeds from `time(NULL)` and the state address (`lua/src/lmathlib.c` `randseed`).
  `play.step {frames, input[]}` runs exactly N fixed steps (scripts, physics, transforms). In headless mode it renders nothing
  unless a screenshot is requested.
  The script sandbox has no wall-clock access (no `os`/`io`); time comes only from fixed steps. Jolt contact callbacks are buffered, sorted by
  `(UUID a, UUID b)`, and dispatched on the main thread after `PhysicsSystem::Update`. Entities are serialized and iterated in a stable order. `stateHash`
  (64-bit FNV-1a of the serialized runtime scene) checks determinism. Only same-binary determinism is promised (§8).
- **Input injection.** Injected events go into the same `InputState` that GLFW callbacks feed, and are stamped with a target frame.
  `{frame, device:"keyboard", key:"Left", action:"press|release|tap", holdFrames}`. Key names are the `KeyCode` enumerators,
  listed as an `enum` in the schema. In GUI play, injected input reaches the game viewport even without OS focus. Scripting must expose
  edge queries (`Input.WasKeyPressed`) as well as level queries.
- **Screenshots.** `viewport.screenshot {source:"game"|"editor", width, height, inline}` renders offscreen at the requested size
  (independent of window size), copies via NVRHI `copyTexture(IStagingTexture*, ...)`, and reads back with `mapStagingTexture(..., &rowPitch)`.
  The LDR output is encoded with `stbi_write_png_to_func` and written atomically to `<project>/.onyx/Screenshots/<frame>.png`. It returns the path, and
  `inline` adds an MCP `image` block (default 1280x720).
- **Logs.** A custom spdlog sink (`base_sink<std::mutex>::sink_it_`) **copies** each message into a ring of 10,000 entries.
  Each entry is `{seq, timeMs, frame, level, logger, message, file?, line?}`. `log.read {since, minLevel, limit<=500}` returns `{entries,
  nextCursor, dropped}`, where `dropped` counts entries evicted after `since`. Lua errors (sol2 protected calls) are logged with script path and line,
  and repeats are rate-limited per (entity, callback, message).
- **Live query/patch.** `scene.query {filter:{name?, tag?, withComponents?[]}, include?[], limit, cursor}` returns
  component JSON identical to the scene file format, because there is one serializer. Patches go through `scene.set_components` (merge-patch).
- **Long-running work.** `project.export` and `player.run` accept `waitMs` (default 90,000, below Claude Code's 2-minute
  backgrounding). Progress is reported at least every 1 s. A call still running at the deadline returns `{status:"running", jobId}`, and the agent continues with `job.wait
  {jobId, waitMs}` or `job.cancel`. Onyx doesn't depend on the MCP tasks extension in v1.
- **Human and agent concurrency.** Everything runs on the main thread, at frame boundaries, outside ImGui frame building. While a human
  drag (gizmo or inspector) is active, agent mutations wait up to 2 s, then fail with `Busy`. Panels revalidate their cached selection
  after each command. The status bar shows an `Agent: <label>` toast. Agents never depend on GUI selection; `editor.select` exists only for
  showing things to the human. If the human presses Stop during `play.step`, the agent gets `Cancelled`.
- **Security** (threat model: `mcp-spec/docs/docs/2026-07-28/tutorials/security/local-server-security.mdx`). Bind `127.0.0.1`
  only, on a port the OS assigns. The token is 32 bytes from the OS CSPRNG (`getrandom`,
  `arc4random_buf`, `BCryptGenRandom`; `std::random_device` has no cryptographic guarantee), hex-encoded and compared in constant time.
  The discovery file is `<project>/.onyx/Session.json`, `{pid, port, token, protocol, engineVersion, project, startedAt}`, with mode 0600
  on POSIX; it is written after `listen` and removed on exit. A stale file (dead pid or refused connection) is ignored. A connection must send `rpc.hello {token}`
  within 5 s. A first line starting with an HTTP method or not starting with `{`/`[` is answered by closing the connection, which blocks browser
  requests. Limits: 16 MiB per line, nesting depth 64, 8 connections. File paths are project-relative, with `..`/absolute
  paths rejected (`PathOutsideProject`), except for `project.create/open`, export output, and import sources. `script.eval` runs inside the game
  sandbox. OnyxPlayer never opens sockets.

## 5. Transport and process architecture

```
Claude Code ──stdio MCP──► OnyxEditor mcp ──(in-process)──► AutomationServer ─► main thread ─► CommandRegistry
                                   └──────TCP NDJSON JSON-RPC (attach)──► OnyxEditor (GUI) ── same pipeline
OnyxEditor call ──TCP──► GUI or `serve` instance        OnyxEditor --headless --rpc-stdio ◄─stdio─ tests/CI
OnyxPlayer --headless --report r.json  (no sockets; optional --automation stdio subset)
```
- **Framing.** NDJSON everywhere. Writers emit compact `dump()` output, which never contains raw newlines. Readers strip one trailing `\r`, cap lines at 16 MiB
  with `asio::dynamic_buffer(s, max)` (`read_until` fails with `error::not_found` when full, per
  `asio/include/asio/impl/read_until.hpp`), and pre-scan nesting depth before `json::parse(line, nullptr, false)`. JSON-RPC
  batches are supported: they execute in order, and notifications produce no response. Batches are not atomic; use `scene.batch` for atomicity. Onyx rejects Content-Length (LSP) framing
  because it is harder to hand-write and MCP doesn't use it.
- **Native session.** `rpc.hello {token, client:{name,version}, protocol:1}` returns `{server, protocol, commandsHash,
  sceneRevision}`. The other native methods are `rpc.discover` and `rpc.cancel {id}`, plus the notification `rpc.progress {id, progress, total?, message?}`.
- **Sockets: asio 1.39.0** (tag `asio-1-39-0`, `190a8d8daf1cc62909b4e0c72ff491ba264ca98e`, BSL-1.0). Vendor
  `include/asio.hpp`, `include/asio/**` (682 files, 7.2 MB), `LICENSE_1_0.txt`, and `COPYING`. Defines: `ASIO_STANDALONE`,
  `ASIO_NO_DEPRECATED`, and `_WIN32_WINNT=0x0A00` on Windows (otherwise `detail/config.hpp` warns). No SSL. asio is included only in
  `Automation/Transport/TcpTransport.cpp`; public headers never see it. Measured with GCC 16.2: that TU compiles in 1.5 s at -O0 and 2.1 s at
  -O2, with 380 MB peak (`asio-probe/probe.cpp`, a loopback NDJSON echo that passed). The rejected alternative is a hand-written
  Winsock/BSD layer. It would need self-pipe or loopback-pair wakeups, WSAPoll/EINTR/SIGPIPE handling, and partial-write queues, all untestable
  here on Windows and macOS. (asio already handles SIGPIPE via `MSG_NOSIGNAL`/`SO_NOSIGPIPE` in `detail/impl/socket_ops.ipp`.)
- **Threading.** The TCP io thread (`io_context`) and the stdin reader thread only frame and parse, then `AutomationServer::Submit()` into
  a mutex+condvar FIFO. The main loop runs `PollEvents → AutomationServer::Pump(4 ms GUI budget) → OnUpdate → ImGui → Render`.
  Arrivals wake the GUI loop with `glfwPostEmptyEvent()`, which is callable from any thread (`glfw/include/GLFW/glfw3.h`). Headless mode
  blocks in `WaitForWork()` when idle. Replies go out via `asio::post` to a per-connection write queue. stdio uses a single
  writer guarded by a mutex. Multi-frame commands (GUI `play.step`, export) return `Deferred` and complete later.
- **stdio hygiene** (all stdio modes): POSIX `protocolFd = dup(1); dup2(2, 1)`. Windows `_setmode(_O_BINARY)` on
  stdin/stdout, a duplicated protocol handle, then stdout redirected to stderr (`_dup2`, `SetStdHandle`). Stray `printf`, Lua `print`
  (`lua_writestring` uses `fwrite` to `stdout`), and driver or layer output can then never corrupt the stream. Also ignore SIGPIPE, exit on stdin
  EOF, and treat SIGINT as an immediate shutdown request.
- **Modes and flags.** Exit codes in every mode: 0 ok, 1 command or script error, 2 usage (including any unknown flag), 3 startup
  failure (GPU or project), 4 connection or auth failure. Common flags: `--project P`,
  `--gpu auto|discrete|integrated|cpu|<index>` (`cpu` selects lavapipe for deterministic CI), `--log-file F`, `--log-level L`.

| Invocation | Purpose |
|---|---|
| `OnyxEditor [--project P]` | GUI editor with a TCP server and the session file |
| `OnyxEditor --headless --project P --rpc-stdio` | Windowless editor driven over stdio (tests, CI). Renders on demand. |
| `OnyxEditor serve --headless --project P` | Persistent headless server for CLI sessions (TCP plus session file) |
| `OnyxEditor run --headless --project P --commands F.jsonl [--keep-going]` | Batch run of NDJSON requests. Exits 1 on the first error. |
| `OnyxEditor call <method> [json\|@file\|-] [--project P] [--pretty]` | CLI client. Result JSON goes to stdout, logs and error JSON to stderr. |
| `OnyxEditor mcp [--project P] [--attach auto\|never]` | MCP stdio server. At the first tool call it binds to a live editor (matching `commandsHash`, else `Unsupported`) or starts a lazy in-process headless engine, and it keeps that choice for the life of the process. |
| `OnyxPlayer --headless --frames N --fixed-dt S --seed N --input F.json --screenshot N:path --report R.json` | Verifies an exported game. The report has frames, errors, screenshots, and `stateHash`. Any logged error gives exit 1. |

- **Windows console.** A GUI-subsystem exe has no console, and shells don't wait for it. Link `OnyxEditor` as a console-subsystem app and
  call `FreeConsole()` in GUI mode only when `GetConsoleProcessList` reports this process alone (launched from Explorer). OnyxPlayer
  stays GUI-subsystem; its verification relies on the report file and the exit code. Verify on the first Windows CI run (§9).

```cpp
// Onyx/Source/Onyx/Automation/CommandRegistry.h (contract sketch)
#pragma once

#include "Onyx/Core/Json.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Onyx {

	enum class CommandAccess { Read = 0, Write, Destructive, Execute }; // maps to MCP annotations
	enum class CommandMode { Any = 0, Edit, Play };

	struct CommandSpec
	{
		std::string Name;          // "scene.create_entity"; MCP tool name replaces '.' with '_'
		std::string Title;
		std::string Description;   // first sentence carries the search keywords
		Json ParamsSchema;         // generated, JSON Schema 2020-12 subset, root type "object"
		Json ResultSchema;         // generated, root type "object" (legacy MCP needs object results)
		CommandAccess Access = CommandAccess::Write;
		CommandMode Mode = CommandMode::Any;
		bool Idempotent = false;
		bool Undoable = true;      // runs inside one EditorTransaction
		bool LongRunning = false;  // may return CommandResult::Deferred and report progress
	};

	// Threading: handlers run on the main thread only, inside AutomationServer::Pump().
	using CommandHandler = std::function<CommandResult(const Json& params, CommandContext& context)>;

	class CommandRegistry
	{
	public:
		// Asserts on programmer error: bad name, duplicate after '.'->'_' mapping, schema outside the subset.
		void Register(CommandSpec spec, CommandHandler handler);
		const CommandSpec* Find(std::string_view name) const;
		// Sorted by name so tools/list is stable and cacheable.
		const std::vector<CommandSpec>& GetSpecs() const { return m_Specs; }
		const std::string& GetSpecsHash() const { return m_SpecsHash; }
	private:
		std::vector<CommandSpec> m_Specs;
		std::unordered_map<std::string, CommandHandler> m_Handlers;
		std::string m_SpecsHash;
	};

	// Thread-safe: Submit() and Cancel() may be called from any thread; Pump() and WaitForWork() from the main thread.
	class AutomationServer
	{
	public:
		void Submit(AutomationRequest request);
		void Cancel(ConnectionID connection, const Json& requestID);
		uint32_t Pump(std::chrono::microseconds budget); // returns the number of requests executed
		bool WaitForWork(std::chrono::milliseconds timeout); // headless idle; false on timeout
	};

}
```
`Json` is an Onyx alias for `nlohmann::json`. JSON is the data model of this module, which justifies this exception to CodeStyle §7.

## 6. Minimal tool set (MCP names; the native method uses `.`, e.g. `scene.create_entity`)

Access: R = read-only, W = write, D = destructive, X = execute. Idem = idempotent. Core = needed for the §7 game.

| Tool | Acc | Idem | Core | Purpose |
|---|---|---|---|---|
| `editor_status` | R | Y | Y | Mode, project, scene, revision, frame, backend (`headless`/`attached-gui`), log cursor, error count |
| `docs_get` | R | Y | Y | Generated docs: `workflow`, `scripting-api`, `components`, `project-layout` |
| `project_create` / `project_open` | W | Y | Y | Scaffold (folders, project file, agent files) and open |
| `project_get_settings` / `project_set_settings` | R / W | Y | Y | Start scene, fixed dt, input map, window, physics (merge-patch) |
| `project_write_file` / `project_read_file` | D / R | Y | Y | Sandboxed text I/O for scripts, materials, and data files |
| `asset_refresh` | W | Y | Y | Rescan and hot-reload changed files. Returns per-file diagnostics. |
| `asset_import` / `asset_list` | W / R | N / Y | N | Import glTF, textures, HDRI, and audio. List the registry. |
| `script_check` | R | Y | Y | Compile a Lua file without running it; returns `diagnostics[{line, message}]` |
| `scene_open` (`create:true`) / `scene_save` | W | Y | Y | Open or create, then save atomically |
| `scene_query` | R | Y | Y | Filtered, paginated entities with selected component JSON |
| `scene_create_entity` | W | Y with `id` | Y | Name, parent, `components{}`, optional `prefab` |
| `scene_set_components` | D | Y | Y | Merge-patch components; `null` removes one |
| `scene_destroy_entity` | D | with `ifExists` | N | Destroy an entity and its children |
| `scene_batch` | D | N | Y | Atomic list of create, set, and destroy operations in one undo step |
| `prefab_save` | W | Y | N | Save an entity subtree as a prefab asset |
| `component_list_types` | R | Y | Y | Component names, field schemas, docs |
| `editor_undo` / `editor_redo` | D | N | N | Steps, guarded by `expectedRevision` |
| `play_start` / `play_stop` | W | N | Y | Enter play from an edit-scene copy with `seed` and `fixedDt`; leave and discard |
| `play_step` | W | N | Y | Advance N fixed frames with inline input; returns frame, summary, `stateHash?` |
| `input_inject` | W | N | N | Inject input during real-time GUI play |
| `script_eval` | X | N | Y | Run a sandboxed Lua chunk in play context; returns its JSON value |
| `viewport_screenshot` | W | N | Y | PNG to path, optionally inline |
| `log_read` | R | Y | Y | Cursor-based log ring read |
| `project_export` | X | N | Y | Build a standalone OnyxPlayer bundle (long-running) |
| `job_wait` / `job_cancel` | R / W | Y | Y | Continue or stop a long-running operation |
| `player_run` | X | N | Y | Run an exported build headless; returns its report |

## 7. Worked example: "Trifall"

Trifall is an original falling-block puzzle: three-cell pieces (I and L trominoes) fall into an 8x16 well, full rows clear,
and the speed rises every 10 rows. Calls are shown in native form. Through MCP they are the same calls with `_` names.
Component, field, and Lua API names are illustrative until the component and scripting designs fix them.

1. `project.create {path:"~/Games/Trifall", name:"Trifall"}` creates the folders, `AGENTS.md`, `.mcp.json`, and skills.
   Then `docs.get {topic:"scripting-api"}` and `component.list_types` give the agent the vocabulary.
2. `project.write_file` creates `Scripts/Trifall.lua`: a well grid, a piece spawner using `Random(seed)`, move/rotate/drop on
   `Input.WasKeyPressed`, gravity counted in fixed steps, row clear, score, and game over. A pool of 128 cell entities is toggled
   on and off instead of being spawned per frame. It also writes `Materials/Cell*.omat`, 3 colours as JSON.
3. `script.check {path:"Scripts/Trifall.lua"}` returns `diagnostics:[]`. `asset.refresh` registers the materials.
4. `scene.open {path:"Scenes/Main.oscene", create:true}`, then one `scene.batch` creates the camera, directional light, well walls
   (3 scaled cubes), the 128-cell pool from `prefab`/components, and a `GameManager` with
   `Script {Path:"Scripts/Trifall.lua", Fields:{Width:8, Height:16}}`. The result has `sceneRevision: 2`.
5. `project.set_settings {patch:{StartScene:"Scenes/Main.oscene", FixedDt:0.0166667}}`, then `scene.save`.
6. `play.start {seed:1234, paused:true}`, `play.step {frames:60}`, then
   `scene.query {filter:{tag:"ActiveCell"}, include:["Transform"]}` shows 3 cells. `log.read {since:0, minLevel:"warn"}` is empty.
7. `play.step {frames:2, input:[{frame:0, key:"Left", action:"tap"}]}` should leave the active cells at x-1. The agent checks the query
   again, then runs `play.step {frames:1500}` and `viewport.screenshot {source:"game", inline:true}`.
8. Bug found: `newErrorCount:1`. `log.read` shows `Script Trifall.lua:88 attempt to index a nil value (field '?')` for a
   row-clear off-by-one. The agent fixes the file, then runs `asset.refresh`, `script.check`, `play.stop`, `play.start {seed:1234}`, and repeats
   steps 6–7. `script.eval {code:"return Game.Score"}` now returns `300` after a scripted input sequence.
9. Determinism: two runs with the same seed and inputs report the same `stateHash` from `play.step`.
10. `project.export {outputDir:"Exports/Trifall-linux", config:"Dist"}` returns `{status:"running", jobId}`. Then
    `job.wait {jobId}` returns `{status:"done", outputDir:"Exports/Trifall-linux"}`, containing OnyxPlayer plus the cooked game data.
11. `player.run {exportDir:"Exports/Trifall-linux", frames:1800, seed:1234, input:"Tests/Inputs.json",
    screenshots:[600,1800]}` returns `{exitCode:0, errors:0, stateHash}`. The hash equals the editor's for the same input file and
    frame count, which proves that the exported build matches.

## 8. Pitfalls verified in source

| # | Pitfall (source) | Mitigation |
|---|---|---|
| 1 | nlohmann `dump_float` writes NaN/Inf as `null` (`json/single_include/nlohmann/json.hpp` `dump_float`) | Reject non-finite input, and assert finite before serializing |
| 2 | The nlohmann serializer recurses (`serializer::dump`, ~L18828), while the parser is iterative (`sax_parse_internal`, `states` stack) | Check depth ≤ 64 before parsing. Use `parse(s, nullptr, false)` + `is_discarded()`, and `dump(-1, ' ', false, error_handler_t::replace)` to avoid exceptions on invalid UTF-8 |
| 3 | The TS SDK reads stdio by splitting on `\n`, stripping `\r`, and calling `JSON.parse` (`prior-art/mcp-ts-sdk/v1-stdio-shared.ts`), so integers above 2^53 lose precision | UUIDs as hex strings in every payload, ideally in scene files too |
| 4 | Lua 5.4.9 seeds `math.random` from `time(NULL)` and `(size_t)L` at library open (`lua/src/lmathlib.c` `randseed`, `setrandfunc`) | `math.randomseed(seed)` on every play start. The engine RNG is per scene. |
| 5 | Lua `print` uses `fwrite(..., stdout)` (`lua/src/lauxlib.h` `lua_writestring`) | Rebind `print` to the logger, plus the fd-level stdout redirect |
| 6 | Jolt is deterministic only with the same binary and the same API order. Listener callbacks arrive from several threads in nondeterministic order, and `GetActiveBodies` and broadphase queries are nondeterministic. Cross-platform determinism needs `CROSS_PLATFORM_DETERMINISTIC` (about 8% slower) (`jolt/Docs/Architecture.md` §Deterministic Simulation) | Buffer and sort events. Promise same-binary determinism only. |
| 7 | spdlog `log_msg::payload` is a `string_view` that is valid only inside `sink_it_` (`spdlog/include/spdlog/details/log_msg.h`). `ringbuffer_sink` has no cursor (`sinks/ringbuffer_sink.h`). | Write a custom `base_sink<std::mutex>` that copies each message and assigns `seq` |
| 8 | `stbi_flip_vertically_on_write` sets a process-global static (`stb/stb_image_write.h` ~L294). UTF-8 paths need `STBIW_WINDOWS_UTF8` (L39). | Never call it. Use `stbi_write_png_to_func` with our own atomic UTF-8 file write. |
| 9 | NVRHI Vulkan `mapStagingTexture` → `mapBuffer` waits for the last command list that used the buffer (`nvrhi/src/vulkan/vulkan-buffer.cpp` ~L578) | Read back at end of frame on the main thread. The stall is acceptable for automation. |
| 10 | The GLFW 3.5.1 null platform can create Vulkan surfaces only through `VK_EXT_headless_surface` (`glfw/src/null_window.c` L704–731) | Headless renders offscreen without a swapchain and doesn't depend on that extension |
| 11 | miniaudio `ma_engine_config.noDevice` skips device creation (`miniaudio/miniaudio.h` L11321) | Headless/CI audio uses `noDevice` |
| 12 | Claude Code stops servers within 500 ms, and stdout must carry only MCP messages (`claude-code-docs/mcp.md`, MCP `stdio.mdx`) | No shutdown work; stdio hygiene (§5) |
| 13 | Windows CRT text mode writes `\n` as `\r\n` | `_setmode(_O_BINARY)` on stdin and stdout |
| 14 | Godot silently ignores unknown args; Blender exits 0 on script exceptions (`prior-art/godot-cli.html`, `blender-args.html`) | Unknown flag exits 2, and any failure exits non-zero |
| 15 | asio auto-links `ws2_32`/`mswsock` only through `#pragma comment` under `_MSC_VER` or Borland, not MinGW (`asio/include/asio/detail/socket_types.hpp` L47–55) | Define `ASIO_NO_DEFAULT_LINKED_LIBS` and link `ws2_32 mswsock` explicitly in CMake |

## 9. Open items (genuinely unverifiable here)
- Check that `${ONYX_EDITOR}` in `.mcp.json` expands from the `env` block of `.claude/settings.local.json`. Resolve in Phase 2
  with `claude mcp get onyx` once OnyxEditor builds. The fallback is `PATH`.
- Windows/macOS behaviour (console subsystem, asio on MSVC 17.8 and Apple Clang 16, `_setmode`, `FreeConsole`). The first CI run on those
  platforms will resolve it, since only Linux is available here.
- The MCP tasks extension (Claude Code ≥ v2.1.304, modern servers only) is deferred. Revisit it after v1, when `project.export` jobs exist.
