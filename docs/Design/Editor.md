# Onyx Editor GUI Design

Status: Phase 1 design (WP 1.4), 2026-12-01. Refines `docs/Architecture.md` (authoritative, cited as Arch §x) and
`docs/Roadmap.md` Phase 11 and never contradicts them; the changes it needed were settled by the WP 1.5 review and are
logged in `docs/Decisions.md` (§15). Companions: `Design/Automation.md` (`EditorContext`, commands, transactions,
journal), `Design/Renderer.md` (`IOverlayPass`, §14), `Design/RHI.md` (ImGui backend §9, `ReadbackRing`),
`Design/Scene.md` (descriptors, transform math), `Design/Physics.md`, `Design/Core.md` (`Window`, `InputState`,
`TypeInfo`). Research is cited as RHI, Rendering, Auto; vendor lines cite the pinned trees in `.cache/research/` (ImGui
v1.93.1-docking, ImGuizmo `5b473bc`).

## 1. Scope

**Responsibilities** (`OnyxEditorLib`, Roadmap Phase 11, never linked into `OnyxPlayer`: Arch §15 symbol scan): the
windowed `EditorApplication` around the Phase 4 command core (frame order, startup restore, project switch, exit, device
loss, fonts, DPI, layout and preferences); the panels (Viewport, Hierarchy, Inspector with material and import-settings
editors, Content Browser, Console, Project Settings, Preferences, Stats, Automation), toolbar, menu bar, status bar and
dialogs; the viewport's camera, gizmos, picking, play-mode input routing and overlays; `EditorActions` (the complete
GUI-action → command map); the GUI tests.

| Non-goal (v1) | Rationale |
|---|---|
| Multi-viewport, several scene views, multi-scene editing, marquee selection | Arch §1; RHI §8.3 |
| Multi-entity inspector editing (mixed values) | One edit path; gizmos and hierarchy actions already act on the whole selection |
| Asset thumbnails (only the selected texture gets a preview) | Loading a folder of textures can cook synchronously and freeze the GUI (Arch §6) |
| Native file dialogs | No pinned dependency; an ImGui file dialog over `Platform` directory listing |
| Themes, key remapping, layout presets; edit-mode audio preview | One dark theme, fixed shortcuts (§8.3), one default layout; Arch §1, Audio.md |
| Lua access to the GUI | Everything is reachable through commands |
| Script text editing (an embedded code editor, or an action that opens files in another program) | A production code editor is a product of its own; the user's editor gets LuaLS stubs (`.onyx/Types/onyx.d.lua`, `.luarc.json`), saved scripts hot-reload through the GUI's polling (Arch §9.3), and the editor spawns only `OnyxPlayer` and `codesign` (Arch §12.2). The Content Browser copies a script's absolute path and the Console a `path:line`; the user guide (WP 12.4) describes the workflow (Arch §1) |

## 2. Structure

### 2.1 Types and files
`OE/` = `OnyxEditor/Source/OnyxEditor/`. WP 11.0 freezes every header (header-only files are complete in 11.0); the
listed WP owns the `.cpp` files.

| Types | Files (`OE/…`) | WP |
|---|---|---|
| `EditorApplication`; `EditorGUI` (builds one ImGui frame without window or GPU, so CPU tests drive it); `GUICommandQueue` (§3); `EditorPreferences`, `EditorState` (§9); `EditorLayout`, `EditorStyle`, `EditorFonts`; `WindowCapture` (`Source: Window`) | `App/` | 11.1 |
| `Panel`, `PanelContext`, `EditorGUIState` (header-only) | `Panels/Panel.h`, `Panels/PanelContext.h` | 11.0 |
| `EditorAction`, `EditorActionSpecs` (header-only `constexpr` table, §4) | `Core/EditorActions.h` | 11.0 |
| `MenuBar`, `Toolbar`, `StatusBar`, `Dialogs/*` | `Panels/` | 11.1 |
| `ViewportPanel`, `EditorCamera`, `GizmoController`, `PickingService`, `ViewportRenderer` (§6) | `Viewport/` | 11.2 |
| `GridOverlayPass` (written by 6.5 for headless screenshots, Arch D85), `ColliderLines` (`Viewport/`, written by 8.4), `DebugLinesOverlayPass`, `SelectionOutlinePass`, `PickingPass`, `IconOverlay` (§7) | `Overlays/`, `Viewport/`, `OnyxEditor/Shaders/Overlays/` | 11.2 (6.5's and 8.4's files by transfer, Roadmap Phase 11) |
| `HierarchyPanel`, `HierarchyModel`, `InspectorPanel`, `MaterialEditor`, `PreferencesPanel` (drawn with 11.3's field drawers, Arch D103) | `Panels/` | 11.3 |
| `FieldDrawerRegistry`, `SubmitFieldEdit`, asset and entity pickers, `TagList`, `VectorIcons` | `Widgets/` | 11.3 |
| `ContentBrowserPanel`/`Model`, `ConsolePanel`/`Model`, `ProjectSettingsPanel`, `StatsPanel`, `AutomationPanel` | `Panels/` | 11.4 |

### 2.2 Frame (GUI mode; refines Arch §5 and RHI.md §4.1)
```
PollEvents                  imgui_impl_glfw (chained after the Window callbacks, RHI §8.3); OnEvent (game input, §6.4)
GUICommandQueue::Drain()    GUI commands submitted during the previous ImGui frame, in order (§3)
automation.Pump(4 ms)       agent commands (Arch §5)
OnUpdate(dt)                play session; picking readback → Select (§6.3); AssetManager::PollForChanges(1 ms),
                            which only detects and latches (HasDetectedChanges): while it holds, no interaction is
                            open and none is queued, one asset.refresh (origin GUI) is queued for the next Drain
OnRender()
  ImGui NewFrame → ImGuizmo::BeginFrame (RHI §8.3)
  EditorGUI::BuildFrame     panels read const EditorContext and submit actions; ViewportPanel pins its texture
  ImGui::Render; GUICommandQueue::EndFrame()   (interaction liveness, §3.2)
  ViewportRenderer          RenderSceneBuilder → the visible SceneRenderer (scene view + overlays, or game view + UI)
  ImGuiRenderer::Render     into the swapchain; the viewport is ImGui::Image(ViewportColor) (RHI.md §9)
  WindowCapture             pending Source: Window screenshots re-record the draw data offscreen (RHI.md §9)
  present; EndFrame; the pinned texture is released
```
- `ViewportRenderer` owns two `SceneRenderer`s (Renderer.md §21): the scene view (overlays, `IncludeScreenUI = false`)
  and the game view (UI; created on first use). It renders only the one shown.
- `SceneRenderer::Render` recreates targets on resize after `ImGui::Image` received `GetViewportColor()`, so the panel
  holds an `nvrhi::TextureHandle` to that texture until the frame's ImGui pass is recorded (RHI.md §9: the caller keeps
  it alive through the frame); a resize frame shows the previous image stretched once.
- Idle (unfocused, not playing, no automation traffic): the window waits for events ≤ 100 ms and automation threads wake
  it with `glfwPostEmptyEvent` (Auto §5). Minimized: `AcquireNextImage` skips (RHI.md §4.1); commands still run.
- `EditorApplication final : Application` (Arch §5) overrides `OnUpdate`, `OnRender` and `OnEvent` (close request,
  content scale, file drop, game-input gate), and adds `OnProjectChanged` (§9.2) and `OnDeviceLost` (RHI.md §5.2, §12).

## 3. Mutation discipline (Arch D11, D12, §12.1)

### 3.1 Rules
- A panel receives only a `PanelContext`: `const EditorContext&` plus the `CommandExecutor&` behind `GUICommandQueue`.
  It changes editor state only by submitting an `EditorAction`; a direct mutation does not compile.
- Commands never run while panels read (Auto §4.1: "outside ImGui frame building"): submissions queue during the ImGui
  frame and `Drain()` runs them at the next frame boundary, before agent commands, keeping the human's order. A callback
  runs right after its command; items it submits run next (continuations), before older queued items.
- Live state is read through const `EditorContext` accessors (scene, selection, revision, mode, undo labels, jobs,
  journal, log ring, registry, settings, automation clients, render stats). Read commands run only on demand
  (`script.get_properties`, `script.check`, `asset.find_references`, `project.list_files`), never per frame.
