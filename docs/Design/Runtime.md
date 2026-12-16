# Onyx Runtime and OnyxPlayer Design

Status: Phase 1 design, 2026-12-01. Refines `docs/Architecture.md` (authoritative, cited as Arch §x) and
`docs/Roadmap.md` and never contradicts them; a needed change is reported for a `docs/Decisions.md` entry (Arch §17.6).
Research is cited as Sim, Auto, Assets and RHI. Sibling designs: Physics.md (`PhysicsWorld`), Audio.md (`AudioWorld`),
Scripting.md (`ScriptHost`, Lua tables), Scene.md (serializer, deferred queue), Renderer.md (`RenderScene`),
Automation.md (`play.*`, `player.run`), Export.md (pak, layouts).

## 1. Scope

| Part (`Onyx/Source/Onyx/Runtime/`, `OnyxPlayer/`) | Responsibility | Phase (WP) |
|---|---|---|
| `Application` | Process main loop (Arch §5), subsystem lifetime and order, windowed and headless modes | 5 (5.0, 5.1) |
| `SceneRuntime`, `FixedStepper`, `Session`, `StateHash`, `InputScript` | One play session: frame order, flush points, time, switching, quit, RNGs, hash, injected input | 8 (8.0, 8.1) |
| `Systems/{PhysicsSystem,AudioSystem,ScriptSystem}` | Entity ↔ body and entity ↔ voice bridges (D10); script instances and dispatch | 8 (8.2, 8.3), 9 (9.1) |
| `RenderSceneBuilder` (runtime entry) | Interpolated presentation poses into the `RenderScene` | 6 (6.0), 8 (8.4) |
| `GameBootstrap`, `UserSettings`, `PlayerReport` | Data discovery, VFS mounts, runtime settings, command line, verification report | 6 (6.5), 5 (`PlayerReport`: 5.0 header, 5.6 implementation), 8 (8.4), 10 (10.0, 10.2) |
| `OnyxPlayer` (`PlayerApplication`) | The shipped runtime executable: interactive and verification modes | 5 (5.6), 6, 8, 10 |

**Non-goals (v1):** a layer stack; several live scenes, additive or asynchronous loading; save games (`Session` is
in-memory); a frame limiter with VSync off; any automation endpoint or socket in the player; editing in the player;
determinism across environments (Arch §14, D94).

## 2. Application

| # | Decision | Rationale |
|---|---|---|
| A1 | No `LayerStack`; `OnyxEditor` and `OnyxPlayer` override `OnPreInit`, `OnInit`, `OnFrameBoundary`, `OnUpdate`, `OnRender`, `OnEvent`, `OnShutdown` | Two clients, one indirection fewer (Arch §5) |
| A2 | No global `Application::Get()`; subsystems receive their dependencies explicitly | Every module stays testable without an `Application` (Q3) |
| A3 | Subsystems are members declared in construction order; `Shutdown()` releases them in exact reverse | A lazily created device (headless editor) still dies in the fixed order |
| A4 | `Run()` returns the exit code; a startup failure is a `Result`, never an exception or abort | Q2; exit codes are the CLI contract |

**Construction order.** Steps 3, 5, 6 and 8 follow `DeviceCreation` (`AtStartup`; `OnDemand` = the first
`EnsureGraphicsDevice()`; `Never`); step 4 is windowed only.

| # | Subsystem | Notes |
|---|---|---|
| 1 | Logging: stderr, log ring, error counter | Core; the file sink is added in `OnPreInit` once its path is known |
| 2 | Platform services: paths, VFS, CSPRNG, monotonic clock | Then `OnPreInit()`: the player mounts its data and sets window, device and audio options (§11) |
| 3 | Vulkan loader | RHI D3; loaded before GLFW and unloaded after `glfwTerminate` (RHI §3.4) |
| 4 | Window: `glfwInitVulkanLoader` → `glfwInit` → window | GLFW is never initialised headless (RHI §3.4) |
| 5 | `GraphicsDevice` (+ surface and swapchain when windowed) | RHI.md |
| 6 | `ShaderLibrary` | Build-time SPIR-V (D8) |
| 7 | `AssetManager` | CPU only (Arch §9.3) |
| 8 | `Renderer`: the device-wide GPU asset cache, IBL cache, fonts and pipelines | Renderer.md §3; clients create one `SceneRenderer` per output (Arch §13.5) |
| 9 | `AudioEngine`: device backend, or offline (no device, no threads) | Audio.md; offline when `AudioDevice` is false (headless) |
| 10 | Jolt runtime: allocator, factory, types, temp allocator, job system | Sim §1.2; Physics.md |

**Shutdown** (RHI §3.4 order): `OnShutdown()` (the client drops every runtime, panel and GPU handle it holds) → 10 → 9 →
`WaitIdle` → 8 → 7 → 6 → `RunGarbageCollection` → 5 (NVRHI device, then semaphores, swapchain, `VkDevice`, surface,
messenger, instance) → 4 (`glfwTerminate`) → 3 (unload) → 2 → 1 (flush).

**Loop** (exactly Arch §5):
```
int Application::Run()
	steps 1-2; OnPreInit(); steps 3-10; OnInit()   // any failure: log, ShowErrorDialog when interactive, return 3
	ResetFrameClock()
	while m_Running:
		frameDelta = FixedFrameDelta ? *FixedFrameDelta : min(clock.Tick(), 0.25 s)
		if windowed: window.PollEvents()    // input events → m_Input, then DispatchEvent() → OnEvent()
		OnFrameBoundary()                   // editor: GUI command queue, then automation.Pump(4 ms) or WaitForWork()
		OnUpdate(frameDelta)                // player: SceneRuntime::Update; editor: upkeep or play
		OnRender()                          // device BeginFrame … EndFrame (RHI.md §4.1); minimised: skipped, then
		                                    // window.WaitEvents(100 ms)
		m_Input.EndFrame(); profiler.EndFrame(); ++m_FrameCount
	OnShutdown(); Shutdown(); return m_ExitCode
```
`Application.h` is frozen complete by WP 5.0, with forward declarations of `AssetManager`, `Renderer`, `AudioEngine`
and `PhysicsEngine`; `Application*.cpp` passes from WP 5.1 (steps 1–6) to WP 6.5 (asset manager, renderer) to WP 8.4
(audio engine, Jolt runtime) to WP 9.5, each a Roadmap transfer. `Application` holds no `ScriptEngine` (Arch D55): the
player's `PlayerApplication` and the editor's `EditorProject` own one each and pass it through `RuntimeServices`.
- `DispatchEvent` records key, button, cursor and scroll events into `m_Input`, handles `FramebufferResizeEvent`
  (swapchain `RequestResize`), then calls `OnEvent`; a `WindowCloseEvent` left unhandled calls `Close(0)`.
- The clock is read only when `FixedFrameDelta` is unset. `ResetFrameClock()` runs after startup and after any frame
  that loaded a scene, so loading time is never simulated.

```cpp
namespace Onyx {

	enum class ApplicationMode { Windowed = 0, Headless };
	enum class DeviceCreation { AtStartup = 0, OnDemand, Never };

	struct ApplicationSpecification
	{
		std::string Name = "Onyx";                       // Window title; the log file is <ExeStem>.log (Arch §7, D38)
		ApplicationMode Mode = ApplicationMode::Windowed;
		DeviceCreation Device = DeviceCreation::AtStartup;
		GraphicsDeviceSpecification Graphics;            // Adapter and validation (RHI.md)
		WindowSpecification Window;                      // Logical size, fullscreen, platform (Core.md §3.4)
		bool VSync = true;                               // Swapchain::Create(device, VSync): FIFO, else MAILBOX/IMMEDIATE
		std::optional<float> FixedFrameDelta;            // Deterministic runs: FixedTimestep; the clock is never read
		bool AudioDevice = true;                         // false: offline AudioEngine
		std::optional<uint32_t> PhysicsWorkerCount;      // Unset: cores − 1 (Sim §1.2)
		LogLevel ConsoleLogLevel = LogLevel::Info;       // stderr and file only; the ring and error counter see all
	};

	// Base of OnyxEditor and OnyxPlayer: owns the process-wide subsystems (Runtime.md §2 order, members declared in
	// that order) and runs the Arch §5 loop. One per process; main thread only.
	class Application
	{
	public:
		explicit Application(const ApplicationSpecification& specification); // Cheap; Run() initializes
		virtual ~Application();                                               // Asserts that Run() has returned

		int Run();                            // Returns the exit code; 3 on a startup failure
		void Close(int exitCode = 0);         // Ends the loop after the current frame; the first call's code wins
		void ResetFrameClock();               // The next delta excludes a long load
		Result<void> EnsureGraphicsDevice();  // OnDemand: creates device, shader library, renderer; GPUError on failure

		Window* GetWindow() const;            // Null when headless
		GraphicsDevice* GetGraphicsDevice() const; // Null until created; so is GetRenderer()
		Renderer* GetRenderer() const;             // Device-wide; SceneRenderers are per output (Renderer.md §3)
		AssetManager& GetAssetManager() const;
		AudioEngine& GetAudioEngine() const;
		PhysicsEngine& GetPhysicsEngine() const;   // Process-wide Jolt runtime (name per Physics.md)
		InputState& GetInput() { return m_Input; } // OS input of the window
	protected:
		// Between steps 2 and 3; may adjust the specification. An error exits 3 before any window or device exists.
		virtual Result<void> OnPreInit(ApplicationSpecification& specification);
		virtual Result<void> OnInit();        // After step 10; an error exits 3
		virtual void OnFrameBoundary();       // After events, before OnUpdate
		virtual void OnUpdate(Timestep timestep);
		virtual void OnRender();
		virtual void OnEvent(Event& event);   // After input recording and the Application's own handling
		virtual void OnShutdown();            // Before subsystems are released
	private:
		ApplicationSpecification m_Specification;
		InputState m_Input;
		// m_Running, m_ExitCode, m_FrameCount, then Scope<> members for steps 3-10 in construction order (A3)
	};

}
```

