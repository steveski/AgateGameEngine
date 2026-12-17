# Onyx Design: Scene, Components and Serialization

Status: Phase 1 design (WP 1.4), 2026-12-01. Refines `docs/Architecture.md` (authoritative, `Arch §x`) and
`docs/Roadmap.md` Phase 3 (WP 3.0 headers, 3.3 scene core, 3.4 reflection and serialization) and never contradicts
them; needed changes go to the orchestrator for `docs/Decisions.md`. Research: `Sim` (SimulationScripting), `Assets`
(AssetsAndBuild), `Auto` (Automation); EnTT paths are relative to `.cache/research/entt/src/entt/`; `O/` =
`Onyx/Source/Onyx/`.

## 0. Decisions

| # | Decision | Rationale |
|---|---|---|
| S1 | Components are aggregates (public fields with defaults; no constructors, bases or methods), listed once in a compile-time `AllComponents` that builds name-sorted `ComponentDescriptor`s | Designated initializers; arity-based completeness test; serializer, commands, Lua, inspector and tests share one table (Arch D4) |
| S2 | `Scene` owns no UUID generator; callers pass UUIDs or a `UUIDGenerator&` | Edit-time and session generators differ (Arch §7); the session one outlives scene switches |
| S3 | `RelationshipComponent` holds UUIDs; `SetParent` is its only mutator; the scene keeps an ordered root list | Parent and children cannot disagree; sibling order is file order (Arch §10.2) |
| S4 | Traversals are iterative; world transforms are recomputed in full on request (no dirty flags) | A 100,000-deep chain cannot overflow any stack (8 MiB everywhere, Arch §3.1); fewer moving parts |
| S5 | `Destroy`, `RemoveComponent` and `SetActive` always pass one request queue: held while deferring, else flushed at once | One code path; EnTT forbids removal during iteration (Sim §2); explicit flush points (Arch §5) |
| S6 | One `SceneObserver` (implemented by `SceneRuntime`) hears every structural change; EnTT signals are unused | A defined order for OnDestroy → End contacts → body removal (Arch §5) |
| S7 | Reading builds a fresh `Scene` and discards it on any error (≤ 50 collected) | No partially loaded scene escapes |
| S8 | A `Prefab` is a validated template `Scene`; instantiate, duplicate and undo restore copy subtrees through descriptors | Parse once, spawn many; one remapping path |
| S9 | `ScriptFieldType` (the Arch §11.2 list) lives in `Components.h`; the Script module supplies the resolver | Scene stays below Script (Arch §4); one type list everywhere |
| S10 | Production documents start at `FormatVersion` 1 without steps; Core's runner (Arch D37) is proven by its test-only `MigrationTest` type, and the scene reader by an injected step | No invented history; every later step ships fixtures (Arch §8.2) |
| S11 | Enums shared with the Renderer (`CameraProjection`, `ExposureMode`, `Tonemapper`, `TextAlignment`) come from `Core/RenderTypes.h` (Arch D30); `BodyType` stays here | One declaration per enum; Renderer cannot include Scene |
| S12 | glTF data arrives converted (`ModelData`, Arch D35); `InstantiateModel` maps records one to one | One conversion, at import, deterministic in the cooked bytes |

## 1. Scope and files