- One gesture is at most one undo entry: an action on N entities is one list-taking command or one `scene.batch`;
  compound actions (instantiate at the cursor) are bracketed by `BeginInteraction` / `EndInteraction(true)`.
- While an interaction is open, every other GUI action is disabled (menus grey, shortcuts ignored).
- View-only state (`EditorGUIState`, §4.3) changes directly; no command can observe it.
- `EditorApplication` restores state through actions; only the device-loss path serializes the edit scene directly.

### 3.2 Interactions

| Source | Begin | While active | End | Cancel |
|---|---|---|---|---|
| Gizmo | Rising edge of `ImGuizmo::IsUsing()` (it registers no ImGui item, Arch §12.1) | Absolute `scene.set_components` per selection root when values changed (§6.2) | Falling edge → `EndInteraction(true)` | Esc → `EndInteraction(false)`; `ImGuizmo::Enable(false)` clears its drag (`ImGuizmo.cpp:1167-1181`) until LMB release; a new drag needs a new click (`CanActivate`, `:1781-1788`) |
| Drag widgets (`Drag*`, `Slider*`, color picker) in inspector, settings, material editor | `IsItemActivated()` on the field's group | Absolute value through the target's set command | `IsItemDeactivated()` → `EndInteraction(true)` | ImGui restores the activation value on Esc or right-click (`imgui_widgets.cpp:2689-2720`); the drawer reports `DragCancel` → `EndInteraction(false)` |
| Text, combo, checkbox, picker | — | — | One command on commit (`IsItemDeactivatedAfterEdit`, selection) | `InputText` reverts on Esc |

- Agent mutations wait ≤ 2 s while an interaction is open, then fail with `Busy` (1004); reads proceed (Arch §12.1).
- **Liveness.** The owner calls `KeepInteractionAlive()` every frame; `EndFrame()` commits an interaction that was not
  refreshed (closed panel, vanished widget) and warns, so a dead drag never blocks agents.
- Play and Simulate use the same brackets (agents wait, Esc restores) but record no undo entry (Arch §10.5).
- The label is the undo label: "Move Cube", "Rotate 3 Entities", "Edit Rigid Body: Mass".

```cpp
namespace Onyx {

	using CommandCallback = std::function<void(const Result<JSON>& result)>;

	// Queue for GUI-originated commands (GUI origin, Automation.md). Main thread only; never throws. Submit and the
	// interaction calls may run while an ImGui frame is built; Drain() asserts that none is.
	class GUICommandQueue
	{
	public:
		explicit GUICommandQueue(CommandExecutor& executor);

		void Submit(EditorAction action, JSON params, CommandCallback onDone = {});
		void BeginInteraction(std::string label); // Asserts that no interaction is open
		void KeepInteractionAlive();              // Called by the interaction owner every frame
		void EndInteraction(bool commit);
		bool IsInteractionOpen() const { return m_InteractionOpen; }
		void Drain();    // Runs items in order; a failure is logged once, toasted, then passed to onDone
		void EndFrame(); // Commits an interaction that was not kept alive this frame
	private:
		CommandExecutor& m_Executor;
		std::deque<QueuedItem> m_Items; // Commands, interaction edges, continuations
		bool m_InteractionOpen = false;
	};

	// The only inputs of a panel (Arch D11). EditorGUIState is view-only (§4.3).
	struct PanelContext
	{
		const EditorContext& Context;
		GUICommandQueue& Queue;
		EditorGUIState& GUI;
		const EditorPreferences& Preferences;
	};

	// Base of every dockable panel. OnImGuiRender runs inside an ImGui frame; action methods are public, so tests
	// call them without rendering. Main thread.
	class Panel
	{
	public:
		Panel(std::string windowName, PanelContext& context); // Stable "Title###ID": also the imgui.ini key
		virtual ~Panel() = default;

		virtual void OnImGuiRender() = 0;
		bool IsOpen() const { return m_IsOpen; }
		void SetOpen(bool open) { m_IsOpen = open; }
	protected:
		PanelContext& m_Context;
		std::string m_WindowName;
		bool m_IsOpen = true;
	};

}
```

## 4. EditorActions

### 4.1 Contract
```cpp
namespace Onyx {

	// Every GUI operation that reads or changes editor state (Arch D11). View-only state (§4.3) is not an action.
	enum class EditorAction : uint16_t
	{
		NewProject = 0, OpenProject, NewScene, OpenScene, SaveScene, SaveSceneAs, ImportAssets, ExportGame,
		ValidateProject, SetProjectSettings, ListFiles, RestoreRecovery, Exit,
		Undo, Redo, Select, Duplicate, Delete, Rename, SetActive, Reparent, Focus,
		CreateEntity, Instantiate, SaveAsPrefab, SetComponents, SetMaterial, SetImportSettings, GetScriptProperties,
		CheckScript, CreateScript, CreateMaterial, CreateFolder, MoveAsset, DeleteAssets, FindReferences,
		RefreshAssets, ClearCache,
		Play, Simulate, Pause, Resume, Step, Stop, EvalLua,
		SetCamera, SetDebugView, Screenshot, CancelJob,
		Count
	};

	struct EditorActionSpec
	{
		EditorAction Action = EditorAction::Count;
		std::string_view Label;                      // Menu and button text; default undo label
		std::string_view Command;                    // Registered command (Arch §12.1 catalog)
		std::array<ImGuiKeyChord, 2> Shortcuts = {}; // ImGuiMod_Ctrl = Primary (Cmd on macOS, imgui.cpp:2001-2010)
		bool Blocking = false;                       // A busy overlay is drawn the frame before it runs (Arch §6)
	};

	// One entry per EditorAction in enum order; a static_assert walks the table and checks the order.
	inline constexpr std::array<EditorActionSpec, static_cast<size_t>(EditorAction::Count)> EditorActionSpecs = {{
		{ EditorAction::NewProject, "New Project...", "project.create" },
		{ EditorAction::OpenProject, "Open Project...", "project.open", {}, true },
		// ... one line per action, as in §4.2
	}};

	// "Cmd+S" on macOS, "Ctrl+S" elsewhere: ImGui::GetKeyChordName always prints "Ctrl+" (imgui.cpp:10379).
	std::string FormatShortcut(ImGuiKeyChord chord, bool macOS); // Defined in App/EditorStyle.cpp

}
```

### 4.2 Map
Key names follow `Design/Automation.md`; every action has a test exemplar whose params are validated against the
command's generated schema (§16), so drift fails a test.