## 3. SceneRuntime

`SceneRuntime` is one play session (D5): `Create(json, specification, services)` is both the editor's Edit → Play call
(in-memory JSON of the edit scene) and the player's start-scene call. It implements `ScriptHost` (§7).

### 3.1 State and creation

| Scope | Contents |
|---|---|
| Session (survives switches; members of `SceneRuntime`) | Specification, `Session`, session `Random`, UUID generator, `FixedStepper`, frame index, fixed-step count, elapsed times, `TimeScale`, `InputPlayback`, quit request, stats |
| Scene (rebuilt by a switch; private `LoadedScene`) | `Scene`, `PhysicsSystem` (world, bodies, contact pairs, poses), `AudioSystem` (world, voices), `ScriptSystem` (Lua state, instances), the scene's deferred queue, `DebugDrawList` |

Creation (start and switch target alike):
1. Strict-read the Scene document (Scene.md serializer, migrations) and run the Arch §10.3 load checks (unknown layer,
   Dynamic body with six locked axes). Scene takes explicit UUIDs (Scene.md S2), so every runtime creation draws from
   the session generator: `ScriptHost` creations and play-mode commands use `GetUUIDGenerator()`. Register the observer
   (§3.4).
2. `UpdateWorldTransforms()` and active state.
3. `PhysicsSystem`: bodies for every body owner active in hierarchy, in scene order (`AddBodiesPrepare/Finalize`,
   Sim §1.2), then trigger sensors.
4. `AudioSystem`: a stopped voice per `AudioSource` active in hierarchy (clips load in scene order); `PlayOnStart`
   voices are queued for step 7 of the first frame.
5. Play mode: `ScriptSystem` creates the Lua state with `ScriptLimits`, one instance per `Script` in scene order
   (inactive entities included, Arch §10.2), calls `OnCreate` in that order, then `Flush()`.

A data error in 1–3 returns the `Error` (with a JSON Pointer) and nothing remains; a script error in 5 faults that
instance (§3.5). After `Create` the frame index is 0 and `ComputeStateHash()` is the frame-0 hash.

### 3.2 Frame order, call by call

**Frame numbering** (Arch D51). Frame `F` is the `Update` that starts when `GetFrameIndex() == F` (0-based);
`Time.GetFrameCount()` returns `F` during it; it ends by setting the index to `F + 1`. Results, checkpoints and
reports count completed frames, so "after N frames" (`--screenshot N`, `ScreenshotFrames [N]`) is the state and image
at the end of frame N − 1.

| Step (Arch §5) | Calls, in order |
|---|---|
| 1 Input | `DebugDrawList::Advance(previous frame's scaledDelta)` (0 at frame 0): primitives whose remaining duration is ≤ 0 are removed, so a duration-0 draw lives one rendered frame and a 1 s draw lives 60 frames at 1/60 s (Arch D57); `scaledDelta = frameDelta × TimeScale` (fixed for the whole frame); `Log::SetFrame(F)` (Arch D51); `InputPlayback::Apply(F, input)`: the events due at F, through `InputState::ApplyInjected` (§9) |
| 2 OnUpdate | `ScriptSystem::DispatchUpdate(scaledDelta)`; `Flush()` |
| 3 Transforms | `Scene::UpdateWorldTransforms()` (depth-first, scene order) |
| 4 Fixed loop | `n = stepper.Advance(scaledDelta)`; per step: `DispatchFixedUpdate(h)` → `Flush()` → `PhysicsSystem::Step(h)` (one call: pre-sync, `PhysicsWorld::Step`, i.e. Jolt `PhysicsSystem::Update` and the only place Jolt workers run, post-sync and event collection, Physics.md §6.2; each sub-step is traced through `RuntimeTrace`) → `ScriptSystem::DispatchContacts(events)` (each `EntityContactEvent` copied field for field into a `ScriptContactEvent`, order kept, §8) → `Flush()` → `++fixedStepCount`. `h` = `FixedTimestep` |
| 5 OnLateUpdate | `DispatchLateUpdate(scaledDelta)`; `Flush()` |
| 6 Transforms | `UpdateWorldTransforms()`; `alpha = stepper.GetAlpha()`; `PhysicsSystem::CollectPresentationPoses(alpha, poses)` (§10), never written to the ECS |
| 7 Audio | `AudioSystem::Update(poses, frameDelta)` (§8.2, Audio.md §7): listener, emitters, fields, queued commands, the audio clock (unscaled delta), end flags, offline pump |
| 8 Switch | A pending quit is published; else a pending switch runs (§3.6); then `++frameIndex` and `Log::SetFrame(F + 1)`, so entries logged between frames carry the next frame to run (Arch D51) |

`Update` asserts it is not re-entered (from a callback) and is not called after a published quit.

### 3.3 Flush points

`SceneRuntime` holds a Scene `DeferralScope` around every step that iterates entities or runs scripts, and the script
system holds one around every callback (Scene.md §5.3), so `Destroy`, `RemoveComponent` and `SetActive` only queue
there. `Flush()` drains the scene's deferred queue (Scene.md) in request order until it is empty. Requests issued during
the flush (from `OnDestroy`) are appended and handled in the same flush; past 65,536 requests in one flush the rest
stays queued for the next flush point and an error is logged (a script ping-pong never hangs the frame, Q2).

| Request | Effect, in order |
|---|---|
| `Destroy(e)` | Ignored when `e` is invalid or already destroyed. Subtree `S` = `e` and its descendants. (a) `OnDestroy` for every live instance in `S`, post-order (children first, siblings in order). (b) `End` events for every open pair with one side in `S` and the other outside, sorted by (UUID a, UUID b), delivered to the outside partner while `S` is still valid; pairs inside `S` are dropped. (c) Bodies owned in `S` removed and destroyed; bodies losing a collider from `S` are marked for a shape rebuild at the next pre-sync; voices in `S` stopped and released; instances released. (d) Entities destroyed, children first |
| `RemoveComponent(e, T)` | `Script`: `OnDestroy`, release. `RigidBody`: `End` events for its open pairs to both sides (`e` stays alive), body removed, its colliders re-resolve at the next pre-sync. A collider: its body is marked for a rebuild (a trigger's sensor body is removed after `End` events). `AudioSource`: voice stopped and released. Then the component is removed |
| `SetActive(e, v)` | No-op when unchanged or `e` is pending destruction. Scene recomputes `InactiveInHierarchy` for the subtree. Deactivated entities: `End` events to active partners (the inactive side gets no callback), bodies removed, voices stopped. Activated entities: bodies at the next pre-sync, `PlayOnStart` voices start at step 7, update callbacks resume with the next pass; `OnCreate` is not repeated |
| `ReplaceComponent(e, Script)` | From a `Script.Script` write (`ScriptHost::RequestReplaceScript`), queued in Scene's same FIFO (Scene.md §5.3), so it orders with the other three. Ignored when `e` is gone or its `Script` is pending removal. The old instance gets `OnDestroy` (unless faulted) and is released; the component keeps its written data; a new instance is created from `Fields` and gets `OnCreate` before the flush continues |

- **Invariants.** No callback reaches an instance after its `OnDestroy`. Until the flush, a component pending removal
  stays readable and writable; `AddComponent` of a type already present (even pending removal) fails. Core components
  (`Transform`, `ID`, `Name`, `Relationship`) cannot be removed.
- **Outside `Update`** (automation at a frame boundary) hosts call `Flush()` after their edits, so the next command
  observes the result.

### 3.4 Spawning and structural changes

- `CreateEntity`, `AddComponent`, `Instantiate`, `InstantiateModel` and `SetParent` take effect at once (Arch §5).
  Whatever the caller (Lua, a play-mode command, engine code), Scene notifies the runtime's observer at the end of each
  mutating call, once the created subtree is complete (Scene.md §5.3); a call made from inside an observer callback
  notifies before that callback returns, so notifications follow call order. A direct `Scene` call therefore cannot
  bypass the systems.
- **Scripts.** Each new `Script` gets an instance appended to the creation-order vector and receives `OnCreate` before
  the spawning call returns (for a subtree: in scene order, after the whole subtree exists). Callback nesting
  (spawning from `OnCreate`) is capped at 16 (Arch §5, Scripting.md §4.3); deeper, the spawning call raises a Lua error.
- **Passes.** A dispatch pass iterates the vector length captured at its start, so an instance joins every pass that
  begins after its `OnCreate` returns: its first `OnUpdate` is in the next frame (Arch §5), while one spawned in
  `OnUpdate` already gets this frame's `OnFixedUpdate` and `OnLateUpdate`. The vector is compacted, order kept, at the
  end of each flush.
- **Bodies.** New body owners and dirty subtrees join a pending list in notification order; pre-sync creates them in
  that creation order. Calls on a pending body are buffered: velocities become creation state, forces, impulses and
  torques apply right after `AddBody` in the same pre-sync, reads return the buffered values, and queries do not see the
  body. `spawned.RigidBody:SetLinearVelocity(v)` right after `Scene.Instantiate` therefore works. Voices are created
  at once, stopped; `PlayOnStart` starts at step 7.

### 3.5 Script dispatch (`ScriptSystem`)

- One instance vector in creation order: scene order at start, then spawn order (Arch §5 step 2). Passes skip faulted
  and released instances and entities inactive in hierarchy.
- Every call is a protected call (Scripting.md) under the log context `{Entity, EntityName, Script, Callback}`. An error
  faults the instance: it gets no further callback, `OnDestroy` included, and the game keeps running (Arch §11.4).
- `DispatchContacts` delivers each `ScriptContactEvent` to its `Receiver`'s instance in the order Physics produced
  (Physics.md §6.2 step 7: smaller UUID, larger UUID, Collision before Trigger, emission order; the smaller UUID's side
  first). `OnReload` (hot reload in any editor host, triggered by `asset.refresh`) runs at a frame boundary, outside
  `Update`.
- **Simulate mode** creates no `ScriptSystem` and no Lua state: script steps are no-ops, contact pairs are tracked but
  not dispatched, and switches come only from `play.load_scene`. Physics, audio, flushes and the hash are unchanged.

### 3.6 Time, scene switch, quit

- **Time.** `TimeScale` (finite, in [0, 100], default 1; Scripting.md §9.6) is read once at step 1: `OnUpdate` and
  `OnLateUpdate` get `scaledDelta`, the stepper advances by it, and `OnFixedUpdate` always gets `h`. A change takes
  effect next frame. Audio advances with the unscaled delta (sounds keep playing at scale 0). `Time` = Σ `scaledDelta`
  and `UnscaledTime` = Σ `frameDelta` are doubles. Dropped steps (§4) warn once per session and are counted in
  `GetStats()`.
- **Requests.** `Result<void> RequestLoadScene(AssetHandle scene)` (the `ScriptHost` method, Scripting.md §11.1) checks
  now that the handle names a Scene asset, else returns `InvalidArgument`, which the binding raises as a Lua error;
  the last request before step 8 wins; during teardown it is ignored with a warning. `RequestQuit(code)` takes 0–255;
  the first request wins and a quit beats a pending switch.
- **Switch at step 8.** (1) Strict-read the target's *saved* file (never the editor's unsaved edit scene) and run the
  §3.1 load checks; on failure log an error naming the file and pointer, drop the request and keep the scene. (2)
  Teardown: `OnDestroy` once for every live, unfaulted instance in scene order; structural requests (create,
  instantiate, add or remove component, destroy, set active, set parent; a creation returns an invalid entity), switch
  requests, physics and audio calls made during teardown are ignored with one warning per kind, so no instance is
  created that would miss its `OnDestroy`; no collision events. Then `ScriptSystem` (Lua state), `AudioSystem`,
  `PhysicsSystem` and the `Scene` are released, the reverse of creation. (3) A quit requested during teardown ends the
  runtime here. (4) Create the target (§3.1) with the carried state; `GetSceneGeneration()` increments. A failure at (4)
  can only be resource exhaustion: it logs a critical error and publishes quit code 1.
