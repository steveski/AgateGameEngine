# Onyx Scripting Design (Lua 5.4.9 + sol2 v3.5.0)

Status: **Phase 1 design**, 2026-12-01. Refines `docs/Architecture.md` (authoritative, cited as Arch §x) and
`docs/Roadmap.md` (built in Phase 9; `ScriptHost.h` freezes in WP 8.0, `ScriptLimits.h` with `ProjectSettings.h`) and
never contradicts them; a change needs a `docs/Decisions.md` entry (Arch §17.6). Facts cite
`docs/Research/SimulationScripting.md` (Sim §x) and the pinned sources under `.cache/research/` (`lua/` = 5.4.9,
`sol2/` = v3.5.0). Neighbours: `Design/Runtime.md` (frame order, flush, `SceneRuntime`), `Physics.md`, `Audio.md`,
`Scene.md` (components, `TypeInfo`), `Automation.md` (commands), `Testing.md` (Feature Test, coverage gates).

## 0. Decisions

| # | Decision | Rationale |
|---|---|---|
| S1 | Lua compiled as C++; sol2 with safeties on; `LUA_USER_H` defines a constant `luai_makeseed` (§2) | Destructors run when errors cross C++ frames; clean binding errors; reproducible string hashes (Sim D10–D11, Arch D16) |
| S2 | One `sol::state` per loaded runtime scene, plus a lazily created metadata state that only runs chunk top levels | No stale references across scenes; `Properties` without running callbacks (Arch §11.1) |
| S3 | Per-script environments without `_G` fallback; engine globals are immutable userdata proxies; `getmetatable` sees tables only; `setmetatable` rejects `__gc` | Protects the host and the shared API; no finalizer can run script code inside a binding or during `lua_close` |
| S4 | Count hook every 1,000 instructions, escalating to every instruction after a trip; instruction budget always; time budget only on clock-timed frames | Defeats `pcall` loops (Sim §3.4); deterministic runs never read the clock (Arch §5) |
| S5 | Allocator budget per state plus binding-side caps on engine objects | The Lua allocator cannot see the C++ memory that bindings create |
| S6 | A script returns a class table; instance metatable = class; one `Script` per entity | Arch §11.2; plain Lua OOP |
| S7 | Callbacks run in creation order; a pass visits instances whose `OnCreate` returned before the pass began | Deterministic and spawn-safe (Arch §5) |
| S8 | `ScriptAPIBuilder` is the only binding path; it converts arguments itself and records metadata and call counters | Errors name binding and parameter (sol2's name C++ signatures, Sim §3.5); one source for docs, stubs, coverage (Sim D13) |
| S9 | Component proxies are generated from `TypeInfo` | Every field bound, validated and counted without hand-written code (Arch D4) |
| S10 | Script reads `Scene` directly; structural changes, time, session and services go through `ScriptHost` | Flush semantics stay in Runtime; Script never includes Runtime, Physics or Audio (Arch §4, D10) |
| S11 | Faults are per instance; errors are records deduplicated by (Script, Callback, Line, Message) | The game keeps running; logs stay readable (Arch §11.4) |
| S12 | Hot reload swaps metatables only after a successful load and re-arms faulted instances | Sim §3.5 |
| S13 | `Test` cases are coroutines resumed after `OnUpdate` in registration order; results live in session-level data | Cross-frame tests; results survive scene switches; failures fail cases, not instances |
| S14 | `math.random` runs Lua 5.4's algorithms on the session xoshiro256** | Familiar signatures, reproducible draws (Arch §14) |
| S15 | `api.json`, `onyx.d.lua` and the Markdown reference are generated, never committed | Arch D25 |
| S16 | sol2 appears only in module-private headers under `Script/Internal/` (Arch D28), included through `ScriptSol.h`, the only engine file that includes `<sol/sol.hpp>` (Arch D99; the vendor smoke source `Tests/Vendor/VendorSmoke.cpp` is the one other includer, exempt from lint L4); only Script `.cpp` files and Script unit tests (which link `OnyxLua`/`OnyxSol2`) include them, and sol2 binding calls appear only in `ScriptAPIBuilder` (lint) | The builder is a sol2 template; public headers stay free of Lua and sol2 (Arch §4) |
| S17 | Chunks load only through `AssetManager::Get<ScriptAsset>` (Assets.md A17) | One source for directory and pak data, reload notifications and remembered failures |
| S18 | One `ScriptEngine` per open project (an `EditorProject` member) or running game (a `PlayerApplication` member); hosts pass it through `RuntimeServices`, `ExportContext`, `ValidationContext` and `SceneReadContext` (Arch D55) | `Application.h` stays frozen; every host has exactly one engine |
| S19 | Lua angular velocities are deg/s; bindings pass them through unchanged and Runtime's `ScriptPhysics` adapter converts to and from rad/s exactly once (Arch D56) | A double conversion cannot happen; set-then-get tests cannot hide one because a physical test checks the turn rate |
| S20 | `Test.Case` registers only when the session runs tests (`ScriptRuntimeSpecification::RunTests`, from `play.start {RunTests}`, `player.run {RunTests}` or `--tests`; Arch D90); otherwise it checks its arguments, is counted, and registers nothing | A game's harness ships in its scenes but never runs, or fails, for a person playing |
| S21 | A failing check raises an error and does not count in `Checks`; the case fails only when an error leaves its body; re-registering a finished case's name is ignored with one Info line (Arch D91) | Lua's `pcall` semantics hold, so `Test.Fail` is assertable; a scene reload re-runs `OnCreate` safely |

## 1. Scope

**Responsibilities.** The `Script` module (`Onyx/Source/Onyx/Script/`; includes Core, Platform, Asset, Scene) owns the
Lua states with their sandbox and limits; script assets and classes; instances, callback dispatch and fault isolation;
hot reload; the complete v1 Lua API (§9) and the Test runtime (§10); the binding registry, call counters and API
generators; script inspection for the editor, validation and export; the `ScriptHost` contract (§11). The `script.*`
handlers live in `OnyxEditorLib` (`OE/Commands/ScriptCommands.cpp`) and only call this module.
**Elsewhere.** Frame order and flush points (Runtime, Arch §5); bodies, voices and `Session` storage (Runtime, Physics,
Audio, reached through `ScriptHost`); command transport, schemas and undo (Automation); inspector widgets (Editor).
**Non-goals (v1).** `require` and shared modules (Sim §3.3: later, same rules); several scripts per entity; edit-mode
callbacks; debugger or per-script profiler; LuaJIT, C modules, bytecode; script events beyond callbacks, `GetInstance`
and `Session`; wall-clock or OS APIs; a Lua state that survives a scene switch.

## 2. VM, build and states

- **Targets** (`docs/Dependencies.md` §5): `OnyxLua` STATIC, `lua/src` minus `lua.c`/`luac.c` compiled as C++ (`LANGUAGE
  CXX`); PUBLIC `SOL_USING_CXX_LUA=1`; PRIVATE `LUA_USER_H="OnyxLuaUser.h"`, `LUA_USE_POSIX` (Linux, macOS),
  `_CRT_SECURE_NO_WARNINGS` (MSVC); never `LUA_USE_DLOPEN` or `LUA_COMPAT_5_3`. **Header pinning** (Arch D99): with
  `SOL_USING_CXX_LUA`, sol2 includes `<lua/lua.h>` whenever `__has_include` finds one
  (`sol2/include/sol/compatibility/lua_version.hpp:31-40`), which a host Lua in `/usr/local/include` or a Homebrew
  prefix would satisfy. So `OnyxLua` generates `<build>/Generated/LuaInclude/lua/{lua.h,lauxlib.h,lualib.h}`, each
  starting with `#pragma GCC system_header` under `__GNUC__` and MSVC's `#pragma system_header` under `_MSC_VER` (the
  vendored headers it pulls in keep system-header status, so `LUAL_BUFFERSIZE`'s `(int)` cast, `luaconf.h:775`, never
  trips `-Wold-style-cast -Werror`; an unguarded GCC pragma would be MSVC warning C4068, an error under `/W4` with
  warnings as errors, Arch D99) and including the vendored file by absolute path. That directory is the include
  directory of `OnyxLuaHeaders`, a non-SYSTEM INTERFACE target that `OnyxLua` links PUBLIC: a plain `-I`, which precedes
  `CPATH` and every `-isystem` directory, where the SYSTEM `OnyxLua` target would have put it behind a host `CPATH`; it
  is the one exception to Dependencies §1's SYSTEM-include rule. `Script/Internal/ScriptSol.h` (WP 9.0), the only engine
  file that includes `<sol/sol.hpp>` (lint L4 treats `<sol/…>` like `<entt/…>`), and the vendor smoke source
  `Tests/Vendor/VendorSmoke.cpp` (the one other includer, exempt from L4) `static_assert(LUA_VERSION_RELEASE_NUM ==
  50409)`, so a leaked header fails the build. `OnyxSol2` INTERFACE, linking `OnyxLua`, with PUBLIC
  `SOL_ALL_SAFETIES_ON=1 SOL_PRINT_ERRORS=0 SOL_DEFAULT_AUTOMAGICAL_USERTYPES=0`; `SOL_EXCEPTIONS_SAFE_PROPAGATION`
  stays undefined (Sim §3.2). `Onyx` links both PRIVATE. `OnyxLua`'s own include directory `Vendor/Lua/src` is
  PRIVATE, so consumers reach Lua only as `<lua/…>`.
- **`Vendor/Integration/OnyxLuaUser.h`** holds only `#define luai_makeseed(L) ((void)(L), 0x2E1F6B5Du)`
  (`lua/src/lua.h:149`, `lstate.c:58,388`) and `#define l_randomizePivot() (0x2545F491u)` (Arch D63): `ltablib.c`
  includes `lua.h`, and so `LUA_USER_H`, before its `#if !defined(l_randomizePivot)` guard (`ltablib.c:233`), so
  `table.sort` never mixes `clock()` and `time()` into pivots for arrays above 100 elements. Being PRIVATE, it must
  never define anything that changes Lua's ABI.

| State | Owner | Lifetime | Runs |
|---|---|---|---|
| Runtime | `ScriptRuntime` | Play start or scene load → teardown (Arch §10.5) | Top levels, callbacks, test cases, `script.eval` |
| Metadata | `ScriptEngine`, at the first inspection (editor, validation, export; never in OnyxPlayer) | Until the engine is destroyed | Top levels only |
| Scratch | `ScriptEngine::GetAPIRegistry()` | First use per process | Binding only |

- **Creation** (one code path, inside one protected call, so a memory error is a `Result` error): `lua_newstate` with
  the Onyx allocator (§4.1) and panic handler (§4.4); `luaL_requiref` for base, math, string, table, utf8 and coroutine
  only; string metatable `__metatable = false`; count hook (§4.2); `BindAll` (§12); engine proxies (§3.2).
- **Chunks** come from `AssetManager::Get<ScriptAsset>` (Assets.md §7: `Source` with the UTF-8 BOM stripped,
  `ChunkName` `@Assets/<path>`; Arch §11.1) through `luaL_loadbufferx(…, ChunkName, "t")`: binary chunks fail with
  `attempt to load a binary chunk (mode is 't')` (`lua/src/ldo.c:1009-1027`), and tracebacks show project paths.
- **GC** is incremental with Lua's defaults; generational mode is not offered in v1 (Sim §3.1 and Sim §3.6: lower peak
  memory but stop-the-world majors).

## 3. Sandbox

### 3.1 Environment contents (one environment per script asset and state)

| Group | Members |
|---|---|
| Base (copied) | `assert error ipairs next pairs pcall rawequal rawget rawlen rawset select tonumber tostring type xpcall _VERSION`; `_G` = the environment itself |
| Replaced (registered bindings, §9.7) | `print` → `Log.Info`; `getmetatable` (tables only, nil for any other value); `setmetatable` (rejects a metatable that has `__gc`); `math.random` |
| Libraries | Shallow per-environment copies of `math` (no `randomseed`), `string` (no `dump`), `table`, `utf8`, `coroutine`; `math.floor = nil` stays local (Sim §3.3) |
| Engine globals (shared proxies) | `Vec2 Vec3 Vec4 Quat Color Entity Scene Input Key MouseButton CursorMode Physics Audio Time Random Session Log Application Debug Test` |
| Absent | `io os debug package require load loadfile dofile collectgarbage warn string.dump math.randomseed`, and the state's real globals table |

`warn` is dropped because it writes to stderr past the logger; time comes from `Time`, never `os` (Arch §0).

### 3.2 Immutable engine API
- Each engine global is a full-userdata proxy per state with `__index` = the real table (native lookup), `__newindex`
  raising `Scene is read-only`, `__call` forwarding to the real table (constructors such as `Vec3(…)`) and
  `__metatable = false`. `rawset` rejects userdata, so the shared API cannot change; a miss raises
  `Scene has no member 'FindEntity'; did you mean 'FindEntityByName'?`.