| Action | Trigger | Command | GUI-supplied params |
|---|---|---|---|
| `NewProject`, `OpenProject` | Project dialog; File > Recent | `project.create` then `project.open`; `project.open` | Path, Name, agent-file opt-out (Arch §12.2); Path |
| `NewScene` | Primary+N; Content Browser > Create > Scene | `scene.new` (+ `scene.save` from the Content Browser) | Path when known |
| `OpenScene` | Primary+O; double-click; scene dropped on the viewport | `scene.open` | Path; discard flag after "Don't Save" |
| `SaveScene`, `SaveSceneAs` | Primary+S, Primary+Shift+S | `scene.save`, `scene.save_as` | —, Path |
| `ImportAssets` | File > Import; Content Browser button; OS file drop | `asset.import` | Sources (absolute), Destination = current folder |
| `ExportGame` | File > Export Game | `project.export` | OutputDirectory, PlayerRuntime (preference), `SaveFirst: true` after the unsaved-changes dialog chose Save (Automation.md A20), WaitMs 0 → job |
| `ValidateProject`, `SetProjectSettings`, `ListFiles` | Project menu; Project Settings panel; Content Browser on registry change | `project.validate`, `project.set_settings`, `project.list_files` | —; merge patch of the edited field; "Assets", folders |
| `RestoreRecovery` | Recovery dialog (§12) | `project.write_file`, then `OpenScene` | original Path, recovered content |
| `Exit` | Window close, File > Exit | `editor.shutdown` | after the unsaved-changes dialog |
| `Undo`, `Redo` | Primary+Z; Primary+Y, Primary+Shift+Z | `editor.undo`, `editor.redo` | ExpectedRevision = revision displayed when pressed |
| `Select` | Clicks in Hierarchy, viewport (pick), Console; Primary+A | `editor.select` | Entities (empty = clear), Mode Replace / Add / Toggle |
| `Duplicate`, `Delete` | Primary+D; Delete (Backspace on macOS) | `scene.duplicate`, `scene.destroy_entity` | selection roots, one command |
| `Rename`, `SetActive` | F2, double-click; context menu, inspector | `scene.set_components` | Entity, Name; Entity, Active (`scene.batch` for N) |
| `Reparent` | Hierarchy drag | `scene.set_parent` | Entities, Parent, sibling index, keep world transform |
| `Focus` | F; double-click a row | `viewport.focus` | Entities |
| `CreateEntity` | Hierarchy > Create (Empty, Cube, Sphere, Plane, Capsule, Cylinder, Directional/Point/Spot Light, Camera, UI Text, UI Image); mesh dropped on the viewport | `scene.create_entity` | ID (GUI-generated, then `Select`), Name, Parent, Components (§5.1) |
| `Instantiate` | Instantiate Model…; model or prefab dropped | `scene.instantiate` (+ Transform set, one interaction) | Asset, Parent; drop point (§6.5) |
| `SaveAsPrefab` | Context menu; entity dropped on a folder; Create > Prefab | `prefab.create` | Entity, Path |
| `SetComponents` | Inspector edits; Add / Remove / Reset Component; gizmo drags | `scene.set_components` | Entity, merge patch: `{T: {}}` add, `{T: null}` remove, `{T: defaults}` reset |
| `SetMaterial`, `SetImportSettings` | Material editor; import-settings Apply | `material.set`, `asset.set_import_settings` | Asset, merge patch; Asset, Settings |
| `GetScriptProperties`, `CheckScript` | Script component shown; Check button | `script.get_properties`, `script.check` | Path (script handle); Path |
| `CreateScript`, `CreateMaterial`, `CreateFolder` | Content Browser > Create | `script.create`, `material.create`, `asset.create_folder` | unique Path in the current folder (scripts: Template Behaviour) |
| `MoveAsset`, `DeleteAssets` | Rename, drag to a folder; Delete + confirmation | `asset.move`, `asset.delete` | From, To; Paths |
| `FindReferences`, `RefreshAssets`, `ClearCache` | Context menu; Assets menu | `asset.find_references`, `asset.refresh`, `asset.clear_cache` | Asset; —; — |
| `Play`, `Simulate` | Toolbar; Primary+P | `play.start` | Mode Play or Simulate; `Paused: false` (the command defaults to paused for automation); `RunTests: false` unless the `RunTestsInPlay` preference is on (the command defaults to true for automation; a person playing runs no `Test.Case`, Arch D90); Seed when the `PlaySeed` preference ≠ 0 |
| `Pause`, `Resume`, `Step`, `Stop` | Toolbar; Primary+Shift+P; Primary+Alt+P; Primary+P while playing | `play.pause`, `play.resume`, `play.step`, `play.stop` | —; —; Frames 1; — |
| `EvalLua` | Console Lua line (Play only) | `script.eval` | Code; the console logs the echo and the result or error (`App`) |
| `SetCamera` | End of a navigation gesture; EditorState restore | `viewport.set_camera` | camera (§6.1) |
| `SetDebugView`, `Screenshot`, `CancelJob` | Toolbar combo; View > Save Window Screenshot; progress dialog | `renderer.set_debug_view`, `viewport.screenshot`, `job.cancel` | View; Source Window; JobID |

Actions whose command is unavailable in the current mode (CommandSpec `Mode`, play state) are disabled with the reason
as tooltip; the GUI encodes no second rule. An entry exists only for a registered command: if the user swaps Phases 10
and 11, WP 10.0 adds `ExportGame` to `EditorActions.h` and the File menu as an amendment (Roadmap §0).

### 4.3 View-only state (no command; never changes a command result)

| State | Holder | Why it is not a command |
|---|---|---|
| Panel visibility, dock layout, Reset Layout | imgui.ini | Presentation only |
| Gizmo operation (W/E/R), space, snap toggle and values | `EditorGUIState`, preferences | Agents set transforms directly |
| Viewport source (Editor or Game in Edit), grid, collider and physics-body display, entity icons | `EditorGUIState` | Screenshots choose their source and, for the Editor source, their overlays per call (`viewport.screenshot {Overlays: {Grid, Colliders, PhysicsBodies}}`, Automation.md §8), so an agent sees what these toggles show without changing GUI state; entity icons are ImGui glyphs of the GUI scene view only (§7) and appear in `Source: Window` screenshots, never as a parameter (Arch D85) |
| Camera during a navigation gesture | `EditorCamera` | Committed by `SetCamera` when the gesture ends |
| Hierarchy expansion and filter; Content Browser folder, tile size, selection; Console filters, Clear, history | Panels | Presentation only |
| Preferences, including the output volume (`AudioEngine::SetOutputVolume`, Audio.md A12) | `EditorPreferences` | User-level settings; headless never reads them (Arch §8.1) |
| Copy ID, path or file:line to the clipboard | Panels | No editor state |

## 5. Panels