- **Carried over:** `Session`, both RNG states, frame index, fixed-step count, stepper accumulator, elapsed times,
  `TimeScale`, the master volume (Audio.md A12), pending injected input, the prefab library. **Not carried:** entities,
  bodies, voices, the Lua state, contact pairs, deferred requests, debug draws.
- **Quit.** A published quit leaves the scene intact so the host can render, screenshot and hash the last frame;
  teardown (`OnDestroy` in scene order) runs in the destructor. OnyxPlayer exits with the code (§11.6) after that
  frame; the editor's `play.step` ends with `StopReason: Quit` after the frame's screenshots and the session stops
  (Automation.md §8).

### 3.7 Interface

```cpp
namespace Onyx {

	enum class RuntimeMode { Play = 0, Simulate }; // Simulate: physics and audio, no scripts (Arch §10.5)

	struct SceneRuntimeSpecification
	{
		RuntimeMode Mode = RuntimeMode::Play;
		uint64_t Seed = 0;                  // Session Random, math.random, runtime UUIDs (§5)
		float FixedTimestep = 1.0f / 60.0f; // s; ProjectSettings Simulation.FixedTimestep
		uint32_t MaxFixedStepsPerFrame = 8; // ProjectSettings Simulation.MaxFixedStepsPerFrame
		glm::uvec2 ViewportSize = { 1280, 720 }; // Logical game viewport (Arch D50): GetViewportSize, rays, UI layout
		bool Interpolation = true;          // Presentation only (§10)
		PhysicsSettings Physics;            // Gravity, layers, layer matrix (Physics.md)
		ScriptLimits Limits;                // Arch §11.1
		bool RunTests = false;              // Test.Case registers only when true (Arch D90): play.start {RunTests},
		                                    // player.run {RunTests} or --tests; passed to ScriptRuntimeSpecification
		RuntimeTrace* Trace = nullptr;      // Optional step and callback trace (tests, onyx-debug); not owned
	};

	// Process-wide services owned by the host Application; they outlive every SceneRuntime.
	struct RuntimeServices
	{
		AssetManager& Assets;
		PhysicsEngine& Physics;          // Jolt runtime and job system (Physics.md)
		AudioEngine& Audio;              // Device or offline (Audio.md)
		ScriptEngine* Scripts = nullptr; // Required in Play mode from Phase 9 on; owned by PlayerApplication or
		                                 // EditorProject (Arch D55)
	};

	// One play session: the playing scene with its physics, audio and script worlds, plus the session state that
	// survives scene switches (Runtime.md §3.1). Shared by editor play (D5) and OnyxPlayer. Main thread only; never
	// re-entered from a callback (asserted). Implements ScriptHost (Scripting.md; services in Runtime.md §7).
	class SceneRuntime final : public ScriptHost
	{
	public:
		// Runtime.md §3.1. Data errors return the Error with a JSON Pointer; script errors fault instances instead.
		static Result<Scope<SceneRuntime>> Create(const JSON& scene, const SceneRuntimeSpecification& specification,
			const RuntimeServices& services);
		~SceneRuntime() override; // Teardown as in §3.6, step 2

		// One frame, Arch §5 steps 1-8. frameDelta: unscaled seconds, finite, >= 0. Applies due injected events to
		// input; the caller calls input.EndFrame() afterwards. Never throws.
		void Update(float frameDelta, InputState& input);
		void Flush(); // Applies deferred requests now; hosts call it after editing the scene outside Update

		// Frame-stamped injection (Arch D31) into the session's InputPlayback, the one pending-input queue (Arch D86):
		// the event applies at attachFrame + event.Frame, which must be >= GetFrameIndex(); frames count completed frames.
		Result<void> InjectInput(const InputEvent& event, uint64_t attachFrame);
		// Event frames relative to GetFrameIndex(). Conflict naming the last pending frame while an earlier script still
		// has pending events (Arch D52).
		Result<void> AttachInputScript(const InputScript& script);
		std::optional<uint64_t> GetLastPendingInputFrame() const; // Absolute; nullopt when nothing is pending
		// Windowed player: framebuffer / pixel ratio in logical pixels (Arch D89); deterministic hosts never call it.
		void SetViewportSize(glm::uvec2 size);
		UUIDGenerator& GetUUIDGenerator();    // Session generator for every runtime creation (hosts and commands)
		PrefabLibrary& GetPrefabs();          // Session-scoped prefab cache (Scene.md §7)

		Scene& GetScene();                    // Replaced by a switch: never cache across Update calls
		uint64_t GetFrameIndex() const;       // Completed frames since play start (carried over)
		uint64_t GetFixedStepCount() const;
		uint64_t GetSceneGeneration() const;  // Incremented by each completed switch
		std::optional<int32_t> GetQuitRequest() const;
		uint64_t ComputeStateHash() const;    // §6; computed on demand
		std::span<const PresentationPose> GetPresentationPoses() const; // §10; valid until the next Update
		const RuntimeStats& GetStats() const; // Bodies, voices, instances, faulted instances, dropped steps
		const Session& GetSession() const;
	private:
		struct LoadedScene;                   // Scene-scoped state (§3.1)
		Scope<LoadedScene> m_Scene;
	};

}
```
`RuntimeTrace` records `{Frame, FixedStep, Point, Entity, Callback}` for every step boundary, flush request and script
callback; it is how tests prove the frame order without timing assumptions.

## 4. FixedStepper (Sim §5.1)