- Usertypes (value types, `Entity`, component proxies) get sol2 `index`, `new_index`, `static_index` and
  `static_new_index` fallbacks (`sol2/documentation/source/api/usertype.rst:78`) that raise did-you-mean and read-only
  errors, so sol2's runtime member additions are impossible.
- `getmetatable` returning nil for non-tables makes the string metatable and all sol2 metatables unreachable; the string
  metatable is also locked as a second barrier.
- Lua marks an object for finalization only when `setmetatable` installs a metatable that already has `__gc` (Lua manual
  §2.5.3, `lua/doc/manual.html:904-912`). Rejecting such metatables, and class tables with `__gc` (§5.1), means no
  script object has a finalizer, so no script code runs inside a binding's allocation or during `lua_close`.
- `__mode` cannot be blocked (metatables are ordinary tables): weak tables work but are outside the determinism
  contract.

### 3.3 Threat model
Protected: the host (files, processes, network, environment, native code), the engine process (no crash, hang or
unbounded memory), the shared API, determinism. Adversary: any script text, AI-written or hostile, in an opened project
(the metadata state runs top levels when a project opens).

| Threat | Mitigation |
|---|---|
| OS, file or network access; native code | Libraries absent (§3.1); Lua never opens files; text-only chunks |
| Escape through shared tables or metatables | §3.2; no `debug` library, so upvalues and the registry are unreachable |
| Endless loops, including `pcall`, `xpcall` and coroutine tricks | Count hook with escalation (§4.2) |
| Lua memory exhaustion | Allocator budget; `LUA_ERRMEM` is an ordinary error and the state stays usable (Sim §3.4) |
| Engine memory exhaustion through bindings | Caps (§4.3) |
| Re-entrancy, use after free | No finalizers; handles `{entt::entity, UUID}` checked on every use (Sim D8); invariant 3 (§17) |
| Stack exhaustion | `LUAI_MAXCCALLS` = 200 and `LUAI_MAXSTACK` = 10⁶ raise errors; callback nesting ≤ 16 |
| Log flooding | Error deduplication (§7); log caps (§4.3) |
| Out of scope | Isolation between scripts of one scene (one state; they cooperate through instances and `Session`); C functions cannot be preempted (patterns, §19); timing side channels |

## 4. Limits

### 4.1 Budgets
```cpp
namespace Onyx {

	// The "Scripting" section of Project.oxproj (reflected, Arch §8.3; rows in Scene.md §9), frozen with
	// ProjectSettings.h in WP 3.0. 0 = no limit.
	struct ScriptLimits
	{
		uint32_t MemoryLimitMiB = 256;            // Per Lua state (allocator); 0–65,536
		uint64_t InstructionBudget = 100'000'000; // Per top-level call; 0–10^12
		uint32_t TimeBudgetMilliseconds = 1000;   // Per top-level call, clock-timed frames only; 0–600,000
		bool PlayerInstructionHook = true;        // false: windowed OnyxPlayer runs without the hook (§4.2)
	};

}
```
- **Memory** (Sim §3.4): a custom `lua_Alloc` counts bytes per state; only growth past the limit fails (a failed shrink
  returns the old block); Lua collects, retries, then raises `LUA_ERRMEM`, recorded as `not enough memory (script memory
  limit of 256 MiB)`.
- **Top-level call** = any C++→Lua entry: callback, test-case resume, chunk top level, `script.eval`. Nested entries (an
  `OnCreate` run by `Scene.Instantiate` inside `OnUpdate`) share the outer budget and never reset it.
- **Time budget** is armed only on frames `ScriptRuntime::BeginFrame(true)` marks as clock-timed (real-time play in the
  GUI editor, windowed OnyxPlayer). `play.step`, verification runs and tests never read the clock (Arch §5, §14, §11.1:
  a watchdog read would make a slow machine fault a script a fast one keeps, so deterministic runs rely on the
  instruction budget and the §4.3 caps); the metadata state always arms it (nothing simulates there). Tests inject the
  clock (§11.2).

### 4.2 Count hook (Sim §3.4)
- Installed at state creation with `LUA_MASKCOUNT`, count 1,000. Coroutines inherit the hook and the extra space
  (`lua/src/lstate.c:305-312`), which points to the state's `ScriptContext`.