| Panel | Behaviour |
|---|---|
| Hierarchy | `HierarchyModel` flattens the expanded rows of the edit or runtime scene in scene order for `ImGuiListClipper`; the filter keeps ancestors. Click replaces, Primary-click toggles, Shift-click selects the visible range. Inline rename. Drag rows: onto a row = child, top or bottom quarter = sibling before or after, empty area = root; cycles are refused as drop targets. Context menu: Create submenu, Duplicate, Delete, Rename, Save as Prefab, Instantiate Model…, Toggle Active, Focus, Copy ID. Inactive rows dimmed |
| Inspector | Active entity (last selected; header "N selected") or selected asset. Name, Active, ID (read-only, copy). `Transform` first, then the other components in descriptor (name) order as collapsing headers labelled by `TypeInfo` ("Rigid Body", Arch §10.1) with Reset and Remove (absent when `Removable` is false). Add Component lists `ComponentDescriptor`s (Scene.md §4) with search; present types and a second collider (`IsCollider`) are disabled with the reason, mirroring `Add`. Script section from `script.get_properties`. Assets: material editor (`.oxmat` editable, glTF materials read-only), import settings (staged; Apply or Revert), texture preview, script diagnostics |
| Content Browser | Folder tree + grid (type glyph, name; sub-assets nested under their source) from the registry and `ListFiles`; Create menu; F2 rename, drag to move, Delete with a confirmation listing `FindReferences` ("cannot be undone"); Import button; an OS drop imports into the current folder; double-click opens folders and scenes; context menu Copy Path (absolute; scripts are edited in the user's own editor, §1); drag source for assets |
| Console | Mirrors the log ring (Arch §7): level toggles, logger and text filters, Collapse repeats, Clear (display only). Click: `Context.Entity` → `Select`; `File`/`Line` → copy `path:line`. Lua line in Play (history 50) |
| Project Settings, Preferences | Generated from `TypeInfo` with the drawers of §5.2; StartScene picker limited to Scene assets; physics layers with the layer-matrix editor (§5.2). Preferences apply at once and save atomically on deactivation; restart-only fields are marked |
| Stats | CPU frame and GUI build time, per-pass GPU timers, draws, triangles, visible objects, lights; in Play: script, physics and audio scopes |
| Automation | Port and EditorSession.json path (never the token); clients (name, version, transport, requests, last command); journal (`Seq`, `Origin`, `Command`, `Outcome`, `SceneRevision`: `JournalEntry`, Automation.md §6.2) with JSON detail in Cousine, copy, Origin and Errors filters |
| Toolbar (top side bar) | Play, Simulate, Pause/Resume, Step, Stop; W/E/R, Local/World, Snap and values; Camera Editor/Game; debug view; Grid, Colliders (Selected/All), Physics bodies |
| Status bar (bottom side bar) | Mode, scene name and dirty mark, `Rev N`, error count (click → Console filtered to errors), job progress; toasts "Agent: <Title>" for 3 s after a non-GUI journal entry (latest + count), "<Label> failed: <message>" for 5 s and asset hot-reload notices (Assets.md §12) |
| Menu bar | File, Edit, Assets, Project, Play, View (panels, Reset Layout, Save Window Screenshot), Help (About: version, build ID, GPU) |
| Dialogs | Project (new, open, recent); Unsaved Changes (Save / Don't Save / Cancel) before NewScene, OpenScene, NewProject, OpenProject and Exit; file dialog; asset-delete confirmation; busy and job-progress modals (Cancel → `CancelJob`); Recovery (§12) |

### 5.1 Created entities
Primitives get `MeshRenderer {Mesh: Builtin/Meshes/<Shape>}` and no collider (a collider implies a static body, Arch
§10.4; Add Component supplies matching defaults). Lights and cameras get their component with defaults, the directional
light rotated (−50°, −30°, 0). UI Text gets `UIText {Text: "Text"}`, UI Image `UIImage`. New entities become children of
the clicked row (else roots) and are selected.

### 5.2 Field drawers
The inspector, material editor, settings, import settings and preferences share one path: the target is read as
canonical JSON (one serializer, Auto §4.1), each `TypeInfo` field is drawn by kind, and an edit becomes a merge patch.

| Field kind (Core.md `FieldKind`) | Widget | Commit |
|---|---|---|
| Bool, BVec3 | Checkbox(es) X Y Z | One command |
| Int, Float | `DragInt`/`DragFloat`; `Range` → min/max + `AlwaysClamp`; speed (max − min)/1000 or 0.01 (Shift ×10, Alt ×0.01: `imgui_widgets.cpp:2574-2578`); label and unit from `TypeInfo` | Drag = interaction; typed value = one command |
| Vec2, Vec3, Vec4 | `DragFloatN` in one group | Interaction |
| Color3, Color4 | `ColorEdit3/4` + picker; values are sRGB and stored unchanged (D15), so the swatch shows the authored color | Interaction |
| String | `InputText` (multi-line for `UIText.Text`) | On deactivation after edit |
| Enum | Combo of `TypeInfo` names | One command |
| AssetRef | Name + type glyph; popup with search, None, `Builtin/` and registry assets filtered by `AssetType`; asset drop target; writes handles (Arch §9.1) | One command |
| AssetRef array | Picker list with add and remove | Whole array (RFC 7396 replaces arrays) |
| EntityRef | Search by name in scene order; entity drop target; a dangling reference shows "(missing <id>)" | One command |
| String array (`Tag.Tags`) | Chips with remove + add field; 1–64 chars, no duplicates | Whole array |
| Struct | Tree node of child drawers (material texture slots) | Nested patch |
| Override `Script.Fields` | Drawers built from `script.get_properties` (Number, Integer, Boolean, String, Vec2–4, Color, Entity, Asset + AssetType); unknown fields listed with Remove | `{Script: {Fields: {<Name>: v}}}` |
| Override `RigidBody.Layer` | Combo of the project's layer names (Physics.md §9) | One command |
| Override physics layer matrix | Below | Whole field |

Per-field ranges clamp in the widget; cross-field rules (`FarClip > NearClip`, `InnerConeAngle < OuterConeAngle`,
`MinDistance ≤ MaxDistance`, exposure min ≤ max) are left to the command: a rejected edit leaves the target unchanged
and the field shows the error as a tooltip for 5 s. A text field commits last-writer-wins against agent edits.

**Physics layer matrix.** A checkbox grid over the layer names (upper triangle with diagonal). A click toggles the pair
in both `CollidesWith` lists, which must stay symmetric (Scene.md §9, Physics.md §4), and sends the whole
`Physics.Layers` array in one `SetProjectSettings` patch (RFC 7396 replaces arrays). Renaming or removing a layer in use
asks for confirmation that scenes using it fail to load until fixed (Arch §10.3) and that `ValidateProject` lists them.

```cpp
namespace Onyx {

	enum class FieldEditKind { None = 0, Commit, Drag, DragEnd, DragCancel };

	struct FieldEdit
	{
		FieldEditKind Kind = FieldEditKind::None;
		JSON Value; // Absolute new value (Commit, Drag)
	};

	// Draws one field (Core.md FieldInfo: kind, label with unit, range, enum names, asset type) and reports this
	// frame's edit; widgets sit in BeginGroup/EndGroup (imgui.cpp:12807-12816). Main thread, inside an ImGui frame.
	using FieldDrawer =
		std::function<FieldEdit(const FieldInfo& field, const JSON& value, const PanelContext& context)>;

	class FieldDrawerRegistry
	{
	public:
		void Register(FieldKind kind, FieldDrawer drawer);
		void RegisterOverride(std::string_view typeName, std::string_view fieldName, FieldDrawer drawer);
		const FieldDrawer& Find(const TypeInfo& owner, const FieldInfo& field) const; // Override, else kind; asserts
	};

	// Commit = one command; Drag = BeginInteraction + absolute sets; DragEnd/DragCancel = EndInteraction(true/false),
	// through SetComponents, SetMaterial or SetProjectSettings. Import settings stage until Apply; preferences apply.
	void SubmitFieldEdit(PanelContext& context, const EditTarget& target, std::string_view pointer,
		const FieldEdit& edit);

	// Folder tree and listings from the registry and ListFiles; no ImGui. Folders first, then ASCII case-folded names.
	class ContentBrowserModel
	{
	public:
		void Rebuild(std::vector<ContentEntry> entries); // {Path, Type, Handle, IsFolder}
		std::span<const ContentEntry> GetChildren(std::string_view folder) const;
		std::string MakeUniquePath(std::string_view folder, std::string_view stem, std::string_view extension) const;
		Result<std::string> MakeRenamedPath(std::string_view path, std::string_view newName) const; // Arch §8.1 rules
	};

	// Mirrors the log ring through its cursor (Arch §7) and resolves click targets; no ImGui.
	class ConsoleModel
	{
	public:
		void Pull(const LogRing& ring);                                  // New entries; counts Dropped
		std::vector<uint32_t> Filter(const ConsoleFilter& filter) const; // Levels, logger, text, collapse
		ConsoleClickTarget GetClickTarget(uint32_t index) const;         // Entity UUID, "path:line" or none
		uint32_t GetErrorCount() const;                                  // Error and Critical since Clear
		void Clear();                                                    // Display only; the ring is untouched
	};

}
```

## 6. Viewport

### 6.1 Editor camera

| Input (starts with the viewport hovered; continues outside it until release) | Effect |
|---|---|
| Alt+LMB drag | Orbit about the focus point (Position + forward × OrbitDistance), 0.25°/px, pitch ±89° |
| MMB drag, or Alt+Primary+LMB (trackpads) | Pan; the point at OrbitDistance follows the cursor exactly |
| Wheel | Dolly: OrbitDistance × 0.85 per notch, 0.05–10,000 m |
| RMB + WASD/QE | Fly at 5 m/s (Shift ×4; the wheel while RMB is held scales the speed ×1.25, 0.1–500 m/s); cursor disabled through `Window` (Core.md), which imgui_impl_glfw leaves alone (`imgui_impl_glfw.cpp:1003`) |
| F | `Focus` (`viewport.focus`) |

- Perspective, 60° vertical FOV, near 0.05 m, far 5,000 m; the frame's `RenderView` builds the reverse-Z projection
  (Renderer.md `RenderView::GetProjectionMatrix`), so overlays, icons and rays use the same matrices.
- `ViewportPanel` fills `EditorCameraInput` from ImGui's IO (mouse delta, wheel, keys), so ImGui's hover and capture
  rules apply and tests inject navigation through `ImGuiIO` like every other GUI input.
- The editor camera lives in `EditorContext` (`viewport.set_camera`/`get_camera`, Phase 6). The GUI navigates a local
  copy, submits `SetCamera` when a gesture ends (button release, or 0.25 s after the last wheel notch) and adopts the
  context camera whenever a command changed it. `OrbitDistance` is GUI-local and persisted in `EditorState`.

### 6.2 Gizmos
- `ImGuizmo::Manipulate` on the active entity's world matrix with `SetDrawlist` (viewport window), `SetRect` (image
  rect), W/E/R, Local/World (scale is always local: `ImGuizmo.cpp:2850`) and snap 0.5 m / 15° / 0.1 while Snap is on
  (holding Primary inverts it).
- **Projection.** ImGuizmo receives a standard-Z twin of the reverse-Z matrix: the x, y and w rows are identical, only z
  differs. Its ray (`ImGuizmo.cpp:868-914`) handles reversed and infinite depth either way, but `Manipulate`'s
  behind-camera test (clip z < 0.001, `:2859-2864`) holds only for standard Z: under reverse-Z the clip z stays positive
  behind the camera, so a mirrored gizmo would be drawn.
- Unless a gizmo drag is active, `Manipulate` is skipped while Alt is held or a navigation gesture runs (Alt+LMB always
  orbits); never called in Play or the Game view. The viewport image is an `ImGui::Image` (no item ID), because
  `CanActivate` needs no hovered or active ImGui item.
- Multi-selection acts on the selection roots (selected entities without a selected ancestor):

| Operation | Active entity | Other roots |
|---|---|---|
| Translate | ImGuizmo's world matrix → local TRS | Same world translation delta |
| Rotate | → local TRS | World delta M_now · M_start⁻¹ applied to the drag-start world matrix (orbits the active pivot) |
| Scale | → local Scale | Local Scale × (S_now / S_start) per axis; position kept |

Each frame recomputes absolute values from the drag-start snapshot (no drift): local = parentWorld⁻¹ · world, then
Scene.md's `DecomposeTransform` (§5.1: canonical Euler with β ∈ [−90°, 90°], shear dropped). Of the two equivalent Euler
triples, each component unwrapped by ±360°, the controller keeps the one nearest the drag-start Euler, so authored
angles never jump during a rotation; a mirror sign stays on the axis that carried it at drag start.

### 6.3 Picking (Edit and Simulate, editor camera)

| Step | Rule |
|---|---|
| Click | LMB press + release within ImGui's drag threshold, not over a gizmo (`ImGuizmo::IsOver()`), not navigating; Shift = Add, Primary = Toggle |
| 1. Icons (CPU) | Nearest-to-camera icon within 12 px × UI scale (then nearest on screen, then scene order) → `Select` at once; no GPU work |
| 2. GPU request | `PickingPass` draws this frame's `OverlayContext::Items` (`EntityID` = EnTT entity index + 1, `Scene::GetEntityIndex`, Renderer.md §14; Mask items alpha-tested through their material set) into its own R32_UINT + D32 1x target scissored to 5×5 around the cursor pixel ((mouse − image min) × framebuffer scale) and enqueues the block on RHI.md's `ReadbackRing`; the `EntityID` → UUID table of the rendered items (`Scene::FindEntityByIndex` at render time, Scene.md §5) is captured with the ticket, so a recycled index never selects the wrong entity |
| 3. Readback | `TryRead` succeeds once that frame completed, `MaxFramesInFlight` frames later, without stalling (Rendering §1 #9) |
| 4. Resolve | Centre texel if non-zero, else the non-zero texel nearest the centre (row-major tie-break); 0 = background |
| 5. Apply | Only the newest request applies (a request made while the ring is full waits a frame): `Select` (background + Replace clears); an entity that no longer exists is ignored |

`viewport.pick` (11.2; GUI and headless) runs both stages synchronously at the `viewport.screenshot` size defaults and
returns the entity or null and whether an icon matched.

```cpp
namespace Onyx {

	// Navigation camera; its state is EditorState.Camera (§9.2). Pure math, no ImGui or GPU; main thread.
	class EditorCamera
	{
	public:
		// One frame of navigation; true when a gesture ended (the caller then submits SetCamera).
		bool Update(const EditorCameraInput& input, float deltaTime, const glm::vec2& viewportPixels);
		void SetState(const EditorCameraState& state);                   // Position, Rotation, FOV, OrbitDistance
		RenderView GetRenderView(uint32_t width, uint32_t height) const; // Reverse-Z through RenderView
		glm::mat4 GetGizmoProjection(float aspect) const;                // Standard-Z twin (§6.2)
	};

	struct GizmoFrame // Observed by ViewportPanel after ImGuizmo::Manipulate
	{
		bool IsUsing = false;              // ImGuizmo::IsUsing()
		bool Cancel = false;               // Esc pressed this frame
		glm::mat4 World = glm::mat4(1.0f); // Active entity's world matrix as ImGuizmo left it
	};

	// Turns IsUsing() edges into one interaction per drag (§3.2); unit-tested with scripted GizmoFrames.
	class GizmoController
	{
	public:
		void Update(PanelContext& context, const GizmoFrame& frame, GizmoOperation operation);
		bool IsDragging() const { return m_State == State::Dragging; }
		bool IsSuppressed() const { return m_State == State::Cancelled; } // From Esc until LMB release
	private:
		enum class State { Idle = 0, Dragging, Cancelled };
		State m_State = State::Idle;
		std::vector<GizmoTarget> m_Targets; // UUID, start local TRS, start world, parent world
	};

	// Two-stage picking (Arch §13.5). PickOutcome = {Entity UUID or 0, SelectMode, FromIcon}.
	class PickingService
	{
	public:
		// Icon test first, else schedules PickingPass this frame; a newer request supersedes an unread one.
		void RequestPick(const glm::vec2& mouse, const glm::uvec2& pixel, SelectMode mode, const IconOverlay& icons);
		std::optional<PickOutcome> PollResult();             // Once per frame in OnUpdate
		Result<PickOutcome> PickNow(const PickQuery& query); // viewport.pick: blocking readback
		uint32_t GetGPUPickCount() const;                    // Tests: icon hits issue none
	};

	// Entity icons drawn with ImGui over the viewport image (§7); HitTest returns the icon nearest to the camera.
	class IconOverlay
	{
	public:
		void Build(const Scene& scene, const glm::mat4& viewProjection, const ImageRect& image, float uiScale);
		void Draw(ImDrawList& drawList, std::span<const UUID> selection) const; // Far to near
		std::optional<UUID> HitTest(const glm::vec2& mouse, float radius) const;
	};

}
```

### 6.4 Play mode
- The viewport shows the primary game camera (Arch §10.5) without gizmo, icons, overlays or picking ("No primary camera"
  when none). Simulate keeps the editor camera, overlays and gizmos; its edits hit the runtime scene, not undoable.
- **Session viewport** (Arch D50): the game view renders the play session's logical size (`play.start
  {ViewportWidth, ViewportHeight}`, default `ProjectSettings.Window`; the toolbar's Play passes the project size)
  and letterboxes it into the panel, so scripts, UI layout and screenshots see the size the exported game has, and
  GUI and headless `play.step` agree whatever the dock layout. OS mouse positions are mapped from the panel's image
  rect to logical pixels by `InputState::SetViewport(imageOrigin, imageSize, sessionViewport)` (Core.md §3.4, the same
  mapping as the windowed player's pixel ratio, Arch D89); outside the image they are clamped and button presses are not
  delivered.
- A GUI-started Play focuses the viewport. OS events reach the game's `InputState::OnEvent` (Core.md §3.4) only while
  the viewport window is focused and no text field is active, so scripts see the player's coordinates. Closing the gate
  sends a synthetic `WindowFocusEvent {Focused: false}`, which releases OS-held keys and buttons and keeps queued
  injections; injected input (`input.inject`, `play.step`) bypasses the gate (Auto §4.1).
- While the game has input, only Primary+P (Stop), Primary+Shift+P (Pause) and Shift+F1 (return input to the editor)
  reach editor shortcuts; Esc and letter keys belong to the game.
- Play and Simulate multiply window and title backgrounds by `PlayModeTint` (default sRGB 0.80, 0.87, 1.00).

### 6.5 Drag and drop
In-process payloads `OX_ASSETS` (handles + type) and `OX_ENTITIES` (UUIDs). Viewport ← model or prefab (`Instantiate` at
the ray ∩ y = 0 point, else 10 m along the ray), mesh (`CreateEntity` with `MeshRenderer` and `Transform`), scene
(`OpenScene`). Hierarchy row ← model or prefab (as child), script (`SetComponents` adding `Script`), entities
(`Reparent`). Inspector picker ← matching `AssetType` or entities. Content Browser folder ← assets (`MoveAsset`), entity
(`SaveAsPrefab`).

## 7. Overlays
Registered on the scene-view `SceneRenderer` in this order and run in pass 16 (Renderer.md §5, §14): ViewportColor
target, ResolvedDepth read-only, `ViewBindings` in set 0, own resources in set 1, own targets allowed. `ViewportPanel`
fills their per-frame inputs (outlined UUIDs = selection plus descendants, line list, pick pixel, toggles).

| Overlay | Shaders (`OnyxEditor/Shaders/Overlays/`) | Rules |
|---|---|---|
| `GridOverlayPass` (6.5, for the headless Editor-source screenshot; the GUI reuses it) | `Grid.vert/.frag` | Fullscreen triangle; view ray ∩ y = 0, t < 0 discarded; writes `gl_FragDepth` (reverse-Z) and depth-tests against ResolvedDepth; 1 m and 10 m lines with `fwidth` coverage (Rendering §8); X axis red, Z axis blue; fades with distance (to 25 × camera height, 50–1,000 m) and grazing angle |
| `DebugLinesOverlayPass` | Renderer's `DebugRenderer` (`OverlayContext::Lines`, one `DebugDrawList` per frame, x-ray 30 %) | Selected entities, or all colliders when Colliders = All: outlines from 8.4's `ColliderLines` over Physics.md's `CollectColliderLeaves` (the placement that simulates; headless screenshots use the same helper) in green (0.30, 1.00, 0.40), triggers yellow (1.00, 0.85, 0.20), `MeshCollider` as mesh bounds; point range sphere, spot cones, 2 m directional arrow in the light color; camera frustum (gray) to `FarClip`; audio Min/Max spheres. The Physics bodies toggle (non-Dist) adds `PhysicsWorld::DrawDebug` here in Simulate and to the game view's `RenderSceneBuildOptions::DebugLines` (pass 15) in Play |
| `SelectionOutlinePass` | `SelectionMask.vert/.frag` (variants Opaque, Mask), `SelectionEdge.frag` | Mask (own R8_UNORM 1x target, no depth attachment): outlined entities via `DrawItem`, 1.0 visible / 0.5 occluded against ResolvedDepth, MAX blend; Mask items bind their material set and alpha-test like the prepass, so cut-outs outline exactly (Arch §13.3). Edge (into ViewportColor): mask = 0 pixels with a non-zero neighbour on a 2 px × framebuffer-scale ring (8 taps, ≤ 4 px): opaque if visible, 35 % if occluded; orange sRGB (1.00, 0.55, 0.10) |
| `PickingPass` (click frames only) | `PickingIDs.vert/.frag` (variants Opaque, Mask) | §6.3; Mask materials honour alpha, so clicks pass through cut-outs |
| `IconOverlay` (ImGui draw list over the image, Arch §13.5) | — | Vector glyphs (no atlas, no icon font): sun, bulb, cone, camera, speaker, ear, diamond (entity with no mesh, light, camera, audio or UI component); 20 px × UI scale; lights in their color, selected ones in the outline color; drawn far to near; inactive entities hidden |

Overlays draw only in Edit and Simulate with the editor camera. Pipelines are created at load and targets at resize
through the RHI creation helpers (RHI.md lints raw `createTexture` outside `O/RHI/`); `Render` allocates nothing. Every
overlay shader passes the binding-reflection test (Arch §13.3).

## 8. Layout, fonts, DPI, shortcuts

### 8.1 Layout
- One OS window, `ImGuiConfigFlags_DockingEnable`, no `ViewportsEnable` (RHI §8.3). Toolbar and status bar are
  `ImGui::BeginViewportSideBar` strips (`imgui_internal.h:3850`); `DockSpaceOverViewport` fills the rest.
- **Default layout** (DockBuilder ratios, DPI-independent): left 18 % Hierarchy; right 25 % Inspector (Project Settings
  and Preferences dock there when opened); bottom 30 % of the centre split 60/40 into Content Browser and Console
  (Automation and Stats as tabs, Console selected); centre Viewport (`AutoHideTabBar`).
- `io.IniFilename = nullptr`: imgui.ini is loaded with `LoadIniSettingsFromMemory` and saved through atomic writes when
  `io.WantSaveIniSettings` is set (at most once per second) and at exit. It is ignored (default layout) when missing,
  unreadable or when `EditorPreferences.LayoutVersion` ≠ the build's `DefaultLayoutVersion` (bumped when panels
  change). View > Reset Layout rebuilds the default.

### 8.2 Fonts and DPI
- Roboto-Medium 16 px (UI) and Cousine-Regular 15 px (console, Lua line, JSON views), read from `Engine/Fonts/` (the
  files behind `Builtin/Fonts/Default` and `Mono`, Arch D26, §9.4); `EditorFonts` keeps the bytes alive
  (`FontDataOwnedByAtlas = false`). A missing file falls back to ImGui's embedded font with one error.
- Scale = content scale × `UIScale` (0.5–3), the content scale from `ImGui_ImplGlfw_GetContentScaleForWindow`: OS
  scale on Windows and X11, 1.0 on macOS and Wayland, where the framebuffer scale carries density (RHI §6). On every
  change the style is rebuilt from the unscaled base (`ScaleAllSizes(scale)` never accumulates), `FontScaleDpi` =
  content scale, `FontScaleMain` = `UIScale`; `ConfigDpiScaleFonts` stays off (experimental, does not scale sizes:
  `imgui.h:2595`). Retina and Wayland glyph density is automatic with `RendererHasTextures` (`imgui.cpp:584-587`).
- macOS sets `ConfigMacOSXBehaviors`; ImGui swaps Cmd and Ctrl at the event (`imgui.cpp:2001-2010`), so
  `ImGuiMod_Ctrl` is the Primary modifier everywhere.

### 8.3 Shortcuts
The §4.2 triggers plus W/E/R (gizmo operation), Esc (cancel a drag, close a popup) and Shift+F1 (return input from the
game), all through `ImGui::Shortcut`. Global routes (scene, undo, play chords) lose to an active text field, which keeps
its own Primary+Z, Delete, …; Primary+D, Delete, F2 and Primary+A act on the focused Hierarchy, Viewport or Content
Browser; W/E/R and F need the viewport hovered with RMB up (RMB+W/E/Q fly).

## 9. Data formats
Both documents are `TypeInfo`-reflected, written by the canonical `JSONWriter` and read strictly (Arch §8.2).

### 9.1 `EditorPreferences` (`<UserConfig>/Onyx/EditorPreferences.json`; `ONYX_SETTINGS_DIR` in tests; never headless)
```cpp
namespace Onyx {

	struct EditorPreferences // Type "EditorPreferences", FormatVersion 1
	{
		float UIScale = 1.0f;                             // 0.5–3, multiplies the content scale
		glm::vec3 PlayModeTint = { 0.80f, 0.87f, 1.00f }; // sRGB
		float OutputVolume = 1.0f;                        // 0–1, AudioEngine::SetOutputVolume (Audio.md A12)
		float CameraFlySpeed = 5.0f;                      // m/s
		float CameraOrbitSensitivity = 0.25f;             // deg/px
		float SnapTranslation = 0.5f;                     // m
		float SnapRotation = 15.0f;                       // deg
		float SnapScale = 0.1f;                           // Scale factor step
		uint64_t PlaySeed = 0;                            // 0 = the command's default seed
		bool RunTestsInPlay = false;                      // Toolbar Play passes RunTests: true (Arch D90)
		std::string PlayerRuntime;                        // Export runtime override (Arch §15)
		std::string GPU = "auto";                         // Restart; --gpu wins
		bool Validation = false;                          // Restart; --validation wins
		std::vector<std::string> RecentProjects;          // Absolute UTF-8 paths, newest first, at most 10
		std::string LastDialogDirectory;
		uint32_t LayoutVersion = 0;                       // §8.1
	};

}
```
An invalid file is renamed `EditorPreferences.invalid.json` and defaults apply, with one warning.

### 9.2 `EditorState` (`<project>/.onyx/EditorState.json`, gitignored scratch)
```json
{
	"Camera": {
		"OrbitDistance": 9,
		"Position": [0, 4, 8],
		"Rotation": [-25, 0, 0],
		"VerticalFieldOfView": 60
	},
	"FormatVersion": 1,
	"OpenScene": "Assets/Scenes/Main.oxscene",
	"Selection": ["3f2a9c0d1e4b5a67"],
	"Type": "EditorState"
}
```
`Camera` holds the `viewport.get_camera` keys (Automation.md) plus `OrbitDistance`. Written atomically for the outgoing
project whenever the open project changes (GUI or agent), at exit and on device loss. Restored after `project.open`
through `OpenScene`, `Select` (missing UUIDs dropped) and `SetCamera`; an invalid file is ignored with a warning.
Other files: `<UserConfig>/Onyx/imgui.ini` (ImGui's own format, not an Onyx document) and
`<project>/.onyx/Recovery/<scene project path>.recovery.oxscene` (canonical scene JSON; untitled →
`Untitled.recovery.oxscene`).

## 10. Invariants
1. No command runs inside an ImGui frame (`Drain` asserts; `EditorApplication` brackets the frame).
2. Panels change editor state only through `EditorActions`; `Submit` takes an `EditorAction`, never a command name.
3. One gesture = at most one undo entry; at most one interaction is open; every interaction ends no later than the
   frame in which its widget disappears.
4. Panels keep UUIDs and asset handles across frames, never `Entity` handles, pointers or iterators (Arch §7).
5. Everything shown about the project comes from `EditorContext`; view-only state never changes a command result.
6. The GUI changes project content only through commands; it writes directly only imgui.ini,
   `EditorPreferences.json`, `.onyx/EditorState.json` and `.onyx/Recovery/`.
7. A texture passed to `ImGui::Image` stays alive until that frame's ImGui pass is recorded.
8. A pick applies only if it is the newest request and its entity still exists.
9. GUI timers (toasts, gestures, tooltips) use the frame delta, fixed in tests, never the wall clock.
10. `OnyxPlayer` contains none of this; the exporter packs only `Engine/Shaders/Onyx/**` (RHI.md §13).

## 11. Threading
- Everything here runs on the main thread (Arch §6, D3): ImGui, ImGuizmo, GLFW calls, panels, overlay recording,
  `GUICommandQueue`, file dialogs, PNG encoding for window screenshots.
- Other threads reach the GUI only through thread-safe types: `AutomationServer::Submit` plus the `glfwPostEmptyEvent`
  wake-up (Auto §5), and the log ring, which `ConsoleModel` reads through its cursor.
- No GUI worker threads: imports block after a one-frame busy overlay (Arch §6); exports run as jobs whose progress the
  GUI reads from `EditorContext` each frame.

## 12. Error handling
| Condition | Behaviour |
|---|---|
| A GUI command fails | Logged once (Warn: action, command, error), 5 s toast, `onDone` gets the error; a field shows it as a tooltip; the target is unchanged |
| A command fails mid-drag | The drag continues; `EndInteraction(true)` commits what applied |
| Project refused: live EditorSession.json of another process (`project.open` returns Conflict, §15) | The dialog shows the owner pid; with `--project`, a stderr line and exit 3 (Arch §12.2) |
| GPU initialization fails | stderr and log line, exit 3; when launched without a console also Platform's `ShowErrorDialog` (Core.md §3.3) |
| Device lost (`OnDeviceLost`, RHI.md §5.2) | Commit the open interaction, serialize the dirty edit scene to `.onyx/Recovery/` (CPU only; GPU calls are no-ops by then), write EditorState, remove the session file, log Critical, exit 3 (Arch §7) |
| Recovery files at project open | Per file: Restore (`RestoreRecovery`; replaces the saved version), Discard (deletes the scratch file), Later |
| Invalid imgui.ini, EditorPreferences or EditorState | Defaults and one warning (§8.1, §9) |
| Missing font or overlay SPIR-V | ImGui's embedded font, or that overlay disabled; one error; the editor stays usable |
| Picking readback fails | No selection change, one warning |
| `Source: Window` while minimized or headless | `Unsupported` (1008) with a hint to use `Game` or `Editor` |

## 13. Platform notes
| Topic | Windows | macOS | Linux |
|---|---|---|---|
| Primary modifier, labels | Ctrl, "Ctrl+S" | Cmd, "Cmd+S" (`FormatShortcut`) | Ctrl, "Ctrl+S" |
| Content scale | Per monitor (GLFW scale-to-monitor); restyle on change | 1.0; Retina through framebuffer scale | X11 `Xft.dpi`; Wayland as macOS |
| Mouse | Alt alone does not open the window menu (GLFW keyboard-menu hint off) | No MMB on trackpads: Alt+Cmd+LMB pans; Ctrl+click is a right click | — |
| Quit, delete keys | Window close; Delete | Cmd+Q → close request → unsaved dialog; Backspace also deletes | Window close; Delete |
| File dialog | Drive roots; UTF-8 ↔ wide only in `Platform` | `/Volumes` | `/` |
| Process | Console-subsystem exe; `Console::DetachIfSoleOwner()` when launched alone (Auto §5, Core.md §3.3) | A plain executable, not an `.app`, in v1 (Arch §3.1), started from a terminal, an agent or MCP; GPU startup failures also use `ShowErrorDialog` | X11 locally; Wayland in release CI (Arch §3.2) |

## 14. Exposure
- **Automation.** The GUI adds no command. It implements `viewport.screenshot {Source: Window}` through the
  `IWindowCapture` interface that WP 11.0 freezes with `EditorContext::SetWindowCapture`/`GetWindowCapture()`: WP 11.1
  implements and installs it, and 11.2's `ViewportCommands.cpp` calls it (null headless → `Unsupported`); and
  `viewport.pick` (`PickingService::PickNow`). `Source: Editor` renders the scene view with the GPU overlays its
  `Overlays` param selects (Renderer.md §21; the grid from Phase 6, colliders and physics bodies from Phase 8; defaults:
  grid on, colliders of the selection) but without ImGui icons or the gizmo; `Source: Window` shows
  exactly what the human sees. Agent work reaches the human through toasts, the journal panel and live panels;
  `editor.select` drives the GUI selection, and agents never depend on it (Auto §4.1).
- **Lua.** None; scripts run only inside play sessions (Arch §11).

## 15. Risks and requests

| Risk | Mitigation |
|---|---|
| ImGui hover and ImGuizmo activation interplay | The viewport is an `ImGui::Image`; a test drags a real gizmo through injected input |
| DockBuilder is internal API without a stability promise (`imgui_internal.h:4001`) | Confined to `EditorLayout.cpp`; re-verified at every ImGui bump |
| No ImGui Test Engine (not pinned) | Own IO driver over the public `ImGuiIO::Add*Event` API; CPU GUI tests with a null texture backend that completes the RHI §8.1 protocol (atlases build without a device: `imgui_draw.cpp:4005`) |
| Window golden drift (Mesa, fonts) | Rendering §12 tolerances; volatile text (timers, GPU name) is never visible in the default layout |
| Windows and macOS input conventions untested here | §13 by review; the `editor` label's CPU GUI tests (shortcut formatting, panels, gizmo drags) run in the `windows` and `macos` CI jobs from the Phase 11 gate (Arch D108); a failure is fixed at that gate or recorded in a `KI-11-<n>` file that the user accepts as `NotVerified` |

| Request | Resolution (WP 1.5, `docs/Decisions.md`) |
|---|---|
| ImGuizmo gets a standard-Z twin projection (§6.2) | Arch §13.1 |
| `GUICommandQueue::Drain()` runs before `automation.Pump` | Arch §5 frame order and D11 |
| `EditorPreferences` and `EditorState` document types | Arch §8.2 Type list |
| Recovery files live in `.onyx/Recovery/` (next to the scene under `Assets/` the registry would scan them) | Arch §7 |
| `OnyxEditor/Resources/Layouts/` has no content (code-built DockBuilder layout) | Dropped from Arch §2 and Roadmap 11.1 |
| WP 11.0 also freezes `OE/App/{EditorApplication,EditorGUI,GUICommandQueue,EditorPreferences,EditorState,EditorLayout,EditorStyle,EditorFonts,WindowCapture}.h` and `T/Support/EditorGUI*.h`; 11.1 implements the harness; 11.5 owns `T/GPU/EditorGUI/**`; 6.5's `OE/Overlays/Grid*`, `OESh/Overlays/Grid*`, `OE/Viewport/Headless*` and 8.4's `OE/Viewport/ColliderLines*` stay outside 11.0's freeze and transfer to 11.2 (revision round 2) | Roadmap Phase 11 |
| Interactions accept any undoable command, restore on cancel in Play and Simulate without an undo entry, record nothing without net change; the Busy timeout reads an injectable clock; `scene.set_parent` takes `SiblingIndex`; `project.open` refuses a live foreign session with `Conflict`; `scene.new`/`scene.open` take `Discard`; `EditorContext` has the §3.1 const accessors | Automation.md §3.4, §7, §8, §10.3 |
| A vetoable window close; the editor camera reads ImGui's IO | Core.md §3.4, §7 |
| `EntityID` = EnTT entity index + 1 with `Scene::GetEntityIndex` and `FindEntityByIndex` | Arch §13.3, Scene.md §5 |
| `DecomposeTransform` also serves gizmo drags (§6.2) | Scene.md §5.1 |
| The macOS editor is a plain executable in v1 | Arch §3.1 |

## 16. Tests

**Seams.** CPU GUI harness (`editor` label, OnyxEditorTests): the Phase 4 headless `EditorFixture` + `GUICommandQueue` +
`EditorGUI` on an ImGui context with a null texture backend, DisplaySize 1280×720, DeltaTime 1/60 and an IO driver
injecting mouse and key events; panels are built, nothing is rendered. GPU fixture (`gpu`, `golden`):
`EditorApplication` on GLFW Null + lavapipe with validation (Arch §16.2). Suite `TEST_SUITE("Editor")`.

| Case | Kind | Proves |
|---|---|---|
| "EditorActions: every entry maps to a registered command" · "every action's exemplar validates against its command schema" · "every panel action yields the expected journal entries" (table-driven; an action without an exemplar fails) · "view-only state changes leave the journal and SceneRevision unchanged" | CPU | Mapping, journal, key names, §4.3 |
| "GUICommandQueue: commands run only at Drain, in order, continuations first" · "an interaction not kept alive is committed at EndFrame" | CPU | §3 |
| "Toolbar: Play sends Paused false and RunTests false, and RunTests true with the RunTestsInPlay preference" (`T/Editor/App/`, WP 11.1, with the `EditorPreferences`, `EditorState`, `EditorStyle` and `FormatShortcut` cases below) | CPU | §4.2, Arch D90 |
| "GizmoController: IsUsing edges make one Begin/End pair, and Esc ends with commit=false and suppresses until release" · "multi-selection rules" · "Euler continuity across plus or minus 180 degrees" | CPU | §3.2, §6.2 |
| "Gizmo: a translate drag makes exactly one undo entry" · "Esc restores the pre-drag transform" (real ImGuizmo, injected drag) · "Alt+LMB orbits without activating" · "an entity behind the camera shows no gizmo" | CPU | Acceptance, §6.2 |
| "Gizmo: drags on an instantiated glTF model root" (`T/Editor/Gizmo/`, WP 11.2; the real ImGuizmo with injected drags on the root of a three-node model instantiated with `scene.instantiate`): translate unsnapped and snapped to 0.5 m, rotate snapped to 15°, scale, each in World and Local space, give the expected local `Transform` within 1e-4 (computed from the drag's start and end rays and §6.2's rules); the children's world transforms equal root world × their unchanged local transforms; each drag makes exactly one undo entry, and undo restores the root byte-identically | CPU | Acceptance (Roadmap Phase 11), brief: "gizmo to position them" |
| "Inspector: a slider drag makes exactly one undo entry" · "Esc and right-click restore the value" · "a color drag stores sRGB unchanged" · "a cross-field violation leaves the scene unchanged" · "Add Component disables a second collider" | CPU | Acceptance, §5 |
| "FieldDrawerRegistry: every field of every component, ProjectSettings, MaterialAsset, import settings and EditorPreferences has a drawer" | CPU | Coverage |
| "Inspector: every field of every component commits through its drawer" (table-driven over the registry; each value from `NonDefaultValues.h` is committed through the drawer's IO-driven edit, producing exactly one `scene.set_components` journal entry with origin `GUI` and the stored value equal to the input) | CPU | Acceptance (Roadmap Phase 11: inspector for every component) |
| "ContentBrowser: ImportAssets from the button and from a simulated OS FileDropEvent imports into the current folder" (a `.gltf` with its `.bin` and texture, a PNG; one `asset.import` journal entry with origin `GUI` each; the registry lists the sub-assets) | CPU | Acceptance (asset import in the GUI) |
| "HotReload: a script rewritten on disk during GUI Play is detected by polling, journals one GUI asset.refresh and runs OnReload with fields kept" (`T/GPU/EditorGUI/`, the real `PollForChanges`, injected file time) | GPU | Acceptance (hot reload in the editor, Arch §9.3, §11.4) |
| "HierarchyModel: scene order, filter keeps ancestors, range selection, drop index, cycles refused" · "ContentBrowserModel: order, unique names, rename validation" · "ConsoleModel: filters, Dropped, click targets" | CPU | §5 |
| "EditorCamera: orbit keeps the focus, pan tracks the cursor (1e-4), clamps, and viewport camera round trip" · "Picking: an icon within 12 px wins, nearest to the camera" | CPU | §6 |
| "EditorPreferences, EditorState: canonical round trip, invalid files fall back, and LayoutVersion mismatch applies the default layout" · "EditorStyle: rescaling is idempotent" · "FormatShortcut: Cmd+S on macOS, Ctrl+S elsewhere" | CPU | §8, §9 |
| "CoEditing: an agent edit over TCP appears in the inspector" (a recording drawer decorator observes the drawn value) | CPU + TCP | Acceptance |
| "CoEditing: an agent undo with a stale ExpectedRevision after a human edit fails with Conflict" · "a GUI undo queued behind a revision-changing GUI command fails with Conflict" | CPU + TCP | Acceptance |
| "CoEditing: an agent mutation during a human drag returns Busy after 2 s, while reads proceed" (injectable clock) · "an agent destroys the inspected entity, and selection revalidates" | CPU + TCP | Acceptance, robustness |
| "CoEditing: an OnyxEditor mcp client started in the repository root opens Games/<X> held by the GUI editor, attaches, and its scene_set_components edit appears in the inspector" (Arch D70; a child `OnyxEditor mcp` with `CLAUDE_PROJECT_DIR` = the repository root) | GPU + MCP | Acceptance |
| "Picking: the entity at a known pixel after MaxFramesInFlight frames, background -> none, and a 1-px line inside the 5x5 block" · "an icon hit issues no GPU pick" · "viewport.pick equals the GUI pick" · "Overlays: binding reflection of every overlay shader" | GPU | Acceptance, Arch §13.3 |
| Goldens `Editor/Grid`, `Editor/SelectionOutlineVisibleAndOccluded`, `Editor/ColliderAndLightLines` (256², `Test` preset, Rendering §12) | Golden | Acceptance |
| "EditorGUI: smoke 300 frames" (`T/GPU/EditorGUI/`): every panel open; create, select, injected gizmo and inspector drags, undo, redo, play, pause, step, stop, one agent command, every view-only toggle; zero validation messages and error logs; the journal equals the expectation; after stop, the canonical edit scene, `SceneRevision`, both undo stacks and the dirty flag equal their pre-play values (Runtime.md §15's PlaySession check, repeated in the GUI) | GPU | Acceptance |
| Golden `EditorWindow/DefaultLayout`: 1280×720, scale 1.0, Feature Test scene with a mesh selected, `viewport.screenshot {Source: Window}` at frame 240 | Golden | Acceptance |
| "EditorGUI: GUI-editor play.step equals the headless editor at every Feature Test checkpoint" (`T/GPU/EditorGUI/`, `EditorApplication` on GLFW Null with `AudioDevice = false` (Audio.md §5.1); seed 1234, the Feature Test input script attached once, session viewport 640×360 in a game panel of another size, letterboxed) | GPU | Arch §14 parity, Runtime.md law L5, Testing.md §5.3 |
| Scenario `T/Scenarios/GUI/HeadlessViewport.jsonl`: `viewport.pick` returns the expected entity; `Source: Window` → 1008 | Scenario | Headless parity |

| Roadmap Phase 11 acceptance | Cases |
|---|---|
| Goldens: grid, selection outline (visible and occluded), collider and light lines | `Editor/*` goldens |
| Picking numeric test; icon picking before GPU picking | Picking cases |
| One undo entry per gizmo drag and per inspector slider drag; Esc restores | Gizmo and Inspector cases |
| Translate (snapped and unsnapped), rotate and scale drags on a glTF model root, World and Local; children follow | "Gizmo: drags on an instantiated glTF model root" |
| Every `EditorActions` entry maps to a registered command; panel actions yield the expected journal entries | EditorActions cases |
| GUI smoke test, 300 frames on GLFW Null + lavapipe, every panel, zero validation messages and errors | "EditorGUI: smoke 300 frames" |
| The `Window` screenshot of the default layout matches its golden | `EditorWindow/DefaultLayout` |
| Co-editing: agent edit visible; undo honours ExpectedRevision; Busy after 2 s; an MCP client from the repository root attaches | CoEditing cases |
| Inspector commits every field of every component through its drawer | "Inspector: every field of every component commits through its drawer" |
| Asset import from the button and an OS drop | "ContentBrowser: ImportAssets ..." |
| GUI hot reload during Play | "HotReload: a script rewritten on disk during GUI Play ..." |

Manual verification (Roadmap): open a project, drop in a glTF, place it with gizmos, add a script, play, pause, step,
stop, then undo everything.