`Advance(d)`: assert `d` finite and ≥ 0; `accumulator += min(d, 0.25)`; `total = floor(accumulator / h)`; `run =
min(total, MaxFixedStepsPerFrame)`; `accumulator -= total × h`; `dropped += total − run`; return `run`. The backlog
beyond the cap is dropped, the fraction is kept for interpolation. The accumulator is a `double` and `h = double(float
FixedTimestep)`, so `d == h` returns exactly 1 every call and the accumulator stays exactly 0 (`x / x == 1` in IEEE).
The interface is Sim §5.1's class plus `uint64_t GetDroppedStepCount() const`; the constructor asserts `0 <
fixedTimestep ≤ MaxFrameDelta (0.25 s)` and `maxFixedStepsPerFrame ≥ 1`. It is session-scoped state (carried over).

## 5. Session store and RNGs

| Session rule | Value |
|---|---|
| Keys | 1–128 bytes of valid UTF-8; at most 1,024 keys; sorted (canonical), so iteration and hashing are deterministic |
| Values | JSON booleans, int64 integers, finite doubles, valid UTF-8 strings, arrays, objects; depth ≤ 16; `null` is never stored (`Set(key, null)` removes `key`) |
| Size | Canonical text of the whole store ≤ 1 MiB; a violating `Set` fails with `InvalidArgument` and changes nothing |
| Lifetime | Empty at play start; survives switches; discarded on stop and exit (no persistence in v1) |
| Lua (binding in Scripting.md) | `nil` removes; boolean; integer; float (NaN and infinity rejected); string (invalid UTF-8 rejected); a table with keys exactly 1..n → array; only string keys → object; `{}` → object; functions, userdata (`Entity`, `Vec3`), threads, cycles and mixed keys → Lua error naming the key path. `Get` returns a fresh copy (Arch §11.3) |

`Session.h` (main thread only): `Result<void> Set(std::string_view key, const JSON& value)` stores a copy (null removes;
any violation returns `InvalidArgument` with a JSON Pointer and changes nothing), `const JSON* Get(key) const` (null
when absent), `bool Remove(key)`, `Clear()`, `const JSON& GetData() const` and `const std::string& GetCanonicalText()
const` (cached `JSONWriter` text, hashed by §6); constants `MaxKeys`, `MaxKeyBytes`, `MaxDepth`, `MaxTotalBytes`.

| Generator (Core `Random`: xoshiro256**, Onyx-written distributions) | Seeding | Consumers |
|---|---|---|
| Session `Random` | `Random(seed)` (Core's SplitMix64 expansion) | Lua `Random.*` and `math.random` (one stream, call order) |
| Runtime UUID generator | `Random(seed ^ RuntimeUUIDSalt)`, `RuntimeUUIDSalt = 0xD1B54A32D192ED03` | `CreateEntity`, `Instantiate`, `InstantiateModel` during play; draws again while the value is below `0x10000` or already used in the scene |

- **Seed source.** `play.start {Seed}` (Automation.md); OnyxPlayer `--seed`, else 0 when headless, else an OS CSPRNG
  value logged at Info (`Seed 8211…; rerun with --seed 8211…`) so interactive games vary between launches.
- **State.** `Random::GetState()`/`SetState()` expose the four words. Switches keep both generators (no reseeding);
  `StateHash` appends both states.

## 6. StateHash (Arch §14)

FNV-1a 64 (Core) over the concatenation below; integers little-endian, floats as raw IEEE-754 bits
(`std::bit_cast<uint32_t>`); printed as 16 lowercase hex digits (`{:016x}`).

| # | Bytes | Content |
|---|---|---|
| 1 | `"OXSH"`, u32 `StateHashVersion` = 1 | Any change to this table bumps the version |
| 2 | u64 length, bytes | Canonical runtime-scene JSON: `JSONWriter` text of the Scene document, entities in scene order, runtime-only components excluded (Arch §10.2) |
| 3 | u32 count, 33 bytes per body | Solid bodies by owner entity in scene order: u64 owner UUID, 3 × u32 linear-velocity bits, 3 × u32 angular-velocity bits, u8 sleeping (1 = asleep); sensor bodies are excluded, because their state follows from transforms row 2 already covers (Physics.md §7); bodies pending creation are absent |
| 4 | 4 × u64, 4 × u64 | Session `Random` state, then UUID generator state |
| 5 | u64 length, bytes | `Session::GetCanonicalText()` |
| 6 | u64, u64 | Frame index, fixed-step count |

Not hashed: Lua instance state, audio state, input, presentation poses, debug draws, logs. `StateHash.h`:
`constexpr uint32_t StateHashVersion = 1`; `uint64_t ComputeStateHash(const StateHashInput& input)` (pure,
thread-safe; used by `SceneRuntime` and by fixture tests) and `std::string FormatStateHash(uint64_t hash)`.
`StateHashInput` carries rows 2–6: `SceneJSON`, `Bodies` (`std::span<const BodyStateRecord>`, `BodyStateRecord {UUID
Owner; glm::vec3 LinearVelocity, AngularVelocity; bool IsSleeping;}` in row-3 order, filled by
`PhysicsSystem::CollectBodyStates`), `RandomState`, `UUIDGeneratorState`, `SessionJSON`, `FrameIndex`,
`FixedStepCount`.

## 7. ScriptHost services (interface in Scripting.md)

All services are main-thread only and valid during `Update` or a host `Flush()`.

| Service | Behaviour in `SceneRuntime` |
|---|---|
| Scene switch, quit | `RequestLoadScene`, `RequestQuit` (§3.6) behind `Scene.Load` and `Application.Quit` |
| Physics by entity | The `ScriptPhysics` adapter (`O/Runtime/Internal/ScriptServices/`, WP 8.4) forwards forces, impulses, torques, velocities, wake/sleep and queries to `PhysicsSystem` (§8.1), which works in SI units and rad/s; the adapter converts angular velocities between deg/s and rad/s exactly once, and bindings pass deg/s through unchanged (Arch D56). Rules, identical in Physics.md §9 and Scripting.md §9.4: a force, impulse, torque or velocity setter on a Static or Kinematic body returns `InvalidArgument` naming the body type, which the binding raises as a Lua error; on an entity without a body (inactive in the hierarchy, or no `RigidBody` or collider) calls are ignored and getters return zero or false; on a body awaiting the next pre-sync calls are queued in call order and velocity getters return the queued values |
| Audio | The `ScriptAudio` adapter (`O/Runtime/Internal/ScriptServices/`, WP 8.4; Arch D86) forwards to the current scene's `AudioSystem`, which implements no script interface: Play, Stop, Pause, Resume and one-shots queued for step 7 in call order; `IsPlaying` returns the logical state from the Onyx audio clock (Arch D36: true from `Play`, including a queued one, until `Stop` or the clip end in audio time). The adapter is session-scoped, so `ScriptHost::GetAudio()` stays valid across switches, and during teardown it ignores calls with one warning, like `ScriptPhysics` (§3.6) |
| Input | Read-only view of this frame's `InputState`; cursor-mode requests are applied by the host after `Update` (player: the window; editor: when the game view has focus; headless: recorded only) |
| Time | Exactly `ScriptTimeInfo` (Scripting.md §11.1): `DeltaTime` (scaled), `UnscaledDeltaTime`, `FixedDeltaTime`, `Time`, `UnscaledTime`, `FrameCount` (the running frame, 0-based, Arch D51), `TimeScale` (get/set in [0, 100]; a change applies from the next frame and never scales audio) |
| Viewport | `GetViewportSize` returns the session's logical viewport (`SceneRuntimeSpecification::ViewportSize`, Arch D50); camera rays and `WorldToScreen` use it |
| Session, RNG | `Session` through the validated `ScriptHost` session methods (§5 limits; Scripting.md §11.1) and the session `Random` (§5) |
| Debug draw | Lines and shapes into the scene's `DebugDrawList` with a duration in scaled seconds; rendered with each frame while alive and expired by `Advance` at step 1 (Arch D57), also in Dist |
| Log context | `{Entity, EntityName, Script, Callback}` around each callback, so `Log.*` lines and errors carry it into the ring (Arch §7) |

## 8. Systems bridges (D10)

Scene-scoped members of `SceneRuntime`, called only by it, main thread only. `changes` is the observer's ordered list
(§3.4) as `SceneChange` records (`Runtime/Systems/SceneChange.h`, WP 8.0: `{Kind (Created, ComponentAdded,
ParentChanged, Activated), Entity, Component}`), the same span for every system; removal hooks run inside §3.3 (b)–(c).

The bridge interfaces are owned by their designs and frozen by WP 8.0; this table names what `SceneRuntime` calls.

| Header (owner) | Methods called by `SceneRuntime` |
|---|---|
| `Systems/PhysicsSystem.h` (Physics.md §6.4) | `OnRuntimeStart()` (start bodies in scene order, before any `OnCreate`), observer forwarding through `OnSceneChanged(changes)` (created, component added, reparented, activated; the deactivation and removal paths are `EndContacts` → dispatch → `RemoveBodies`), `Step(h)` (refresh, structure, create, update, step, post-sync, events: Physics.md §6.2), `EndContacts` → dispatch → `RemoveBodies` at flushes, `CollectBodyStates(out)`, `CollectPresentationPoses(alpha, out)` at step 6, body services by entity (§7) |
| `Systems/AudioSystem.h` (Audio.md §4.2, §7) | `OnRuntimeStart()`, `OnSourceAdded`, `OnSourceWritten`, `OnSourceRemoved`, `Update(poses, unscaledDelta)` at step 7, `SetPaused`, source services (§7), `GetState()` for `audio.get_state` |
| `Systems/ScriptSystem.h` (Scripting.md §11; frozen by WP 8.0 as a stub that does nothing without a `ScriptEngine`, implemented by WP 9.1) | `OnSceneChanged(changes)` (new `Script` → instance + `OnCreate`), `DispatchUpdate(dt)` (then due test cases), `DispatchFixedUpdate(h)`, `DispatchLateUpdate(dt)`, `DispatchDestroy(postOrder)`, `DispatchContacts(std::span<const ScriptContactEvent>)` (the one dispatch name, forwarding to `ScriptRuntime::DispatchContacts`), `Compact()` |
| `Internal/ScriptServices/` (WP 8.4; not a frozen header) | `ScriptPhysics` over `PhysicsSystem` (the one deg/s ↔ rad/s conversion, Arch D56) and `ScriptAudio` over the current `AudioSystem` (Arch D86), both session-scoped with the teardown guard of §3.6; `SceneRuntime::GetPhysics()`/`GetAudio()` return them |

**Contact events** (Arch D86): `PhysicsSystem::Step` and `EndContacts` return `EntityContactEvent`s already expanded to
both sides and sorted (Physics.md §6.2 step 7). `SceneRuntime` copies each into a `ScriptContactEvent` (ScriptHost.h:
the same `Type`, `Kind`, `Receiver`, `Other`, `Point`, `Normal`) without reordering and passes the span to
`ScriptSystem::DispatchContacts`; Simulate mode, which has no `ScriptSystem`, drops them. There is no second sort and no
per-pair form.

### 8.1 PhysicsSystem (implements Arch §10.4 and Physics.md's bridge section)

| Duty | Rule |
|---|---|
| Entity map | Side table entity → solid and sensor body handles, owner UUID, last-applied transform, previous and current world pose, pending state; stored in scene or creation order, never iterated unordered |
| Body owners | Arch §10.4, re-resolved for dirty subtrees (new entities, added or removed components, `SetParent`, activation) at pre-sync |
| Pre-sync | Arch §5 order (Physics.md §6.2 is authoritative): refresh world transforms edited since the last refresh → re-derive owners of reported entities → create new bodies in creation order and apply their pending calls → per existing body in creation order: changed `RigidBody` fields (a `BodyType` change before any move), shape rebuild (`SetShape`), pose (kinematic `MoveKinematic(world pose, h)`; moved statics without activation; teleports of dynamics whose world pose differs from the one cached at the last post-sync, previous = current = new pose) |
| Post-sync | Awake dynamic bodies in scene order (parents first): local = inverse(parent world) × body world, local scale kept, Euler from Scene's helper; last-applied value cached; previous = current, current = new; world transforms of the subtree refreshed |
| Contacts | Listener buffer (Physics.md) mapped to owner entities; Begin on a 0 → 1 pair count, End on 1 → 0; per receiver, sorted by (smaller UUID, larger UUID, Collision before Trigger, emission order), the smaller UUID's side first; `{Point, Normal}` on Collision Begin, the normal pointing toward the receiver (Arch §11.2) |
| Queries | Against the state after the last step or pre-sync; sensors and pending bodies excluded; multi-hit results sorted by distance, then owner UUID, and the closest hit breaks equal distances by owner UUID as well (Physics.md §5.6) (Arch §14) |
| Presentation | `CollectPresentationPoses(alpha, out)`: dynamic body owners in scene order, lerp/slerp(previous, current, alpha); kinematic and static owners use their `Transform` |

### 8.2 AudioSystem (Audio.md owns `AudioWorld`, voices and the offline pump)

| Duty | Rule |
|---|---|
| Mapping | One voice per `AudioSource` on an entity active in hierarchy, created stopped (start, spawn, activation); clips load through `AssetManager` |
| `PlayOnStart` | Starts at step 7 of the frame in which the source becomes active in a running scene: start, spawn or re-activation |
| Fields | Every step 7: `Clip` (a change stops and rebinds), `Volume`, `Pitch`, `Loop`, `Spatial`, `MinDistance`, `MaxDistance`, `Rolloff` |
| Listener | The first `AudioListener` active in hierarchy in scene order; else the primary camera (first active `Camera` with `Primary`); else the previous pose (origin, facing −Z, at start); poses are presentation poses |
| Velocities | (position − previous frame's position) / unscaled delta, 0 when the delta is 0; listener and spatial emitters (Doppler) |
| Commands | Queued Play/Stop/Pause/Resume and one-shots applied in call order |
| Stop | On destroy, deactivation, component removal and teardown; no fades in v1 |
| Clock | `AudioWorld` advances by the unscaled delta; script-visible state (`IsPlaying`, clip end) comes from this simulated audio clock, never the device, so device and offline runs agree; offline mode renders the matching PCM frames |

## 9. Input routing and InputScript

- **OS input.** Player: GLFW → `Application::GetInput()` → `SceneRuntime::Update`. Editor: a separate game
  `InputState` that receives OS events only while the game viewport has focus (Automation.md). Focus loss releases held
  keys and buttons (Core.md §3.4).
- **Injection.** `InputPlayback` (session-scoped, `O/Runtime/Internal/SceneRuntime/`, WP 8.1) is the one pending-input
  queue (Arch D86): it expands each `Tap` into a Press at F and a Release at F + `HoldFrames`, and at step 1 applies the
  events due at the running frame through Core's immediate `InputState::ApplyInjected`, the same state GLFW feeds, so it
  works without OS focus and headless. `InputState` itself keeps no queue. Per frame: Tap-generated releases first, then
  events in file or injection order. Sources: `AttachInputScript` (OnyxPlayer `--input` at frame 0; `play.step
  {InputFile}` at the call's first frame) and `InjectInput` (`play.step {Input}`, `input.inject`). **Attach rule** (Arch
  D52): pending events of every source live in one queue ordered by (absolute frame, submission order); attaching an
  input script while an earlier script still has pending events returns `Conflict` naming the last pending frame, so a
  script is attached once per session; `Input[]` and `input.inject` events always merge.
- **Tap.** `Tap` at frame `F` with `HoldFrames = h` applies Press at `F` and Release at `F + h`: `WasKeyPressed` is
  true only at `F`, `IsKeyDown` during `F … F + h − 1`, `WasKeyReleased` at `F + h`.

Events are Core.md's `InputEvent` (Arch D31), the one injected-input type of `.oxinput`, `play.step` and
`input.inject`:

| `InputEvent` key | Rule |
|---|---|
| `Frame` | uint64, relative to the attach frame; non-decreasing in file order |
| `Device`, `Key`, `Button` | `Keyboard` (then `Key`, a `KeyCode` enumerator name, is not `Unknown`) or `Mouse` (`Key` stays `Unknown`; `Button`, a `MouseButton` name, applies to button actions, default `Left`). The rules are on values, never on key presence, because the canonical writer emits every field (Core.md §3.4) |
| `Action`, `HoldFrames` | `Press`, `Release`, `Tap`; `Move` and `Scroll` for the mouse only; `HoldFrames` differs from its default 1 only with `Tap` (1–1,000,000) |
| `Position`, `Scroll` | Mouse only (null otherwise). `Position` `[x, y]` in game-viewport pixels, origin top-left, +y down (the `Input.GetMousePosition` space): non-null for `Move`, optional with a button action and applied before it. `Scroll` `[dx, dy]` in wheel notches: non-null exactly for `Scroll` |

The document (`.oxinput`, Type `InputScript`, FormatVersion 1, ≤ 16 MiB, ≤ 1,000,000 events) uses the strict reader of
Arch §8.2 (unknown key → error with a JSON Pointer and a suggestion):
```json
{
	"Events": [
		{ "Action": "Tap", "Device": "Keyboard", "Frame": 10, "HoldFrames": 3, "Key": "Left" },
		{ "Action": "Press", "Button": "Left", "Device": "Mouse", "Frame": 20, "Position": [640, 360] },
		{ "Action": "Scroll", "Device": "Mouse", "Frame": 25, "Scroll": [0, -1] }
	],
	"FormatVersion": 1, "Type": "InputScript"
}
```
`InputScript.h`: `InputScript { std::vector<InputEvent> Events; static Result<InputScript> FromJSON(const JSON&); JSON
ToJSON() const; }`; `FromJSON` enforces every rule above and the non-decreasing frames, and reports the first error's
JSON Pointer (`ParseError`, Arch D33).

## 10. RenderSceneBuilder: runtime entry

Renderer.md §16 owns `RenderSceneBuilder` and the general build rules. The runtime adds presentation poses, so
`RenderSceneBuilder.h` (frozen in WP 6.0) already declares `PresentationPose`, `GetPresentationWorld` and
`RenderSceneBuildOptions::Poses` (a `std::span<const PresentationPose>`), and WP 8.4 changes only `.cpp` files. Poses
are computed once at step 6, in scene order, for dynamic body owners only; `AudioSystem` (listener and emitters) and
the builder use the same `GetPresentationWorld` rule, so the listener hears what the camera shows.

## 11. GameBootstrap and OnyxPlayer

### 11.1 Startup and frame

1. `main()` parses the command line (`ParsePlayerCommandLine`, pure, unit-tested): a usage error prints one line naming
   the flag to stderr and exits 2; `--version` and `--help` print to stdout and exit 0 before any subsystem exists.
2. `PlayerApplication::Run()`: logging, platform → `OnPreInit`: `PrepareGameData` (§11.2–§11.3), log file sink, window,
   device and audio options → subsystems (§2) → `OnInit`: start scene JSON → `SceneRuntime::Create` → loop.
3. A failure before a device exists logs, writes one stderr line, calls Platform's `ShowErrorDialog` when interactive
   (Windows, macOS; Arch §15), and exits 3; later startup failures show the error screen (§11.6).
4. Per frame: `OnUpdate` runs `runtime.Update(frameDelta, GetInput())`, calls `ResetFrameClock()` when the scene
   generation changed, records checkpoint hashes, and `Close`s on a published quit or the `--frames` cap. `OnRender`
   renders when windowed or when a screenshot is due (headless renders nothing else), then presents or writes the PNG.

### 11.2 Data discovery and mounts (Arch §15)

| Order | Candidate | Accepted when |
|---|---|---|
| 1 | `--project <path>` (relative to the CWD: the only CWD use) | A directory containing `Project.oxproj`, or a file ending in `.oxpak` |
| 2 | `<exeDir>/<ExeStem>.oxpak` | The file exists |
| 3 | macOS, executable in an exported `*.app/Contents/MacOS/`: `../Resources/Game.oxpak` (literal name, Arch §15) | The file exists |
| — | Nothing found | Exit 3: `No game data found; pass --project <directory or .oxpak>` |

`exeDir` comes from Platform (`/proc/self/exe`, `GetModuleFileNameW`, `_NSGetExecutablePath` + `realpath`), never from
`argv[0]` or the CWD (Assets §6.1).

| Mount | Directory project (must be cooked) | Pak |
|---|---|---|
| `Assets/` | `ProjectDirectorySource(directory, fileSystem, ProjectAccess::ReadOnly)` without a cook function: a missing product is `NotFound` "`<path>`: not imported: run asset.refresh" (Assets.md §6), which `GetOrFallback` logs once as a warning before the fallback | `PakSource` |
| `Builtin/` | Registered in memory: meshes, materials and textures are made by code, environments and fonts are read from `Engine/` (below) | Same |
| `Engine/` | `<exeDir>/Resources`, beside every dev and runtime player on every OS (no dev player is a bundle, Arch D84); the built-in environments and fonts are read from this mount through the data source (Assets.md §6) | The pak's `Engine/` only, so exports are self-contained; `PakSource` reads the built-in environments and fonts from these entries |

Pak checks (WP 10.2): magic, version and TOC CRC-32 at mount (failure → exit 3); each entry's CRC-32 on read (failure →
`IOError` for that read: exit 3 while reading `Project.oxproj`, `AssetRegistry.json` or the start scene, afterwards an
error log and a fallback).

### 11.3 Settings

**Project settings.** The pak carries the whole canonical `ProjectSettings` (Export.md §4). The player reads: `Name` and
`StartScene`; `Window` (`Title`, `Width`, `Height`, `Fullscreen`, `VSync`, `Resizable`); `Simulation`
(`FixedTimestep`, `MaxFixedStepsPerFrame`, `Interpolation`); `Physics` (gravity, layers, matrix); `Scripting`
(limits); `Rendering.Quality`; `Audio.MasterVolume`; `UI.ReferenceHeight`. `Publishing` is read only by the exporter
(Export.md §6.2).

**Precedence:** command line > `UserSettings` (interactive only) > `Project.oxproj` > built-in defaults, for the window
and quality keys. **Logical size** (Arch D89): `Window.Width/Height`, `--width/--height` and `UserSettings` sizes are
logical pixels. A windowed player creates its window with that client size in screen coordinates (GLFW scales it by the
monitor's content scale on Windows and X11; macOS and Wayland screen coordinates already are logical) and computes
`pixelRatio = max(contentScale.x, framebufferWidth / windowWidth)`; its session viewport is the framebuffer size ÷
`pixelRatio`, rounded to whole logical pixels, updated on every resize through `SetViewportSize`, and `InputState` maps
framebuffer positions into that logical space (Core.md §3.4). Rendering stays at framebuffer resolution and UI layout is
proportional to the target height, so an unresized window on any display reports `Window` to scripts, exactly as
`play.step` and headless runs do. `OutputVolume` is no project setting: it only scales the output through
`AudioEngine::SetOutputVolume` and never replaces `Audio.MasterVolume`, which scripts read (Arch D58, Audio.md A12).
**UserSettings** lives at `<OS config dir>/<GameName>/Settings.json` (Arch D38:
`Paths::GetUserConfigDirectory(<GameName>)`; `ONYX_SETTINGS_DIR` replaces `<OS config dir>` in tests; `<GameName>` =
`Name` with characters outside `[A-Za-z0-9 ._-]` replaced by `_`). Keys, all optional (absent = no override): `Width`,
`Height` (320–16384), `Fullscreen`, `VSync`, `Quality` (`Low`, `Medium`, `High`), `OutputVolume` (0–1, the same name as
`EditorPreferences.OutputVolume`). A missing file is normal; an invalid file logs one warning and is ignored as a whole;
OnyxPlayer never writes it in v1. Headless runs never read it (Arch §8.1).
```json
{ "FormatVersion": 1, "Fullscreen": false, "Height": 1080, "OutputVolume": 0.8, "Quality": "High",
	"Type": "UserSettings", "VSync": true, "Width": 1920 }