- Each firing adds the count to `Executed`. Past the budget or the deadline it sets `Tripped`, sets count 1 on the
  current and main threads and raises with `luaL_error` (the hook is not a binding; it is the one place Onyx raises
  directly). While `Tripped`, every instruction raises again, so `while true do pcall(f) end`, an `xpcall` handler loop
  or an endless coroutine cannot swallow it; a thread at count 1 while not tripped is reset to 1,000. Every top-level
  entry resets `Executed`, `Tripped`, the deadline and the main thread's count. Messages: `instruction budget of
  100000000 exceeded`, `time budget of 1000 ms exceeded`.
- `PlayerInstructionHook = false` removes the hook only in windowed OnyxPlayer runs; the editor and `OnyxPlayer
  --headless` (whose results must equal the editor's) always keep it. The default stays `true` unless the Phase 9
  measurement (§20) shows the hook costing over 25 % of the Feature Test's script time; then a `Decisions.md` entry
  makes it `false`.

### 4.3 Binding-side caps (constants)

| Cap | Value | On excess |
|---|---|---|
| Entities in a runtime scene | 100,000 | `Scene.CreateEntity`/`Instantiate` raise `entity limit (100000) reached` |
| Callback nesting | 16 | The innermost call raises `callback nesting deeper than 16` |
| Bytes of one string entering engine state (names, string fields, `UIText.Text`, `Session`) | 65,536 bytes (stricter rules win: names 1–256 and tags 1–64 Unicode code points, as in files and commands, Arch D39) | Error |
| `Session` store | Runtime.md §5: canonical text ≤ 1 MiB, ≤ 1,024 keys of 1–128 bytes, depth ≤ 16 | `Session.Set` raises with the key path |
| Script log | 4,096 bytes per message; 1,000 lines per frame per runtime | Truncated with `…`; extra lines dropped, one warning at frame end |
| Debug primitives | 65,536 per frame | Dropped, one warning per frame |
| `Test.Case` registrations | 10,000 per play session | Error |
| `ScriptError` records | 1,000 distinct per play session | Counted in `DroppedErrors` |

### 4.4 Panic
A Lua error outside any protected call reaches the Onyx panic handler, which throws `ScriptPanic` (a `std::exception`;
Lua compiled as C++ unwinds with destructors). Every `ScriptRuntime` entry point catches it, marks the runtime
**failed** (no more Lua; the state is only destroyed), logs one error and calls `ScriptHost::RequestQuit(1)`: the editor
returns to Edit, OnyxPlayer exits with code 1. All Lua work runs in protected calls (§2), so a panic is an Onyx bug.

## 5. Script assets and properties

### 5.1 Shape
`Assets/**.lua` files are `Script` assets with a `.meta` (Arch §9.1); import checks only size, UTF-8 and the
binary-chunk byte (Assets.md §3.3), and `project.write_file`, `asset.refresh`, `script.check`, `project.validate` and
export add `ScriptEngine::InspectScript` diagnostics once the project has a `ScriptEngine` (Arch D64); the pak stores
the source (Arch §15). A chunk runs once per state in its own environment and returns its class table:

```lua
-- Assets/Scripts/Turret.lua
---@class Turret : ScriptInstance
local Turret = {}

Turret.Properties = {
	TurnSpeed = 90.0,                                         -- Number (float literal) [deg/s]
	Ammo = 12,                                                -- Integer (integer literal)
	Target = { Type = "Entity", Description = "What to aim at" },
	Bullet = { Type = "Asset", AssetType = "Prefab" },
	Glow = { Type = "Color", Default = Color.FromHex("#FF8800") },
	Range = { Type = "Number", Default = 25.0, Min = 1, Max = 100 },
}

function Turret:OnCreate() self.Cooldown = 0 end             -- self.Entity and the properties already exist

function Turret:OnUpdate(dt)
	local transform = self.Entity.Transform
	if self.Target ~= nil and self.Target:IsValid() then transform:LookAt(self.Target.Transform:GetWorldPosition()) end
	self.Cooldown = self.Cooldown - dt
	if self.Bullet ~= nil and self.Cooldown <= 0 and self.Ammo > 0 and Input.WasKeyPressed(Key.Space) then
		local bullet = Scene.Instantiate(self.Bullet, transform:GetWorldPosition() + transform:GetForward())
		bullet.RigidBody:AddImpulse(transform:GetForward() * 20) -- Applied when the body is created
		self.Ammo, self.Cooldown = self.Ammo - 1, 0.25
	end
	local position = transform.Translation                    -- A copy: read, modify, write back
	position.y = 1.5
	transform.Translation = position
end

function Turret:OnCollisionBegin(other, contact)
	if contact.Normal.y > 0.7 then Log.Info("landed on", other:GetName()) end
end

return Turret
```
- **Load-time API.** While a top level runs, only Lua's libraries (except `math.random`), `Vec2 Vec3 Vec4 Quat Color`
  and `Key MouseButton CursorMode` work; any other engine function raises `Scene.CreateEntity is not available while the
  script loads; call it from a callback`. The metadata and runtime states thus see identical top levels.
- **Class checks** (load errors): the chunk returns a table; `Properties` is valid (§5.2); callback fields are
  functions; the class has no `__gc`. The engine sets `Class.__index = Class` unless the script set `__index`. Warning:
  a function field named `On…` that is no callback (`OnUpdat is not an Onyx callback; did you mean 'OnUpdate'?`).

### 5.2 Properties
- **Short form** infers the type from the default: float → `Number`, integer → `Integer` (`Speed = 90` is an Integer;
  write `90.0`), boolean, string, `Vec2`/`Vec3`/`Vec4`. Other types need the table form.
- **Table form** `{Type, Default, Min, Max, Description, AssetType}`: `Type` required; `Min`/`Max` only for Number and
  Integer, `Min ≤ Default ≤ Max`; `AssetType` only for Asset (an asset type name, `Design/Assets.md`); an unknown key
  is an error with a suggestion (`Properties.Speed: unknown key 'Tooltip'; did you mean 'Description'?`).
- **Names** are Lua identifiers, PascalCase recommended (warning otherwise), never `Entity`, `Properties` or a callback
  name. Properties are reported sorted by name: Lua tables keep no declaration order.

| Type | Default if omitted | Lua value | JSON in `Script.Fields` |
|---|---|---|---|
| `Number`, `Integer` | 0 | float, integer | a finite number; an Integer is integral within ±(2^53 − 1), so `12.0` is accepted and `1.5` and `9007199254740992` are not |
| `Boolean`, `String` | false, "" | boolean, string | boolean, string (UTF-8 without control characters, Scene.md §3.3) |
| `Vec2` `Vec3` `Vec4` | zero | VecN | `[x, y(, z(, w))]`: exactly 2, 3 or 4 finite numbers |
| `Color` | (1, 1, 1, 1) | `Color` (sRGB `Vec4`, D15) | sRGB `[r, g, b, a]`, 4 numbers in [0, 1]; readers also accept `"#RRGGBB"` and `"#RRGGBBAA"` in either letter case |
| `Entity` | nil | `Entity` or nil | a UUID of 16 lowercase hex digits, not all zeros, or `null` |
| `Asset` | nil (a reference string is allowed) | handle string or nil | 16-hex handle, or a path that a registry resolves to its handle (writers emit handles), or `null` |

The JSON column is what `ComponentRegistry` checks once the script's declared types are known (Scene.md §4); until
then a value needs only one of the shapes that every `Script.Fields` value has: null, a boolean, a finite number, a
string or an array of 2–4 finite numbers. A name that the script does not declare is kept with a `NotFound` warning
that names the script (docs/Decisions.md, WP 3.4, V-e).

### 5.3 Fields
```json
"Script": {
	"Fields": { "Ammo": 12, "Bullet": "3f9c0a1b2c3d4e5f", "Glow": [1, 0.5, 0, 1], "Target": "000000000000a1f0" },
	"Script": "9a8b7c6d5e4f3a2b"
}
```
- Fields are validated wherever they meet a class: `scene.set_components` and scene loads in the editor (metadata
  state; `InvalidArgument` with `/Components/Script/Fields/Ammo`); instance creation at runtime (an error log with the
  file's JSON Pointer, then the property default is used); Lua writes to `entity.Script.Fields` (a Lua error).
- A missing field takes its default; an unknown field is kept with a warning (Arch §8.2); an `Entity` UUID absent from
  the runtime scene injects nil with a warning; a missing or wrongly typed asset injects nil with an error. Fields of a
  script that cannot load are kept verbatim and unvalidated, with a warning.

### 5.4 Field type resolver
`Scene::Instantiate` remaps entity references inside a prefab, Script Fields included (Arch §10.5), but Scene cannot
include Script. Scene declares `ScriptFieldTypeResolver` (`Design/Scene.md`); Script implements it with one rule (a
field is an entity reference iff its property type is `Entity`) in `ScriptEngine` (edit mode, inspection cache; the
project's engine, passed by the editor through `SceneReadContext::ResolveScriptFieldType`, Arch D55) and in
`ScriptRuntime` (play, loading the class on demand). A script that cannot load remaps nothing.

## 6. Instances and lifecycle
An instance is a Lua table whose metatable is its class, holding `Entity` and the property values;
`entity.Script:GetInstance()` returns it. The engine calls only callbacks cached from the class at load or reload;
assigning a callback on an instance has no effect.

| Callback | When (Arch §5) | Order |
|---|---|---|
| `OnCreate()` | Runtime start, after every instance received `Entity` and its fields; at once when a Script component is added (`Instantiate`, `AddComponent`, a command) | Start: scene order; spawns: subtree scene order |
| `OnUpdate(dt)` | Step 2; `dt` = scaled frame delta [s] | Creation order, then test cases (§10), then the flush |
| `OnFixedUpdate(dt)` | Step 4, before each physics step; `dt` = fixed step [s] | Creation order |
| `OnCollisionBegin(other, contact)`, `OnCollisionEnd(other)` | Step 4, after each physics step | Events sorted by (UUID a, UUID b); `a`, then `b` |
| `OnTriggerBegin(other)`, `OnTriggerEnd(other)` | Same | The trigger's entity and the other body's owner both receive it |
| `OnLateUpdate(dt)` | Step 5 | Creation order |
| `OnDestroy()` | The flush after `Destroy` or `RemoveComponent("Script")`, children first; teardown | Flush: request order; teardown: scene order |
| `OnReload()` | After a successful hot reload (§8) | Creation order |

- **Creation order** = scene order at start, then spawn order. A pass visits live, unfaulted instances of entities
  active in the hierarchy whose `OnCreate` returned before the pass began: a spawn in `OnUpdate` gets `OnFixedUpdate`
  and `OnLateUpdate` this frame and its first `OnUpdate` next frame (Arch §5).
- **Contacts** go to body owners (Arch §10.4): `other` is the partner's owner; `contact = {Point, Normal}` (world, m;
  unit normal pointing toward the receiver) is a new table per call; End events carry no contact. Receivers that are
  inactive, faulted or without a Script are skipped.
- **Inactive entities** (Arch §10.2) get `OnCreate`, `OnDestroy` and `OnReload`, never update or collision callbacks.
  **Destroyed entities** stay valid, and keep their callbacks, until the flush that destroys them.
- **Teardown** (stop, quit, scene switch, Arch §10.5) snapshots the live instances and calls `OnDestroy` in scene order;
  structural requests (creation returns nil), `Scene.Load`, physics and audio calls made meanwhile are ignored with one
  warning per kind (Runtime.md §3.6), so no instance misses its `OnDestroy`; pending test cases fail (§10); then every
  reference is destroyed and the state closed.
- **Nesting.** A callback may trigger nested callbacks (`OnCreate` from `Scene.Instantiate`) up to depth 16; an error in
  a nested call faults the nested instance, not the caller. Every callback runs inside a Scene `DeferralScope`
  (Scene.md §5.3), so destruction, component removal and activation changes wait for the runtime's flush points.

## 7. Errors and fault isolation
- Every C++→Lua call is a cached `sol::protected_function` whose handler is lua.c's `msghandler`
  (`lua/src/lua.c:135-147`: non-string error objects via `__tostring`, then `luaL_traceback`) plus the innermost Lua
  frame `{Source, Line}` from `lua_getinfo` (C API; no `debug` library). A message without a position gets
  `Assets/…:<line>: ` prepended.
- Bindings throw `ScriptBindingError` (a `std::exception`), never `luaL_error`; sol2's trampoline turns it into a Lua
  error (`sol2/include/sol/trampoline.hpp:103-127`) and the builder prefixes the binding name. A stale handle raises
  `Entity handle is no longer valid`.

| Failure | Outcome |
|---|---|
| Error in a callback (Lua, binding, budget, memory) | The instance is **faulted**: no callbacks at all, `OnDestroy` included, until a successful reload; one `ScriptError`; the game continues |
| `LUA_ERRMEM` | As above; Lua runs no handler for memory errors, so there is no traceback (Sim §3.4) |
| Load error (syntax, top level, class checks) | `Callback = "Load"`; entities using that script get no instance; other scripts run |
| Reload error | `Callback = "Reload"`; the old class stays (§8) |
| Failed check inside a test case | The case fails (§10); the instance is untouched |
| `script.eval` error | Returned to the caller (§14); nothing is logged or faulted |
| Invalid Fields | Error log with the JSON Pointer; the default is used (§5.3) |
| Panic | The runtime fails (§4.4) |

Records `ScriptError {Entity, Script, Callback, Line, Message, Traceback, Count, FirstFrame}` are keyed by (Script,
Callback, Line, Message) and live in session-level data, surviving scene switches. The first occurrence logs one
`Script` error with traceback, entity UUID and name; repeats increment `Count` and log one line at 10, 100, 1,000, …
(Arch §7). `play.step` reports them through `NewErrorCount` and `Errors` (Arch §12.1); `script.get_errors` lists them.

## 8. Hot reload
Runs between frames when the AssetManager reports a changed script during play, always through `asset.refresh`
(submitted by GUI polling with origin `GUI`, or by an agent) in any mode (Arch §9.3). OnyxPlayer never reloads; in Edit
mode a change only clears the inspection cache.
1. Load the new source into a fresh environment in the same state; run its top level (budgets apply) and class checks.
2. Failure: log a `Reload` error with diagnostics; the old class and environment stay, every instance keeps running.
3. Success, for each live instance of the script in creation order: `lua_setmetatable` to the new class; inject the
   properties whose keys the instance lacks (authored value, else default); re-cache callbacks; clear `Faulted`; call
   `OnReload` (an error faults it again). Instance fields survive; chunk-level locals and globals are rebuilt.
4. Release the old class and environment.

## 9. Lua API v1
### 9.0 Conventions
`T.F(a: Type, b?: Type = default) → R`: `.` static, `:` method; `?` after a name = optional, after a type = may be nil;
`T[]` = array table; units in brackets. Engine values are copies (Arch §11.3). Common errors, always Lua errors, apply
to every row without repetition:
- **Arg**: arity or type, `Physics.Raycast: argument 2 'direction': Vec3 expected, got nil`; `no overload of Vec3
  matches (string)`.
- **Handle**: `Entity handle is no longer valid`; `RigidBody was removed from 'Crate'`.
- **Name**: unknown component, field, member, enum value or layer, with a suggestion.
- **Value**: non-finite or out-of-range numbers, invalid UTF-8, caps (§4.3), entering engine state:
  `RigidBody.Mass must be in [0.001, 1000000], got 0`.
- **Asset**: `'Assets/Prefabs/Bulet.oxprefab' not found`; `… is a Material, expected Prefab or Model` (reference rule,
  Arch §9.1).
- **Load**: runtime API at load time (§5.1).

### 9.1 Vec2, Vec3, Vec4 (glm, float32)

| Member | Returns | Contract |
|---|---|---|
| `Vec3()`, `Vec3(s)`, `Vec3(x, y, z)`; Vec2 `(x, y)`; Vec4 `(x, y, z, w)` | VecN | `()` = zero; `(s)` fills every component |
| `x y z w` | number | Read and write on the value |
| `+ -`; `*` (VecN or number, either side); `/` (VecN or number on the right); unary `-`; `==`; `tostring` | VecN, boolean, string | Component-wise; `==` exact; `Vec3(1, 2, 3)` |
| `:Length()`, `:LengthSquared()`, `:Distance(other)`, `:Dot(other)` | number | |
| `:Normalized()` | VecN | A zero vector stays zero (never NaN) |
| `Vec3:Cross(other)` | Vec3 | Right-handed |
| `VecN.Lerp(a, b, t)` | VecN | `a + (b − a)·t`, t unclamped |
| `VecN.Zero`, `VecN.One`; `Vec3.Up Down Right Left Forward Back` | VecN | A new value per read; Forward = (0, 0, −1) (Arch §13.1) |

### 9.2 Quat (glm; fields `w x y z`) and Color (sRGB-encoded `Vec4`, D15)

| Member | Returns | Contract |
|---|---|---|
| `Quat()`, `Quat(w, x, y, z)`, `Quat.Identity`; fields `w x y z` | Quat, number | `()` = identity |
| `Quat.FromEuler(degrees: Vec3)` | Quat | The Transform convention, `glm::quat(glm::radians(v))` (Arch §10.3) |
| `Quat.AngleAxis(degrees: number, axis: Vec3)` | Quat | Axis normalized; a zero axis → Value |
| `Quat.LookRotation(forward: Vec3, up?: Vec3 = Vec3.Up)` | Quat | −Z along `forward`; zero `forward` → Value; `forward` ∥ `up` uses +X as up |
| `Quat.Slerp(a, b, t)` | Quat | Shortest arc; t clamped to [0, 1] |
| `:ToEuler()` | Vec3 [deg] | One equivalent triple (`glm::eulerAngles`), not necessarily the authored one |
| `:Inverse()`, `:Normalized()` | Quat | |
| `q * q`, `q * v`, `==`, `tostring` | Quat, Vec3, boolean, string | `a * b` applies `b` first; `q * v` rotates a Vec3 |
| `Color.FromHex(hex: string)` | Color | `#RRGGBB` or `#RRGGBBAA`, any case; else Value |
| `Color.FromSRGB(r: number, g: number, b: number, a?: number = 1)` | Color | Components in [0, 1], which catches 0–255 mistakes; else Value |
| `Color.Lerp(a: Color, b: Color, t: number)` | Color | Interpolates the encoded values; t clamped to [0, 1] |

### 9.3 Entity

| Member | Returns | Contract |
|---|---|---|
| `:IsValid()` | boolean | False once destroyed; never raises |
| `:GetID()` | string | 16 lowercase hex characters (Arch §8.2) |
| `:GetName()`, `:SetName(name: string)` | string, — | 1–256 Unicode code points of UTF-8 (the file and command rule, Arch D39) |
| `:IsActive()`, `:IsActiveInHierarchy()` | boolean | The applied state; changes land at flush points |
| `:SetActive(active: boolean)` | — | At the next flush point (Arch §5) |
| `:HasTag(tag: string)`, `:AddTag(tag)`, `:RemoveTag(tag)` | boolean, —, — | 1–64 code points; `AddTag` adds the `Tag` component if needed and ignores duplicates; `RemoveTag` ignores absent tags |
| `:GetParent()`, `:GetChildren()` | Entity?, Entity[] | Children in `Children` order |
| `:SetParent(parent: Entity?, keepWorldTransform?: boolean = true)` | — | At once; nil makes a root; a cycle → Value |
| `:HasComponent(name: string)` | boolean | Counted per component name (`<Component>@Has`, §12) |
| `:AddComponent(name: string, fields?: table)` | proxy | At once; `fields` validated like proxy writes; already present or a second collider → Value; `Script` runs `OnCreate` before returning |
| `:RemoveComponent(name: string)` | — | At the next flush; absent or `Transform` → Value |
| `:Destroy()` | — | The entity and its subtree at the next flush, children first; repeats are ignored |
| `==`, `tostring` | boolean, string | Same UUID; `Entity(Player, 3f9c0a1b2c3d4e5f)` |
| `.Transform`, `.Camera`, … one per component of Arch §10.3 | proxy? | nil when absent; `Transform` always exists; counted as `<Component>@Access`, like `@Add` and `@Remove` for the two methods above (§12) |

Two handles to one entity compare equal but are distinct userdata: use `GetID()` as a table key.

### 9.4 Component proxies
- Every `TypeInfo` field is a property under its JSON name. Reads return copies: numbers, booleans, strings, VecN,
  colors as `Color` (color3 fields read `w = 1`), enums as names, asset references as handle strings or nil, arrays and
  `bvec3` as new tables. `tostring(proxy)` → `RigidBody(Crate)`.
- Writes check type, range, enum name, asset type, finiteness and length, then the component's cross-field rules
  (`Design/Scene.md`, e.g. `NearClip < FarClip`); a failed write changes nothing; writing a color3 field ignores `w`. A
  successful write calls `ScriptHost::OnComponentWritten`.
- `Script`: reading `Fields` returns the authored values typed by the class's Properties; writing `Fields` validates and
  stores them without touching the live instance (set `self.X` for that); writing `Script` replaces the instance at the
  next flush (`OnDestroy`, a new instance from `Fields`, `OnCreate`).

| Method | Returns | Contract |
|---|---|---|
| `Transform:GetWorldPosition()` | Vec3 [m] | From the current local values of the entity and its ancestors; never stale |
| `Transform:SetWorldPosition(position: Vec3)` | — | Sets `Translation` so the world position matches |
| `Transform:GetWorldRotation()`, `:SetWorldRotation(degrees: Vec3)` | Vec3 [deg], — | Euler, Transform convention |
| `Transform:GetRotationQuat()`, `:SetRotationQuat(q: Quat)` | Quat, — | Local rotation, stored back as Euler degrees |
| `Transform:GetForward()`, `:GetRight()`, `:GetUp()` | Vec3 | World −Z, +X, +Y; unit length |
| `Transform:LookAt(target: Vec3, up?: Vec3 = Vec3.Up)` | — | Turns world −Z toward `target`; no change when `target` is the position |
| `Transform:Translate(delta: Vec3)`, `:Rotate(degrees: Vec3)` | — | World-space offset [m]; rotation about the entity's own axes, after the current one |
| `Transform:GetInterpolatedWorldPosition()` | Vec3 [m] | Presentation pose between the last two fixed steps (Sim §5.1), for camera follow in `OnLateUpdate`; never in `StateHash` |
| `RigidBody:AddForce(force: Vec3)` [N], `:AddTorque(torque: Vec3)` [N·m] | — | World space; act on the next fixed step only (call from `OnFixedUpdate` for a steady force) |
| `RigidBody:AddImpulse(impulse: Vec3)` [N·s], `:AddAngularImpulse(impulse: Vec3)` [N·m·s] | — | Immediate velocity change |
| `RigidBody:GetLinearVelocity()`, `:SetLinearVelocity(velocity: Vec3)` | Vec3 [m/s], — | |
| `RigidBody:GetAngularVelocity()`, `:SetAngularVelocity(velocity: Vec3)` | Vec3 [deg/s], — | Axis × rate; passed through unchanged, converted once by Runtime's `ScriptPhysics` adapter (S19) |
| `RigidBody:IsSleeping()`, `:WakeUp()` | boolean, — | |
| `Camera:ScreenToWorldRay(point: Vec2)` | Vec3, Vec3 | Origin and unit direction; `point` in game-viewport pixels (origin top-left, +y down); orthographic rays are parallel |
| `Camera:WorldToScreen(position: Vec3)` | Vec2? | Game-viewport pixels; nil behind the camera |
| `AudioSource:Play()`, `:Pause()`, `:Stop()` | — | Applied at step 7; `Play` restarts, or resumes after `Pause`; `Stop` rewinds |
| `AudioSource:IsPlaying()` | boolean | True from `Play` (already while queued) until `Pause`, `Stop` or the end of a non-looping clip; deterministic |
| `Script:GetInstance()` | table? | The instance (also when faulted); nil when the script failed to load |

Forces, impulses and velocity setters need a Dynamic body (Static or Kinematic → Value: `RigidBody on 'Wall' is Static;
AddForce needs a Dynamic body`). A body that the next pre-sync will create records the calls and applies them in order
right after creation. On an entity without a body or voice (inactive in the hierarchy, or lacking the components), calls
are ignored and getters return zero or false. Physics.md §9 and Runtime.md §7 state the same rules (Arch D56). Camera
methods use the host's projection, which is the renderer's, over the session viewport (Arch D50).

### 9.5 Scene, Input, Physics

| Member | Returns | Contract |
|---|---|---|
| `Scene.CreateEntity(name?: string = "Entity", parent?: Entity)` | Entity | At once; identity Transform; last among its siblings |
| `Scene.Instantiate(asset: Asset, position?: Vec3, parent?: Entity)` | Entity | A Prefab or a Model asset (Arch §10.5; a model's root is named after its file stem, `InstantiateModel`); root of the new subtree, fresh UUIDs; `position` = the root's world position (default: the prefab's own, or the origin for a model); its scripts' `OnCreate` run before the call returns |
| `Scene.FindEntityByName(name: string)` | Entity? | First in scene order, active or not |
| `Scene.FindEntitiesByName(name: string)`, `Scene.FindAllWithTag(tag: string)` | Entity[] | Scene order |
| `Scene.GetEntityByID(id: string)` | Entity? | 16 lowercase hex characters, else Value; nil when absent |
| `Scene.GetEntitiesWith(component: string, ...: string)` | Entity[] | Entities with every listed component, scene order |
| `Scene.GetPrimaryCamera()` | Entity? | The game camera as reported by the host: the first active `Camera` with `Primary` in scene order |
| `Scene.Load(scene: Asset)` | — | `ScriptHost::RequestLoadScene`: switches at step 8 of this frame (Arch §10.5); the frame's last call wins; a non-Scene asset → Value; load failures of the target file are the runtime's |
| `Scene.GetName()` | string | The scene's `Name` |
| `Input.IsKeyDown(key: Key)`, `Input.WasKeyPressed(key)`, `Input.WasKeyReleased(key)` | boolean | Edges hold for the whole frame, so every fixed step of a frame sees the same edge: read edges in `OnUpdate` |
| `Input.IsMouseButtonDown(button: MouseButton)`, `WasMouseButtonPressed(button)`, `WasMouseButtonReleased(button)` | boolean | |
| `Input.GetMousePosition()` | Vec2 [px] | Game viewport, origin top-left, +y down |
| `Input.GetMouseDelta()`, `Input.GetScrollDelta()` | Vec2 | Pixels this frame; scroll units this frame (+y away from the user) |
| `Input.GetCursorMode()`, `Input.SetCursorMode(mode: CursorMode)` | CursorMode, — | Headless: recorded, no effect |
| `Key`, `MouseButton`, `CursorMode` | read-only tables | Every enumerator of Core's `KeyCode` and `MouseButton` (`Core/KeyCodes.h`, Arch D30) and Platform's `CursorMode` (Core.md §3.4); each value is its name (`Key.Left == "Left"`) and functions also accept names |
| `Physics.Raycast(origin: Vec3, direction: Vec3, maxDistance: number, layers?: string\|string[])` | RaycastHit? | Closest hit; equal distances by owner UUID (Physics.md §5.6 breaks ties by the UUID in body user data) |
| `Physics.RaycastAll(origin, direction, maxDistance, layers?)` | RaycastHit[] | Sorted by (Distance, UUID) |
| `Physics.OverlapSphere(center: Vec3, radius: number, layers?)` | Entity[] | Overlapping body owners, by UUID |
| `Physics.GetGravity()`, `Physics.SetGravity(gravity: Vec3)` | Vec3 [m/s²], — | |

`RaycastHit = {Entity, Collider, Point [m], Normal (unit), Distance [m]}`: `Entity` = the body owner (Arch §10.4), as in
collision callbacks; `Collider` = the entity whose collider was hit (a compound's child, or `Entity` itself). Sleeping
does not end a contact; triggers never report Static bodies; a ray that starts inside a collider ignores it (Arch
§10.4). `direction` is normalized (zero → Value); `maxDistance` and `radius` are finite and > 0; `layers` are
ProjectSettings layer names (nil = all). Queries see the bodies of the last fixed step; sensors and inactive entities
are never returned.

### 9.6 Audio, Time, Random, Session, Log, Application, Debug

| Member | Returns | Contract |
|---|---|---|
| `Audio.PlayOneShot(clip: Asset, position?: Vec3, volume?: number = 1)` | — | Fire and forget; nil position = non-spatial; volume 0–4 (linear gain); the asset must be an AudioClip |
| `Audio.GetMasterVolume()`, `Audio.SetMasterVolume(volume: number)` | number, — | Linear gain 0–1; starts at `ProjectSettings.Audio.MasterVolume` and survives scene switches (Audio.md A12) |
| `Time.GetDeltaTime()` | number [s] | Scaled frame delta (the `dt` of `OnUpdate`) |
| `Time.GetUnscaledDeltaTime()` | number [s] | The frame delta before `TimeScale` (the delta audio advances by) |
| `Time.GetFixedDeltaTime()` | number [s] | The fixed step (1/60 by default, Arch §5) |
| `Time.GetTime()`, `Time.GetUnscaledTime()`, `Time.GetFrameCount()` | number [s], number [s], integer | Scaled and unscaled time since play start, and the running frame's 0-based index (Arch D51: 0 during the first frame, so after N frames the next frame reads N), carried across scene switches |
| `Time.GetTimeScale()`, `Time.SetTimeScale(scale: number)` | number, — | [0, 100]; 0 stops fixed steps; applies from the next frame; never affects audio playback (Audio.md A11) |
| `Random.Seed(seed: integer)` | — | Reseeds the session generator, for every script and `math.random` |
| `Random.Value()` | number | [0, 1), 53 random bits |
| `Random.Range(min: number, max: number)` | number | [min, max); `min > max` → Value; `min == max` returns `min` |
| `Random.Integer(min: integer, max: integer)` | integer | Uniform in [min, max] by masked rejection, as `math.random`; `min > max` → Value |
| `Session.Get(key: string, default?: any)` | any | A deep copy of the stored value, else `default` |
| `Session.Set(key: string, value: any)` | — | Plain data (below); nil removes the key |
| `Session.Has(key: string)`, `Session.Remove(key: string)` | boolean, — | `Remove` ignores absent keys |
| `Log.Trace(...)`, `Log.Info(...)`, `Log.Warn(...)`, `Log.Error(...)` | — | Arguments `tostring`ed, joined by single spaces; logger `Script`; context = calling `path:line` and the running callback's entity; `Log.Error` counts as an error (Arch §15) but faults nothing |
| `Application.Quit(exitCode?: integer = 0)` | — | Step 8, after which the frame still renders; editor: `play.step` ends with `StopReason: Quit` and play stops; OnyxPlayer: exit with `exitCode` (0–255), unless an error was logged or, with `--tests`, a test case failed or is pending, which exits 1 (Runtime.md §11.6); games should use 0 or codes ≥ 10 |
| `Application.GetViewportSize()` | Vec2 [px] | The session's logical viewport (Arch D50: `play.start {ViewportWidth, ViewportHeight}` or `--width/--height`, default `ProjectSettings.Window`; the GUI game view letterboxes it; a windowed player reports its framebuffer divided by its pixel ratio, which equals `Window` until the user resizes, Arch D89) |
| `Debug.DrawLine(from: Vec3, to: Vec3, color?: Color = white, duration?: number = 0)` | — | |
| `Debug.DrawBox(center: Vec3, halfExtents: Vec3, color?: Color, duration?: number)` | — | Axis-aligned |
| `Debug.DrawSphere(center: Vec3, radius: number, color?: Color, duration?: number)` | — | All three go to the scene's `DebugDrawList` (Core); `duration` in scaled seconds (0 = this frame only); a primitive is rendered every frame until step 1 of a later frame expires it (`Advance`, Arch D57); never in `StateHash` |

**Plain data** (`Session`, Runtime.md §5 owns the rules): nil (removes), boolean, integer, finite float, UTF-8 string,
and tables that are sequences `1..n` or have only string keys, nested ≤ 16 deep, without cycles; anything else → Value
naming the path (`Session.Set: value.Items[3] is a function`). Keys are 1–128 bytes of UTF-8, at most 1,024; the
canonical text of the whole store is ≤ 1 MiB. Values are stored as JSON in the runtime `Session` (Arch D16) through
the validated `ScriptHost` session methods and keep the integer/float distinction.

### 9.7 Test (runtime in §10) and replaced globals

| Member | Returns | Contract |
|---|---|---|
| `Test.Case(name: string, body: function)` | — | Registers a case when the session runs tests (S20; otherwise only the arguments are checked); a name pending or running in this play session raises, a finished one is ignored with one Info line (S21) |
| `Test.WaitFrames(frames?: integer = 1)` | — | Suspends the case for 1–1,000,000 frames; only in the case's own coroutine |
| `Test.Assert(condition: any, message?: string)` | — | Fails when `condition` is false or nil |
| `Test.Equal(actual: any, expected: any, message?: string)` | — | Lua `==` (metamethods apply); `expected 4, got 3` |
| `Test.Near(actual, expected, tolerance?: number = 1e-4, message?: string)` | — | number, VecN, Quat or Color; absolute, per component |
| `Test.Fail(message: string)` | — | Always raises a failing check (S21); a `pcall` around it catches the error like any other |
| `Test.GetSummary()` | TestSummary | `{Total, Passed, Failed, Pending}` for the whole play session; all zero when the session runs no tests |
| `math.random()`, `(m)`, `(m, n)`, `(0)` | number, integer | Lua 5.4.9's algorithms (`lua/src/lmathlib.c:549-606`) on the session generator: float in [0, 1) from the top 53 bits; integer in [1, m] or [m, n] by masked rejection; `(0)` = 64 random bits; `m > n` → `interval is empty`; an argument error draws nothing |
| `print(...)`, `getmetatable(value)`, `setmetatable(t, mt)` | —, table?, table | §3.1 |

## 10. Test runtime
- **On request only** (S20, Arch D90). `ScriptRuntimeSpecification::RunTests` comes from `play.start {RunTests = true}`,
  `player.run {RunTests = true}` (`--tests`) or `OnyxPlayer --tests`; the GUI toolbar's Play, the export smoke run and
  interactive players pass false. Without it `Test.Case` converts and checks its arguments (counted for coverage, a
  bad argument still raises) and registers nothing, `Test.GetSummary()` returns zeros, `TestReport` stays empty and
  the player's exit-1 rule for failed or pending cases does not apply (Runtime.md §11.6).
- `TestRunner` (internal to `ScriptRuntime`) keeps one coroutine per case (`lua_newthread`, inheriting the hook) and
  writes results into the session-level `TestReport` (§11.1).
- A case is first resumed at the next test step: frame 0's (the first frame, Arch D51) when registered at runtime start,
  the current frame's when registered during the `OnUpdate` pass, else the next frame's. Each step (Arch §5 step 2,
  after `OnUpdate`) resumes due cases in registration order; each resume is a top-level call.
- `Test.WaitFrames(n)` is bound with `sol::yielding` (tables only, `sol2/documentation/source/api/yielding.rst`); it
  records `ResumeFrame = frame + n` and yields, and raises unless it runs in the case's own coroutine (a call inside
  `coroutine.wrap` fails instead of yielding to the wrong resumer).
- **Checks and failure** (S21, Arch D91). A passing `Test.Assert`, `Test.Equal` or `Test.Near` increments the case's
  `Checks`; a failing one, and every `Test.Fail`, raises an error (message such as `expected 4, got 3`, prefixed with
  the optional message) and counts nothing. The case fails only when an error leaves its body: a failed check, a
  binding error or a budget trip that no `pcall` caught → `Failed` with message, line and traceback (`luaL_traceback`
  on the dead coroutine) plus one `Script` error line, logged only then; a `pcall` that catches the error lets the case
  continue, so `local ok, err = pcall(Test.Fail, "x"); Test.Assert(not ok)` passes. A returning body with at least one
  passing check → `Passed`; a returning body without one → `Failed` with "no checks" (Arch D78), so a case cannot pass
  by only calling bindings. The registering instance is not faulted, and cases outlive it.
- **Asserted bindings** (Arch D78): while a case's coroutine runs, every Lua coverage ID entered (§12) is marked in that
  case's set; when the case ends `Passed` with `Checks` ≥ 1 its set joins the `Asserted` map of the dump (Core's
  `CoverageDump`, Arch D101). Callbacks are dispatched outside cases and are asserted through the effects their cases
  check, so `Callback.*` IDs are exempt.
- **Names and scene switches.** Names are unique per play session. Cases pending at a scene switch or teardown fail
  (`interrupted by a scene switch at frame 812`, `did not finish before play stopped`); finished results survive
  switches. Registering a name that is pending or running raises a Lua error; re-registering a name that already
  finished is ignored with one Info line (`Test.Case: 'Spawn' already ran in this session; ignored`), so a scene
  reload that re-runs `OnCreate` (Trifall's R) never faults the test script. A check that must run after a reload
  therefore gets a new name behind a `Session` flag set by an earlier case (example below). `Pending` counts Pending
  and Running cases.
- **Feature Test runner** (Arch D92, Testing.md §5.2): one `Runner:` case per stage makes the stage's `Scene.Load` or
  `Application.Quit` call and returns in the same frame; the fixed frames 2,899 and 2,999 bound the run.

```lua
-- Assets/Tests/PhysicsTests.lua: cases run as coroutines across frames
local PhysicsTests = {}
function PhysicsTests:OnCreate()
	Test.Case("Crate falls", function()
		local crate = Scene.FindEntityByName("Crate")
		local startY = crate.Transform:GetWorldPosition().y
		Test.WaitFrames(30)
		Test.Assert(crate.Transform:GetWorldPosition().y < startY, "crate did not fall")
	end)
end
return PhysicsTests
```
```lua
-- Assets/Tests/RestartTests.lua: a check after the recorded input's R (frame 1,500) reloads the scene
local RestartTests = {}
function RestartTests:OnCreate()
	Test.Case("Top-out shows game over", function() -- After the reload this registration is ignored (S21)
		Test.WaitFrames(1490)
		Test.Assert(Scene.FindEntityByName("GameOver").UIText.Visible, "no game over")
		Session.Set("RestartTests.Reloaded", true) -- Then return: nothing is pending when frame 1,500 reloads
	end)
	if Session.Get("RestartTests.Reloaded", false) then
		Test.Case("R resets the score", function() -- A new name, registered only after the reload
			Test.Equal(Scene.FindEntityByName("Score").UIText.Text, "Score 0")
		end)
	end
end
return RestartTests
```
`play.get_state` and `PlayerReport` (Arch §15) carry the `TestReport` (§11.1) under `"Tests"` (in Edit mode
`play.get_state` returns the last session's, cleared by `play.start`), and `play.step` its counts (Arch D102), e.g.
`{"Cases":
[{"EndFrame": 30, "Line": 8, "Message": "crate did not fall", "Name": "Crate falls", "Script":
"Assets/Tests/PhysicsTests.lua", "StartFrame": 0, "Status": "Failed"}], "Failed": 1, "Passed": 0, "Pending": 0,
"Total": 1}`.

## 11. C++ interfaces
Public headers (`Onyx/Source/Onyx/Script/*.h`) never include Lua or sol2; module-private headers (`Script/Internal/`)
may: the builder and `ScriptValue` (§12); `ScriptContext` (per state, via `lua_getextraspace`: host, runtime, hook
data, load-time flag, running callback and nesting depth); `ScriptClass` {asset, path, environment, class table, cached
callbacks, `ScriptClassInfo`}; `ScriptInstance` {entity handle, class, table, creation index, `Faulted`}; `TestRunner`
(§10).

### 11.1 `ScriptHost.h` (frozen in WP 8.0, with the plain data that Runtime stores)

| Type (reflected where it reaches JSON) | Fields |
|---|---|
| `ScriptBodyAction`, `ScriptAudioAction` | {AddForce, AddImpulse, AddTorque, AddAngularImpulse, SetLinearVelocity, SetAngularVelocity, WakeUp}; {Play, Pause, Stop} |
| `ScriptRay`, `ScriptRaycastHit` | `Origin`, `Direction` (unit); `Entity` (body owner), `Collider` (the hit collider's entity), `Point` [m], `Normal` (unit), `Distance` [m] |
| `ScriptContactEvent` | One callback for one side of a pair, a field-for-field copy of Physics' `EntityContactEvent` (Arch D86): `Type` {Begin, End}, `Kind` {Collision, Trigger}, `Receiver`, `Other` (body owners or trigger entities), `Point` [m] and `Normal` (unit, from `Other` toward `Receiver`), Collision Begin only. Runtime passes them in Physics order (smaller UUID, larger UUID, Collision before Trigger, emission order; the smaller UUID's side first) and the script side never re-sorts (Runtime.md §8) |
| `ScriptTimeInfo` | `DeltaTime` (scaled frame delta) [s], `UnscaledDeltaTime` [s], `FixedDeltaTime` [s], `Time` (scaled, since play start) [s], `UnscaledTime` [s], `FrameCount`, `TimeScale` |
| `ScriptError` | `Entity` (UUID of the first raiser; 0 for Load and Reload), `Script` (path), `Callback`, `Line` (0 = unknown), `Message`, `Traceback` (empty for memory errors), `Count`, `FirstFrame` |
| `TestCaseResult`, `TestReport` | `Name`, `Script`, `Status` {Pending, Running, Passed, Failed}, `Line`, `Message`, `StartFrame`, `EndFrame` (running frames, Arch D51), `Checks` (passing `Test.Assert`, `Equal` and `Near` calls, Arch D78); `Total`, `Passed`, `Failed`, `Pending` (incl. Running), `Cases[]` (registration order) |
| `ScriptSessionData` | `Errors[]` (≤ 1,000), `DroppedErrors`, `Tests`; owned by `SceneRuntime` for the whole play session |

| Service interface (pure virtual, main thread) | Methods and contract |
|---|---|
| `ScriptPhysics` (`Design/Physics.md`; never inside `PhysicsSystem::Update`; implemented by Runtime's adapter in `O/Runtime/Internal/ScriptServices/`, WP 8.4, over `PhysicsSystem`, which works in rad/s) | `Result<std::optional<ScriptRaycastHit>> Raycast(origin, direction, maxDistance, std::span<const std::string> layers)`; `Result<void> RaycastAll(…, std::vector<ScriptRaycastHit>& hits)`; `Result<void> OverlapSphere(center, radius, layers, std::vector<Entity>& owners)`; `GetGravity()`/`SetGravity(glm::vec3)` [m/s²]; `Result<void> ApplyBodyAction(Entity, ScriptBodyAction, const glm::vec3& value)` (N, N·s, N·m, N·m·s, m/s or deg/s by action; the adapter converts deg/s to rad/s exactly once, S19; recorded for a body awaiting the next pre-sync; ignored without a body; `InvalidArgument` naming the body type for a Static or Kinematic target, raised as a Lua error); `GetLinearVelocity(Entity)` [m/s], `GetAngularVelocity(Entity)` [deg/s, converted from rad/s by the adapter], `IsSleeping(Entity)` (zero or false without a body). Hits sorted by (Distance, owner UUID), overlaps by UUID; sensors never returned; empty `layers` = every layer |
| `ScriptAudio` (`Design/Audio.md`; implemented by Runtime's session-scoped adapter in `O/Runtime/Internal/ScriptServices/`, WP 8.4, over the current `AudioSystem`, Arch D86) | `ApplySourceAction(Entity, ScriptAudioAction)` (applied at step 7; ignored without a voice); `bool IsPlaying(Entity)` (from the Onyx audio clock, Arch D36; includes a queued Play); `PlayOneShot(AssetHandle clip, std::optional<glm::vec3> position, float volume)`; `GetMasterVolume()`/`SetMasterVolume(float)` |

```cpp
namespace Onyx {

	// What Script needs from the runtime that owns it; implemented by SceneRuntime. Main thread only, called from
	// callbacks, test cases and script.eval. Script reads the scene directly and writes component fields, names and
	// tags directly (reporting field writes); every structural change goes through this interface.
	class ScriptHost
	{
	public:
		virtual ~ScriptHost() = default;

		virtual Scene& GetScene() = 0;
		virtual void OnComponentWritten(Entity entity, const TypeInfo& component) = 0; // Systems resync body/voice data

		// At once (Arch §5). The host runs ScriptRuntime::CreateInstance for each Script component it adds, so their
		// OnCreate has run when these return. Errors: caps, invalid parents, component validation.
		virtual Result<Entity> CreateEntity(std::string_view name, Entity parent) = 0;
		// asset: a Prefab (Scene::Instantiate) or a Model (Scene::InstantiateModel, root named after the file stem);
		// another asset type is InvalidArgument, raised as a Lua error.
		virtual Result<Entity> Instantiate(AssetHandle asset, const std::optional<glm::vec3>& worldPosition,
			Entity parent) = 0;
		virtual Result<void> AddComponent(Entity entity, const TypeInfo& component, const JSON& fields) = 0;
		virtual Result<void> SetParent(Entity entity, Entity parent, bool keepWorldTransform) = 0;

		// Next flush point, in request order: all four enter Scene's one FIFO (Arch §5, Scene.md §5.3).
		virtual void RequestDestroy(Entity entity) = 0;
		virtual void RequestRemoveComponent(Entity entity, const TypeInfo& component) = 0;
		virtual void RequestSetActive(Entity entity, bool active) = 0;
		virtual void RequestReplaceScript(Entity entity) = 0; // Script.Script was written (§9.4): ReplaceComponent

		// Step 8: the frame's last LoadScene wins, Quit wins over LoadScene; a LoadScene during teardown is ignored
		// with a warning. InvalidArgument (raised as a Lua error) when scene is not a Scene asset.
		virtual Result<void> RequestLoadScene(AssetHandle scene) = 0;
		virtual void RequestQuit(int32_t exitCode) = 0; // Editor: stop play; OnyxPlayer: exit with exitCode

		virtual ScriptPhysics& GetPhysics() = 0;
		virtual ScriptAudio& GetAudio() = 0;
		virtual const InputState& GetInput() const = 0; // Mouse positions in game-viewport pixels
		virtual void SetCursorMode(CursorMode mode) = 0;
		virtual ScriptTimeInfo GetTime() const = 0;
		virtual void SetTimeScale(float scale) = 0;     // [0, 100], from the next frame
		virtual Random& GetRandom() = 0;                // Session generator (Core), also behind math.random
		// The runtime Session (Arch D16), validated by Runtime (Runtime.md §5 limits); Get returns a copy or nullopt.
		virtual Result<void> SetSessionValue(std::string_view key, const JSON& value) = 0; // null removes
		virtual std::optional<JSON> GetSessionValue(std::string_view key) const = 0;
		virtual bool RemoveSessionValue(std::string_view key) = 0;
		virtual DebugDrawList& GetDebugDraw() = 0;
		virtual glm::vec2 GetViewportSize() const = 0;  // The session's logical viewport [px] (Arch D50)
		virtual Entity GetPrimaryCamera() const = 0;    // Null entity when none
		virtual ScriptRay ScreenToWorldRay(Entity camera, const glm::vec2& point) const = 0;
		virtual std::optional<glm::vec2> WorldToScreen(Entity camera, const glm::vec3& position) const = 0;
		virtual glm::vec3 GetInterpolatedWorldPosition(Entity entity) const = 0;
	};

}
```

### 11.2 `ScriptRuntime.h`, `ScriptEngine.h` (frozen in WP 9.0)
```cpp
namespace Onyx {

	struct ScriptRuntimeSpecification
	{
		ScriptLimits Limits;
		bool InstructionHook = true;              // false: windowed OnyxPlayer with PlayerInstructionHook = false
		// Test.Case registers only when true (§10, S20): play.start {RunTests}, player.run {RunTests} or --tests;
		// never interactive players or smoke runs.
		bool RunTests = false;
		ScriptSessionData* SessionData = nullptr; // Required; outlives the runtime
		std::function<uint64_t()> Clock;          // Monotonic nanoseconds; empty = steady_clock (test seam)
	};

	// The Lua state of one loaded runtime scene and its instances; made by ScriptEngine::CreateRuntime. Main thread
	// only. Never throws: Lua errors fault instances; a panic marks the runtime failed and asks the host to quit (1).
	class ScriptRuntime
	{
	public:
		~ScriptRuntime(); // Destroys every Lua reference, then the state

		void BeginFrame(bool clockTimed);    // Arms the time budget for this frame (§4.1)
		void Start();                        // Instances in scene order with fields, then OnCreate in scene order
		void CreateInstance(Entity entity);  // The host added a Script component: instance and OnCreate at once
		void DestroyInstance(Entity entity); // Flush point: OnDestroy unless faulted, then release
		void Update(float deltaTime);        // Step 2: OnUpdate in creation order, then due test cases
		void FixedUpdate(float fixedDeltaTime);
		void DispatchContacts(std::span<const ScriptContactEvent> events); // Each to its Receiver, in the given order
		void LateUpdate(float deltaTime);
		void Shutdown();                     // Teardown (§6)

		Result<void> ReloadScript(AssetHandle script);                              // Between frames (§8)
		Result<JSON> Evaluate(std::string_view code, std::optional<Entity> entity); // script.eval (§14)
		const ScriptFieldTypeResolver& GetFieldTypeResolver() const;               // §5.4
		bool HasFailed() const;
	private:
		struct Impl; // sol::state (first member), environments, classes, instances, test runner
		Scope<Impl> m_Impl;
	};

	// Script services of one open project (an EditorProject member, created at project open) or game (a
	// PlayerApplication member, created before the start scene) (Arch D55). The registry and counters are
	// process-wide; the metadata state exists only after the first inspection. Main thread only.
	class ScriptEngine
	{
	public:
		ScriptEngine(AssetManager& assets, const ScriptLimits& limits);
		~ScriptEngine();

		static const ScriptAPIRegistry& GetAPIRegistry(); // First use binds every area into a scratch state
		static ScriptCoverage& GetCoverage();

		Result<Scope<ScriptRuntime>> CreateRuntime(const ScriptRuntimeSpecification& specification, ScriptHost& host);
		ScriptInspection InspectScript(std::string_view projectPath, std::string_view source); // Metadata state (§5.1)
		const ScriptInspection& GetInspection(AssetHandle script); // Cached by content hash; cleared by asset changes
		const ScriptFieldTypeResolver& GetFieldTypeResolver() const; // Edit-mode prefab instantiation (§5.4)
	};

}
```
Plain data in `ScriptTypes.h`: `ScriptInspection {Diagnostics[{Line (1-based, 0 = file), Message, Severity: Error |
Warning}], Class?}`, `ScriptClassInfo {Script, Path, Properties (sorted by name), Callbacks (defined ones, §6 order)}`,
`ScriptPropertyInfo {Name, Type, Default (JSON, §5.2 encoding), Min?, Max?, Description, AssetType}`.

## 12. Binding layer, registry and coverage
```cpp
// Script/Internal/ScriptAPIBuilder.h: module-private (includes sol2)
namespace Onyx {

	// The only way to expose engine API to Lua (CheckLayering.py rejects sol2 binding calls elsewhere). Every binding
	// is wrapped: coverage counter, ScriptType argument conversion, binding name prefixed to errors, load-time and
	// nesting checks. Metadata is recorded once per process and asserted. Main thread, during state setup only.
	class ScriptAPIBuilder
	{
	public:
		ScriptAPIBuilder(sol::state& state, ScriptContext& context, ScriptAPIRegistry& registry,
			ScriptCoverage& coverage);

		ScriptTableBuilder Table(std::string_view name, std::string_view description);
		template<typename T>
		ScriptUsertypeBuilder<T> Usertype(std::string_view name, std::string_view description);
		template<typename TEnum>
		void ConstantTable(std::string_view name, std::string_view description); // Enumerator names from TypeInfo
		void ComponentProxies(); // One usertype per registered component, properties from TypeInfo (§9.4)
	};

	// ScriptSignature<N> = {Parameters (N x {Name, Units, Description}), Returns, Description, Errors}. Types come from
	// ScriptType<Args...> and ScriptType<R>, never from text; a type without a specialization fails to compile
	// (Sim §3.7). ScriptTableBuilder: Function(name, R (*)(ScriptContext&, Args...), signature) and YieldingFunction
	// (sol::yielding, which works in tables, not usertypes: Test.WaitFrames). ScriptUsertypeBuilder<T>:
	// Constructor(T (*)(Args...)), Method(name, R (*)(ScriptContext&, T&, Args...)), Static,
	// Operator(ScriptOperator, R (*)(const T&, const U&)), Field(name, TValue T::*) and Constant(name, value),
	// each with its signature or description.

}

// Bindings/Physics.cpp
void BindPhysics(ScriptAPIBuilder& api)
{
	api.Table("Physics", "Physics queries and world settings.")
		.Function("OverlapSphere", &OverlapSphere, {
			.Parameters = { { "center", "m", "Sphere center." }, { "radius", "m", "Radius, > 0." },
				{ "layers", "", "Layer names; nil = every layer." } },
			.Returns = "Overlapping body owners, sorted by UUID.",
			.Description = "Bodies overlapping a sphere. Sensors and inactive entities are never returned.",
			.Errors = { "radius is not finite or not > 0", "unknown layer name" } });
}
```

| C++ (`ScriptType<T>`, Sim §3.7's `ScriptTypeName<T>` plus conversion) | Lua type | Conversion |
|---|---|---|
| `bool`; `int32_t`, `int64_t`, `uint32_t`; `float`, `double` | boolean; integer; number | Strict booleans; integers accept integral floats, range-checked; finiteness checked where values enter engine state |
| `std::string` | string | UTF-8 and length checked |
| `glm::vec2/3/4`, `glm::quat`, `ScriptColor` | Vec2/3/4, Quat, Color | Usertype copies; `Color` is a `Vec4` |
| `ScriptEntity`, `ScriptAssetReference`, `ScriptLayerList` | Entity, Asset, `string\|string[]` | Checked handle; reference rule (Arch §9.1); layer names |
| `std::optional<T>`, `std::vector<T>`, `std::tuple<T...>` | `T?` (optional parameter), `T[]`, multiple returns | nil or absent; new table |
| `ScriptPlainValue`, `ScriptVariadic`, `ScriptFunction`, `ScriptTable` | any, `...any`, function, table | Plain-data rules (§9.6); `Log`; `Test.Case`; instances and result tables |

- **Registration.** `BindAll` calls the areas in a fixed order (Math, Color, Entity, Components, Transform, Scene,
  Input, Time, Random, Session, Log, Application, Debug, Physics, RigidBody, Camera, Audio, Script, Test, Sandbox);
  counter indices follow it, so every process of one build numbers bindings identically.
- **Asserted at registration** (and by a unit test through `ScriptAPIRegistry::Validate()`): PascalCase table, type,
  function, method, field and constant names, except vector components, metamethods (`__add`, …) and the Lua names
  `print getmetatable setmetatable math.random`; camelCase parameter names; non-empty descriptions; one documented name
  per parameter; no duplicate (table, name, overload).
- **Registry** (`ScriptAPIRegistry.h`, public, pure data): `ScriptTableInfo {Name, Kind: Table|Type|Component|Enum,
  Description}` and `ScriptBindingInfo {Table, Name, Kind: Function|Method|Constructor|Operator|Field|Constant,
  Parameters[{Name, Type, Optional, Units, Description}], Returns[], Description, Errors[], Readable, Writable, Yields,
  FirstCounter}`, sorted by (table, name, overload); plus callbacks, enums, property types and the §3.1 sandbox table.
- **Coverage** (`ScriptCoverage.h`; process-wide, main thread, plain counters; Arch D53): one counter per overload,
  field accessor, constant and callback, IDs `Physics.Raycast`, `Entity:SetParent`, `Vec3.__mul#2`, `Vec3.__call#3`
  (constructor), `Vec3.Up@Get`, `Quat.Identity@Get` (constants), `RigidBody.Mass@Get`/`@Set`, `Callback.OnUpdate`; plus
  four counters per registered component, `<Component>@Add`, `@Remove`, `@Has` and `@Access`, bumped inside
  `Entity:AddComponent`, `:RemoveComponent`, `:HasComponent` and the `entity.<Component>` accessor once the name has
  converted to that component (the generic binding's own counter, such as `Entity:HasComponent`, counts as well). Enum
  tables (`Key`, `MouseButton`, `CursorMode`) are data and are not counted. `GetReport()` returns `{Bindings, Callbacks,
  ComponentFields, Components}`, each `{Total, Covered, Uncovered[]}`. A counter counts on entry into the binding body
  after argument conversion, so a binding that always raises (`Test.Fail` under `pcall`, `Transform@Remove`) is covered
  and a call rejected for its argument types is not. `GetDumps()` returns three Core `CoverageDump`s (Core.md §2.7):
  `LuaBindings` (bindings, constants and callbacks), `ComponentFields` and `Components`, each listing its whole universe
  with zeros and an `Asserted` map (IDs entered inside a passing case with checks, §10; the `Asserted` field of Core's
  reflected `CoverageDump`, Arch D101); they reach the coverage gate
  in-band (`script.get_api_coverage {OnlyMissing: false}`, `PlayerReport.Coverage`) and their harness writes them
  (Testing.md §6, Arch §16.5).

## 13. Generated API description
`GenerateScriptAPIJSON`, `GenerateLuaLSStubs` and `GenerateScriptAPIMarkdown(const ScriptAPIRegistry&, engineVersion)`
(`APIExport.h`) are deterministic: same registry, same bytes. Their outputs are build outputs, never committed (D25):
`<bin>/Docs/ScriptAPI/` (a post-build step runs `OnyxEditor docs export`; 9.0 adds it as a stub to
`OnyxEditor/CMakeLists.txt`), `docs.export {OutputDirectory}`, and on project open `.onyx/Types/onyx.d.lua`
(rewritten only when its content differs) plus `.luarc.json` (only if absent), written by the project-open hook that
WP 9.4 adds with the project's `ScriptEngine` (Arch D55, D103).

| `api.json` key | Content |
|---|---|
| `FormatVersion`, `Type`, `EngineVersion` | 1, `"ScriptAPI"`, `OX_VERSION` + build ID |
| `Tables[]` | `{Name, Kind, Description, Members[]}` sorted by name; components list their `TypeInfo` fields (`Type`, `Units`, `Min`, `Max`, `Default`, `Values` for enums) and methods |
| `Members[]` | `{Name, Kind, Parameters[], Returns[], Description, Errors[], Readable, Writable, Yields}`; items `{Name, Type, Optional, Units, Description}`, `Type` a LuaLS type expression |
| `Enums[]`, `Callbacks[]`, `PropertyTypes[]` | `{Name, Values[]}`; `{Name, Parameters[], Description}` in §6 order; the §5.2 table |
| `Sandbox` | `{Base[], Replaced[], Libraries{Name: Functions[]}, Absent[]}` (§3.1), so agents know what exists |

```lua
---@meta onyx
-- Generated from the Onyx script API registry (engine 0.1.0+3f2a9c1). Do not edit.
---@alias Asset string 16-hex asset handle or project path

---Closest hit along a ray. Sensors and inactive entities are never hit.
---@param origin Vec3 Ray start (m)
---@param direction Vec3 Normalized internally; zero raises an error
---@param maxDistance number Maximum distance (m), > 0
---@param layers? string|string[] Layer names; nil = every layer
---@return RaycastHit|nil
function Physics.Raycast(origin, direction, maxDistance, layers) end
```
Stubs declare one `---@class` per type, table and component (fields as `---@field`, operators as `---@operator
add(Vec3): Vec3`, constructors as `---@overload fun(x: number, y: number, z: number): Vec3`), `---@alias Color Vec4`
(the `Color` table is `---@class ColorLibrary`), `---@enum` for `Key MouseButton CursorMode`, `RaycastHit`, `Contact`,
`TestSummary`, and `ScriptInstance` (`Entity` plus optional callback fields) for `---@class Turret : ScriptInstance`.
The stubs use a fixed annotation subset, `---@meta`, `---@class`, `---@field`, `---@param`, `---@return`,
`---@overload`, `---@operator`, `---@alias` and `---@enum`, which a unit test parses line by line (every `---@` line
matches the subset's grammar and every referenced type is declared or built in); a reviewed golden excerpt
(`T/Unit/Script/API/Data/StubExcerpt.d.lua`: `Vec3`, `Entity`, `Physics.Raycast`) must match byte for byte. LuaLS itself
is neither pinned nor required. The Markdown reference has a section per table with a signature table; `docs.get {Topic:
"ScriptingAPI"}` serves it. The project `.luarc.json` uses LuaLS's dotted keys
(`https://luals.github.io/wiki/settings/`): `{"runtime.builtin": {"debug": "disable", "io": "disable", "os": "disable",
"package": "disable"}, "runtime.version": "Lua 5.4", "workspace.library": [".onyx/Types"]}`.

## 14. Script commands and editor exposure

| Command | Access, mode | Params → result | Semantics |
|---|---|---|---|
| `script.create` | Write, Any; not undoable (file system) | `{Path, Template?: "Behaviour"\|"Test"}` → `{Path, Handle}` | `Path` under `Assets/`, `.lua`, stem a Lua identifier (the class name); writes the template and its `.meta` atomically, then ends with `Refresh` (Automation.md §8); same content = no-op, different = `Conflict` |
| `script.check` | Read, Any | `{Path?, Code?}` (exactly one) → `{Diagnostics: [{Line, Message, Severity}]}` | Metadata state: compile, run the top level with budgets, class checks (§5.1); script problems are diagnostics, never command errors |
| `script.eval` | Execute, Play; not undoable | `{Code, Entity?}` → `{Value}` | Chunk `=eval`, text only, at the frame boundary, in a fresh sandbox environment or, with `Entity`, in that instance's script environment plus `self`; per-call budgets; at most one return value; Lua→JSON below; errors → 1005 `ScriptError` with message and traceback, nothing logged or faulted; Simulate mode → `WrongMode` |
| `script.get_properties` | Read, Any | `{Path}` → `{Script, Path, Properties[], Callbacks[], Diagnostics[]}` | From the inspection cache; `Path` takes a handle or a path |
| `script.get_errors` | Read, Any | `{}` → `{Errors[], Dropped}` | Play: this session's records; Edit: the last session's (cleared by `play.start`) |
| `script.get_api` | Read, Any | `{Table?}` → without `Table` the index `Tables[] {Name, Summary, MemberCount}`, else that table's record; the whole `api.json` only through `docs.export` (the result budget, Automation.md A26) | Static registry; no project needed |
| `script.get_api_coverage` | Read, Any | `{OnlyMissing = true}` → `{Bindings, Callbacks, ComponentFields, Components}` (each `{Total, Covered, Uncovered[]}`), plus `Dumps` (the `LuaBindings`, `ComponentFields` and `Components` `CoverageDump`s with whole universes) when `OnlyMissing` is false | This process's counters since start; the Feature Test harness records the dumps (Testing.md §6) |

**Lua→JSON (`script.eval`).** nil → null; booleans, integers, strings (invalid UTF-8 bytes → U+FFFD) as themselves;
floats → numbers (NaN, ±Inf → `"nan"`, `"inf"`, `"-inf"`); VecN and Color → arrays; Quat → `[w, x, y, z]`; Entity →
its 16-hex UUID; component proxy → its component JSON as in scene files; sequences → arrays, string-keyed tables →
objects, other tables → objects with `tostring` keys, `{}` → `[]`; functions, coroutines, other userdata →
`"<function>"`, `"<thread>"`, `"<userdata>"`; cycles → `"<cycle>"`; depth over 32 → `"<depth limit>"`; output over
1 MiB → error 1005. `Session` uses the strict plain-data subset (§9.6) and raises instead.
**Elsewhere.** `project.validate` and export inspect every script and refuse on any Error diagnostic (Arch §15);
`project.write_file` and `asset.refresh` return `InspectScript` diagnostics for the scripts they touch (Arch D64), and
`asset.refresh` triggers hot reload in play; `play.get_state` reports `Tests`. The
inspector (Phase 11) draws Script properties from `GetInspection` (units, Min/Max sliders, sRGB pickers, entity and
asset pickers filtered by `AssetType`, unknown fields flagged with a remove action) and edits them through
`scene.set_components`; the console links errors to `file:line` and has a `script.eval` line in Play; the content
browser's "New Script" runs `script.create`.

## 15. Threading, determinism, performance
- **Threading.** Every Lua state, the registry and the counters belong to the main thread (Arch §6). Automation I/O
  threads never touch Lua; Jolt contact callbacks only buffer (Sim D6), so contacts reach scripts on the main thread;
  `IsPlaying` comes from the Onyx audio clock, never from miniaudio's end flags (Arch D36); the `Script` logger is
  spdlog (thread-safe).
- **Determinism** (Arch §14). Creation-order dispatch, sorted contacts, scene-ordered queries and sorted physics
  results; the constant string seed makes `pairs()` reproducible over string, number and boolean keys, and the
  constant sort pivot (§2, Arch D63) makes `table.sort` call the comparator identically in every run. Unspecified, so
  never to be stored or used for decisions: `pairs()` over table, userdata or function keys, `tostring` of tables and
  functions, `%p`, weak-table contents (GC timing). `math.random` and `Random` draw from the session generator; no clock
  reaches scripts. The instruction budget is deterministic and the time budget is off on fixed-delta frames; a tripped
  budget is an error, so a passing run never depends on one. Hot reload (any editor mode, on change notifications from
  GUI polling or `asset.refresh`) and `script.eval` are interactive, outside the contract (Arch §11.4).
- **Performance.** Dispatch through cached protected functions allocates nothing (Sim §3.1: 10,000 `OnUpdate` calls, 0
  C++ and 0 Lua allocations); counters and budget resets are plain stores. Each Vec temporary is ≈84 B of userdata (Sim
  §3.1) and `contact` tables allocate per event: accepted for v1, and the docs teach hoisting values out of hot loops.
  Any hook makes Lua trap every instruction (≈2× on tight loops, Sim §3.4). Targets (label `perf`, Release, dev box):
  10,000 empty `OnUpdate` calls ≤ 3 ms per frame; hook overhead and GC step time recorded.

## 16. Platform notes

| Platform | Notes |
|---|---|
| All | Lua as C++ (`-x c++`, `/TP`); 64-bit `lua_Integer`, double `lua_Number`; chunk names are `/`-separated project paths; Lua never opens files (VFS bytes, BOM stripped; CRLF counts as one line); number parsing and printing follow `LC_NUMERIC`, which Onyx never changes (Arch §8.1); `libm` differences make cross-platform results differ (Arch §1 non-goal) |
| Windows (MSVC 17.8+) | `/bigobj` (Arch §3.3; sol2 usertypes hit C1128, `sol2/documentation/source/errors.rst:24`); the Lua forwarding headers declare themselves system headers with MSVC's `#pragma system_header` (§2, Arch D99), which the `windows` and `windows-min` CI builds of `OnyxVendorSmoke` prove from the Phase 2 gate; every Onyx executable links an 8 MiB main-thread stack (`/STACK:8388608`, Arch §3.1), matching Linux, because Lua allows 200 nested C calls (`LUAI_MAXCCALLS`) and callbacks nest 16 deep: a CI test drives both limits; `_CRT_SECURE_NO_WARNINGS` for Lua |
| macOS (Apple Clang 16+, Xcode 16.0+; the `macos` CI job verifies the floor, Arch D104, U7) | `LUA_USE_POSIX`; the Lua-as-C++ and sol2 probes run in CI (Sim §6) |
| Linux | `LUA_USE_POSIX`; probes verified with GCC 16, Clang 23 and ASan/UBSan (Sim §3.1) |

## 17. Invariants
1. Every `sol::reference` dies before its `sol::state`: the state is `Impl`'s first member (destroyed last) and
   `Shutdown` clears instances, classes, environments, proxies and coroutines first; `load_result` and
   `protected_function_result` are converted at once, in LIFO order (Sim §3.5).
2. Lua runs only inside protected calls entered through `ScriptRuntime` or `ScriptEngine`; only top-level entries reset
   budgets.
3. Bindings never hold a component pointer, EnTT view or iterator across a Lua call, a Lua allocation or a host call
   that can run callbacks: they compute C++ values first and push last.
4. Script-visible userdata are trivially destructible values (VecN, Quat, entity and component handles): garbage
   collection has no engine side effects, and script tables never get finalizers.
5. Engine globals, usertypes and metatables are immutable from Lua (§3.2).
6. Every number entering engine state is finite and in range; every string is valid UTF-8 within its cap.
7. Callback order depends only on scene order, spawn order and the sorted contact list.
8. The clock is never read on fixed-delta frames; one Lua state is touched by one thread.
9. Nothing generated from the registry is committed.

## 18. Work packages and files

| WP | Files (`O/` = `Onyx/Source/Onyx/`) | Content |
|---|---|---|
| 3.0 | `O/Script/ScriptLimits.h`; the stub `O/Script/ScriptLimits*.cpp` and the test skeleton `T/Unit/Script/ScriptLimits*`, which transfer to 3.4 | §4.1, needed by `ProjectSettings.h` (Roadmap 3.0; its `DescribeType` is WP 3.4's until 9.1 takes `ScriptLimits*.cpp` and its tests) |
| 3.4 | `O/Script/ScriptLimits*.cpp`, `T/Unit/Script/ScriptLimits*` (from 3.0; both transfer to 9.1) | `ScriptLimits`'s `DescribeType`, the `Scripting` section of `Project.oxproj` (§4.1) |
| 8.0 | `O/Script/ScriptHost.h`, `O/Runtime/Systems/ScriptSystem.h` | §11.1 with the plain data Runtime stores, implemented by `SceneRuntime` without scripts until Phase 9; a `ScriptSystem` that does nothing without a `ScriptEngine` |
| 9.0 | `O/Script/*.h` except `ScriptHost.h` and `ScriptLimits.h`, `O/Script/Internal/{ScriptAPIBuilder,ScriptValue,ScriptContext,ScriptSol}*` (the shared builder surface it implements; never the other private headers, Arch D28), `O/Script/Bindings/BindAll.cpp`, `O/Script/{ScriptAPIRegistry,ScriptAPIBuilder,ScriptValue,ScriptCoverage}*.cpp`, `T/Support/ScriptTestHost*`, skill `onyx-add-script-api`; amendments: `EditorProject::GetScripts()`, the `PlayerApplication` member, `RegisterScriptCommands`, the `ScriptingAPI` topic registration, the docs-export post-build stub | Frozen interfaces; a working builder and conversions with the four coverage kinds (9.2 and 9.3 bind against them in parallel); a fake `ScriptHost` with a bare test state; the skill (builder use, metadata, unit test, Feature Test case, coverage) |
| 9.1 | `O/Script/{ScriptEngine,ScriptRuntime,Sandbox,ScriptLimits,ScriptClass,HotReload,ScriptErrors}*.cpp` (`ScriptLimits*` by transfer from 3.4), `O/Script/Internal/{ScriptClass,ScriptInstance,Sandbox}*`, `O/Runtime/Systems/ScriptSystem*.cpp` (the real implementation replaces 8.0's stub), `Vendor/Integration/OnyxLuaUser.h`, `T/Unit/Script/Vm/**`, `T/Unit/Script/ScriptLimits*` (transfer from 3.4), `T/Data/Script/**` | §2–§8; `Sandbox.cpp` registers `print getmetatable setmetatable math.random`; the Lifecycle trace test carries `OX_TEST_PENDING("9.3")` and moves to 9.3 |
| 9.2 | `O/Script/Bindings/{Math,Color,Entity,Components,Transform,Scene,Input,Time,Random,Session,Log,Application,Debug}*.cpp`, `T/Unit/Script/BindingsA/**` | §9.1–§9.6 except Physics and Audio |
| 9.3 | `O/Script/Bindings/{Physics,RigidBody,Camera,Audio,Script,Test}*.cpp`, `O/Script/TestRunner*.cpp`, `O/Script/Internal/TestRunner*`, `T/Unit/Script/BindingsB/**` | §9.4 methods, Physics and Audio (§9.5, §9.6), §9.7, §10, contact dispatch; enables 9.1's Lifecycle trace |
| 9.4 | `O/Script/APIExport*.cpp`, `OE/Commands/ScriptCommands.cpp`, `OE/Commands/{Project,Asset}Commands.cpp` (transfer: `InspectScript` diagnostics, Arch D64), `OE/Project/**`, `OE/Core/EditorContext*.cpp`, `OE/PlayMode/**/*.cpp` (all by transfer), `OE/Docs/ScriptingAPI*`, `OT/Export/ProjectValidator*.cpp` (transfer: V8 and the script parts of V4–V6), `T/Unit/Script/API/**`, `T/Editor/Commands/Script/**`, `T/Editor/ScriptHosting/**` | Editor hosting (S18, Arch D103): the `ScriptEngine` at project open, passed through `PlaySession`'s `RuntimeServices`, `ValidationContext` and `SceneReadContext`; `.onyx/Types` and `.luarc.json` at project open. §12–§14, the stub-grammar test and golden excerpt |
| 9.5 | `OP/**`, `O/Runtime/{Application,GameBootstrap}*.cpp` (by transfer), `T/FeatureTest/**`, `T/System/Feature/**`, `T/Golden/Images/System/Feature/**`, `Scripts/CheckCoverage.py` | Player hosting (S18): the `ScriptEngine` per game, passed through `RuntimeServices`; `--tests` reaches `ScriptRuntimeSpecification::RunTests` (S20). One script per area (`Assets/Tests/<Area>Tests.lua`; every component field written and read and every component added, removed, tested and accessed by hand, the gate catching omissions), the runner with its `Runner:` cases (Arch D92), the error-path session (`Log.Error` inside a passing case, the hot-reload step) |

## 19. Risks

| Risk | Mitigation or resolution |
|---|---|
| Pathological string patterns: C pattern matching cannot be preempted (worst case O(nᵏ)) | Documented; the Phase 12 Lua-loader fuzzer includes pattern corpora; if a practical hang appears, port `lstrlib`'s matcher with a step budget (decided at the Phase 12 gate) |
| Count-hook cost | Measured in Phase 9 on the Feature Test; `PlayerInstructionHook` rule (§4.2) |
| Loops over expensive bindings on fixed-delta frames are bounded only by the instruction budget and the §4.3 caps (seconds) | Decided (WP 1.5): no watchdog clock read in deterministic runs (Arch §11.1); the Phase 9 perf test records the worst case in `docs/Performance.md` |
| sol2 and Lua-as-C++ untested on MSVC and Apple Clang here | `/bigobj`; `OnyxVendorSmoke` compiles sol2 and Lua in the `windows`, `windows-min` and `macos` CI jobs from the Phase 2 gate, and the ported Sim §6 probes and the Script `unit` tests join when their WPs merge (Phase 9 for the bindings; Arch D108); a failure is fixed at its gate or recorded in a `KI-N-<n>` file that the user accepts as `NotVerified` |
| Value semantics surprise (`t.Translation.x = 5` does nothing) | Stubs, docs, templates and the `onyx-make-game` skill teach read-modify-write |
| Runtime, Physics and Audio must implement this `ScriptHost` exactly | Frozen in WP 8.0 from §11.1; reconciled with Runtime.md, Physics.md and Audio.md by the WP 1.5 review (Arch §4) |

## 20. Tests
Files mirror sources (`TEST_SUITE("Script")`, cases `"<Type>: <behaviour>"`, Arch §16.1). Every binding has a success
case and one case per documented error. No GPU or golden tests are needed beyond the Feature Test's final screenshot.

| File (`T/…`) | Named cases |
|---|---|
| `Unit/Script/ScriptLimitsTests.cpp` (3.4; WP 9.1 receives it with `ScriptLimits*.cpp`, §18) | "ScriptLimits: the TypeInfo describes every field with its range and default" (§4.1; also listed in Scene.md §15) |
| `Unit/Script/Vm/SandboxTests.cpp` | "Sandbox: removed globals and library functions are nil"; "Sandbox: binary chunks are rejected" (bytecode dumped by a separate plain state); "Sandbox: string metatable is unreachable"; "Sandbox: engine tables reject assignment, rawset and setmetatable"; "Sandbox: usertypes reject new members"; "Sandbox: library copies and globals are per script"; "Sandbox: setmetatable and class tables reject __gc"; "Sandbox: print logs at Info"; "Sandbox: escape corpus is inert" (`T/Data/Script/Escapes/*.lua`; a canary file outside the project stays untouched) |
| `Unit/Script/Vm/LimitsTests.cpp` | "Limits: runaway loop stops and the state stays usable"; "Limits: pcall-swallowing loop stops"; "Limits: xpcall handler loop stops"; "Limits: endless coroutine and coroutine.wrap stop"; "Limits: coroutine bomb hits the memory limit"; "Limits: memory bomb stops and memory returns to baseline"; "Limits: coroutines recover their hook count after a trip"; "Limits: time budget trips only on clock-timed frames" (injected clock); "Limits: nesting stops at 16"; "Limits: binding caps"; "Limits: a panic fails the runtime and requests quit 1"; "Limits: PlayerInstructionHook affects only windowed player runs" |
| `Unit/Script/Vm/IsolationTests.cpp` | "Isolation: a faulted instance stops while others keep running"; "Isolation: identical errors merge into one record logged at 1, 10, 100"; "Isolation: stale entity and removed component raise errors"; "Isolation: errors name binding, argument and line"; "Isolation: a memory error faults only the calling instance"; "Isolation: a load error disables only that script" |
| `Unit/Script/Vm/LifecycleTests.cpp` | "Lifecycle: trace matches Arch section 5" (golden `T/Data/Script/Lifecycle.trace`: start, spawn in OnUpdate, Destroy in OnFixedUpdate, contacts, SetActive, test step, teardown); "Lifecycle: fields and Entity exist before OnCreate"; "Lifecycle: spawned instance joins passes that start after its OnCreate"; "Lifecycle: inactive entities get only OnCreate, OnDestroy, OnReload"; "Lifecycle: teardown snapshot in scene order"; "Lifecycle: Script.Script write replaces the instance at the flush"; "Lifecycle: destruction with live coroutines is ASan-clean" |
| `Unit/Script/Vm/PropertiesTests.cpp` | "Properties: short form inference"; "Properties: table form errors with suggestions"; "Properties: Fields round trip for every type"; "Properties: mismatch logs a JSON Pointer and uses the default"; "Properties: unknown fields are kept with a warning"; "Properties: metadata and runtime states agree"; "Properties: resolver remaps Entity fields of a prefab"; "Properties: runtime API at load time raises the load-time error" |
| `Unit/Script/Vm/HotReloadTests.cpp` | "HotReload: success swaps class, keeps fields, calls OnReload"; "HotReload: failure keeps the old class"; "HotReload: faulted instances are re-armed"; "HotReload: new properties are injected" |
| `Unit/Script/Vm/DeterminismTests.cpp` | "Determinism: pairs order is identical in two child processes" (string, number and boolean keys; the test spawns itself twice); "Determinism: table.sort of a 1,000-element adversarial array with ties gives the same order and comparator call count in two child processes" (D63); "Determinism: math.random and Random follow the session RNG" (C++ reference sequence for `random()`, `(6)`, `(-3, 3)`, `(0)` and `Random.*` after `Random.Seed`); "Determinism: a script-heavy scene hashes equal twice and across processes"; "Determinism: callback dispatch allocates nothing" |
| `Unit/Script/BindingsA/*`, `BindingsB/*` | Per area, e.g. "Components: every TypeInfo field round-trips through Lua" (component law, Arch §16.5); "Components: enum names, ranges and cross-field rules"; "Transform: world setters under a rotated, scaled parent"; "Scene: Instantiate runs OnCreate before returning"; "Scene: Instantiate accepts a Prefab or a Model and rejects other types"; "Input: a Tap is pressed on exactly one frame"; "Session: plain-data round trip and rejection paths"; "Physics: hit fields, ordering, layers and sensors"; "RigidBody: a force on a Static or Kinematic body raises a Lua error naming the body type, calls on an inactive entity are ignored, and angular velocity is deg/s"; "RigidBody: impulse on a pending body applies at creation"; "Application: GetViewportSize returns the session viewport"; "Camera: ScreenToWorldRay inverts WorldToScreen"; "AudioSource: IsPlaying reflects a queued Play"; "Test: WaitFrames, case failures and GetSummary"; "Test: a case without a passing check fails with no checks, and Checks counts passing checks"; "Test: a failing check caught by pcall does not fail the case" (S21); "Test: re-registering a finished case's name is ignored with one Info line and a pending name raises" (S21); "Test: without RunTests, Test.Case registers nothing, is still counted, and GetSummary returns zeros" (S20); "Coverage: IDs entered inside a passing case with checks are asserted, while a failing or check-less case asserts nothing" |
| `Unit/Script/API/*` | "APIRegistry: Validate reports no violations"; "APIExport: api.json is canonical and byte-identical twice"; "APIExport: onyx.d.lua parses with the embedded Lua and declares every registry entry"; "APIExport: every ---@ line parses against the emitted annotation subset and names declared types"; "APIExport: the golden stub excerpt matches"; "APIExport: Markdown has a section per table"; "Coverage: every counter kind counts and dumps, constants as @Get and components as @Add/@Remove/@Has/@Access" |
| `Editor/Commands/Project/*`, `Editor/Commands/Asset/*` (9.4) | "ProjectCommands: write_file returns InspectScript diagnostics for a .lua once the project has a ScriptEngine"; "AssetCommands: refresh returns diagnostics of changed scripts" |
| `Editor/ScriptHosting/*` (9.4), `System/Feature/*` (9.5) | "ScriptHosting: the editor's RuntimeServices and ValidationContext carry the project's ScriptEngine" (9.4); "ScriptHosting: edit-mode prefab instantiation remaps Entity script fields" (9.4); "FeatureTest: the player creates its engine before the start scene" (9.5) |
| `Editor/Commands/Script/*` | Per command: success, validation with JSON Pointer, errors (`WrongMode`, `Conflict`, 1005); "script.check: syntax error gives Line and Message, and OnUpdat warns with a suggestion"; "script.eval: Lua->JSON rules, one return value, Entity environment"; "script.get_errors: survives a scene switch, cleared by play.start" |
| `System/Feature/*` (label `feature`) | "FeatureTest: editor play.step run passes"; "FeatureTest: OnyxPlayer --project run passes"; "FeatureTest: StateHash equal at every checkpoint"; "FeatureTest: error-path session covers Log.Error and OnReload" (editor only, Testing.md §5.3); "FeatureTest: the three Lua coverage kinds are 100 %" (`AssertedBindings` reported; gated from WP 10.4, with "FeatureTest: --gpu none run passes" over the three-process set, Arch D92) |
| `Perf/Script/*` (label `perf`, WP 9.1) | "ScriptPerf: count-hook overhead on the Feature Test" (the orchestrator records it in `docs/Performance.md` at the Phase 9 gate; decides §4.2); "ScriptPerf: 10,000 empty OnUpdate calls"; "ScriptPerf: GC step time" |

| Roadmap Phase 9 acceptance | Proven by |
|---|---|
| Sandbox suite: absent libraries and functions, binary chunks, read-only string metatable and engine tables | `SandboxTests` |
| Limits: runaway loop, pcall loop, endless coroutine, memory bomb; the state stays usable | `LimitsTests` |
| A faulted instance is isolated | `IsolationTests` |
| Hot reload keeps fields; a failed reload keeps the old class | `HotReloadTests` |
| `pairs()` order across two processes; `math.random` follows the session RNG | `DeterminismTests` |
| Feature Test through editor and player with 0 errors; Lua and component-field coverage 100 %; equal `StateHash` | `System/Feature` + `CheckCoverage.py` (union of the Feature Test processes) |
| `onyx.d.lua` parses and declares every binding; its annotations follow the emitted grammar; `script.check` and `project.write_file` report `{Line, Message}` | `API` tests, `script.check` and `ProjectCommands` tests |
| The script engine is wired into every host | `ScriptHosting` tests (editor, 9.4) and `FeatureTest: the player creates its engine before the start scene` (9.5) |
| Count-hook overhead measured, fixing the player default | `ScriptPerf` |