Scene owns the EnTT wrapper, `Entity`/`Scene`, hierarchy, scene order, world transforms, active state, tags, the
structural-change queue, every component and its `DescribeType`, `ComponentRegistry`, scene and prefab writing,
reading and migration, prefab, duplicate and model instantiation, and `ProjectSettings` (Runtime module).
**Non-goals:** systems (bodies, voices, script instances and rendering react through `SceneObserver`, Arch D9, D10);
file I/O (callers use Platform's VFS and atomic writes); undo, selection and revisions (editor); live prefab links and
nested overrides (Arch §1); additive or streamed scenes; EnTT groups, snapshots and signals.

| WP 3.0 header (`O/Scene/`) | Implementation (WP) |
|---|---|
| `EnTT.h`, `Components.h`, `ComponentRegistry.h` | `ComponentTypes.cpp` (every `DescribeType`), `ComponentRegistry.cpp` (3.4) |
| `Entity.h`, `Scene.h`, `SceneObserver.h`, `TransformMath.h` | `Scene`, `Entity`, `Hierarchy`, `TransformSystem`, `ActiveState`, `DestroyQueue` `.cpp` (3.3) |
| `SceneSerializer.h`, `SceneMigrations.h` (step tables of Scene, Prefab and Project; the runner is Core's), `Prefab.h`, `PrefabLibrary.h`, `ModelInstantiation.h`; `O/Runtime/ProjectSettings.h` | Same-named `.cpp` (3.4); `Prefab.cpp` also defines `Scene::Instantiate`/`DuplicateEntity`, `ModelInstantiation.cpp` `Scene::InstantiateModel` |

## 2. EnTT rules (Sim §2)

- `Onyx/Scene/EnTT.h` is the only engine path to EnTT (lint, Arch §4; the vendor smoke source, a separate executable, is
  lint L4's one exemption), so every engine TU sees one configuration. Default 32-bit `entt::entity` (20 index bits);
  `Scene::MaxEntities` = 1,000,000 stays below the limit.
- Views only, never groups, and no scene mutation inside a view loop. Views iterate newest-first
  (`entity/sparse_set.hpp:39-40`), so they serve order-free work; simulation, files and hashes use scene order or the
  runtime's creation order (Arch §14).
- `try_get`/`all_of` on unchecked data; `get` only for core components or right after a check. No component pointer or
  reference survives a structural change or a frame (swap-and-pop); Lua proxies re-resolve per access (Sim §3.6).
- Empty components (`Disabled`, `InactiveInHierarchy`, `AudioListener`) have no instances under the empty-type
  optimisation: `get` returns `void` and `try_get` does not compile (`entity/component.hpp:25`,
  `entity/storage.hpp:789,887`), so `GetComponent`/`TryGetComponent` `static_assert` a non-empty type.

```cpp
#pragma once
// The only engine include of EnTT (Arch §4). ENTT_ASSERT_CONSTEXPR defaults to ENTT_ASSERT and runs inside constexpr
// functions (core/bit.hpp:45), so OX_CORE_ASSERT must expand to a constexpr-compatible statement.
#include "Onyx/Core/Assert.h"

#define ENTT_USE_ATOMIC
#define ENTT_ASSERT(condition, message) OX_CORE_ASSERT(condition, message)

#include <entt/core/type_info.hpp>
#include <entt/entity/registry.hpp>
```

## 3. Components

### 3.1 Naming and registration (Arch §10.1)

- Component name = C++ type name minus `Component` = JSON key = Lua property (`entity.RigidBody`, Arch §11.3); field
  names = member names; PascalCase; acronyms upper case (`UIText`, `EV100`, `ID`); enums serialize by value name;
  inspector labels split words before capitals, keep acronyms and append the unit ("Vertical Field Of View (deg)").
- Registration asserts PascalCase (`^[A-Z][A-Za-z0-9]*$`), uniqueness (components, fields per type, enumerators per
  enum) and `Name + "Component"` = the last `::` segment of `entt::type_name<T>` (`core/type_info.hpp:125`, MSVC's
  `struct ` stripped). "Field name = member name" is not checkable at run time in C++20, so a lint requires `X = Y` in
  each `.Field("X", &T::Y` (`Scripts/CheckFiles.py` rule F8, Arch §10.1). A field named like its enum type is declared
  with the qualified type (`Onyx::BodyType BodyType`): GCC rejects the unqualified form (`-Wchanges-meaning`, verified
  with GCC 16.2; CodeStyle §1).
- Suggestion-only `Synonyms` (Core.md §2.6) feed did-you-mean messages and are never accepted as keys: Transform
  `Translation` {Position, Location}, `Rotation` {Orientation, EulerAngles}, `Scale` {Size}; Camera
  `VerticalFieldOfView` {FieldOfView, Fov}, `NearClip` {Near, NearPlane}, `FarClip` {Far, FarPlane}; RigidBody
  `BodyType` {Type, MotionType}; AudioSource `Clip` {Sound}; UIText `FontSize` {Size}. `Postion` is OSA distance 1 from
  `Position`, so the Arch §8.2 example suggests `Translation`.

### 3.2 Component table (verbatim copy of Arch §10.3)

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

Each field declares its unit with `Units` (§3.5) as the short symbol of this table: `m`, `kg`, `deg`, `lux`, `cd`,
`cd/m²`, `EV`, `px` for reference pixels, `em`, and `texels` for the two `ShadowNormalBias` fields, whose bias the table
gives in shadow texels; ranges without a unit (`Friction`, `Rolloff`) declare none (docs/Decisions.md, WP 3.4, V-ae).

### 3.3 Refinements (values Arch §10.3 leaves open)

- **Ranges** are in the table (the WP 1.5 review moved this document's refinements into Arch §10.3), as are the
  finite-value fields, the first-wins warnings and the whole-component validation rule.
- **Colors:** channels in [0, 1] (sRGB, Arch D15); readers also accept `"#RRGGBB"` (color3, or color4 with alpha 1) and
  `"#RRGGBBAA"` (color4); writers emit arrays. **Strings:** well-formed UTF-8 without control characters, which are
  Unicode's Cc (U+0000–U+001F and U+007F–U+009F; `UIText.Text` allows `\n`), checked by one Scene-internal function
  that `ValidateEntityName`, `ValidateTag` and every descriptor read share: `Utils::ValidateSceneString` with a
  `SceneStringRule` (`O/Scene/Internal/Core/SceneStringRule.h`, WP 3.3), a strict RFC 3629 decoder that rejects
  truncated sequences, overlongs, surrogates and values above U+10FFFF, counts code points and rejects Cc controls,
  except U+000A where the rule's `AllowsLineFeed` is set; it is pure and never logs, and its error carries the caller's
  code and pointer and names the first bad byte's offset, the control as `U+XXXX` at its offset or the count against
  the bound (docs/Decisions.md, WP 3.3, S-i); the JSON Schema subset has no `pattern` (Arch D39), so each such field's
  `description` states the rule (Automation.md §2.2); lengths count Unicode code points (Arch D39): `Name` 1–256, tags
  1–64 and unique per entity (schema `minLength`, `maxLength`, `uniqueItems`); `RigidBody.Layer` names a project layer
  (§9).
- **Cross-field rules** (`TypeBuilder::Constraint`, Core.md §2.6): `FarClip > NearClip`; `InnerConeAngle <
  OuterConeAngle`; auto-exposure min ≤ max; `MaxDistance ≥ MinDistance`; `MeshCollider.IsTrigger` requires `Convex`; a
  Dynamic body keeps a free axis; every `|Scale|` component ≥ 1e-6.
- **Asset types:** Mesh (`MeshRenderer.Mesh`, `MeshCollider.Mesh`), Material, Environment, Font, Texture
  (`UIImage.Texture`), Script, AudioClip. Malformed text or a wrong type is a read error; documents keep an unknown
  well-formed handle with a warning (fallback at run time, Arch §9.3), and it fails `project.validate`; a path that
  names no registered asset is `NotFound` at its pointer (Assets.md §2.4).
- **Every data entry path validates before storing** (JSON, merge patches, Lua writes, commands), cross-field rules
  included; a rejected Lua write names the conflict ("NearClip 2000 must be below FarClip 1000; set FarClip first").
  Engine C++ writes fields directly and keeps the rules; tests check them with `ComponentRegistry::Validate`.

### 3.4 `Components.h`

```cpp
namespace Onyx {

	// CameraProjection, ExposureMode, Tonemapper and TextAlignment come from Onyx/Core/RenderTypes.h (Arch D30).
	enum class BodyType : uint8_t { Static = 0, Dynamic, Kinematic };
	// Declared type of a script property (Arch §11.2); shared with the Script module.
	enum class ScriptFieldType : uint8_t
	{
		Unknown = 0, Number, Integer, Boolean, String, Vec2, Vec3, Vec4, Color, Entity, Asset
	};
	// Declared type of a script field from the script's Properties; supplied by the Script module (Phase 9). While it
	// is empty, Script.Fields are neither type-checked nor remapped (§6.2, §7).
	using ScriptFieldTypeResolver = std::function<ScriptFieldType(AssetHandle script, std::string_view field)>;

	// Core components: on every entity; serialized as the entity-level keys ID, Name, Parent and Active (§6.1).
	struct IDComponent
	{
		UUID ID = {}; // Immutable identity; never null.
	};
	struct NameComponent
	{
		std::string Name = "Entity"; // Display name; not unique.
	};
	struct RelationshipComponent
	{
		UUID Parent = {};                // Null for roots.
		std::vector<UUID> Children = {}; // Derived; sibling order equals file order.
	};
	struct DisabledComponent {};    // Present iff the entity's own Active flag is false.
	// Derived and never serialized (Arch §10.2).
	struct WorldTransformComponent
	{
		glm::mat4 Matrix = glm::mat4(1.0f); // ParentWorld · T · R · S as of the last UpdateWorldTransforms().
	};
	struct InactiveInHierarchyComponent {}; // Present iff the entity or an ancestor has DisabledComponent.

	// ... the 20 component structs of the table below, then:
	template<typename... Component>
	struct ComponentList {};
	// Every serialized component, in Arch §10.3 order. A new component = struct + DescribeType + entry here.
	using AllComponents = ComponentList<TransformComponent, CameraComponent, MeshRendererComponent,
		DirectionalLightComponent, PointLightComponent, SpotLightComponent, EnvironmentComponent, PostProcessComponent,
		UITextComponent, UIImageComponent, RigidBodyComponent, BoxColliderComponent, SphereColliderComponent,
		CapsuleColliderComponent, CylinderColliderComponent, MeshColliderComponent, ScriptComponent,
		AudioSourceComponent, AudioListenerComponent, TagComponent>;
	// Also the lists CoreComponents and ColliderComponents and the ComponentList helpers ContainsComponent,
	// GetComponentCount, GetComponentIndex and IsSceneComponent; Components.h states their contracts.
	// TransformComponent::MinimumScale = 1e-6: readers reject a smaller |Scale| component, and decomposition (§5.1)
	// and model instantiation (§8) clamp to it.

}
```

Each row below is one aggregate in `Components.h`, written like the core structs above: the type documentation as the
comment above `struct <Name>Component`, Allman braces, members in the listed order, one per line, each with the listed
default member initializer (`= {}` for an empty default, CodeStyle §4) and its documentation as its trailing comment.
These sentences are the `Documentation` strings (inspector tooltip, schema `description`, LuaLS comment); units, ranges
and rules come from §3.2–§3.3. "+ layout" and "+ collider tail" append the members of the two helper rows, in their
order. The three string fields end their sentences with §3.3's control-character rule, which the schema `description`
has to state, since the JSON Schema subset has no `pattern` (Arch D39); a sentence too long for a trailing comment
stands above its member (docs/Decisions.md, WP 3.4, V-b).

| Struct: type documentation | Members (`C++ declaration`: documentation) |
|---|---|
| `TransformComponent`: Position, orientation and size relative to the parent. | `glm::vec3 Translation = { 0.0f, 0.0f, 0.0f }`: Position relative to the parent. `glm::vec3 Rotation = { 0.0f, 0.0f, 0.0f }`: Euler angles, applied about X, then Y, then Z. `glm::vec3 Scale = { 1.0f, 1.0f, 1.0f }`: Size factor per local axis; negative values mirror. |
| `CameraComponent`: Viewpoint; the first active Primary camera in scene order is the game camera. | `CameraProjection Projection = CameraProjection::Perspective`: Perspective or orthographic projection. `float VerticalFieldOfView = 60.0f`: Vertical angle seen by a perspective camera. `float OrthographicSize = 10.0f`: Full height of the view volume of an orthographic camera. `float NearClip = 0.1f`: Distance to the near clipping plane. `float FarClip = 1000.0f`: Distance to the far clipping plane; greater than NearClip. `bool Primary = true`: Candidate for the game camera. |
| `MeshRendererComponent`: Draws a mesh with per-submesh materials. | `AssetHandle Mesh = {}`: Mesh to draw; null draws nothing. `std::vector<AssetHandle> Materials = {}`: Material per submesh; a missing or null entry uses the mesh's own. `glm::vec4 Tint = { 1.0f, 1.0f, 1.0f, 1.0f }`: Multiplies base color and alpha of this instance. `bool CastShadows = true`: Renders into shadow maps. `bool ReceiveShadows = true`: Receives shadows from other objects. `bool Visible = true`: Draws the mesh; false hides it without deactivating the entity. |
| `DirectionalLightComponent`: Sun-like light shining along the entity's −Z axis. | `glm::vec3 Color = { 1.0f, 1.0f, 1.0f }`: Light color. `float Intensity = 100000.0f`: Illuminance on surfaces facing the light. `bool CastShadows = true`: Casts cascaded shadows; only the first such light in scene order does. `float ShadowDistance = 100.0f`: Distance from the camera covered by the shadow cascades. `float ShadowDepthBias = 2.0f`: Slope-scaled depth bias against shadow acne. `float ShadowNormalBias = 1.0f`: Offset of shadow lookups along the surface normal. |
| `PointLightComponent`: Light emitted equally in all directions from the entity's position. | `glm::vec3 Color = { 1.0f, 1.0f, 1.0f }`: Light color. `float Intensity = 1000.0f`: Luminous intensity. `float Range = 10.0f`: Distance at which the light's influence ends. |
| `SpotLightComponent`: Cone of light shining along the entity's −Z axis. | `glm::vec3 Color = { 1.0f, 1.0f, 1.0f }`: Light color. `float Intensity = 1000.0f`: Luminous intensity inside the inner cone. `float Range = 10.0f`: Distance at which the light's influence ends. `float InnerConeAngle = 30.0f`: Half-angle of the full-intensity cone. `float OuterConeAngle = 45.0f`: Half-angle at which the light has faded out. `bool CastShadows = false`: Renders a shadow map for this light. `float ShadowDepthBias = 2.0f`: Slope-scaled depth bias against shadow acne. `float ShadowNormalBias = 1.0f`: Offset of shadow lookups along the surface normal. |
| `EnvironmentComponent`: Sky and image-based lighting; the first active one in scene order is used. | `AssetHandle EnvironmentMap = BuiltinAssets::StudioEnvironment`: Sky and lighting source; null uses AmbientColor. `float Intensity = 30000.0f`: Luminance of the environment. `float Rotation = 0.0f`: Rotation of the environment about +Y. `bool ShowSkybox = true`: Draws the environment as the background. `glm::vec3 BackgroundColor = { 0.05f, 0.05f, 0.05f }`: Background when the skybox is hidden; ignores exposure. `glm::vec3 AmbientColor = { 0.5f, 0.5f, 0.5f }`: Constant ambient light when EnvironmentMap is null. |
| `PostProcessComponent`: Exposure, tonemapping, bloom and ambient occlusion of every view; the first active one in scene order is used. | `Onyx::ExposureMode ExposureMode = Onyx::ExposureMode::Manual`: Fixed exposure or automatic adaptation. `float EV100 = 15.0f`: Exposure value of manual exposure; higher is darker. `float ExposureCompensation = 0.0f`: Exposure offset in stops; positive values brighten. `float AutoExposureMinEV100 = 5.0f`: Lowest exposure value automatic exposure may choose. `float AutoExposureMaxEV100 = 17.0f`: Highest exposure value automatic exposure may choose. `Onyx::Tonemapper Tonemapper = Onyx::Tonemapper::PBRNeutral`: Curve that maps HDR values to the display. `float BloomIntensity = 0.04f`: Strength of the glow around bright areas. `bool AmbientOcclusion = true`: Darkens creases and contact areas. `float AmbientOcclusionRadius = 0.5f`: World-space radius of the occlusion search. |
| `UITextComponent`: Screen-space text; Transform is ignored. | `std::string Text = {}`: Text to draw; `\n` starts a new line, and no other control character (U+0000-U+001F, U+007F-U+009F) is allowed. `AssetHandle Font = BuiltinAssets::DefaultFont`: Font used to render the text. `float FontSize = 32.0f`: Em size in reference pixels. `glm::vec4 Color = { 1.0f, 1.0f, 1.0f, 1.0f }`: Text color and opacity. `TextAlignment Alignment = TextAlignment::Left`: Horizontal alignment of the lines. `float OutlineWidth = 0.0f`: Outline thickness; 0 disables the outline. `glm::vec4 OutlineColor = { 0.0f, 0.0f, 0.0f, 1.0f }`: Outline color and opacity. + layout |
| `UIImageComponent`: Screen-space image or solid rectangle; Transform is ignored. | `AssetHandle Texture = {}`: Image to draw; null draws a solid rectangle. `glm::vec4 Color = { 1.0f, 1.0f, 1.0f, 1.0f }`: Multiplies the image, or fills the rectangle without one. `glm::vec2 Size = { 100.0f, 100.0f }`: Width and height in reference pixels. + layout |
| (layout: appended to `UIText` and `UIImage`) | `glm::vec2 Anchor = { 0.0f, 0.0f }`: Viewport point the element is attached to, as a fraction from the top-left. `glm::vec2 Pivot = { 0.0f, 0.0f }`: Point of the element's own rectangle placed at the anchor, as a fraction. `glm::vec2 Position = { 0.0f, 0.0f }`: Offset from the anchor; +x right, +y down. `int32_t SortOrder = 0`: Draw order; higher draws on top, ties in scene order. `bool Visible = true`: Draws the element. |
| `RigidBodyComponent`: Simulated body; colliders on this entity and its children give it a shape. | `Onyx::BodyType BodyType = Onyx::BodyType::Dynamic`: Static never moves; Dynamic is simulated; Kinematic follows its Transform. `float Mass = 1.0f`: Mass of a dynamic body. `float Friction = 0.5f`: Friction coefficient of the body's surfaces. `float Restitution = 0.0f`: Bounciness: 0 absorbs impacts, 1 keeps all energy. `float LinearDamping = 0.05f`: Linear velocity damping c in dv/dt = −c·v. `float AngularDamping = 0.05f`: Angular velocity damping c in dω/dt = −c·ω. `float GravityFactor = 1.0f`: Multiplier on the project gravity. `std::string Layer = "Default"`: Physics layer name from ProjectSettings; no control characters (U+0000-U+001F, U+007F-U+009F). `glm::bvec3 LockTranslation = { false, false, false }`: Prevents motion along the world X, Y and Z axes. `glm::bvec3 LockRotation = { false, false, false }`: Prevents rotation about the world X, Y and Z axes. `bool ContinuousCollision = false`: Sweeps fast bodies so they cannot tunnel through thin geometry. `bool AllowSleeping = true`: Lets a resting body sleep until something wakes it. |
| `BoxColliderComponent`: Box collision shape. | `glm::vec3 HalfExtents = { 0.5f, 0.5f, 0.5f }`: Half the box size along each local axis. + collider tail |
| `SphereColliderComponent`: Sphere collision shape; needs uniform scale. | `float Radius = 0.5f`: Sphere radius. + collider tail |
| `CapsuleColliderComponent`: Capsule collision shape along local Y; needs uniform scale. | `float Radius = 0.5f`: Radius of the cylinder and its hemispherical caps. `float HalfHeight = 0.5f`: Half the height of the cylindrical part. + collider tail |
| `CylinderColliderComponent`: Cylinder collision shape along local Y; X and Z scale must match. | `float Radius = 0.5f`: Cylinder radius. `float HalfHeight = 0.5f`: Half the cylinder height. + collider tail |
| (collider tail: appended to the four shapes above) | `glm::vec3 Offset = { 0.0f, 0.0f, 0.0f }`: Shape center relative to the entity origin. `bool IsTrigger = false`: Reports overlaps through trigger callbacks instead of colliding. |
| `MeshColliderComponent`: Collision shape from a mesh asset. | `AssetHandle Mesh = {}`: Mesh to collide with; null uses the MeshRenderer's mesh. `bool Convex = false`: Uses the convex hull (at most 256 points); non-convex suits static and kinematic bodies. `bool IsTrigger = false`: Reports overlaps through trigger callbacks; requires Convex. |
| `ScriptComponent`: Runs a Lua script class on this entity. | `AssetHandle Script = {}`: Lua script asset; null runs nothing. `JSON Fields = JSON::object()`: Values of the script's Properties by name; undeclared names are kept. |
| `AudioSourceComponent`: Plays an audio clip, positioned at the entity when Spatial. | `AssetHandle Clip = {}`: Audio clip to play. `float Volume = 1.0f`: Linear gain. `float Pitch = 1.0f`: Playback speed and pitch multiplier. `bool Loop = false`: Restarts the clip when it ends. `bool PlayOnStart = false`: Starts playing when the entity starts in a runtime scene. `bool Spatial = true`: Attenuates and pans by position; false plays unattenuated in 2D. `float MinDistance = 1.0f`: Distance up to which the sound is not attenuated. `float MaxDistance = 50.0f`: Distance beyond which the sound gets no quieter. `float Rolloff = 1.0f`: Steepness of the inverse-distance attenuation. |
| `AudioListenerComponent`: Where the game hears from; the first active listener in scene order, else the primary camera. | None (empty struct) |
| `TagComponent`: Labels for lookups. | `std::vector<std::string> Tags = {}`: Labels found by `Scene.FindAllWithTag` and `scene.query`; unique per entity, without control characters (U+0000-U+001F, U+007F-U+009F). |

### 3.5 `DescribeType`

One `DescribeType` specialization per component and one `GetEnumNames` specialization per Scene-owned enum (`BodyType`,
`ScriptFieldType`; Core.md §2.6) in `ComponentTypes.cpp`; the Core enums that components and settings use
(`CameraProjection`, `ExposureMode`, `Tonemapper`, `TextAlignment`, `QualityPreset`) take Core's own specializations
(`Core/RenderTypes.h`, WP 2.2), never a second one; fields in declaration order, using exactly Core's builder: `Units`,
`Range`, `MinimumExclusive` (`> 0`), `Length` (code points), `Count`, `Unique`, `Color`, `AssetType(name)`, `Synonyms`
and `Required` per field, and `Constraint(rule, fields, predicate)` per type (the first named field gets the pointer;
the rule sentence joins the schema `description` and every error message). Asset fields are `AssetHandle` members (Arch
D32), so no modifier can confuse them with entity references. Rules that need project data run in the descriptor (§4).

```cpp
template<>
void DescribeType(TypeBuilder<RigidBodyComponent>& type)
{
	type.Name("RigidBody").Documentation("Simulated body; colliders on this entity and its children give it a shape.");
	type.Field("Mass", &RigidBodyComponent::Mass, "Mass of a dynamic body.").Units("kg").Range(0.001, 1.0e6);
	type.Field("Layer", &RigidBodyComponent::Layer,
			"Physics layer name from ProjectSettings; no control characters (U+0000-U+001F, U+007F-U+009F).")
		.Length(1, 32);
	// ... one line per field, in declaration order
	type.Constraint("A Dynamic body needs at least one unlocked axis.",
		{ "LockRotation", "LockTranslation", "BodyType" }, [](const RigidBodyComponent& body) {
			return body.BodyType != BodyType::Dynamic || !glm::all(body.LockTranslation)
				|| !glm::all(body.LockRotation);
		});
}
```

A rule names every field that its predicate reads, so the Dynamic-body rule lists `BodyType` after the two locks, and
its pointer stays at `LockRotation`, the first (docs/Decisions.md, WP 3.4, V-a).

## 4. Component registry (`ComponentRegistry.h`)

```cpp
namespace Onyx {

	// Type-erased operations on one component type, built once from AllComponents (thread-safe first use) and
	// immutable. Operations assert a valid Entity; data problems are reported, never asserted. Main thread.
	struct ComponentDescriptor
	{
		std::string_view Name;          // "RigidBody"
		const TypeInfo* Type = nullptr; // Fields, docs, units, ranges, JSON Schema
		bool Removable = true;          // False for Transform
		bool IsCollider = false;        // At most one collider per entity (Arch §10.4)
		bool FirstActiveWins = false;   // Environment, PostProcess, AudioListener: duplicates warn (§6.1)

		bool (*Has)(Entity entity) = nullptr;
		Result<void> (*Add)(Entity entity) = nullptr;    // Default value; InvalidArgument if present or a 2nd collider
		Result<void> (*Remove)(Entity entity) = nullptr; // Queued while deferring; InvalidArgument for Transform
		JSON (*ToJSON)(Entity entity) = nullptr;         // Canonical object with every field; asserts presence
		// Strict read of a whole object (missing fields take defaults); adds when absent; stores only a valid value;
		// errors go to context.Diagnostics at pointer + "/<Field>". ApplyMergePatch: RFC 7396 patch of a present
		// component (null resets a field, Script.Fields merges by key, arrays are replaced), validated in full first.
		bool (*FromJSON)(Entity entity, const JSON& value, const std::string& pointer,
			SceneReadContext& context) = nullptr;
		bool (*ApplyMergePatch)(Entity entity, const JSON& patch, const std::string& pointer,
			SceneReadContext& context) = nullptr;
		void (*Copy)(Entity source, Entity destination) = nullptr; // Any two scenes; adds when absent (§7)
	};

	class ComponentRegistry
	{
	public:
		static std::span<const ComponentDescriptor> GetAll();         // Ordinal name order
		static const ComponentDescriptor* Find(std::string_view name); // nullptr when unknown
		template<typename T>
		static const ComponentDescriptor& Get();
		// {"<Component>": object | null}: removals, then additions and patches, each in name order, validated on a
		// scratch entity first (all-or-nothing). Asserts !IsDeferring(); for commands and undo. Returns whether it was
		// applied; when a removal's callbacks destroy the entity, it ends there and returns true.
		static bool ApplyComponentsPatch(Entity entity, const JSON& patch, const std::string& pointer,
			SceneReadContext& context);
		static void Validate(Entity entity, SceneReadContext& context); // Tests and project.validate
	};

}
```

**Context rules** (in `FromJSON`, both patch paths and `Validate`): `RigidBody.Layer` ∈ `context.PhysicsLayers`; asset
references by the Arch §9.1 rule (paths become handles; type checks need `context.Assets`); one collider;
`Script.Fields` values are null, booleans, finite numbers, strings or arrays of 2–4 finite numbers, and with a resolver
each has the JSON form of its declared type (Scripting.md §5.2: an Integer is integral within ±(2^53 − 1), a `Vec2` to
`Vec4` exactly 2 to 4 numbers, a Color 4 numbers in [0, 1], `"#RRGGBB"` or `"#RRGGBBAA"`, an Entity a non-zero UUID or
null, an Asset a handle, a path that a registry resolves to its handle, or null), while an undeclared name is kept with
a warning naming the script (Arch §8.2; docs/Decisions.md, WP 3.4, V-e). They run only on an object that Core's strict
read accepted, as Core checks a type's Constraints only on a clean object, so an object with a range error does not
also report its unknown layer (V-f). Every content error, of a read and of both patch paths, carries `context.Code`
(V-j), and a warning about an unknown handle, an unknown held layer or an undeclared script field carries `NotFound`
(V-g). While it is `ParseError` (documents, `PrefabLibrary`, undo and redo restores), a well-formed handle that names
no registered asset is kept with a warning; with `InvalidArgument` (commands, Lua) it is a `NotFound` error only where
the caller's input supplies it: every reference of a `FromJSON` payload and, for `ApplyMergePatch` and
`ApplyComponentsPatch`, only the values that the patch sets, so a handle that a component already held keeps its
warning. A path that names no registered asset is `NotFound` under either code, and `Validate` reports every unknown
handle as `NotFound` (`project.validate`). A `RigidBody.Layer` that names no project layer follows the same split: it is
an error, with a "did you mean" suggestion and the project's layers in its hint, under `ParseError` always (a load
error, §9; `Validate` reports it too) and under `InvalidArgument` only where the input supplies `Layer`, while a layer
that the component already held is kept with a `NotFound` warning ("…; the layer is kept and physics treats it as
Default until the project defines it", Physics.md §8), so `{"Mass": 2}` succeeds on a body whose layer the project no
longer lists (V-ab). An undo or redo restore reads under `ParseError`, so it refuses such a held layer although the
command that it undoes succeeded with a warning; Phase 4's undo commands settle that case. `ApplyMergePatch` of a
component that the entity lacks returns false with one error at the component's pointer (V-h). When an observer
destroys the entity in a removal's callback, `ApplyComponentsPatch` stops, since nothing is left to add to, and returns
true, what it applied staying applied (V-i); an observer must not add or remove components of the entity being patched
(§5.3). **Law hooks:** `TEST_CASE_TEMPLATE` over `AllComponents` builds non-default values from `TypeInfo` (every field
changed, every enumerator visited) and exercises `ToJSON`, `FromJSON`, `Copy` and the schema validator. Removing an
absent component through a descriptor is a no-op, like an RFC 7396 `null`; the typed `Entity::RemoveComponent<T>`
asserts presence.

## 5. Entities and scenes (`Entity.h`, `Scene.h`)

`Entity` is a non-owning `{entt::entity, Scene*}` handle, valid until its entity is destroyed and never kept across
frames (Arch §7); Lua and RPC caches keep `EntityHandle {entt::entity Handle; UUID ID;}`, which `Scene::Resolve` accepts
only while both match, because EnTT versions wrap after 4095 recycles (Sim D8). `Scene` (main thread; not copyable:
copies go through JSON, Arch D5) holds an `entt::registry`, a `UUID → entt::entity` map (lookups only), the ordered
roots, the request queue, the deferral depth and the observer. Constants: `MaxEntities = 1'000'000`,
`MaxRequestsPerFlush = 65'536`, `AppendSibling = UINT32_MAX`; `ValidateEntityName` and `ValidateTag` take `(text,
pointer = {}, code = InvalidArgument)`, so commands and documents share them (Arch D33).

| Member | Contract |
|---|---|
| `Entity::AddComponent<T>(Args&&...) → T&`, or `void` for an empty `T` (EnTT stores no instance) | Asserts absence and the collider rule; immediate even while deferring; `OnComponentAdded` |
| `Entity::GetComponent<T>() → T&`, `TryGetComponent<T>() → T*`, `HasComponent<T>() const` | `Get` asserts presence; `TryGet` returns `nullptr`; both `static_assert` a non-empty `T` |
| `Entity::RemoveComponent<T>()` | Asserts presence; Transform and core types fail to compile; queued while deferring |
| `Entity::ReplaceComponent<T>()` | A queued request (§5.3) whose flush runs `OnComponentRemoving`, then `OnComponentAdded`, for the stored data (the runtime's `Script.Script` write, Runtime.md §3.3); skipped when the entity or the component is gone by then |
| `Entity::GetUUID`, `GetName`, `SetName(const std::string&)`, `GetParent`, `GetEntityHandle`, `IsValid`, `explicit operator bool`, `operator entt::entity`, `operator==`, `GetScene` | `SetName` asserts `ValidateEntityName`; `GetParent` is invalid for roots; `IsValid` = scene set and slot alive |
| `Entity::IsActive`, `IsActiveInHierarchy`, `SetActive(bool)` | Own flag; effective state (§5.2); forwards to `Scene::SetActive` |
| `Entity::HasTag(std::string_view)`, `AddTag(const std::string&) → bool`, `RemoveTag(std::string_view) → bool` | `AddTag` asserts `ValidateTag`, false if present; on an entity without tags it adds `TagComponent` with the tag already in it, so `OnComponentAdded` sees the complete component; `RemoveTag` keeps the component, even when it becomes empty (docs/Decisions.md, WP 3.3, S-f) |
| `explicit Scene(std::string name = "Untitled")`, `~Scene()` | The destructor notifies nobody; the runtime tears its systems down first |
| `Scene::CreateEntity(const std::string& name, UUID uuid) → Entity` | Active root after the last root with ID, Name, Relationship, Transform and WorldTransform. Asserts a valid name and a non-null, unused UUID. Immediate even while deferring; `OnEntitiesCreated`, then §5.3's end-of-call flush. Invalid Entity and an error log at `MaxEntities` |
| `Scene::DestroyEntity(Entity)` | Subtree, children first (§5.3); queued while deferring; repeats are no-ops |
| `Scene::Instantiate(const Prefab&, Entity parent, const InstantiateOptions&) → Entity`, `DuplicateEntity(Entity, const InstantiateOptions&) → Entity` | §7 |
| `Scene::InstantiateModel(const ModelData&, const std::string& rootName, Entity parent, const InstantiateOptions&) → Entity` | §8 |
| `Scene::FindEntityByUUID(UUID)`, `FindEntityByName(std::string_view)`, `Resolve(const EntityHandle&)` | Invalid when absent; by name = first in scene order; `Resolve` needs index, version and UUID to match |
| `Scene::GetEntityIndex(Entity) → uint32_t`, `FindEntityByIndex(uint32_t) → Entity` | The EnTT entity index (`entt::to_entity`); `ObjectData.EntityID` = index + 1 (Arch §13.3). `FindEntityByIndex` returns the live entity in that slot or an invalid one, also for an index at or beyond EnTT's null index (`entity_mask`, S-i); an index may be recycled, so the editor maps picked IDs to UUIDs with the table captured when it rendered the pick (Editor.md §6.3) |
| `Scene::FindAllWithTag(std::string_view) → std::vector<Entity>` | Scene order |
| `Scene::FindPrimaryCamera()`, `FindFirstActive<T>()` | First active-in-hierarchy match in scene order (Camera with `Primary`; Environment, PostProcess, AudioListener) |
| `Scene::GetSceneOrder() → std::vector<Entity>`, `ForEachInSceneOrder<C...>(F&&)` | Depth-first pre-order; the callback must not create, destroy or reparent (asserted); queued requests are fine. During a walk `DestroyEntity` asserts unless the scene defers, and a flush asserts before it applies a `Destroy` of a live entity, which stays queued (S-d) |
| `Scene::GetAllEntitiesWith<C...>()` (with an optional exclude list; const overloads), `GetEntityCount()` | EnTT view in unspecified order, for order-free work only; live entity count, queued destructions included (the entity storage's `free_list()`, S-i) |
| `Scene::SetParent(Entity child, Entity parent, bool keepWorldTransform, uint32_t siblingIndex = AppendSibling) → Result<void>` | The only relationship mutator. A default parent makes a root and a stale one asserts; the index is clamped to the sibling count (within one parent: the index after removal). `InvalidArgument` for a cycle, a foreign entity, or a child or parent whose destruction is being applied (inside `OnEntitiesDestroying`). Immediate; flips are reported, then `OnParentChanged`, then §5.3's end-of-call flush; a call that changes nothing (the same parent and position) is a no-op without callbacks, and a move within one parent sends `OnParentChanged` without keep-world decomposition. Costs: the cycle check O(min(depth of the new parent, size of the child's subtree)); unlinking and inserting O(1) amortized at the back of a parent's children and at either end of the roots, else O(siblings); `keepWorldTransform` O(depth of the child + depth of the new parent); the subtree is walked only when its active state flips |
| `Scene::GetChildren`, `GetRootEntities` (`std::vector<Entity>`), `GetSiblingIndex(Entity) → uint32_t`, `IsDescendantOf(Entity, Entity ancestor)` | Sibling order |
| `Scene::SetActive(Entity, bool)` | Own flag and `InactiveInHierarchy` maintenance (§5.2); queued while deferring |
| `Scene::UpdateWorldTransforms()`, `UpdateWorldTransforms(Entity root)` | Whole scene, or one subtree whose parent's stored matrix is current; parents first |
| `Scene::ComputeWorldTransform(Entity) const → glm::mat4` | From the ancestors' locals; always current; O(depth) |
| `Scene::BeginDeferral()`, `EndDeferral()`, `IsDeferring()`; RAII `DeferralScope(Scene&)` | Nestable deferral depth. The callers' levels and the scene's own, which it holds during every observer callback, are counted apart: `IsDeferring` is true while either is held, and `EndDeferral` asserts a caller's level, so no caller ends the scene's (S-c) |
| `Scene::FlushStructuralChanges()`, `SetObserver(SceneObserver*)` | §5.3, asserts `!IsDeferring()`; the observer is non-owning, `nullptr` detaches |
| `Scene::CheckInvariants(std::string& failure) const → bool`, `GetName()`, `SetName()` | §10 in O(n) for tests; the document's `Name` |

### 5.1 Hierarchy, scene order and transform math (`TransformMath.h`)

- `c ∈ p.Children ⇔ c.Parent = p` always, because only `SetParent`, creation and destruction touch relationships.
  **Scene order** = depth-first pre-order from the roots, siblings in `Children` order (Arch §10.2); it depends on the
  hierarchy only, never on EnTT ids. `SetParent` validates, unlinks and inserts; with `keepWorldTransform` it sets
  `Local = Decompose(inverse(newParentWorld) · oldWorld)` (both from `ComputeWorldTransform`); it then refreshes active
  state and notifies. Stored world matrices of the subtree stay stale until the next `UpdateWorldTransforms`. When
  that relative matrix is not finite (every `|Scale|` ≥ 1e-6 is valid, so products along a deep chain or the inverse
  can overflow), `SetParent` keeps the child's local transform instead, relinks, succeeds and logs one warning naming
  the child, since decomposing would write NaN or Inf into the Transform (§10, invariant 3; docs/Decisions.md, WP 3.3,
  S-a).
- `ComputeLocalMatrix(t) = T · R · S`, `R = Rz·Ry·Rx = glm::mat4_cast(glm::quat(glm::radians(Rotation)))`: glm's Euler
  constructor composes `qz·qy·qx` (`glm/detail/type_quat.inl:220-229`, glm 1.0.3). `World = ParentWorld · Local`.
  Authored Euler values are stored as written. The matrix is built column by column, the rotation's columns times
  `Scale`, then `Translation`; for finite values it equals `translate · mat4_cast · scale` up to the sign of a zero
  entry (S-g).
- `bool DecomposeTransform(const glm::mat4&, TransformComponent&)` is the canonical inverse, used by keep-world
  reparenting, gizmo drags (Editor.md §6.2 adds an Euler-continuity post-process), the physics post-sync and glTF import
  (`OnyxTools`); `glm::vec3 ComputeEulerAngles(const glm::quat&)` returns the same canonical degrees for a rotation
  alone. Decomposition: translation = column 3; scale = column lengths, computed without overflow (each column divided
  by its largest absolute entry first; a length above `FLT_MAX` becomes `FLT_MAX`), with X carrying the sign when
  `det < 0` (negative scale mirrors; the renderer flags `det < 0`, Arch §13.3), `|s|` clamped to ≥
  `TransformComponent::MinimumScale` (1e-6); columns orthonormalized X → Y, and Z = X × Y, so the result is
  right-handed; with `Rrc` = row r, column c (glm `m[c][r]`): `β = asin(clamp(−R20, −1, 1))`; if `|R20| < 1 − 1e-6`
  then `α = atan2(R21, R22)` and `γ = atan2(R10, R00)`, else `γ = 0` and `α = atan2(−R12, R11)`; Rotation =
  degrees(α, β, γ), an angle of −0 written as +0. A degenerate matrix (a zero column or two parallel ones) still gives
  finite output, and the function returns false: an axis whose column is zero or parallel to an earlier one is completed
  deterministically (the cross product of the two axes found; with one, the next standard axis in cyclic order made
  perpendicular to it, or the one after when that lies too close; with none, the identity). The decomposition runs in
  double, and `ComputeEulerAngles` applies the same extraction to `mat4_cast(rotation)` (S-g).
- **Shear:** normalized columns with `|dot| > 1e-4` lose their shear and the function returns false; `SetParent` logs
  one warning naming the child and the nearest non-uniformly scaled ancestor, searched on the new parent's chain first,
  then on the old one, since keep-world shear can come from either, and still succeeds; "non-uniformly scaled" uses the
  shear tolerance, a relative 1e-4, and the warning names "none" when neither chain holds such an ancestor (S-h).
  Rendering handles shear exactly; physics warns on its own (Sim §1.4).

### 5.2 Active state

`ActiveInHierarchy(e) = ¬Disabled(e) ∧ ActiveInHierarchy(parent(e))`, stored as `InactiveInHierarchyComponent` and
refreshed over the affected subtree after an applied `SetActive`, `SetParent`, a creating call or a load; entities that
flipped go to `OnActiveInHierarchyChanged` in scene order. Inactive entities stay in lookups, scene order and files;
"first active" lookups and consumers skip them (`entt::exclude<InactiveInHierarchyComponent>`); `OnCreate` still runs
(Arch §10.2).

### 5.3 Structural changes and the observer

- **Requests** (`Destroy`, `RemoveComponent`, `SetActive` and `ReplaceComponent`, each by UUID) append to one FIFO, so
  their relative order is the request order (Arch §5). While deferring nothing
  changes until `FlushStructuralChanges()`; otherwise the call appends and flushes at once. The scene holds its own
  deferral level during every observer callback, so requests that callbacks make are queued; a creating or reparenting
  call (`CreateEntity`, `Instantiate`, `DuplicateEntity`, `InstantiateModel`, `SetParent`) ends with one flush only when
  its own callbacks queued requests and no deferral level is held, and that flush applies the whole FIFO in order; a
  call that notified nobody never flushes, and `Entity::AddComponent` and `AddTag` never flush, since they read the
  component after `OnComponentAdded` returns. A call learns that its callbacks queued requests from the FIFO's size
  before its first callback, which holds because nothing flushes while the scene's level is held; the callers' levels
  and the scene's own are counted apart (§5, S-c). Edit scenes hold no other deferral level. `SceneRuntime` holds a
  `DeferralScope` around every step that iterates or runs scripts, the script system around every callback, and the
  runtime flushes at the Arch §5 flush points and after each frame-boundary command (Runtime.md). Queries see pending
  entities until the flush.
- **Flush** (holds a deferral level): targets resolve by UUID (gone = skipped). Destroy: the subtree in post-order goes
  to `OnEntitiesDestroying` while still valid, then each entity is unlinked, unmapped and destroyed, children first.
  RemoveComponent: `OnComponentRemoving`, then removal. SetActive: toggle `DisabledComponent`, refresh, report flips.
  ReplaceComponent (the runtime's `Script.Script` write, Runtime.md §3.3): `OnComponentRemoving`, then
  `OnComponentAdded` for the same component, whose stored data stays as written; skipped when the entity or the
  component is gone. Requests made by callbacks join the same flush; beyond `MaxRequestsPerFlush` requests taken
  (skipped ones count) the rest wait for the next flush with one error log, so a script that respawns forever cannot
  hang a frame. Each request is judged at its turn (a `SetActive` that changes nothing by then is a no-op), and
  Runtime.md §3.3's 'pending' means requested earlier. A flush that empties the FIFO keeps its storage, and a capped
  flush erases the consumed prefix, so the leftovers stay first in line, before any later request (S-c).
  `OnComponentRemoving` must leave its component in place (asserted); through the API it cannot remove it, since its
  own requests queue. The entities of the batch that `OnEntitiesDestroying` receives are marked dying, only while an
  observer is attached, since only callbacks can see the marks; the private `IsDying` asserts a valid entity of this
  scene, so callers check validity first (docs/Decisions.md, WP 3.3, S-d).
- **Creation and additions are immediate** (Arch §5): one `OnEntitiesCreated` per creating call, after hierarchy,
  active state and world transforms are complete, and `OnComponentAdded` for additions to older entities. Creation may
  re-enter from callbacks; spans stay valid because destruction is queued during callbacks.
- **Components patches:** while `ComponentRegistry::ApplyComponentsPatch` notifies, an observer must not add or remove
  components of the entity being patched: the patch was validated on a scratch entity without them, so doing so is a
  programmer error (`AddComponent`'s one-collider rule asserts). Destroying the entity stays allowed and ends the patch
  (§4; docs/Decisions.md, WP 3.4, V-ac).

```cpp
namespace Onyx {

	// Keeps runtime side tables (bodies, script instances, voices) in step with structural changes. Implemented by
	// SceneRuntime; edit scenes have none. Called on the main thread inside the Scene call that caused the change.
	// Creation callbacks may arrive while a runtime step iterates, so they only record work for the owning step.
	// While ApplyComponentsPatch notifies, it must not add or remove components of the entity being patched.
	class SceneObserver
	{
	public:
		virtual ~SceneObserver() = default;

		virtual void OnEntitiesCreated(std::span<const Entity> entities) = 0;    // Scene order
		virtual void OnComponentAdded(Entity entity, const ComponentDescriptor& component) = 0;
		virtual void OnEntitiesDestroying(std::span<const Entity> entities) = 0; // One subtree, children first
		virtual void OnComponentRemoving(Entity entity, const ComponentDescriptor& component) = 0;
		virtual void OnParentChanged(Entity entity) = 0;
		virtual void OnActiveInHierarchyChanged(std::span<const Entity> entities) = 0; // Scene order
	};

}
```

## 6. Serialization

### 6.1 Document rules (Arch §8.2, §10.2)

- Root `{Entities[], FormatVersion, Name, Type}`, `Type` `Scene` or `Prefab`; entity `{Active = true, Components = {},
  ID, Name = "Entity", Parent = null}`; `ID` is required (it has no meaningful default). A prefab has exactly one root
  and its `Name` is the root's name; a different `Name` is a `ParseError` at `/Name` whose hint names the root's name.
  Root defaults: a scene without `Name` reads as "Untitled", Scene's default name, validated at 1–256 code points; a
  prefab without one takes its root's name; a document without `Entities` reads as empty (docs/Decisions.md, WP 3.4,
  V-k).
- **Writing** is canonical via `JSONWriter` (sorted keys, every field, tabs, LF, one-line scalar arrays, shortest
  float32 digits, Core.md §2.5): entities in scene order, components keyed by descriptor name; derived data is never
  written.
- **Reading** is strict and collects errors (`{Message, Pointer, Hint}`, RFC 6901 pointers, messages prefixed with the
  source name, and without a prefix when `SourceName` is empty, migration messages then calling the document "The
  document", docs/Decisions.md, WP 3.4, V-n) up to 50, in passes: (1) depth pre-scan, non-throwing parse (Auto §8),
  `MigrateDocument` (Core's runner, §6.4), which a current document skips (its `Type` the table's and an integral
  `FormatVersion` equal to `CurrentVersion`), since the runner takes the document by value and would copy a large scene
  only to return it unchanged; every other document goes through it, so its errors stay Core's (V-o); (2) unknown root
  or entity keys fail with a "did you mean" suggestion, wrong JSON types fail; (3) IDs are `^[0-9a-f]{16}$`, non-zero
  and unique (a duplicate fails at its own pointer, the hint names the first index), at most `MaxEntities`; (4)
  `Parent` names an ID of the document (`/Entities/7/Parent`) and a cycle fails at its first member; any entity order
  is accepted, siblings and roots keep file order, and the next save writes scene order; (5) the scene is created in
  file order (deterministic EnTT ids, Sim D9), every entity first, then linked in file order, which gives the same
  scene and keeps the load linear, since each entity linked is then the first root, which the root list unlinks in
  O(1) (V-p); (6) components: unknown names fail with a suggestion, then descriptor `FromJSON` (missing fields take
  defaults; wrong types, non-finite numbers, range violations and unknown enum names fail), a second collider fails,
  context rules apply (§4); (7) derived state, plus one warning each when several active Primary cameras,
  Environments, PostProcesses or AudioListeners exist: code `Conflict`, at the first losing holder's component
  (`…/Camera/Primary` for cameras), "<N> active entities have <Component>; the first in scene order wins: '<Name>'
  (<UUID>)" ("have a Primary Camera" for cameras), with a hint that lists up to 8 ignored entities with their
  `/Entities/<i>` pointers, then "<k> more", and the fix; cameras come first, then `AudioListener`, `Environment` and
  `PostProcess` in name order (V-l); (8) any error destroys the new scene and returns the first error, "(and N more)"
  appended, N counting the other collected errors, so at most 49 once the 50-error cap is reached (V-m).

### 6.2 `SceneSerializer.h`

```cpp
namespace Onyx {

	constexpr uint32_t SceneFormatVersion = 1; // Scene and Prefab share the entity schema and bump together

	// Diagnostics of one strict read in document order: errors (at most MaxErrors) fail it; warnings are returned.
	struct ReadDiagnostics
	{
		static constexpr size_t MaxErrors = 50;
		std::vector<Error> Errors;
		std::vector<Error> Warnings;
	};

	// Inputs and diagnostics of one strict read (document, component or patch). Main thread.
	struct SceneReadContext
	{
		const AssetRegistry* Assets = nullptr;                  // Paths → handles and type checks; null = handles only
		std::vector<std::string> PhysicsLayers = { "Default" }; // From ProjectSettings (§9)
		ScriptFieldTypeResolver ResolveScriptFieldType;         // Empty until Phase 9 (§3.4, §7)
		const DocumentMigrations* Migrations = nullptr;         // Null = the production table (§6.4); tests inject one
		std::string SourceName;                                 // "Assets/Scenes/Main.oxscene"
		// The code of content errors: ParseError for documents, InvalidArgument for command and Lua input (§4)
		ErrorCode Code = ErrorCode::ParseError;
		ReadDiagnostics Diagnostics;
	};

	// Canonical writer and strict reader of the entity schema. Pure: no file I/O. Main thread.
	class SceneSerializer
	{
	public:
		static JSON Serialize(const Scene& scene);  // Never fails
		static JSON SerializeEntity(Entity entity); // One Entities[] object (scene.query, undo snapshots)
		static JSON SerializeSubtree(Entity root);  // Prefab document; the root's Parent is written as null
		static Result<Scope<Scene>> Deserialize(const JSON& document, SceneReadContext& context); // §6.1
	};

}
```

### 6.3 Example (`Assets/Scenes/Main.oxscene`, canonical bytes)

The writer prints the shortest float32 digits (`1`, not `1.0`; Core.md §2.5). `0000000000000001` stands for a built-in
mesh handle whose value `Design/Assets.md` assigns. A prefab file has the same shape with `"Type": "Prefab"` and one
root.

```json
{
	"Entities": [
		{
			"Active": true,
			"Components": {
				"Script": {
					"Fields": {
						"Speed": 1.5,
						"Template": "5a1d7c3e9b2f4d60"
					},
					"Script": "c3d4e5f60718293a"
				},
				"Transform": {
					"Rotation": [0, 0, 0],
					"Scale": [1, 1, 1],
					"Translation": [0, 0, 0]
				}
			},
			"ID": "0a9b8c7d6e5f4a3b",
			"Name": "Board",
			"Parent": null
		},
		{
			"Active": false,
			"Components": {
				"MeshRenderer": {
					"CastShadows": true,
					"Materials": ["7f3e2d1c0b4a5968"],
					"Mesh": "0000000000000001",
					"ReceiveShadows": true,
					"Tint": [1, 0.5, 0, 1],
					"Visible": true
				},
				"Transform": {
					"Rotation": [0, 45, 0],
					"Scale": [1, 1, 1],
					"Translation": [-4.5, 8, 0]
				}
			},
			"ID": "5a1d7c3e9b2f4d60",
			"Name": "Block",
			"Parent": "0a9b8c7d6e5f4a3b"
		}
	],
	"FormatVersion": 1,
	"Name": "Main",
	"Type": "Scene"
}
```

### 6.4 Migrations (`SceneMigrations.h`)

The runner is Core's (`Core/Migrations.h`, Core.md §2.5, Arch D37): `MigrateDocument(document, migrations,
sourceName)` checks `Type` and `FormatVersion`, applies `DocumentMigrations::Steps` in order (logging "Migrated <source>
from vN to vN+1") and writes `FormatVersion`. Scene owns only its step tables:

```cpp
namespace Onyx {

	// Production migrations of the documents Scene reads. Scene 1, Prefab 1 and Project 1, with no steps in v1.
	const DocumentMigrations& GetSceneMigrations();
	const DocumentMigrations& GetPrefabMigrations();
	const DocumentMigrations& GetProjectMigrations();

}
```

`SceneMigrations.cpp` holds the real version-1 tables of all three (current and oldest version 1, no steps). Bump rules
are Arch §8.2's; Scene and Prefab bump together, each with its own steps built from shared entity-level helpers; the
next save writes the current version. Every production step ships `Tests/Data/Migrations/<Type>/V<N>.json` →
`V<N+1>.json` (PascalCase per lint rule F6, Arch §8.2), kept forever, which a test requires by walking the production
tables. Core's test-only type `MigrationTest` (`V0.json` → `V1.json` → `V2.json`, Phase 2) proves the runner; the
Roadmap's Phase 3 acceptance injects a Scene v0 → v1 step through `SceneReadContext::Migrations`, proving the serializer
path without inventing history.

## 7. Prefabs, duplication and undo restore (`Prefab.h`)

```cpp
namespace Onyx {

	// ScriptFieldTypeResolver: Components.h (§3.4).
	struct InstantiateOptions
	{
		UUIDGenerator* Generator = nullptr;   // Fresh UUIDs in template scene order; required unless PreserveUUIDs
		bool PreserveUUIDs = false;           // Undo restore: template UUIDs kept (asserted unused), nothing remapped
		// Non-null: the root's UUID (asserted unused; scene.instantiate {ID}), and Generator draws only the
		// descendants' UUIDs. Must be null with PreserveUUIDs (asserted).
		UUID RootID = {};
		uint32_t SiblingIndex = AppendSibling;
		std::optional<glm::vec3> Translation; // Root overrides, applied before the observer runs
		std::optional<glm::vec3> Rotation;
		ScriptFieldTypeResolver ResolveScriptFieldType; // Finds Entity-typed Script.Fields
	};

	// Validated, immutable template: one root subtree in a private Scene. Load once, instantiate many times.
	class Prefab
	{
	public:
		// Strict read of a Prefab document: every §6.1 rule plus exactly one root (else an error at /Entities);
		// ParseError, NotFound (an asset path that names no registered asset) or VersionTooNew.
		static Result<Ref<const Prefab>> Load(const JSON& document, SceneReadContext& context);
		// The constructor takes a passkey that only Prefab and Scene can make, so CreateRef works while only
		// Prefab::Load and Scene build prefabs; it asserts that the template has exactly one root.
		const std::string& GetName() const { return m_Name; }
		size_t GetEntityCount() const;
	private:
		Scope<Scene> m_Template; // Plus the root UUID and the name; Scene is a friend
		std::string m_Name;
	};

}
```

`Scene::Instantiate(prefab, parent, options)` is all-or-nothing: (1) an invalid Entity and an error log when the subtree
would exceed `MaxEntities` or `parent` is being destroyed (inside `OnEntitiesDestroying`; Scene's private `IsDying`);
(2) one UUID per template entity drawn in scene order, root first (a non-null `RootID` is the root's, and the generator
draws only the descendants'), so equal generator states give equal UUIDs (Arch §14); (3) entities created silently (no
callback and no flush), `Active` and every component copied through `descriptor.Copy`; (4) the root linked under
`parent` at `SiblingIndex`, the rest in template order; (5) remap (table below); (6) root overrides; (7) active state
and subtree world transforms; (8) one `OnEntitiesCreated`, then §5.3's end-of-call flush; the root is returned. Scene's
own draws (`Instantiate`, `DuplicateEntity`, model instantiation) draw again when a drawn UUID is in use in the scene,
equals `RootID` or was drawn earlier in the same call, so no collision reaches `CreateEntity`'s assert and a given scene
and seed still give one result; callers that draw UUIDs for `CreateEntity` do the same. Steps (3) and (8) are Scene's
private `CreateEntityUnannounced` and `AnnounceCreatedSubtree`: an entity created unannounced with `active = false`
gets both `Disabled` and `InactiveInHierarchy`, so an unannounced root is consistent before the announcement brings in
its parent's state; callbacks sent meanwhile leave out still-unannounced entities, except `OnEntitiesCreated`, and are
not sent when none remains; `AnnounceCreatedSubtree` clears the marks of the root's whole subtree and announces all of
it once, so a subtree built silently is announced at its root (docs/Decisions.md, WP 3.3, S-e).

| Reference in the copy | Target inside the subtree | Target outside |
|---|---|---|
| `Parent` | New UUID | — (the root takes `parent`) |
| `TypeInfo` entity-reference fields (none in v1 components; the walk is generic) | New UUID | Kept |
| `Script.Fields` entries the resolver types as `Entity` | New UUID | Kept |
| Asset handles, other strings | Kept | Kept |

- **No live link** (Arch §1); `prefab.create` writes `SerializeSubtree` and warns for each `Script.Fields` entry that
  points outside the subtree. **Duplicate** = the same copy of the entity's own subtree, right after it, names kept.
  **Undo restore** = `Prefab::Load(SerializeSubtree(root))` captured before a destroy, instantiated with
  `PreserveUUIDs` at the old parent and index: identical JSON.
- **`PrefabLibrary`** (`PrefabLibrary.h`): `explicit PrefabLibrary(AssetManager&, SceneReadContext template)`, whose
  reads all use `ParseError` as their `Code` whatever the template holds; `Get(AssetHandle) → Result<Ref<const Prefab>>`
  reads the document with `AssetManager::ReadRuntimeData` (Assets.md §6; prefabs have no CPU asset type), validates it
  with `Prefab::Load` and caches it, or the failure, per handle, in two lookup-only maps, so dropping every failure
  never iterates one (Arch §14); its errors are `NotFound` for an unregistered handle, `InvalidArgument` for another
  type, else `ReadRuntimeData`'s error or `Prefab::Load`'s `ParseError`, `NotFound` or `VersionTooNew`; it logs each
  failure once, as an error naming the asset's path, or the handle when the handle is unregistered. It drops the read
  warnings of a prefab that loads (an unknown handle kept under `ParseError`, for example), since `PrefabLibrary.h` has
  no accessor for them and logging them would add log lines: the library is a lookup cache, and a caller that needs a
  prefab's warnings reads it with `Prefab::Load` (docs/Decisions.md, WP 3.4, V-x). As an `IAssetListener`,
  `OnAssetsChanged` drops the named handles and, for a non-empty batch, every cached failure, since a failure can
  depend on other files (from Phase 9, a script's declared fields). `SceneRuntime` (session-scoped) and `EditorContext`
  each own one. Main thread.

## 8. Model instantiation (`ModelInstantiation.h`)

`Scene::InstantiateModel` creates a root named `rootName`: the caller's `Name` (`scene.instantiate {Name}`), else the
model file's stem (`Ship.glb` → `Ship`), never `ModelData.Name`, which is the glTF scene name kept as metadata (Arch
§10.5, Assets.md §4); the root has an identity transform, so a multi-root glTF scene is one gizmo target, and one entity
per `.oxmodel` node beneath it in node order (parents precede children). UUIDs, the silent build, notification, the
end-of-call flush, capacity and the refusal of a parent that is being destroyed work as in §7. `ModelData` (Assets.md
§4, §7) arrives **converted** at import (Arch D35), so instantiation maps each record one to one; `ModelInstantiation.h`
declares the pure per-record mapping functions, which are unit-tested alone. An `.oxmodel` is data, so instantiation
re-checks what Assets.md §3.2 guarantees and never asserts on it: a name that `ValidateEntityName` rejects becomes
`Node <i>`, `i` being the node's index in `ModelData::Nodes`, with one warning per renamed node that never quotes the
rejected bytes (docs/Decisions.md, WP 3.4, V-u), and light and camera values outside the component rules are clamped
as Assets.md §3.2 clamps them, each clamped record with one warning naming the node and the fields (V-v): NaN takes the
component default and ±Inf the bound; a `Range` that is not positive or not finite becomes √(I / 0.01 lx), at least
0.1 m; `OuterConeAngle` is clamped to [1, 89] (NaN gives 45) and `InnerConeAngle` to [0, outer − 1];
`VerticalFieldOfView` to [1, 179]; an `OrthographicSize` ≤ 0 or NaN becomes 10 and +Inf `FLT_MAX`; `NearClip` is
clamped to [0.001, 1e30], and a `FarClip` that is not finite or not above `NearClip` becomes max(1000, 1000 ×
`NearClip`); values that a light's type does not use are ignored. These ranges equal the glTF importer's, so a cooked
model instantiates without clamp warnings (docs/Decisions.md, WP 3.2, U-r). The tree is the reader's guarantee
(Assets.md §4): a node whose `Parent` is not an earlier node is a programmer error, which asserts, and outside
asserting builds the node hangs under the root (V-w).

| `ModelData` node field (Assets.md §3.2 conversion) | Entity data |
|---|---|
| `Name` (node name, else mesh name, else `Node <i>`, `i` the `ModelData` node index) | `Name` |
| `Translation` (m, Model `Scale` baked in), `Rotation` (canonical Euler degrees), `Scale` | `Transform` (a `\|scale\|` below 1e-6 is clamped with a warning) |
| `Mesh`, `Materials` (sub-asset handles) | `MeshRenderer {Mesh, Materials}` |
| `Light` (color clamped to [0, 1] per channel, then sRGB by the exact OETF; intensity clamped to Arch §10.3; `Range` = `range × Scale` when positive and finite, else √(I / 0.01 lx) and at least 0.1 m; cones in degrees, outer clamped to [1, 89], inner to [0, outer − 1]) | `DirectionalLight`, `PointLight` or `SpotLight` with the same field names |
| `Camera` (`VerticalFieldOfView` in degrees, `NearClip` = znear × Scale clamped to [0.001, 1e30], `FarClip` = zfar × Scale when that product is finite and above `NearClip`, else (glTF's infinite zfar included, and a finite zfar whose product overflows, with one warning) max(1000, 1000 × `NearClip`), `OrthographicSize` = 2 · ymag · Scale, an overflowing product clamped to `FLT_MAX` with one warning (docs/Decisions.md, WP 3.1, T-t)) | `Camera` with `Primary = false`, so an import never takes over the game camera |
| skins, morphs, animations, extras | Not in `ModelData` (Arch §1, Assets §2.3) |

## 9. ProjectSettings (`O/Runtime/ProjectSettings.h`; `Project.oxproj`, Type `Project`, version 1)

`struct ProjectSettings` nests the aggregates `WindowSettings`, `SimulationSettings`, `PhysicsSettings` (with
`std::vector<PhysicsLayer>`), `RenderingSettings`, `AudioSettings`, `UISettings`, `ScriptLimits Scripting` (the Script
module's type, below) and `PublishingSettings` (Arch D66; read only by the exporter), all described
by `TypeInfo`, so `project.get_settings`/`set_settings` (merge patch) and the settings panel need no extra code.
`ProjectSettingsSerializer::Serialize → JSON` is canonical; `Deserialize(const JSON&, const AssetRegistry*,
ReadDiagnostics&, ErrorCode code = ErrorCode::ParseError) → Result<ProjectSettings>` migrates and reads strictly
(`/Physics/Layers/2/CollidesWith/0`); `project.set_settings` passes `InvalidArgument`, and an unknown `StartScene`
handle is then `NotFound` only when its patch sets `StartScene` (§4), since it reads its patched copy with null assets
otherwise. `Rendering.Quality` uses Core's `QualityPreset` (`Core/RenderTypes.h`, Arch D30), which the Renderer uses
too, so no mapping exists; `Scripting` is the Script module's `ScriptLimits` (`O/Script/ScriptLimits.h`, frozen with
this header in WP 3.0).

| Member (C++ type = default) | Rule | Documentation |
|---|---|---|
| `Name` (`std::string` = "Untitled") | `^[A-Za-z0-9][A-Za-z0-9 _-]{0,63}$`, no trailing space, not `CON PRN AUX NUL COM1–9 LPT1–9` (any case) | Project and game name; also the exported executable's name |
| `StartScene` (`AssetHandle` = null) | A Scene asset; export requires one | Scene the player starts with |
| `Window.Title` (`std::string` = "") | ≤ 256 bytes | Window title; empty uses Name |
| `Window.Width`, `Window.Height` (`uint32_t` = 1280, 720) | 64–16384 | The game's logical viewport in logical pixels (Arch D50, D89): the headless and editor session viewport, and the initial client size of a windowed player in screen coordinates, whose framebuffer maps back to this size through the pixel ratio (Runtime.md §11.3) |
| `Window.Fullscreen`, `VSync`, `Resizable` (`bool` = false, true, true) | — | Starts fullscreen; syncs to the display; lets the user resize |
| `Simulation.FixedTimestep` (`float` = 1/60) | 0.001–0.1 s | Seconds per physics and `OnFixedUpdate` step |
| `Simulation.MaxFixedStepsPerFrame` (`uint32_t` = 8) | 1–64 | Steps per frame before the backlog is dropped and reported |
| `Simulation.Interpolation` (`bool` = true) | — | Presents transforms interpolated between steps (Sim §5.1) |
| `Physics.Gravity` (`glm::vec3` = (0, −9.81, 0)) | Finite, m/s² | World gravity |
| `Physics.Layers` (`std::vector<PhysicsLayer>` = [{Default, [Default]}]) | 1–16 layers, rules below | Collision layers and their matrix |
| `PhysicsLayer.Name`, `PhysicsLayer.CollidesWith` (`std::string`, `std::vector<std::string>`) | `^[A-Za-z][A-Za-z0-9_]{0,31}$`, unique; listed layers exist, no duplicates | Layer name; layers it collides with |
| `Rendering.Quality` (`QualityPreset` {Low, Medium, High, Test} = High) | Arch §13.5 presets | Rendering preset; users may override it (Phase 10) |
| `Audio.MasterVolume` (`float` = 1) | 0–1 | Master volume each runtime starts with; scripts may change it during play, and the user's output volume multiplies it (Audio.md A12) |
| `UI.ReferenceHeight` (`uint32_t` = 1080) | 1–16384 | Viewport height that UI reference pixels are authored for |
| `Scripting.MemoryLimitMiB` (`uint32_t` = 256) | 0–65536, 0 = off | Lua memory per runtime state, in MiB; 0 turns the limit off |
| `Scripting.InstructionBudget` (`uint64_t` = 100,000,000) | 0–1e12, 0 = off | Instructions per top-level script call; 0 turns the budget off |
| `Scripting.TimeBudgetMilliseconds` (`uint32_t` = 1000) | 0–600,000, 0 = off | Wall time per top-level script call, in milliseconds; 0 turns the budget off |
| `Scripting.PlayerInstructionHook` (`bool` = true) | — | OnyxPlayer installs the count hook; false turns both budgets off there |
| `Publishing.BundleIdentifier` (`std::string` = "") | Empty, or reverse-DNS `^[A-Za-z0-9-]+(\.[A-Za-z0-9-]+)+$`, ≤ 155 bytes | macOS `CFBundleIdentifier` of exports (Arch D66); empty exports as `com.example.<Name>` and `project.validate` warns, as it does for a `com.example.` prefix |
| `Publishing.Version` (`std::string` = "1.0.0") | `^[0-9]+(\.[0-9]+){0,2}$` | Game version: `CFBundleShortVersionString`, `ExportManifest.GameVersion` |
| `Publishing.Build` (`uint32_t` = 1) | 1–4,294,967,295 | Build number: `CFBundleVersion`, `ExportManifest.GameBuild` |

**Layers:** `Default` must exist. `CollidesWith` must be symmetric (`A` lists `B` ⇔ `B` lists `A`); a missing side fails
at that layer's pointer with the hint "add 'A' to B.CollidesWith". A layer's index is its array position (Sim §1.3
builds the Jolt tables from it); scenes reference names, so reordering is safe. Scene and prefab readers receive the
names through `SceneReadContext::PhysicsLayers`, and an unknown `RigidBody.Layer` is a load error; a command or Lua
write keeps a layer that the component already held with a `NotFound` warning and fails only on one that its input
supplies (§4; docs/Decisions.md, WP 3.4, V-ab).

**Field rules** (docs/Decisions.md, WP 3.4, V-c, V-q to V-s). The `Scripting` rows give `ScriptLimits`' own
`Documentation` sentences, which say that 0 turns a budget off, since a schema `minimum` of 0 cannot say it; its fields
declare no `Units`, since the names carry MiB and milliseconds. `PhysicsLayer.Name` is `Required` with
`Length(1, 32)`, so a layer without a `Name` fails at its pointer. Byte limits are Constraints, because Core's `Length`
counts code points: `Window.Title` has "Title must be at most 256 bytes of UTF-8.", and `BundleIdentifier` has
`Length(0, 155)` and its pattern Constraint, whose ASCII pattern makes bytes equal code points. The project `Name`'s
pattern, trailing-space and device-name rules are Constraints, which Core checks only when every field of the object
reads cleanly, so `CON` beside an error elsewhere reports only the other error. Every error and warning starts with
"Project.oxproj: ".

## 10. Invariants (`Scene::CheckInvariants`, run by the property tests)

1. Every entity has the `ID` (non-null, unique, immutable), `Name`, `Relationship`, `Transform` and `WorldTransform`
   components; the UUID map holds exactly the live entities; the count is ≤ `MaxEntities`.
2. The hierarchy is a forest: `c ∈ p.Children ⇔ c.Parent = p`; the roots are the null-parent entities; no cycles.
3. `InactiveInHierarchy` ⇔ `Disabled` on the entity or an ancestor; at most one collider per entity; the values that
   Scene owns satisfy §3.2–§3.3; the context rules, which need a `SceneReadContext`, are checked by
   `ComponentRegistry::Validate` instead.
4. While deferring, `Destroy`, `RemoveComponent` and `SetActive` change nothing until the flush.
5. `JSONWriter(Serialize(Deserialize(bytes)))` = `bytes` for canonical bytes; scene order depends on the hierarchy only.

`CheckInvariants` checks rules 1–3 in O(n), with a mark array sized to the highest live index; it reads the registry
only through the live range of its entity storage, `valid`, and the `contains` and `get` of each component storage,
which it looks up once per check (`get` only after `contains`, so it reads what `all_of` and `try_get` would, and a
missing storage holds nothing), and the UUID map only through `find` and `size`, so it never asserts and always ends,
even on a corrupted scene (docs/Decisions.md, 3.amend-10, Y-b). Its message starts with "Invariant N (rule):" and names
an entity as `'name' (uuid)`, an invalid name in fmt's escaped form (`{:?}`) and a missing one as `<no name>`; the test
helper `Testing::GetComponentLabel` names a descriptor outside `AllComponents` "UnknownComponent" (docs/Decisions.md,
WP 3.3, S-h).

## 11. Threading, errors, platforms

- **Threading.** Main thread only, not thread-safe (Arch §6). Separate scenes share no mutable state (tools and tests
  may use them on separate threads); the registry is immutable after a thread-safe first use; `ENTT_USE_ATOMIC` makes
  EnTT type ids race-free; Jolt and miniaudio callbacks never touch scenes.
- **Errors.** Asserts cover programmer errors: an invalid or foreign `Entity` (`SetParent` instead returns
  `InvalidArgument` for an entity of another scene, §5), a duplicate `AddComponent`, `GetComponent` of an absent type,
  null or reused UUIDs, invalid names or tags in C++ calls. Data errors (documents, patches, name-based add and remove,
  `SetParent` cycles, strings from Lua or RPC) return `Result` or fill `ReadDiagnostics` with pointer and hint and leave
  the scene unchanged. Codes follow Arch D33: `ParseError` (or `VersionTooNew`) for documents (scenes, prefabs,
  `Project.oxproj`), `InvalidArgument` for command patches and Lua writes; an unknown asset handle is a load warning,
  and `NotFound` in `project.validate` and in command or Lua input that supplies it (§4), while an unknown asset path is
  a `NotFound` error at its pointer (Assets.md §2.4). A full scene yields an invalid Entity and one error log naming
  `MaxEntities`; requests beyond `MaxRequestsPerFlush` stay queued for the next flush, with one error log that names
  `MaxRequestsPerFlush` (§5.3). Warnings: keep-world shear (naming the child and the nearest non-uniformly scaled
  ancestor, §5.1), keep-world with a world matrix that is not finite (naming the child, whose local transform is kept,
  §5.1), uniqueness (first-wins duplicates say "first in scene order wins"), undeclared script fields, unknown handles.
  Of these, the Scene core (WP 3.3) logs four lines itself: the two errors and the two keep-world warnings
  (docs/Decisions.md, WP 3.3, S-a).
- **Windows:** traversals are iterative, so depth never depends on the stack (Onyx links 8 MiB main-thread stacks; the
  Windows default is 1 MiB); `.gitattributes` (`* text=auto eol=lf`) keeps scene files LF, so round trips are
  byte-identical everywhere; MSVC's `__FUNCSIG__` names begin with `struct `; project names avoid device names. **All
  platforms:** numbers are written by fmt (platform-independent shortest form) and parsed in the "C" locale, never
  `setlocale` (Arch §8.1); C-library `sin`/`cos` differ, so world matrices may differ in the last bits across
  environments (platform, compiler or math library) while documents round-trip exactly; `StateHash` equality is
  promised only within one environment (Arch §14, D94); scenes hold handles, never paths; qualified enum-typed members
  compile on GCC, Clang and MSVC.

## 12. Exposure to automation, play mode, Lua and the editor

| Consumer | Uses |
|---|---|
| Automation (Design/Automation.md) | `scene.create_entity` → `CreateEntity` + `ApplyComponentsPatch` (+ `SetParent`; a caller-chosen ID compares `SerializeEntity` for no-op vs `Conflict`); `scene.set_components` → `ApplyComponentsPatch`; `set_parent`, `destroy_entity`, `duplicate`; `scene.instantiate` → `Prefab::Load` + `Instantiate`, or `InstantiateModel`; `prefab.create` → `SerializeSubtree`; `query`, `get_entity`, `get_hierarchy` → `SerializeEntity` in scene order; `component.list_types`, `schema.get` → descriptors and schemas (`Components: {properties: {...}}`, Auto §4.1); `project.get_settings`, `set_settings`; undo → `SerializeEntity`, `SerializeSubtree`, `PreserveUUIDs` restore |
| Play mode (Runtime.md) | `SceneRuntime::Create(json)` → `Deserialize` (D5); observer, deferral scopes, flushes; the session `UUIDGenerator`; layers from `ProjectSettings` |
| Lua (Scripting.md) | Property names = descriptor names (Arch §11.3); `AddComponent`, `RemoveComponent`, `HasComponent(name)` → descriptors; validated field writes (§3.3); `EntityHandle`; `Scene.Instantiate`, tags, `FindAllWithTag`, active state |
| Inspector, docs, coverage | `TypeInfo` labels, units, ranges, colors, enums and asset types; `docs.get Components`; `CheckCoverage.py` enumerates the descriptors |

## 13. Interfaces used from other modules (reconciled by the WP 1.5 review)

- **Core (Core.md):** `UUID`, `AssetHandle` (Arch D32), `UUIDGenerator` (never 0 or below `0x10000`), `JSON`,
  `JSONWriter`, `Error`/`Result`, `FindClosestName`, `MigrateDocument` (D37), exact sRGB conversion
  (`Core/ColorSpace.h`), the render enums of `Core/RenderTypes.h` (D30), an `OX_CORE_ASSERT` that is valid inside
  `constexpr` functions (EnTT's `ENTT_ASSERT_CONSTEXPR`); `TypeInfo` field kinds for every member type used here (bool,
  int32, uint32, uint64, float, vec2–4, bvec3, colors, string, string list, enum, `AssetHandle`, `AssetHandle` list,
  entity `UUID`, `JSON`, nested structs and struct lists) and exactly the §3.5 builder. `ReadDiagnostics` stays in
  `SceneSerializer.h`.
- **Asset (Assets.md):** `AssetRegistry` with the reference rule, asset type names, `BuiltinAssets` constants (§8 there:
  `CubeMesh` = `0x01`, so `0000000000000001` in §6.3 is `Builtin/Meshes/Cube`; `StudioEnvironment`, `DefaultFont`),
  `ReadRuntimeData` for prefab documents, converted `ModelData` (D35). **Script, Runtime:** the resolver (Phase 9), the
  observer, deferral scopes, flushes and the callback-nesting cap of 16 (Arch §5). **Tooling:** the `DescribeType`
  name lint (`Scripts/CheckFiles.py` F8).

## 14. Risks

| Risk | Mitigation |
|---|---|
| Decomposition is not unique: keep-world reparenting and imports may rewrite authored angles | Canonical range documented; round trips never decompose |
| Full recomputes and scene-order walks at 100,000 entities | Phase 8 runtime benchmarks; dirty subtrees can come later behind the same API |
| `OnCreate` spawning recursion up to Lua's 200-level C-stack limit is too deep for a 1 MiB stack | Scene is re-entrant; callback nesting is capped at 16 (Arch §5) and every executable has an 8 MiB stack (Arch §3.1) |
| Order-dependent Lua writes against cross-field rules | Messages name the order; the LuaLS stubs document it |

## 15. Tests

Label `unit`, CPU only (no GPU or golden tests), ASan + UBSan through the phase gate; `TEST_SUITE("Scene")` with fixed
seeds, in `Tests/Unit/Scene/Core/` (3.3), `Tests/Unit/Scene/Serialization/` (3.4) and `Tests/Unit/FeatureTest/` (3.5).
The `ProjectSettings:` cases mirror their source, `Runtime/ProjectSettings*.cpp`: they live in
`Tests/Unit/Runtime/ProjectSettingsTests.cpp` (3.4) under `TEST_SUITE("Runtime")` (docs/Decisions.md, 3.amend-1, P-i).
Likewise the `ScriptLimits:` case mirrors `Script/ScriptLimits*.cpp`: it lives in
`Tests/Unit/Script/ScriptLimitsTests.cpp` (3.4) under `TEST_SUITE("Script")` and passes to WP 9.1 with
`ScriptLimits*.cpp` (Scripting.md §18, §20). The cases that read `FeatureTest.oxscene` live in
`Tests/Unit/FeatureTest/` (WP 3.0's skeletons, completed by WP 3.5, and WP 3.5's own): the three `FeatureTest:` cases,
`SceneSerializer: FeatureTest.oxscene save, load, save is byte-identical` and the five robustness cases,
`Robustness: seeded mutations 1 to 2,000 of FeatureTest.oxscene fail without crashing` and the same for 2,001 to
4,000, 4,001 to 6,000, 6,001 to 8,000 and 8,001 to 10,000, which run WP 3.0's single robustness skeleton in cases of
2,000 mutations, since a unit case stays near 10 s on `linux-clang-debug`. With WP 3.5's `FeatureTestAssets:` and
`FeatureTestProject:` cases the directory holds 16 (docs/Decisions.md, 3.amend-9, X-k to X-u).
WP 3.3's cases find entities by identity, never by name, and each owning WP times its million-entity case against the
scaled `unit` label timeout (T15 has no per-case timeout). WP 3.3 added 18 cases to WP 3.0's 23 skeletons, so the Scene
core runs 41; its two `MaxEntities` cases took about 12 s each in clang debug under the wp gate's load (7.6–7.8 s
alone, against the 60 s `unit` timeout), which the Phase 3 gate's CI run checks with KI-3-1's jobs (docs/Decisions.md,
WP 3.3, S-k). WP 3.4 removed the markers of its 36 skeletons and added 39 cases to the Scene, Runtime and Script suites
(and the 13 `JSONSchemaValidator:` cases of `TEST_SUITE("Support")`, Testing.md §18), and 3.amend-7 added 1, so its
files hold 76 cases. The four `MaxEntities` cases (two of them WP 3.3's) took 7.6–8.5 s alone and up to 10.7 s under
the gate's load in clang debug (docs/Decisions.md, WP 3.4, V-y). 3.amend-10 cut each to 5.3–5.7 s alone in clang debug
(7.4–7.5 s before) and, alone on a loaded machine, to about 9.6 s from 12.0 s, since `CheckInvariants` looks each
component storage up once per check (§10) and a creation looks its parent up once (docs/Decisions.md, 3.amend-10, Y-b).
In the Phase 3 gate's CI run 49982910532, the first MSVC build of this code, the four cases and
`SceneSerializer: a 100,000-deep chain round-trips` passed in every Linux and macOS job that runs `unit`
(`linux-clang`, `linux-gcc13`, `linux-asan` and `macos`). In MSVC Debug they ran past the 60 s `unit` timeout: all
five in the `windows` job and three in `windows-min`, where two of the four `MaxEntities` cases finished within it
under MSVC 14.38. So an MSVC Debug build scales every label's timeout by 5, which gives a `unit` case 300 s, and the
cases stay as they are (Testing.md T15; docs/Decisions.md, 3.amend-11, B-a). **(A)** marks a Roadmap Phase 3
acceptance item.

| Test cases | Prove |
|---|---|
| `Scene: CreateEntity adds the core components and appends a root`; `Scene: DestroyEntity destroys the subtree children first` | Creation and destruction contracts, observer order |
| `Scene: ValidateEntityName and ValidateTag accept 1-256 and 1-64 code points without control characters` (3.3); `Entity: AddComponent notifies the observer, while names, tags and the active flag follow their rules` (3.3) | The validators' name and tag rules (§3.3), which commands and documents share (§5); `AddComponent`'s observer notification and `Entity`'s name, tag and active-flag rules (§5) |
| `Hierarchy: SetParent rejects cycles and foreign entities, and inserts and reorders by sibling index`; `Hierarchy: scene order is depth-first pre-order in sibling order` | Relationship rules, scene order |
| `Hierarchy: a 100,000-deep chain is built, updated and destroyed without recursion` (3.3; built bottom-up, each new entity becoming the parent of the chain built so far, so every `SetParent` is O(1)); `SceneSerializer: a 100,000-deep chain round-trips` (3.4; one read of a canonical 100,000-entity document and one write compared with its canonical bytes, which proves iterative reading and writing, every parent link and byte identity in about 5.5 s alone in clang debug, V-y) | Iterative traversals (ASan) |
| `TransformMath: rotation equals glm::quat(radians(Rotation)) and Rz times Ry times Rx`; `TransformMath: compose then decompose round-trips 10,000 seeded transforms`; `TransformMath: ComputeEulerAngles equals DecomposeTransform's rotation` | Euler convention; gimbal lock and negative scale within 1e-5 |
| `TransformMath: shear is detected and dropped`; `Hierarchy: SetParent keeps the world transform`; `TransformSystem: UpdateWorldTransforms equals ComputeWorldTransform` | Keep-world path, world math |
| `ActiveState: InactiveInHierarchy matches a brute-force reference over 1,000 seeded edits` | Maintenance, reported flips |
| `DestroyQueue: requests apply at the flush in request order`; `DestroyQueue: callback requests join the flush and the cap leaves the rest queued` | Deferral, FIFO, re-entrancy, no hang |
| `Hierarchy: SetParent refuses a dying child or parent and keeps an unchanged call silent` (3.3); `DestroyQueue: a creating call flushes the requests of its callbacks only when no deferral level is held` (3.3); `TransformMath: a Scale of 1e20 and degenerate matrices decompose to finite values` (3.3) | §5, §5.1, §5.3 rules of 3.amend-5 (Q-j, Q-k, Q-m) |
| `Entity: a handle stops resolving after its slot is recycled 4,096 times`; `Scene: CreateEntity fails cleanly at MaxEntities` (3.3); `Scene: Instantiate fails cleanly at MaxEntities` (3.4); `Scene: FindEntityByIndex returns the live entity of GetEntityIndex and nothing for a freed slot` | Sim D8; capacity; `EntityID` lookup |
| `Scene: invariants hold after 1,000 seeded random operations` | §10 property test |
| `Scene: FindEntityByIndex finds nothing at EnTT's null index or beyond`; `Scene: programmer errors assert before anything changes`; `Scene: ForEachInSceneOrder asserts when the callback creates, destroys or reparents`; `Scene: ValidateEntityName and ValidateTag reject ill-formed UTF-8, surrogates, overlongs and C1 controls`; `Scene: CreateEntity at MaxEntities returns an invalid Entity with one error log`; `Scene: CheckInvariants names each corrupted rule`; `SceneStringRule: a line feed passes only where the rule allows it, and bounds apply only where set` (all 3.3) | Lookups, asserts and the string rule (§3.3, §5; S-d, S-i); capacity; §10's messages (S-h) |
| `Entity: ReplaceComponent applied at once reports a removal, then an addition, and keeps the data`; `Hierarchy: SetParent refreshes active state, reports flips before OnParentChanged and ignores an identical call`; `Hierarchy: SetParent keeps the local transform with a warning when a world matrix is not finite`; `Hierarchy: a 100,000-deep chain and a 100,000-child fan are walked, updated and destroyed`; `TransformMath: degenerate and mirrored matrices decompose to finite values` (all 3.3) | §5, §5.1 (S-a, S-g); iterative traversals (ASan) |
| `DestroyQueue: callbacks run deferred and the scene flushes their requests when its call ends`; `DestroyQueue: a request after a capped flush applies after the leftovers`; `DestroyQueue: reparenting into or out of a subtree being destroyed fails and changes nothing`; `DestroyQueue: flushing, changing the observer or ending an unopened deferral asserts`; `RootList: inserts and erases anywhere and keeps sibling order like a vector`; `RootList: FindSibling scans from both ends and gives the size for an absent sibling` (all 3.3; `RootList` holds the roots, `O/Scene/Internal/Core/RootList.h`) | §5.3 (S-c, S-d); the roots' sibling order |
| `ComponentTypes: every data member is described exactly once`; `ComponentTypes: names follow Arch section 10.1`; `ComponentTypes: every synonym of section 3.1 suggests its field` | **(A)** completeness (arity of `T{ AnyField{}... }` = described count, distinct members); name rules; suggestions |
| `ComponentTypes: the synonyms are exactly those of section 3.1`; `ComponentTypes: every string field documents the control-character rule`; `ComponentTypes: units and ranges follow section 3.2` (all 3.4) | §3.1–§3.4: the 15 synonyms, the string sentences in the `TypeInfo` and the generated schema (V-b), every unit symbol, `texels` included (V-ae), and every range |
| `ComponentLaw: non-default values survive JSON and validate against the generated schema`; `ComponentLaw: Copy equals a JSON round trip` | **(A)** component law, JSON part, for every `AllComponents` type; Copy. Both are `TEST_CASE_TEMPLATE`s registered once per component as `<name><Type>` (Requirements B20 cites a glob); the values come from WP 3.4's `NonDefaultValues.h` and the schema check from its `JSONSchemaValidator` (Testing.md §3), which validates `ParseJSON(WriteJSON(value))`, the canonical text that a scene file holds, not `ToJSON`'s doubles (V-aa) |
| `ComponentRegistry: Transform cannot be removed and a second collider is rejected`; `ComponentRegistry: ApplyComponentsPatch swaps collider types and is all-or-nothing` (its unknown component `PointLigth` is one transposition from `PointLight`, within Core.md C8's distance of 2, so the suggestion appears, V-d) | Constraints, patch semantics |
| `ComponentRegistry: ApplyMergePatch resets null fields, merges Script.Fields by key and replaces arrays`; `ComponentRegistry: an invalid merge patch changes nothing and reports every error`; `ComponentRegistry: FromJSON reads a whole object and stores only a valid one`; `ComponentRegistry: Validate reports at the field pointer and changes nothing`; `ComponentRegistry: every content error carries the context code`; `ComponentRegistry: ApplyComponentsPatch notifies removals, then additions, and patches silently`; `ComponentRegistry: ApplyComponentsPatch stops when an observer destroys the entity`; `ComponentRegistry: an undo restore under ParseError brings back a component whose asset was deleted` (all 3.4) | §4 descriptor and patch semantics, error codes (V-h to V-j) |
| `ComponentRegistry: Script.Fields values are null, booleans, finite numbers, strings or 2-4 numbers`; `ComponentRegistry: with a resolver Script.Fields values match their declared types`; `ComponentRegistry: paths become handles, wrong types fail and only handles pass without a registry`; `ComponentRegistry: RigidBody.Layer must name a layer of the context` (3.4, changed by 3.amend-7); `ComponentRegistry: with InvalidArgument an unknown RigidBody.Layer fails only where the input supplies it` (3.amend-7) | §4 context rules: `Script.Fields` shapes and typed forms (V-e), clean reads first and warning codes (V-f, V-g), asset references, held layers (V-ab) |
| `SceneSerializer: FeatureTest.oxscene save, load, save is byte-identical` | **(A)** canonical writer |
| `SceneSerializer: Postion fails at /Entities/0/Components/Transform/Postion with a suggestion` | **(A)** strict reader |
| `SceneSerializer: collects at most 50 errors and creates no scene`; `SceneSerializer: duplicate IDs, dangling parents and parent cycles fail` | Error cap, reference validation |
| `SceneSerializer: missing fields take defaults and unordered entities keep sibling order`; `SceneSerializer: wrong types, non-finite numbers, unknown enums and range violations fail` | Leniency, strictness |
| `SceneSerializer: an unknown RigidBody layer fails and hex colors read as arrays`; `SceneSerializer: undeclared Script fields are kept with a warning`; `SceneSerializer: uniqueness warnings name the first entity in scene order` | Context rules (stub resolver), warnings |
| `SceneSerializer: the Design/Scene.md example is written byte for byte and reads back unchanged`; `SceneSerializer: a Prefab document reads through Deserialize with the Prefab table`; `SceneSerializer: a newer FormatVersion is VersionTooNew and a missing or older one is ParseError`; `SceneSerializer: invalid names and more than MaxEntities entities fail without an assert or a log`; `SceneSerializer: with a registry asset paths read as handles and unknown handles are kept with a warning`; `SceneSerializer: SerializeEntity writes one entity and SerializeSubtree a Prefab named after its root`; `SceneSerializer: Environment, PostProcess, AudioListener and camera warnings point at the first loser`; `SceneSerializer: seeded mutations of a document with every component fail cleanly or load stably` (all 3.4; the last runs 1000 seeded mutants of 1–3 mutations each, and the 10,000 mutations of `FeatureTest.oxscene` below add the rest) | §6.1–§6.4: the canonical example, versions, capacity, references, uniqueness warnings (V-k to V-p), robustness |
| `SceneMigrations: an injected Scene v0 -> v1 step runs through the serializer`; `SceneMigrations: every production step has fixtures and newer versions fail with VersionTooNew` | **(A)** migration fixture (Core's `MigrationTest` fixtures pass in Phase 2); fixture rule |
| `Prefab: instantiation remaps internal references, Script Entity fields included, and keeps external ones`; `PrefabLibrary: caches per handle and drops an entry on a change notification` | **(A)** remapping; prefab cache |
| `Prefab: documents with zero or two roots fail`; `Prefab: an asset path reads as its handle, and a path that names no asset is NotFound at its pointer`; `Prefab: the same generator seed gives the same UUIDs`; `Prefab: PreserveUUIDs restores a destroyed subtree to identical JSON` | One root, asset paths (Assets.md §2.4), determinism, undo restore |
| `Prefab: Instantiate, DuplicateEntity and InstantiateModel send one OnEntitiesCreated in scene order and no callback before it`; `Prefab: DuplicateEntity places the copy right after its source, keeps names, remaps internal references, keeps external ones and honours RootID`; `Prefab: the generic walk remaps EntityRef, EntityRefList, Optional and nested Struct fields and keeps external ones`; `Prefab: Script Entity fields are remapped with a resolver and kept verbatim without one`; `Prefab: DuplicateEntity and InstantiateModel at MaxEntities log one error each and create nothing`; `PrefabLibrary: reads as a document whatever the template's code, so an unregistered handle loads with its warning` (all 3.4) | §7: notification, duplication, the generic remap walk, capacity, the library's read code (V-x) |
| `ModelInstantiation: one root plus one entity per node, with TRS, MeshRenderer materials, lights and cameras (Primary false)` | **(A)** model mapping (synthetic converted `ModelData`) |
| `ModelInstantiation: a name that ValidateEntityName rejects becomes Node <i> with one warning and no assert`; `ModelInstantiation: an empty model gives only the root`; `ModelInstantiation: RootID, the sibling index and the root overrides apply to the root only`; `ModelInstantiation: the light and camera mappings clamp out-of-range and non-finite values as an import does` (all 3.4) | §8 (V-u, V-v) |
| `Scene: Instantiate, DuplicateEntity and InstantiateModel refuse a dying parent`; `Prefab: a UUID drawn twice in one call is drawn again`; `Prefab: a Name that differs from the root name fails at /Name`; `Prefab: an asset path that names no registered asset is NotFound`; `ComponentRegistry: with InvalidArgument a patch reports NotFound only for the handles it sets`; `ModelInstantiation: invalid names become Node <i> and out-of-range lights and cameras are clamped with warnings` (all 3.4) | §4, §6.1, §7, §8 rules of 3.amend-5 (Q-g, Q-l, Q-n, Q-o) |
| `ProjectSettings: defaults round-trip byte-identically and layer, Name and Publishing rules fail with pointers` | Project document |
| `ProjectSettings: StartScene resolves paths to Scene handles and warns for unknown handles` | Reference rule for `StartScene` (§3.3, §9; Assets.md §2.4): a path resolves to its `Scene` handle, and an unknown well-formed handle is kept with a warning |
| `ProjectSettings: with InvalidArgument an unknown StartScene handle fails only when the patch sets it` (3.4, `Tests/Unit/Runtime/ProjectSettingsTests.cpp`, `TEST_SUITE("Runtime")`) | §9 (Q-n) |
| `ProjectSettings: every Publishing rule edge passes, or fails alone at its field`; `ProjectSettings: device names fail in any case, and the names around them pass`; `ProjectSettings: unknown keys in nested sections fail at their pointer with a suggestion`; `ProjectSettings: the first error carries the count of the others, and at most 50 are kept`; `ProjectSettings: the layer rules run only on a Physics section that reads cleanly`; `ProjectSettings: a StartScene handle that the registry knows must name a Scene` (all 3.4) | §9's field rules (V-q to V-s) |
| `ScriptLimits: the TypeInfo describes every field with its range and default` | `ScriptLimits`' ranges and defaults (Scripting.md §4.1) |
| `Robustness: seeded mutations 1 to 2,000 of FeatureTest.oxscene fail without crashing`; `Robustness: seeded mutations 2,001 to 4,000 of FeatureTest.oxscene fail without crashing`; `Robustness: seeded mutations 4,001 to 6,000 of FeatureTest.oxscene fail without crashing`; `Robustness: seeded mutations 6,001 to 8,000 of FeatureTest.oxscene fail without crashing`; `Robustness: seeded mutations 8,001 to 10,000 of FeatureTest.oxscene fail without crashing` (all 3.5) | Arch Q2 under ASan: 10,000 mutations in five cases of 2,000, seeds 1234 + i - 1, each range with every mutation kind and every outcome (docs/Decisions.md, 3.amend-9, X-n, X-o) |
| `FeatureTest: every component appears on an active entity, every field is non-default on some instance and every enumerator appears` | **(A)** Feature Test presence (3.5), per (component, field) (Arch D54): every component is on at least one entity active in the hierarchy, inactive entities may carry the extra non-default copies, and each feature of Arch §16.4's list stays on, checked one by one: the primary camera, the first `Environment`, `PostProcess` and `AudioListener`, and the shadows of the visible meshes and lights (docs/Decisions.md, 3.amend-9, X-u) |
| `FeatureTest: the Tiny entities match the instantiated cooked Tiny.glb` (3.5) | The scene's Tiny subtree equals what `Scene::InstantiateModel` builds from `Tiny.glb` as the editor cooks it (§8), compared as exact text apart from the UUIDs and the root's Transform, which only moves the model onto the floor (X-s) |
| `FeatureTest: the primary camera sees the floor, the Tiny hierarchy and the visible UI elements` (3.5) | The view of the final frame in the project's 640 × 360 window: the floor and every Tiny entity lie in front of the primary camera, between its clip planes and inside the view by 0.1 of its half-extent, and every visible UI element of an active entity lies inside the viewport, a UIText by an upper bound of its size until WP 6.4's `TextLayout::Measure` (X-m, X-n; KI-3-3) |
| `FeatureTestAssets: every committed binary asset equals its generator's output and stays within 64 KiB`; `FeatureTestAssets: cooking a copy of the project reports only the clips' Info lines and leaves every .meta byte-identical`; `FeatureTestAssets: the clips, the model, the environment and the texture cook to their specified products` (all 3.5) | The Feature Test's generated binary assets (Testing.md §3) and their cooks: one Info line per AudioClip and no other diagnostic, exactly the committed `.meta` files, byte for byte, and every product as specified (X-k, X-l, X-t) |
| `FeatureTestProject: Project.oxproj reads without a diagnostic, holds the Feature Test settings and writes back byte-identically`; `FeatureTestProject: every material, Second.oxscene and every .meta file is canonical and reads without a diagnostic`; `FeatureTestProject: a read-only scan of a copy registers every asset with its committed handle and no diagnostic`; `FeatureTestProject: Crate.oxprefab loads without a diagnostic, instantiates with fresh UUIDs and restores byte-identically` (all 3.5) | The project's documents: canonical, read strictly, every asset under its committed handle, and the prefab's instantiation and restore (§6.1, §7, §9) |