```

### 11.4 Command line

| Flag | Meaning and validation (any violation exits 2) |
|---|---|
| `--project <dir or .oxpak>` | Data location (§11.2) |
| `--windowed`, `--fullscreen` | Window mode; mutually exclusive |
| `--width <px>`, `--height <px>` | 64–16384 (the `ProjectSettings.Window` and `play.start` range); logical pixels: the window's logical size, or, headless, the session's logical viewport (default `ProjectSettings.Window`, Arch D50, D89) |
| `--vsync on\|off` | Off: MAILBOX, else IMMEDIATE (RHI §3.4) |
| `--quality Low\|Medium\|High\|Test` | Renderer preset (Arch §13.5) |
| `--gpu auto\|discrete\|integrated\|cpu\|none\|<index>\|<name>` | Adapter (RHI.md §3.2; `<name>` = case-insensitive adapter-name substring); `none` only with `--headless` and without `--screenshot` |
| `--validation` | Khronos layer + NVRHI wrapper; every message is logged at error level (D23); rejected in Dist |
| `--log-level trace\|info\|warning\|error\|critical\|off` | Core's `LogLevel` names plus `off`, the grammar OnyxEditor shares (Automation.md §12); stderr and file threshold only |
| `--version [--json]`, `--help` | `Onyx <OX_VERSION> (<BuildID>, <Configuration>, <Platform>)`, or `{"BuildID", "Configuration", "EngineVersion", "Environment", "FormatVersions", "Platform"}` from Core's `GetBuildInfo()`, Platform's `GetMathLibraryVersion()` and Runtime's `GetRuntimeFormatVersions()` (`O/Runtime/FormatVersions.h`, WP 10.0; the exporter compares the same values, Export.md §5; `Environment` = `{Platform, Architecture, Compiler, MathLibrary}`, Arch D94, D111), or usage text; no other flag allowed |
| `--headless` | No window; offline audio; deterministic frame delta; requires `--frames` |
| `--frames <N>` | Run at most N frames (1–10⁷), also windowed (perf runs) |
| `--fixed-dt <s>` | Overrides `Simulation.FixedTimestep` within its range (0.001–0.1 s, Scene.md §9) and makes the run deterministic: every frame delta equals `FixedTimestep` (Arch §5); headless runs are always deterministic. `play.start {FixedTimestep}` means the same (Automation.md §8) |
| `--seed <uint64>` | Play seed (§5) |
| `--input <file.oxinput>` | Attached at frame 0, once (Arch D52) |
| `--screenshot <N>:<path>` | Repeatable; requires `--frames`, 1 ≤ N ≤ frames; the image after N frames (the end of frame N − 1, Arch D51), written atomically as PNG |
| `--report <path>` | Writes the `PlayerReport` at exit |
| `--coverage` | Requires `--report`; embeds this process's `LuaBindings`, `ComponentFields` and `Components` `CoverageDump`s (Core.md §2.7, Testing.md §6.2, Arch D53) as `Coverage` |
| `--tests` | Verification mode only (requires `--headless` or `--report`); runs the project's `Test.Case`s (`ScriptRuntimeSpecification::RunTests`, Scripting.md §10, Arch D90). Without it they register nothing, `Tests` is empty and failed or pending cases cannot affect the exit code: interactive runs and the export smoke run never pass it, `player.run {RunTests: true}` and every Feature Test, parity and packaging run do |
| `--checkpoint-interval <N>` | Checkpoint hashes every N frames (default 60, 1 = every frame, 0 = final only) |

### 11.5 Verification mode and `PlayerReport`

Verification mode (`--headless` and/or `--report`) exists in every configuration, Dist included, and adds no socket and
no editing. It backs `player.run` (with `--tests` unless `RunTests` is false) and the export smoke run (never with
`--tests`; Export.md §8). The run ends at `--frames`, a published quit or
window close. The report is written with the canonical writer, atomically, whenever the command line parsed (every
exit except 2); it captures every error-level entry regardless of `--log-level`.
```json
{
	"BuildID": "4c1d2e9a0b3f", "Checkpoints": [ { "Frame": 60, "StateHash": "3f1a9c0e5b7d2864" } ], "Coverage": null,
	"EngineVersion": "1.0.0", "Environment": { "Architecture": "x86-64", "Compiler": "Clang 23",
		"MathLibrary": "glibc 2.44", "Platform": "Linux" }, "ErrorCount": 0, "Errors": [], "ExitCode": 0,
	"FormatVersion": 1, "Frames": 120,
	"Performance": null, "Screenshots": [ { "Frame": 120, "Path": "build/linux-clang-debug/TestOutput/Tmp/ft/final.png" } ],
	"ScriptErrors": [],
	"Seed": 1234, "StateHash": "a7c3e19f04d2b658",
	"Tests": { "Cases": [ { "Checks": 2, "EndFrame": 30, "Line": 0, "Message": "", "Name": "Physics: raycast hits floor",
		"Script": "Assets/Tests/PhysicsTests.lua", "StartFrame": 0, "Status": "Passed" } ], "Failed": 0, "Passed": 1,
		"Pending": 0, "Total": 1 },
	"Type": "PlayerReport", "ValidationMessages": []
}
```
- `Errors`: the first 1,000 error-level ring entries `{Frame, Logger, Message, Context}`; `ErrorCount` counts all.
  `ScriptErrors`: `ScriptSessionData.Errors`, each exactly the `ScriptError` that `ScriptHost.h` declares, `{Entity,
  Script, Callback, Line, Message, Traceback, Count, FirstFrame}` (Scripting.md §11.1; one record per distinct error,
  `Count` its repeats, `FirstFrame` the running frame of the first, Arch D51); no other shape exists.
- `Tests`: exactly `ScriptHost.h`'s `TestReport`, `{Total, Passed, Failed, Pending, Cases[{Name, Script, Status, Line,
  Message, StartFrame, EndFrame, Checks}]}` in registration order (Scripting.md §10–§11.1); empty (all zero) without
  `--tests`. With `--tests` a case still pending at exit counts as failed (timed out), and a case that ended without a
  passing check is `Failed` with "no checks" (Arch D78).
  `PlayerReport: canonical output equals a fixture` (§15) uses these field sets.
- `Environment`: the build's `{Platform, Architecture, Compiler, MathLibrary}` (Arch D94), which `player.run` compares
  with the editor's own to report `HashComparable` (Export.md §8, Arch D111).
- `StateHash` is the final frame's hash (`null` before Phase 8); `Checkpoints` per `--checkpoint-interval`, final frame
  included, each `Frame` counting completed frames. `ValidationMessages` (non-Dist): `{Frame, Message}`. `Performance`
  (with a device): median and p95 CPU frame milliseconds, median GPU frame and per-pass milliseconds, filled
  generically from the renderer's named timer scopes (Phase 7 budget check).
- **Ownership** (Roadmap): `PlayerReport.h` is frozen by WP 5.0 with every field above except `Tests` and
  `ScriptErrors`, which WP 8.0 adds as an amendment, and `Environment`, which WP 10.0 adds; WP 5.6 implements it
  (`PlayerReport*.cpp`), WP 8.4 extends it by transfer, WP 10.2 fills `Environment` by transfer (`PlayerReport*.cpp` and
  the fixture of `PlayerReport: canonical output equals a fixture`), and WP 10.0 may only add fields, never re-freeze
  it.

### 11.6 Exit codes and error screen

Precedence: 2 usage → 3 startup (no data, corrupt pak, invalid `Project.oxproj`, start scene fails to load, no device
when one is needed, window failure) → 1 (any error-level log, with `--tests` a failed or pending test case, a failed
screenshot or report write) → the code of `Application.Quit` → 0 (window close, frame cap). Device loss is fatal (Arch
§7): critical log, exit 3. Games should quit with 0 or codes ≥ 10 (documented in Scripting.md). The **error screen**
(windowed, device
alive): `SceneRenderer` draws `<Name> could not start`, the error sentence, its JSON Pointer and the log path with
`Builtin/Fonts/Default` through the screen-UI path on the clear color; Esc, Enter or closing the window exits 3.

```cpp
namespace Onyx {

	// O/Runtime/PlayerOptions.h (frozen complete by WP 5.0, parsed by WP 5.6): PlayerOptions has one field per §11.4
	// flag (optional<> where a flag overrides a setting). arguments = argv as given (argv[0] skipped).
	// InvalidArgument names the offending flag.
	Result<PlayerOptions> ParsePlayerCommandLine(std::span<const char* const> arguments);

	// O/Runtime/GameBootstrap.h: WP 6.0 freezes Assets, Project and StartScene; the WP 10.0 amendment adds User and
	// UserConfigDirectory (UserSettings.h is a Phase 10 header), an additive change listed in Roadmap 10.0.
	struct GameData // Discovery result: the owned data source plus the effective runtime settings
	{
		// ProjectDirectorySource (which reads built-ins from fileSystem's Engine/ mount, so the Application's file
		// system outlives it) or PakSource (Assets.md §6)
		Scope<IAssetDataSource> Assets;
		ProjectSettings Project;         // With UserSettings window/quality keys and flags applied
		UserSettings User;               // (10.0) OutputVolume goes to AudioEngine::SetOutputVolume only
		AssetHandle StartScene;          // Null-constructed (AssetHandle's constructor is explicit)
		std::string UserConfigDirectory; // (10.0) <OS config dir>/<GameName> (Arch D38); empty when headless
	};

	// Discovery (§11.2), mounts into fileSystem, settings (§11.3); an error carries the message printed before exit 3.
	Result<GameData> PrepareGameData(const PlayerOptions& options, VirtualFileSystem& fileSystem);
	Result<UserSettings> ReadUserSettings(const std::string& path); // Strict; the caller downgrades errors to a warning
	// PlayerReport: the §11.5 fields with ToJSON() (canonical writer) and FromJSON() (player.run, tests).

}
```
`PlayerApplication` (`OnyxPlayer/Source/OnyxPlayer/PlayerApplication.h`) derives from `Application`, overrides
`OnPreInit`, `OnInit`, `OnUpdate`, `OnRender`, `OnEvent` and `OnShutdown` (destroys the runtime, then writes the
report), and is the only class in the executable besides `main`.

## 12. Determinism contract (Arch §14, D17)

- **Inputs.** A frame depends only on the runtime state, `frameDelta`, the session viewport size (Arch D50) and that
  frame's input. Only `Application` reads the clock, and only without `FixedFrameDelta`; play-mode edits and real-time
  deltas are outside the contract.
- **Order.** Iteration in scene or creation order, never over unordered containers; contacts and multi-hit results
  sorted; one session RNG stream and a seeded UUID generator; constant Lua string-hash seed; asset loads follow first
  use.
- **Presentation is write-free.** Poses, `BuildRenderScene`, screenshots and audio output never write simulation state.
- **Laws** (tested every runtime phase): L1 two runs give equal hashes every frame; L2 chunking: `play.step(100)` equals
  100 × `play.step(1)`; L3 0 and 11 Jolt workers agree; L4 interpolation on or off, rendering every frame or never,
  give equal hashes; L5 parity: headless editor, GUI editor `play.step` (from Phase 11) and OnyxPlayer (directory and
  pak) agree at every checkpoint.

## 13. Threading, errors, platforms

- **Threading.** Everything in this document runs on the main thread (Arch §6). Jolt workers run only inside
  `PhysicsWorld::Step`; contact callbacks only append to the mutex-guarded buffer (Physics.md); miniaudio threads exist
  only with a device. The runtime adds no thread. `unit` and `editor` labels run clean under TSan (Phase 8).
- **Errors.** Scene and settings data → `Result` with a JSON Pointer (start scene: exit 3; switch: logged, scene kept).
  Script errors fault one instance. Asset errors → fallbacks plus one log line per handle from `GetOrFallback`: a
  warning for `NotFound` (missing or not imported), an error for any other failure (Assets.md §6). Invalid service
  arguments → an error to the calling script. Re-entrant `Update`, `Update` after quit and calls from other threads →
  asserts. Nothing in the runtime throws; sol2 exceptions stop at the Script boundary (Arch §7).

| Platform | Notes |
|---|---|
| Windows | `WIN32_EXECUTABLE` with `/ENTRY:mainCRTStartup` (standard `main`); the shared manifest `cmake/Windows/Onyx.manifest` with UTF-8 `activeCodePage` (so `argv` and paths are UTF-8), `longPathAware`, Windows 10/11 (Arch §3.1); GLFW sets per-monitor DPI; the player calls `Console::AttachToParent()`, which attaches and reopens only std streams whose handle is absent (Core.md §3.3), so `--version`, `--help` and usage text reach a parent console while a redirected stream (the exporter's `--version --json` probe, `player.run`) is never touched; `vulkan-1.dll` from System32 only (RHI.md); `ShowErrorDialog` = `MessageBoxW` |
| macOS | The dev and runtime player is a plain executable with `libMoltenVK.dylib` and `Resources/` beside it (Arch D84); an export assembles the `.app` bundle: `Contents/MacOS/<Game>`, `Frameworks/libMoltenVK.dylib` (the only Vulkan library a Dist runtime loads, Arch §0), `Resources/Game.oxpak`; `GLFW_COCOA_CHDIR_RESOURCES = GLFW_FALSE`; Retina framebuffer pixels drive the swapchain and the mouse position (Core.md §3.4); `ShowErrorDialog` = `CFUserNotificationDisplayAlert` (CoreFoundation) |
| Linux | `/proc/self/exe`; `libvulkan.so.1` via dlopen; X11 whenever `DISPLAY` is set, Wayland (when built) only without it (Arch D80); no error dialog (stderr and log file); release runtimes built in Ubuntu 24.04 (Export.md) |
| All | No CWD reliance (§11.2); no sockets (the player links only `Onyx`, which contains none); stdout only for `--version`, `--help` and usage; log file `<project>/.onyx/Logs/<ExeStem>.log` (directory), `<UserConfig>/<GameName>/Logs/<ExeStem>.log` (pak, interactive), none when headless (Arch §7, D38: an exported game logs as `<Name>.log`, the dev player as `OnyxPlayer.log`) |

## 14. Exposure to the editor, Lua and automation

- **Editor** (`OE/PlayMode`, Automation.md owns the commands): `play.start` → `Create(in-memory JSON, {Seed, Mode,
  ViewportSize, RunTests})`; `play.step` → per frame: injection, `Update(h)`, `EndFrame()`; `play.pause`/`resume` stop
  and resume calling `Update`; `play.stop` destroys the runtime; `play.load_scene` → `RequestLoadScene`;
  `play.get_state` → frame, hash, stats; `input.inject` → `InjectInput`; `physics.get_body`, `audio.get_state` read the
  system tables. Play-mode edits call `Flush()`. A published quit ends `play.step` with `StopReason: Quit` after the
  frame's screenshots, then stops play. Stopping never touches the edit scene (Arch §10.5).
- **Lua** reaches the runtime only through `ScriptHost` (§7) and the observed Scene API (§3.4). **Player automation**
  is out of process: `player.run` spawns `OnyxPlayer` in verification mode and returns its report and exit code.

## 15. Tests

Cases follow Arch §16.1 (`TEST_SUITE("Runtime")`, `"<Type>: <behaviour>"`); fixtures are copied to `TestOutput/`.

| Case | Label, phase | Checks |
|---|---|---|
| `Application: loop and shutdown on GLFW Null and headless` | gpu, 5 | Exact hook order; 150 frames with two resizes; lazy device; validation-clean teardown in the RHI order, loader unloaded after `glfwTerminate` |
| `Application: fixed frame delta never reads the clock` | unit, 5 | Injected clock asserts when read |
| `FixedStepper: steps follow the accumulated delta` | unit, 8 | 1/120 deltas give 0,1,0,1; 0.25 s gives 8 steps and 7 dropped; alpha in [0, 1); `d == h` keeps the accumulator 0 |
| `Session: enforces limits and canonical order` | unit, 8 | Each limit fails with a pointer and leaves the store unchanged; text is byte-stable |
| `StateHash: composition equals a hand-built stream` | unit, 8 | Fixture bytes → fixture hash; flipping any one input field (scene field, velocity bit, sleep flag, RNG word, session value, frame, step count) changes it |
| `InputScript: strict reader and Tap semantics` | unit, 8 | Unknown key and decreasing frames fail with pointers; a Tap makes `WasKeyPressed` true on exactly one frame and holds `HoldFrames` frames |
| `InputPlayback: one queue for scripts and injections` | unit, 8 | Events of `AttachInputScript` and `InjectInput` apply by (absolute frame, submission order), Tap releases first; injecting into a started frame is `InvalidArgument`; pending events survive a scene switch; `GetLastPendingInputFrame` reports the last one |
| `SceneRuntime: frame-order trace equals Arch section 5` | unit, 8 (callbacks and test cases added in 9) | `RuntimeTrace` of 3 frames with 0, 1 and 2 fixed steps equals the expected sequence, including the pre-sync order of Physics.md §6.2 and `Test` cases after `OnUpdate` |
| `ComponentLaw: the play copy preserves every non-default field` | unit, 8 | The component law's play-copy part (Arch §16.5): a scene with every field non-default (`Tests/Support/Scene/NonDefaultValues.h`) goes Edit → JSON → `SceneRuntime::Create` and serializes back byte-identically |
| `ScriptSystem: teardown ignores structural requests` | unit, 9 (WP 9.1, `T/Unit/Script/Vm/ScriptSystem*`, Arch §16.1) | `Instantiate` and `Destroy` from `OnDestroy` during a switch are ignored with one warning each; every instance gets `OnDestroy` once |
| `SceneRuntime: destroy flush order` | unit, 8 | `End` to outside partners while the subtree is valid, then removal, children first |
| `ScriptSystem: destroy flush order with scripts` | unit, 9 (WP 9.1) | `OnDestroy` post-order before the `End` events and the removal; no callback after `OnDestroy` |
| `SceneRuntime: RemoveComponent and SetActive apply at the next flush` | unit, 8 | Body and voice gone after the flush, component readable before it; re-activation restarts `PlayOnStart` |
| `ScriptSystem: spawns` | unit, 9 (WP 9.1) | `OnCreate` before `Instantiate` returns; first `OnUpdate` next frame; bodies created at the next pre-sync in creation order; `SetLinearVelocity` on a pending body applies |
| `ScriptSystem: contacts arrive per receiver in Physics order` | unit, 9 (WP 9.1) | For three simultaneous pairs, the callback sequence equals the `EntityContactEvent` order; both sides receive; the normal points toward each receiver |
| `SceneRuntime: scene switch and quit` | unit, 8 | `Session`, both RNG states, frame index, step count carried; Lua state and bodies recreated; a broken target keeps the current scene; a quit beats a pending switch and leaves the scene intact until destruction |
| `SceneRuntime: TimeScale and Simulate mode` | unit, 8 | Scale 0 runs no step, 2 doubles them, audio keeps advancing; Simulate runs physics and audio without a Lua state |
| `RuntimeDeterminism: laws L1-L4` | unit, 8 | Two runs; chunked runs; 0 vs 11 workers on a 200-body scene; interpolation on/off and render-every-frame vs never (L2 through `play.step` is an `editor` test, Automation.md) |
| `PlayerCommandLine: every flag and every usage error` | unit, 10 | Each §11.4 rule; unknown flag → error |
| `GameBootstrap: discovery, mounts and settings` | unit, 6 and 10 | Fake executable paths for the three candidates; directory vs pak `Engine/`; corrupt TOC → startup error; flag > `UserSettings` > project; an invalid settings file is ignored with one warning; headless ignores it |
| `PlayerReport: canonical output equals a fixture` | unit, 5 (8 adds the script fields, WP 10.2 `Environment`) | Field order, `null` hash before a runtime, checkpoint list, `Environment` from `GetBuildInfo()` and `GetMathLibraryVersion()` |
| `DebugDraw: a duration of 1 s keeps a line for 60 frames` | unit, 8 | Still listed 59 frames later and gone after 61; a duration-0 line lives one frame; `TimeScale` 0 keeps a timed line |
| `ScriptServices: angular velocity is converted once` | unit, 8 (WP 8.4) | `SetAngularVelocity(0, 90, 0)` in deg/s with zero damping turns a body 90° about +Y in 1 s (1e-3); `GetAngularVelocity` returns (0, 90, 0); a force on a Static or Kinematic body is `InvalidArgument`; calls on an inactive entity are ignored and read zero |
| `PlaySession: stop restores the edit scene byte-identically and leaves revision, undo history and Dirty unchanged` | editor, 8 (WP 8.4) | After script, physics and agent (`scene.set_components` in Play) changes, then `play.stop`: canonical edit-scene JSON, `SceneRevision`, both undo stacks and the dirty flag equal their pre-play values |
| `InputScript: a second attach with pending events is Conflict` | unit, 8 | The message names the last pending frame; after the events ran, a second attach succeeds |
| `PlayerShell: headless report` | feature, 5 | `OnyxPlayer --project <copy of Tests/Data/Projects/Empty> --headless --frames 10 --report r.json` exits 0 with a valid report; the `--project` argument keeps the command valid when WP 6.5 adds data discovery (without it a player finds no data and exits 3) |
| `PlayerScreenshot: the static player scene matches its golden` | golden, 6 | `--project <copy of Tests/Data/Projects/PlayerStatic> --headless --gpu cpu --frames 3 --screenshot 3:s.png` (a static project, so later phases never change the image) |
| `Parity: editor and player agree every frame` | feature, 8 | Headless editor `play.step {InputFile}` vs `OnyxPlayer --headless --input F.oxinput --checkpoint-interval 1` |
| `Player: exit codes and --version` | export, 10 | Corrupt pak → 3 with a message; no data → 3; unknown flag → 2; `Application.Quit(7)` → 7; error log → 1; pending test with `--tests` → 1, and the same project without `--tests` → its `Quit` code with `Tests` empty; `--tests` without `--headless` or `--report` → 2; `--version --json` parses and carries `Environment` |
| `Player: a windowed run of the exported Feature Test logs no error and exits 0` | export, 10 (WP 10.4, `T/System/Export/`) | The exported Feature Test, `ONYX_WINDOW_PLATFORM=Null` (GLFW Null on lavapipe), `--frames 300`, no `--report`, no `--tests`: exit 0 and no error line on stderr (Arch D90) |
| `Player: error screen` | golden, 10 | Error screen for a missing start scene at 640×360 |
| `ExportParity: exported player matches editor checkpoints` | export, 10 | Export.md §11's one procedure (`player.run {CheckpointInterval: 100}` against an editor run of 100-frame steps): 0 errors, editor hashes at every checkpoint (owned by WP 10.4) |
| `PlayerWindow: the logical viewport follows the pixel ratio` | unit, 10 (WP 10.2) | With a fake window of content scale 1.5 and 2.0 and framebuffer ratios 1 and 2, `GetViewportSize` and mouse positions equal the logical size of `Window`; a resize updates both (Arch D89) |
| `PlayerSymbols: no editor, importer or socket symbols` | lint, 10 | The Roadmap 10.4 list plus no `socket` or `connect` import in the dev player (Export.md §17); the Dist player is scanned by the release gate (`Packaging.SymbolScan` and the `linux-gcc-dist` step's `PlayerSymbols.py`) |

## 16. Risks and open items

| Risk | Mitigation |
|---|---|
| `StateHash` ignores Lua-only state (Arch §14), so a divergence there shows only once it reaches the scene | Feature Test assertions; `onyx-debug` bisects with `--checkpoint-interval 1` and `RuntimeTrace` |
| Synchronous scene loads hitch switches | Clock reset keeps the simulation from catching up; async loading is a v1.x item |
| `AttachConsole` and `MessageBoxW` behaviour unverified on Windows; `CFUserNotificationDisplayAlert` on macOS | `Console: AttachToParent reopens only absent streams …` runs in the `windows` and `windows-min` CI jobs from the Phase 2 gate (Arch D108), and a failure is fixed at that gate or recorded in a `KI-2-<n>` file that the user accepts as `NotVerified`; the error dialogs have no automated test (CI runners show none) and are checked by review |
| Per-frame hashing of large scenes is slow | Hashes are computed only on demand (checkpoints, `play.step` results) |
