# Onyx Physics Design

Status: **Phase 1 design**, 2026-12-01. Refines `docs/Architecture.md` (authoritative; cited `Arch §x`) and
`docs/Roadmap.md` Phase 8 (WP 8.0 freezes the headers, WP 8.2 implements). It never contradicts them; a needed change
goes to the orchestrator for a `docs/Decisions.md` entry. Facts come from `docs/Research/SimulationScripting.md`
(`Sim §x`) and the pinned Jolt v5.7.0 sources (paths relative to `.cache/research/jolt/`). Units at every C++ API:
metres, kilograms, seconds, radians. JSON, Lua and automation use degrees (Arch §8.2, §11.3).

## 1. Scope

| Part | Responsibility | Location |
|---|---|---|
| `PhysicsEngine` | Jolt process state: allocator, hooks, types, temp allocator, job system, debug-renderer singleton | `Onyx/Physics/` |
| `PhysicsWorld` | One ECS-agnostic simulation: layers, bodies, shapes, stepping, Begin/End contacts, queries, debug draw, readout | `Onyx/Physics/` |
| `PhysicsSystem` | The bridge: Arch §10.4 owners, pre/post-sync, flush hooks, entity contact events, script and automation services | `Onyx/Runtime/Systems/` (Arch D10, D18) |

**Non-goals (v1):** character controller, joints, vehicles, soft bodies, heightfields (Arch §1); per-collider materials
(friction, restitution and layer are per body, Arch §10.4); a `Stay` event (scripts poll state); physics in Edit mode;
cooked collision data (shapes are built with their bodies, §5.3); determinism across environments (Arch §14, D94).

## 2. Build integration (Dependencies §5)

| Jolt option | Value | Rationale |
|---|---|---|
| `CROSS_PLATFORM_DETERMINISTIC` | ON | Same results for any worker count, compiler and configuration (Sim D3; verified 0 vs 11 workers); about 8 % slower |
| `USE_SSE4_1`, `USE_SSE4_2` / every `USE_AVX*`, `USE_LZCNT/TZCNT/F16C/FMADD` | ON / OFF | Jolt's ISA flags are PUBLIC; x86-64-v2 is the Arch §1 floor (Sim D2) |
| `CPP_RTTI_ENABLED`, `CPP_EXCEPTIONS_ENABLED` | ON | Onyx subclasses Jolt interfaces; an exception must unwind through Jolt frames (Sim D5) |
| `DEBUG_RENDERER_IN_DEBUG_AND_RELEASE` / `DEBUG_RENDERER_IN_DISTRIBUTION` | OFF / `NOT OX_DIST` | D21: `JPH_DEBUG_RENDERER` in every non-Dist configuration, never in Dist |
| `JPH_USE_DX12/VK/MTL/CPU_COMPUTE` | OFF | GPU compute needs a host SDK and `dxc` (Sim D4) |
| `OBJECT_LAYER_BITS` / `DOUBLE_PRECISION` | 16 / OFF | 32 object layers (§4); floats stay accurate within about 5 km of the origin |
| `INTERPROCEDURAL_OPTIMIZATION`, `FLOATING_POINT_EXCEPTIONS_ENABLED`, profiler, object stream, install / `USE_STATIC_MSVC_RUNTIME_LIBRARY` | OFF / ON | Dependencies §5; FP traps (MSVC only) would fire on workers running Onyx callbacks; D20 `/MT[d]`. Jolt's CMake also turns `INTERPROCEDURAL_OPTIMIZATION_RELEASE` OFF with the option, so with `OX_DIST` `Vendor/CMakeLists.txt` sets it ON again and Dist links Jolt with LTO like all other code |
| With `OX_SANITIZE`: PUBLIC `JPH_DISABLE_TEMP_ALLOCATOR`, `JPH_DISABLE_CUSTOM_ALLOCATOR` | set by `Vendor/CMakeLists.txt` | Jolt sets them only for configurations named ReleaseASAN or ReleaseTSAN (`Jolt/Jolt.cmake:846`). `JPH_DISABLE_CUSTOM_ALLOCATOR` acts inside Jolt; `JPH_DISABLE_TEMP_ALLOCATOR` changes nothing inside Jolt (only a version-ID bit, `Jolt/Core/Core.h:53`, `RegisterTypes.cpp:88`): it is a switch the client must honour, as Jolt's own tests do (`UnitTests/PhysicsTestContext.cpp:18-22`). Onyx honours it in `PhysicsEngine::Create` step 5, so ASan sees Jolt's temporary allocations in the RelWithDebInfo-based sanitizer presets |

Jolt headers are included only by `Physics/**/*.cpp` and the module-private `Physics/Internal/*.h` (Arch D28: WP 8.0
freezes only `O/Physics/*.h`, WP 8.2 owns `Internal/`), so every
TU that sees Jolt types also sees Jolt's PUBLIC `JPH_*` defines. Tests use the Onyx API only.

## 3. Process lifetime: `PhysicsEngine`

| Step in `PhysicsEngine::Create` (main thread) | Rule |
|---|---|
| 1 `JPH::RegisterDefaultAllocator()` | Before any other Jolt call (Sim §1.2) |
| 2 `JPH::Trace` → `OX_CORE_WARN("Jolt: …")`; `JPH::AssertFailed` (Debug only) → critical log, then the `OX_CORE_ASSERT` failure path | Both may run on workers; spdlog sinks and the log ring are thread-safe (Arch §6). Outside debug dumps Jolt traces only anomalies, so WARN rather than Sim's TRACE |
| 3 `JPH::VerifyJoltVersionID()` | False → `ErrorCode::Internal`, because `RegisterTypes()` would `std::abort()` (`Jolt/RegisterTypes.cpp:70-95`); the executable exits 3 |
| 4 `Factory::sInstance = new JPH::Factory()`, `JPH::RegisterTypes()` | Process-global state |
| 5 `TempAllocatorImplWithMallocFallback(16 MiB)`; `TempAllocatorMalloc` when `JPH_DISABLE_TEMP_ALLOCATOR` is defined (sanitizer builds, §2) | `TempAllocatorImpl` aborts when full; the malloc allocator makes each temporary allocation visible to ASan. A configuration `#ifdef` inside `Physics/Internal`, not a platform `#if` |
| 6 `JobSystemThreadPool`: `SetThreadInitFunction(OnWorkerStart)`, then `Init(cMaxPhysicsJobs, cMaxPhysicsBarriers, n)`, n = max(0, hardware threads − 1) | The main thread runs jobs while it waits. Application names workers `Jolt Worker <i>` in `OnWorkerStart`, because Physics may not include Platform (Arch §4) |
| 7 Non-Dist: one `JPH::DebugRendererSimple` subclass | Jolt's debug renderer is a process singleton (`Jolt/Renderer/DebugRenderer.cpp:75-76`) |

Shutdown runs 7 → 4 in reverse (`UnregisterTypes()`, then `delete Factory::sInstance`). Application owns the engine,
which outlives every `PhysicsWorld` (a live-world count asserts it). A second live instance asserts; create, destroy
and create again in one process is supported (unit tests).

```cpp
namespace Onyx {

	struct PhysicsEngineSpecification
	{
		int32_t WorkerThreadCount = -1;                          // -1 = max(0, hardware threads - 1)
		uint32_t TempAllocatorSize = 16 * 1024 * 1024;           // Bytes; larger requests fall back to malloc
		std::function<void(uint32_t workerIndex)> OnWorkerStart; // Runs on each worker thread as it starts
	};

	// Process-wide Jolt state (Sim §1.2). One live instance, owned by Application. Main thread only.
	class PhysicsEngine
	{
	public:
		// Fails with Internal when the Jolt library was built with another version or other defines.
		static Result<Scope<PhysicsEngine>> Create(const PhysicsEngineSpecification& specification);
		~PhysicsEngine(); // Asserts that no PhysicsWorld is alive

		uint32_t GetWorkerThreadCount() const;
		// Restarts the pool (JobSystemThreadPool::SetNumThreads); never while a world steps. Determinism tests use it.
		void SetWorkerThreadCount(uint32_t count);
	private:
		struct Data; // Jolt objects, defined in Physics/Internal
		Scope<Data> m_Data;

		friend class PhysicsWorld;
	};

}
```

## 4. Layers and project settings

`ProjectSettings.Physics` (Scene.md §9, `O/Runtime/ProjectSettings.h`) owns the schema: `Gravity` (m/s², default
(0, −9.81, 0)) and `Layers`, an array of `{Name, CollidesWith}`. Scene.md validates it with pointers such as
`/Physics/Layers/2/CollidesWith/0`: 1–16 layers, unique names `^[A-Za-z][A-Za-z0-9_]{0,31}$`, `Default` present, and
a symmetric `CollidesWith`. A layer's index is its array position; scenes store names, so reordering is safe.

```json
"Physics": { "Gravity": [0.0, -9.81, 0.0], "Layers": [
	{ "CollidesWith": ["Default", "Player"], "Name": "Default" }, { "CollidesWith": ["Default"], "Name": "Player" } ] }
```

`Physics.SetGravity` changes only the running world. The bridge converts the settings into a `PhysicsLayers` value,
because Physics may not include Runtime (Arch §4).

**Jolt mapping per world** (Sim §1.3, verified in `probes/jolt`): `ObjectLayer = 2 · layer + moving` (moving =
Kinematic or Dynamic; 32 object layers); broad-phase layers `Static` = 0, `Moving` = 1; `ObjectLayerPairFilterTable(32)`
enables (a, b) iff the layers collide and at least one body moves; `BroadPhaseLayerInterfaceTable(32, 2)`;
`ObjectVsBroadPhaseLayerFilterTable(bp, 2, pairs, 32)`. `JPH::PhysicsSystem` holds the three by reference, so they are
members declared before it. Query masks test `mask & (1u << (objectLayer >> 1))`.

```cpp
namespace Onyx {

	// Named collision layers (at most 16) and their symmetric matrix, indexed like ProjectSettings.Physics.Layers.
	// Immutable value; thread-safe.
	class PhysicsLayers
	{
	public:
		static constexpr uint32_t MaxLayers = 16;
		static constexpr uint32_t AllLayers = 0xffffu;

		PhysicsLayers(); // One layer, "Default", colliding with itself
		// names[i] collides with collidesWith[i]. Scene.md has validated the settings; this re-checks count, names
		// and symmetry and fails with InvalidArgument rather than trusting the caller.
		static Result<PhysicsLayers> Create(const std::vector<std::string>& names,
			const std::vector<std::vector<std::string>>& collidesWith);

		std::optional<uint32_t> Find(std::string_view name) const; // Also GetCount(), GetName(), GetDefaultLayer()
		bool ShouldCollide(uint32_t a, uint32_t b) const { return ((m_Masks[a] >> b) & 1u) != 0; }
		// Query mask from layer names; an unknown name is InvalidArgument (Lua raises it).
		Result<uint32_t> MakeMask(const std::vector<std::string>& names) const;
	private:
		std::vector<std::string> m_Names;
		std::array<uint16_t, MaxLayers> m_Masks = {};
	};

}
```

## 5. `PhysicsWorld`

### 5.1 Value types (`Physics/PhysicsTypes.h`; PascalCase POD fields, defaults in parentheses)

| Type | Fields and contract |
|---|---|
| `BodyHandle` | `uint32_t Value` (`0xffffffff` = invalid) = Jolt `BodyID` (23-bit index, 8-bit sequence); `IsValid()`, defaulted `operator<=>`. Valid until `RemoveBody`; its order is deterministic for a deterministic call sequence |
| `MotionType` | `Static = 0, Kinematic, Dynamic`; the bridge maps `RigidBody.BodyType` (Physics cannot include Scene) |
| `ShapeChild` | `ColliderShape Shape` {Box, Sphere, Capsule, Cylinder, ConvexHull, Mesh}; `HalfExtents` (0.5 m); `Radius` (0.5 m); `HalfHeight` (0.5 m, cylindrical part on local Y); `Mesh` (`Ref<const MeshData>`, Assets.md: `Positions` and CCW `Indices` of all submeshes; hulls use the positions only); `MeshKey` (cache key = mesh asset handle, 0 = uncached); `HullTolerance` (1e-3 m); body-space `Position`, `Rotation`, `Scale` (negative X mirrors) |
| `ShapeDesc` | `std::vector<ShapeChild> Children`; none → `EmptyShape`. Results report indices into this vector |
| `BodyProperties` | `Motion` (Dynamic); `Mass` (1 kg); `Friction` (0.5); `Restitution` (0); `LinearDamping`, `AngularDamping` (0.05 /s); `GravityFactor` (1); `LockTranslation`, `LockRotation` (`glm::bvec3`, false); `ContinuousCollision` (false); `AllowSleeping` (true); `Layer` (0). Defaulted `operator==` |
| `BodyDesc` | `Properties`; `Shape`; world `Position`, `Rotation` of the shape origin; initial `LinearVelocity` (m/s), `AngularVelocity` (rad/s); `IsSensor`; `AllowMotionTypeChange` (Jolt `mAllowDynamicOrKinematic`); `CollisionGroup` (0 = none; bodies sharing a non-zero group never interact); `UserData` (the bridge stores the entity UUID) |
| `ShapeDiagnostic` | `ShapeIssue Issue` {BuildFailed, ScaleAdjusted, ConvexFallback}; `DescIndex`; `ChildIndex`; `Message` (Jolt's text, or "scale (1, 2, 1) → (1.333, 1.333, 1.333)") |
| `ContactEvent` | `Type` {Begin, End}; `BodyA` < `BodyB`; `UserDataA`, `UserDataB`; `IsSensor` (either body); Begin only: `Point` (m) and unit `Normal` from A toward B |
| `RaycastQuery` / `OverlapQuery` | `Origin`, `Direction` (normalized by the query; zero = no hit), `MaxDistance` (1000 m) / `Center`, `Radius`; both `LayerMask` (`AllLayers`) |
| `RaycastHit` / `OverlapHit` | `Body`, `ChildIndex`; rays add `Point`, `Normal`, `Distance` (m) |
| `BodyState` | `Motion`, `ShapeKind` {Empty, Single, Offset, Compound}, `Position`, `Rotation`, `LinearVelocity` (m/s, centre of mass), `AngularVelocity` (rad/s), `Layer`, `IsSensor`, `IsSleeping` (never true for Static) |
| `BodyMassProperties` | `Mass` (kg, 0 unless Dynamic), `CenterOfMass` (body space), `Inertia` (`glm::mat3`, kg·m² about the centre of mass) |

### 5.2 Interface

```cpp
namespace Onyx {

	struct PhysicsWorldSpecification
	{
		PhysicsLayers Layers;
		glm::vec3 Gravity = { 0.0f, -9.81f, 0.0f }; // m/s²
		uint32_t MaxBodies = 65536;                 // JPH::PhysicsSystem::Init capacities (Sim §1.2); tests lower
		uint32_t MaxBodyPairs = 65536;              // them to provoke EPhysicsUpdateError
		uint32_t MaxContactConstraints = 10240;
	};

	// One Jolt simulation for one runtime scene; knows nothing about entities. Main thread only; never during Step()
	// or from a Jolt callback (asserted). Uses only the locking BodyInterface and BodyLockRead/Write (Sim D6).
	class PhysicsWorld
	{
	public:
		PhysicsWorld(PhysicsEngine& engine, const PhysicsWorldSpecification& specification);
		~PhysicsWorld(); // Removes and destroys every body; no events

		// Creates and adds one body (activated unless Static). Unsupported when MaxBodies is reached; InvalidArgument
		// for six locked axes on Dynamic or a non-Kinematic sensor. Shape problems go to diagnostics (§5.3).
		Result<BodyHandle> CreateBody(const BodyDesc& desc, std::vector<ShapeDiagnostic>& diagnostics);
		// Start-of-scene bulk add in input order: AddBodiesPrepare/Finalize, then OptimizeBroadPhase.
		std::vector<BodyHandle> CreateBodies(std::span<const BodyDesc> descs, std::vector<ShapeDiagnostic>& diagnostics);
		std::vector<ContactEvent> EndContacts(BodyHandle body); // End for every touching or dormant pair; forgets them
		void RemoveBody(BodyHandle body); // Forgets its pairs silently and wakes the bodies around it (§5.4)

		void SetShape(BodyHandle body, const ShapeDesc& shape, std::vector<ShapeDiagnostic>& diagnostics);
		void SetProperties(BodyHandle body, const BodyProperties& properties); // Applies only the changed fields
		void SetPose(BodyHandle body, const glm::vec3& position, const glm::quat& rotation); // Teleport
		void MoveKinematic(BodyHandle body, const glm::vec3& position, const glm::quat& rotation, float deltaTime);

		// Velocities: m/s at the centre of mass and rad/s. Forces (N) and torques (N·m) act on the next Step only;
		// impulses are N·s and N·m·s. Dynamic bodies only (§5.4).
		glm::vec3 GetLinearVelocity(BodyHandle body) const; // Also SetLinearVelocity, Get/SetAngularVelocity
		void AddForce(BodyHandle body, const glm::vec3& force); // Also AddImpulse, AddTorque, AddAngularImpulse
		void WakeUp(BodyHandle body);
		bool IsSleeping(BodyHandle body) const;
		void SetGravity(const glm::vec3& gravity); // Also wakes every Dynamic body (Jolt does not); GetGravity()

		// Advances deltaTime seconds (finite, > 0); returns the step's Begin/End events in pair order (§5.5).
		std::vector<ContactEvent> Step(float deltaTime);

		// Closest hit; ties by (body UserData = owner UUID, sub-shape ID). CastRayAll sorts by (fraction, UserData,
		// sub-shape ID). Both as §5.6 states.
		std::optional<RaycastHit> CastRay(const RaycastQuery& query) const;
		std::vector<RaycastHit> CastRayAll(const RaycastQuery& query) const;
		std::vector<OverlapHit> OverlapSphere(const OverlapQuery& query) const; // Unique, sorted by (handle, child)

		bool IsValid(BodyHandle body) const;
		BodyState GetBodyState(BodyHandle body) const;
		BodyMassProperties GetMassProperties(BodyHandle body) const;
		void DrawDebug(DebugDrawList& list); // Wireframe of every body; a no-op in Dist (no JPH_DEBUG_RENDERER, D21)
	private:
		struct Data; // JPH::PhysicsSystem, layer tables, listener, pair tracker, shape cache; Physics/Internal
		Scope<Data> m_Data;
	};

}
```

### 5.3 Shapes

1. **Leaves.** Box → `BoxShapeSettings(HalfExtents)` (Jolt's 0.05 m convex radius, clamped to the smallest extent);
   Sphere → `SphereShapeSettings`; Capsule, Cylinder → `…ShapeSettings(HalfHeight, Radius)` (the cylinder is Jolt's
   least stable shape, Sim §1.4); ConvexHull → `ConvexHullShapeSettings(Positions)` with `mHullTolerance`, where Jolt
   keeps at most 256 hull vertices and accepts the capped approximation (`ConvexHullShape.cpp:60-61`); Mesh →
   `MeshShapeSettings(Positions, Indices)`, sanitized, single-sided CCW. Each `Create()` result is checked; an error
   becomes `BuildFailed` with Jolt's text and the child is skipped.
2. **Convexity.** A Mesh child on a Dynamic body or a sensor is built as the ConvexHull of its positions and reports
   `ConvexFallback`: Jolt cannot simulate a dynamic mesh, and a mesh sensor misses bodies fully inside it. A
   `SetProperties` change to Dynamic rebuilds the shape.
3. **Scale.** Each leaf is `ScaleShape(Scale)`. When `MakeScaleValid(|Scale|)` differs from `|Scale|` (relative
   1e-4), the child reports `ScaleAdjusted` with both values (Sphere, Capsule: uniform average; Cylinder: XZ average;
   Sim §1.4). Primitives ignore the sign; hulls and meshes mirror.
4. **Placement.** Children go through `StaticCompoundShapeSettings::AddShape(Position, Rotation, leaf, childIndex)`.
   Jolt returns the leaf itself for one child at the origin, a `RotatedTranslatedShape` for one posed child and a
   `StaticCompoundShape` for two or more (`StaticCompoundShape.cpp:28-56`), exactly Arch §10.4. The compound user data
   keeps the authored index, so results name the right child even when others were skipped. No child left →
   `EmptyShape` (collides with nothing; mass 1, unit inertia, `EmptyShape.cpp:30-35`), so a `RigidBody` without solid
   colliders still falls and takes forces.
5. **Mass.** Dynamic bodies and `AllowMotionTypeChange` statics use `EOverrideMassProperties::CalculateInertia` with
   `Mass` (Sim §1.3). `SetShape` calls Jolt's `SetShape(…, false, …)`, then re-applies
   `MotionProperties::SetMassProperties(allowedDOFs, shape mass scaled to Mass)` under `BodyLockWrite`, because
   `inUpdateMassProperties = true` recomputes mass from density and drops the authored `Mass` (`Body.cpp:123-124`).
6. **Cache.** Mesh-derived leaves (before scaling) are cached per world by `(MeshKey, kind, HullTolerance)`, failures
   included. Primitives are rebuilt each time. Shapes are immutable and shared by reference.

### 5.4 Body semantics

| Topic | Rule |
|---|---|
| Creation | `BodyCreationSettings` from `BodyDesc`. Non-zero `CollisionGroup` → `CollisionGroup(filter, group, 0)` with one shared, pure `GroupFilter` that rejects equal group IDs. A sensor must be Kinematic with `AllowSleeping = false` (Sim D7) |
| Locks | `EAllowedDOFs` on **world** axes (`AllowedDOFs.h:14-19`), Dynamic only: Jolt masks `MoveKinematic` velocities with them (`MotionProperties.inl:17-20`), so kinematic and static bodies use `All` |
| Motion | `ContinuousCollision` → `EMotionQuality::LinearCast` (Dynamic only; sensors stay Discrete). Type changes use `SetMotionType` + `SetObjectLayer` (moving bit); a Static body changes type only if created with `AllowMotionTypeChange` (`Body.cpp:42`) |
| Properties | `SetProperties` applies changed fields only: friction, restitution, gravity factor, layer, motion quality through `BodyInterface`; damping, `AllowSleeping`, mass, DOFs under `BodyLockWrite`. Every change wakes a non-static body |
| Forces | Dynamic only, else no effect (Jolt). Forces and torques last until the next `Step` (`Body.h:179`); impulses and velocity setters wake the body. Velocities clamp at Jolt's 500 m/s and 0.25·π·60 rad/s (2700 °/s) |
| Teleport | `SetPose`: Dynamic and Kinematic → `SetPositionAndRotation(Activate)`, velocities kept; Static → `SetPositionAndRotationWhenChanged(DontActivate)`. The bridge moves kinematic bodies only by `MoveKinematic` |
| Waking | Jolt wakes nothing when a body is removed or moved (Jolt `Docs/Architecture.md:423`). `RemoveBody`, `SetPose` and `SetShape` wake the sleeping Dynamic bodies whose **exact** bounds overlap the old (and new) bounds grown by 5 cm: candidates from `BroadPhaseQuery::CollideAABox`, re-tested against `Body::GetWorldSpaceBounds()`, sorted by handle, then `ActivateBodies`. Broad-phase results alone are not deterministic (`Docs/Architecture.md:808`) |
| Stepping | `collisionSteps = max(1, ceil(deltaTime · 60 − 0.001))`: `1/60.0f · 60` rounds above 1 in float, so a plain `ceil` gives 2. Each `EPhysicsUpdateError` flag warns once per world (contacts were dropped) |

### 5.5 Contacts

- **Listener** (`noexcept` overrides). `OnContactAdded` appends `{Body1, Body2, SubShape1, SubShape2, Added,
  IsSensor, Point = midpoint of manifold point 0 on both shapes, Normal = mWorldSpaceNormal}`; `OnContactRemoved`
  appends `{…, Removed}`. It reads only the two `const Body&` (a locking call would deadlock, Sim §1.5). The buffer is
  a `std::vector` under a `std::mutex`, reserved to the last high-water mark before `Update`; a failed append is
  caught in the callback and reported after `Update`.
- **Ordering.** After `Update` the main thread sorts the buffer by (Body1, Body2, Added before Removed, sub-shape IDs)
  and counts touching sub-shape pairs per body pair. This is exact for one collision step, whose `Added` callbacks all
  precede its `Removed` callbacks (`PhysicsSystem.cpp:2414-2426`). With several collision steps a separation and
  re-touch inside one `Step` nets out, while a touch that starts and ends inside it still gives Begin, then End.

| Transition of a body pair (evaluated after `Update`) | Event |
|---|---|
| 0 → ≥ 1, pair not dormant | Begin, with point and normal of the first `Added` in sort order |
| ≥ 1 → 0, both bodies still added and neither active | None: the pair turns **dormant**. Jolt drops the contacts of a sleeping island (`ContactListener.h:103-104`), yet the bodies still touch |
| ≥ 1 → 0 otherwise | End |
| Dormant pair back to ≥ 1 | None (touching again) |
| Dormant pair still 0 after an `Update` that began with one of its bodies active | End |
| `EndContacts(body)` | End for each touching or dormant pair; Jolt's later `Removed` for the body (`ContactListener.h:134`) is ignored |

Pair state lives in a `std::map` keyed by the ordered handle pair (deterministic iteration). Kinematic sensors detect
Dynamic bodies, Kinematic bodies and other sensors, never Static ones (`Body.inl:39-44`;
`mCollideKinematicVsNonDynamic` stays off, Sim §1.5). Solid contacts need a Dynamic body.

### 5.6 Queries

Queries use `NarrowPhaseQuery`, a layer-mask `ObjectLayerFilter` and a `BodyFilter` that rejects sensors (Jolt queries
return sensors, Sim §1.3). Rays use `mTreatConvexAsSolid = false` with back faces ignored (`RayCast.h:84`), so a ray
that starts inside a collider does not hit it (the "ground check from inside my own capsule" case). `CastRay` keeps
the minimum of (fraction, body `UserData`, sub-shape ID) and sets its early-out fraction one ulp above the best, so
equal-distance hits (a ray down the seam of two blocks) resolve identically every run; the bridge stores the owner's
UUID as every solid body's `UserData`, so ties break by owner UUID exactly as the Lua API promises (Scripting.md §9.5);
`CastRayAll` collects all hits and sorts them by (fraction, `UserData`, sub-shape ID).
`Point = Origin + fraction · MaxDistance · Direction`; `Normal` comes from `Body::GetWorldSpaceSurfaceNormal` under
`BodyLockRead` (Sim §1.6, verified). `OverlapSphere` runs `CollideShape` with a `SphereShape`, deduplicated per (body,
child). `ChildIndex` comes from the compound user data.

**Debug draw and readout.** `DrawDebug` points the engine's `DebugRendererSimple` subclass at `list` and calls
`JPH::PhysicsSystem::DrawBodies` (wireframes in Jolt's motion-type colors; triangles arrive as three lines).
`GetBodyState` is the cheap per-step readout for `StateHash` and `physics.get_body`; `GetMassProperties` serves tests.

## 6. `PhysicsSystem` bridge (`Runtime/Systems`)

### 6.1 Owners, bodies and leaves (Arch §10.4 made precise)

| Rule | Detail |
|---|---|
| Owner | An active entity with a `RigidBody`; or an active entity with a solid collider and no `RigidBody` on itself or any ancestor (an implied Static body with `RigidBody` defaults that never changes type) |
| Membership | An entity carries at most one collider (Arch §10.3). Each active solid collider joins its nearest ancestor-or-self `RigidBody`; colliders of implied owners never merge |
| Child order | Scene order of the collider entities (Arch §10.2) = `ShapeDesc` order |
| Explicit `RigidBody` | Created with `AllowMotionTypeChange`, so a `BodyType` edit keeps the body and its contacts |
| Triggers | Every active `IsTrigger` collider gets its own body: Kinematic sensor, `AllowSleeping = false`, `MoveKinematic` to its entity every step. It takes the layer and `CollisionGroup` of its owning `RigidBody` (nearest ancestor-or-self), else `Default` and none, so a trigger never reports its own body |
| Groups | `CollisionGroup` = creation index + 1 of the `RigidBody` entity, stable when the body is re-created |
| `MeshCollider` | `Mesh` null → the entity's `MeshRenderer.Mesh`; neither → collider skipped with a warning. The `MeshData` comes from `AssetManager::Get<MeshData>` (a failed load skips the collider with an error); its handle is the `MeshKey` |
| Inactive | Entities inactive in the hierarchy own no bodies and contribute no colliders (Arch §10.2) |

**Leaf placement.** For collider entity `C` in the body of owner `O`: `M = inverse(B) · World(C) · T(Offset)`, where
`B` is `O`'s world translation and rotation without scale. Scene's `DecomposeTransform` (Scene.md §5.1) splits `M`
into the child's `Position`, `Rotation` and `Scale` (X carries the sign when `det(M) < 0`). For `C = O` this is
`Position = S ⊙ Offset`, `Scale = S`, with `S` the owner's world scale. When it reports shear (a rotated child under a
non-uniformly scaled ancestor), its approximation is kept and the entity warns once. A trigger uses `O = C`.

**Rebuild key**, compared exactly every fixed step: collider component values, the local `Transform` of every entity
below `O` on the path to each collider (collider included), and the local `Scale` of `O` and every ancestor. The
owner's own `Translation` and `Rotation` are excluded (post-sync writes them), so a moving body never rebuilds.

### 6.2 Fixed-step order (one iteration of Arch §5 step 4)

1. **Refresh** world transforms of entities edited since the last refresh (Scene), so `OnFixedUpdate` edits count.
2. **Structure.** Re-derive owners of the entities that `SceneObserver` (Scene.md §5.3) reported since the last step,
   forwarded by SceneRuntime through `PhysicsSystem::OnSceneChanged`: created, `RigidBody` or collider added,
   reparented, re-activated. Remove bodies whose owner vanished, queuing their End events for this step.
3. **Create** new solid and trigger bodies in creation order (Runtime.md); apply each one's pending operations (§6.3).
4. **Update** existing bodies in creation order: (a) changed `RigidBody` fields → `SetProperties`; (b) changed rebuild
   key → `SetShape`; (c) pose: Kinematic and trigger bodies `MoveKinematic(world pose, dt)`; a Static body `SetPose`
   when its world pose differs from the cached one; a Dynamic body `SetPose` (teleport) when its world pose differs
   from the one cached at the last post-sync.
5. `PhysicsWorld::Step(dt)`.
6. **Post-sync** active Dynamic bodies by (hierarchy depth, creation index), parents first: `DecomposeTransform` of
   `inverse(parentWorld) · T(p) · R(q)` gives the local `Translation` and canonical Euler `Rotation` (Scene.md §5.1);
   the local `Scale` is kept. Then `UpdateWorldTransforms(entity)` refreshes the subtree, the refreshed world pose is
   cached, and the interpolation poses shift (previous ← current ← body pose).
7. **Events.** Step events and queued Ends map to entities (`UserData` = UUID, then the handle table), expand to both
   sides and sort by (smaller UUID, larger UUID, Collision before Trigger, emission order), the smaller UUID's side
   first. SceneRuntime dispatches them, then flushes (Arch §5).

The cached pose is taken **after** the refresh and Scene computes world transforms with one function, so an unedited
entity compares equal bit for bit and never teleports. A step costs O(bodies + colliders) comparisons; hierarchy walks
happen only for reported entities. `OnRuntimeStart()` bulk-creates the start bodies in scene order before any
`OnCreate`, so scripts find their bodies at start.

### 6.3 Flush, pending operations, teardown

- **Flush** (Arch §5). SceneRuntime's `SceneObserver` callbacks `OnEntitiesDestroying` (children first, after
  `OnDestroy`), `OnActiveInHierarchyChanged` (entities turned inactive) and `OnComponentRemoving` (a physics
  component) call `EndContacts(entity, reason)`, dispatch the events while the entity is still valid, then call
  `RemoveBodies(entity, reason)`. Receivers are the sides that are valid, active and not being destroyed, so a
  destroyed or deactivated entity gets nothing; a component removal notifies both sides. An owner that only lost a
  child collider rebuilds at the next pre-sync.
- **Pending operations.** A script call on an entity whose body is created at the next pre-sync (spawned this frame)
  is queued in call order; velocity getters return the queued values. An entity without a body (inactive, or no
  `RigidBody` or collider) ignores calls and its getters return zero. A force, impulse, torque or velocity setter on a
  Static or Kinematic body returns `InvalidArgument` naming the body type, raised as a Lua error (Arch D56; the same
  rule as Scripting.md §9.4 and Runtime.md §7).
- **Teardown.** Stop and scene switches remove all bodies without events (Arch §10.5).

### 6.4 Interface

```cpp
namespace Onyx {

	enum class ContactKind : uint8_t { Collision = 0, Trigger };
	enum class BodyRole : uint8_t { Solid = 0, Trigger }; // An entity can own one body of each role
	enum class BodyRemovalReason : uint8_t { Destroyed = 0, Deactivated, ComponentRemoved };

	// One callback for one side of a pair (Arch §11.2): the canonical contact representation. SceneRuntime copies each
	// into ScriptHost.h's ScriptContactEvent field for field, keeping this order (Arch D86, Runtime.md §8).
	struct EntityContactEvent
	{
		ContactEventType Type = ContactEventType::Begin;
		ContactKind Kind = ContactKind::Collision;
		Entity Receiver;
		Entity Other;
		glm::vec3 Point = { 0.0f, 0.0f, 0.0f };  // Collision Begin only (m)
		glm::vec3 Normal = { 0.0f, 0.0f, 0.0f }; // Collision Begin only: unit, from Other toward Receiver
	};

	// Body-space leaves of an owner's colliders (§6.1): {Collider entity, ShapeChild, IsTrigger, HasShear}. Pure;
	// the editor's collider outlines use it too.
	std::vector<ColliderLeaf> CollectColliderLeaves(const Scene& scene, Entity owner);

	// Bridges one runtime Scene to its PhysicsWorld (Arch §5, §10.4). Owned by SceneRuntime; main thread only.
	// Iterates bodies in creation order; its UUID lookup table is never iterated (Arch §14).
	class PhysicsSystem
	{
	public:
		PhysicsSystem(Scene& scene, PhysicsEngine& engine, const PhysicsSettings& settings, AssetManager& assets);
		~PhysicsSystem(); // Removes every body without events

		void OnRuntimeStart();                                     // Start bodies in scene order, before any OnCreate
		// SceneObserver changes forwarded by SceneRuntime in call order (Scene.md §5.3): created entities, a RigidBody or
		// collider added, SetParent, re-activation. Marks owners dirty for §6.2 step 2; never touches Jolt. Removal and
		// deactivation arrive through EndContacts/RemoveBodies at flushes (§6.3).
		// SceneChange (Runtime/Systems/SceneChange.h, frozen by WP 8.0, shared with ScriptSystem::OnSceneChanged):
		// {Kind (Created, ComponentAdded, ParentChanged, Activated), Entity, const ComponentDescriptor* Component}.
		void OnSceneChanged(std::span<const SceneChange> changes);
		// §6.2 steps 1-7 in one call (Runtime.md §3.2 step 4 calls only this; sub-steps are traced via RuntimeTrace).
		std::vector<EntityContactEvent> Step(float fixedTimestep);
		std::vector<EntityContactEvent> EndContacts(Entity entity, BodyRemovalReason reason); // §6.3
		void RemoveBodies(Entity entity, BodyRemovalReason reason);

		// Body services behind Runtime's ScriptPhysics adapter (Scripting.md §11.1): SI units and rad/s; the adapter alone
		// converts Lua's deg/s (Arch D56). Queued for pending bodies; InvalidArgument for Static or Kinematic (§6.3).
		Result<void> AddForce(Entity entity, const glm::vec3& force); // Also AddImpulse, AddTorque, AddAngularImpulse
		glm::vec3 GetLinearVelocity(Entity entity) const;     // Also Set…, Get/SetAngularVelocity, IsSleeping, WakeUp
		// EntityRaycastHit = RaycastHit with Entity (the body owner, as in contact events) and Collider (the hit
		// collider's entity: a compound's child, or the owner) in place of Body and ChildIndex (Arch §11.3).
		std::optional<EntityRaycastHit> Raycast(const RaycastQuery& query) const; // Also RaycastAll
		std::vector<Entity> OverlapSphere(const OverlapQuery& query) const;      // Unique body owners, by UUID
		PhysicsWorld& GetWorld() { return *m_World; }

		void CollectBodyStates(std::vector<BodyStateRecord>& out) const; // §7: solid bodies, owner scene order (Runtime.md §6)
		// Step 6 of Arch §5: one PresentationPose (RenderSceneBuilder.h) per active Dynamic body owner, in scene order,
		// lerp(previous, current, alpha) and slerp for rotation from the poses post-sync cached; alpha in [0, 1).
		void CollectPresentationPoses(float alpha, std::vector<PresentationPose>& out) const;
		std::optional<BodyState> GetBodyState(Entity entity, BodyRole role) const; // physics.get_body
	private:
		Scope<PhysicsWorld> m_World;
		std::vector<BodyRecord> m_Bodies;                  // Creation order; the §6.1 and §6.2 caches
		std::unordered_map<UUID, uint32_t> m_BodyByEntity; // Lookup only
	};

}
```

## 7. Invariants, threading, determinism

1. Every Jolt call runs on the thread that created the world and outside `Update` (a stepping flag asserts both).
2. Bodies carry no scale; scale lives in the leaves. A Dynamic body's mass equals `RigidBody.Mass` after any change.
3. Handles, Jolt IDs and pointers never reach Lua, JSON or automation; entities and UUIDs do.
4. A body exists iff §6.1 says so. After pre-sync, kinematic, static and trigger bodies hold their entities' world
   poses (kinematic ones at the end of the step); after post-sync each dynamic owner's world pose equals its body's.
5. Per pair: Begin before End and never two Begins without an End; End arrives at the latest when a body is removed.
6. Every `PhysicsWorld` dies before the `PhysicsEngine`; no Jolt shape outlives `UnregisterTypes()`.

| Thread | Physics work | Rule |
|---|---|---|
| Main | Every call into `PhysicsEngine`, `PhysicsWorld`, `PhysicsSystem`; runs jobs while `Update` waits | Single writer (Arch §6) |
| Jolt workers (n) | Jobs inside `Update`: contact listener, group filter, `Trace`, `AssertFailed` | The listener only appends under `std::mutex`; the filter is pure; no ECS, Lua or locking interface (Sim D6) |

Thread-safe types (`PhysicsLayers`, the contact buffer) say so in their headers; TSan runs `unit` at every phase gate.

**Determinism** (Arch §14, Sim §5.3). Call order is fixed: start bodies in scene order, later bodies in creation order,
pre-sync in creation order, post-sync by (depth, creation index), flush removals in request order, pending operations in
call order. Results do not depend on the worker count (`CROSS_PLATFORM_DETERMINISTIC`). Contact events, multi-hit
results and wake sets are sorted; closest-hit ties break by owner UUID (body `UserData`), then sub-shape ID; iteration
never touches an `unordered_map`. **`StateHash` inputs** (Runtime.md): for each solid body in owner scene order, the
owner UUID, linear and angular velocity (raw rad/s float bits) and the sleeping flag. Sensor bodies are excluded,
because their state is a function of transforms the scene JSON already hashes. Interpolation poses are presentation-only
and never hashed.

## 8. Error handling

| Condition | Class | Behaviour |
|---|---|---|
| Jolt version or define mismatch | Build | `PhysicsEngine::Create` → `Internal`; startup exits 3 |
| A shape child fails to build | Data | `BuildFailed`; child skipped; the bridge logs one error per entity per runtime scene; `EmptyShape` if none remain |
| Scale not representable, shear, non-convex mesh on a Dynamic body or trigger, `MeshCollider` without a mesh | Data | Adjusted, approximated, hulled or skipped; one warning per entity per runtime scene (Arch §10.3) |
| `MaxBodies` reached | Environment | `Unsupported`; the entity runs without a body; one error per world |
| `EPhysicsUpdateError` | Environment | One warning per flag per world |
| Non-finite or out-of-range script or RPC values | Data | Bindings raise a Lua error, commands return `InvalidArgument`. `PhysicsWorld` also ignores non-finite input with one error per world, since Jolt would poison the island |
| Unknown layer name, six locked axes, non-convex trigger written at runtime | Data | Rejected by the component setter as at load (Scene.md, Arch §10.3); the bridge treats an unknown layer as `Default`. A command or Lua write that leaves `Layer` alone keeps a layer that the body already held, which the project no longer defines, with a `NotFound` warning, and `project.validate` lists the entity (Scene.md §4; docs/Decisions.md, WP 3.4, V-ab) |
| Invalid handle, call during `Step`, wrong thread | Programmer | `OX_CORE_ASSERT`; no-op in Dist |
| Jolt assert (Debug) | Programmer | Critical log with file and line, then the assert failure path |

## 9. Editor, Lua and automation

**Editor** (Editor.md): reflected inspector fields, with `RigidBody.Layer` as a combo of project layers and the locks
labelled "world axes, Dynamic only"; a Project Settings Physics panel (gravity, layer list, a checkbox matrix that
writes both sides of `CollidesWith`) through `project.set_settings`; collider outlines from `CollectColliderLeaves`, the
placement the simulation uses; a Play and Simulate "Physics bodies" overlay from `DrawDebug` (non-Dist).

| Lua (signatures in Scripting.md) | Behaviour |
|---|---|
| `RigidBody:AddForce(f)`, `:AddTorque(t)` | N, N·m. They act on the next fixed step only, so continuous forces belong in `OnFixedUpdate` (Sim §1.3) |
| `RigidBody:AddImpulse(j)`, `:AddAngularImpulse(j)` | N·s, N·m·s; wake the body |
| `RigidBody:Get/SetLinearVelocity` | m/s at the centre of mass |
| `RigidBody:Get/SetAngularVelocity` | **deg/s** at the Lua boundary; the binding passes the value through and Runtime's `ScriptPhysics` adapter converts to and from rad/s exactly once (Arch D56); `PhysicsSystem` and `PhysicsWorld` are rad/s |
| `RigidBody:IsSleeping()`, `:WakeUp()` | A Static body reports `false`; waking it does nothing |
| `Physics.Raycast(origin, direction, maxDistance[, layers])` | Closest `{Entity, Collider, Point, Normal, Distance}` or `nil`; `Entity` is the body owner (as in collision callbacks), `Collider` the hit collider's entity (a compound's child, or the owner) |
| `Physics.RaycastAll(…)`, `Physics.OverlapSphere(center, radius[, layers])` | Hits sorted by (Distance, UUID); unique body owners sorted by UUID |
| `Physics.GetGravity()`, `Physics.SetGravity(g)` | m/s². Setting wakes every Dynamic body and lasts until the scene unloads |
| Callbacks | `OnCollisionBegin(other, {Point, Normal})`, `OnCollisionEnd(other)`, `OnTriggerBegin(other)`, `OnTriggerEnd(other)` go to the body owner or trigger entity; `Normal` points from `other` to the receiver; sleeping does not end a contact (§5.5) |

Component field writes take effect at the next fixed step. Forces, impulses, torques and velocity setters on a Static
or Kinematic body raise a Lua error naming the body type (kinematic bodies follow their `Transform`); on an entity
without a body they are ignored and getters return zero (§6.3, Arch D56). `layers` is a list of layer names; an unknown
name raises a Lua error.

**Automation.** `physics.get_body {Entity}` (Play or Simulate; Edit → `WrongMode`; unknown entity → `NotFound`)
returns `{Entity, Solid, Trigger, State}`; `Solid` and `Trigger` are `null` when absent, otherwise
`{AngularVelocity (deg/s), BodyType, CenterOfMass, IsSleeping, Layer, LinearVelocity, Mass, Position, Rotation (deg),
Shape}`, for example `"Solid": {"BodyType": "Dynamic", "IsSleeping": true, "Position": [0.0, 0.5, 0.0], …}`. Layers
and gravity go through `project.get_settings` and `project.set_settings`, validated by `ProjectSettings` (Scene.md §9);
`project.validate` lists entities that name unknown layers.

## 10. Platform notes

| Platform | Notes |
|---|---|
| Linux x86-64 | Jolt adds PUBLIC `-msse4.2 -mpopcnt` to Onyx TUs (x86-64-v2, Arch §1). Workers are named with `pthread_setname_np` (at most 15 bytes; `Jolt Worker 10` fits) |
| Windows x64 | `/MT[d]` through `USE_STATIC_MSVC_RUNTIME_LIBRARY` (a mismatch is LNK2038). No `/arch` flag: SSE4 comes from `JPH_USE_SSE4_*` intrinsics, which MSVC allows without one. Jolt emits those PUBLIC definitions for MSVC only when `CMAKE_VS_PLATFORM_NAME` is x86 or x64 (`Jolt.cmake:974-983`), which only Visual Studio generators set, and MSVC never defines `__SSE4_1__`, so with Onyx's Ninja presets `Jolt/Core/Core.h:177-181` would fall back to SSE2; `Vendor/CMakeLists.txt` therefore adds `target_compile_definitions(Jolt PUBLIC JPH_USE_SSE4_1 JPH_USE_SSE4_2)` for MSVC x64 (PUBLIC, as Jolt's own `EMIT_X86_INSTRUCTION_SET_DEFINITIONS`, so consumers match). FP exceptions stay off; `/fp:precise` engine-wide (Arch §3.3); `SetThreadDescription` |
| macOS universal | `CMAKE_OSX_ARCHITECTURES` contains arm64, so Jolt adds no ISA flags or `JPH_USE_SSE4_*` (`Jolt.cmake:988`): `-msse4.2` never reaches the arm64 slice, and the x86_64 slice uses Apple Clang's default ISA, below §2's x86-64-v2 floor (`docs/KnownIssues/KI-2-1.md`, which WP 8.2 resolves). Results stay correct; the arm64 and x86_64 slices are different `Architecture`s, so hashes are promised only within one environment (Arch §14, D94). `pthread_setname_np` names only the calling thread, so naming runs inside each worker |
| All | Physics touches no files or OS APIs: mesh data arrives as `MeshData`, thread naming through `OnWorkerStart` |

## 11. Open risks

| Risk | Mitigation |
|---|---|
| Dormant-rule edge: a body that falls asleep and is woken in the next step may get End, then Begin one step later | Rare and deterministic; tests cover the common paths; a `BodyActivationListener` could refine it later |
| Triggers attached to dynamic bodies lag one fixed step (moved by `MoveKinematic` after post-sync) | Documented; Jolt has no sensor sub-shapes |
| Repeated Jolt init and shutdown in one process is not an upstream test case | Covered by a unit test; fallback: one engine per test process |
| Runtime hull and mesh building for large `MeshCollider`s | Per-world cache by mesh handle; cooked collision data can later sit behind `ShapeChild` |
| Precision beyond about 5 km from the origin | Documented limit; `DOUBLE_PRECISION` would change the API to `RVec3` |
| MSVC and Apple Clang builds are untested here | CI unit tests plus the ported `probes/jolt` (Sim §6) |
| `Physics/Internal/` must stay out of WP 8.0's freeze | Resolved by Arch D28: WP 8.0 freezes `O/Physics/*.h`, WP 8.2 owns `O/Physics/Internal/**`, and the layering lint admits Jolt includes there |

## 12. Tests

Unit tests live in `Tests/Unit/Physics/` (WP 8.2's owned path, the bridge included), `TEST_SUITE("Physics")`, label
`unit`, CPU only. A `PhysicsFixture` creates a `PhysicsEngine` with an explicit worker count and a world; bridge tests
build a `Scene` from JSON without scripts and capture logs to count warnings.

| Roadmap Phase 8 acceptance | Test case |
|---|---|
| Drop test matches the analytic fall | `PhysicsWorld: a dropped sphere follows the analytic fall`: damping 0, 60 steps of 1/60 s from y = 10; within 1e-3 m of symplectic Euler `10 − ½·g·t·(t + dt)` and 0.1 m of `10 − ½·g·t²` |
| L-shaped compound: mass properties, one body | `PhysicsWorld: an L-shaped compound has the expected mass properties` (three unit boxes, `Mass` 3: centre of mass and parallel-axis inertia within 1e-4); `PhysicsSystem: an L-shaped compound lands as one rigid body` (children keep relative poses within 1e-5) |
| Trigger with a sleeping body; layer matrix | `PhysicsContacts: a trigger keeps a sleeping body until it leaves` (Begin; sleep without End; End after the trigger moves away); `PhysicsContacts: ignored layer pairs neither collide nor report` |
| Raycast points and normals | `PhysicsQueries: ray hits on every collider shape have exact points and normals` (all six shapes; 1e-4) |
| 200-body hash, 0 and 11 workers | `PhysicsWorld: a 200-body state hash is independent of the worker count` (300 steps at 0 and 11 workers via `SetWorkerThreadCount`, plus a repeat run) |
| End to the partner while the entity is valid | `PhysicsSystem: destroying an entity mid-contact sends End to the partner first` |
| Scale and convex warnings | `PhysicsSystem: a non-uniformly scaled sphere warns once` (across rebuilds and re-activation); `PhysicsSystem: a dynamic non-convex MeshCollider warns once and collides as a hull` |

**Further unit cases** (`<Type>: <behaviour>`):
- `PhysicsEngine`: init, shutdown and re-init in one process; `SetWorkerThreadCount` restarts the pool.
- `PhysicsLayers`: `Default` is found at any index; asymmetric `CollidesWith` and a 17th layer fail; the Jolt pair
  table equals the matrix with static-static pairs off; an unknown name in a mask fails.
- `PhysicsWorld`: one collision step at 1/60 s and two at 1/30 s; forces last one step; `SetShape` keeps the authored
  mass; kinematic bodies ignore locks and reach their targets; six locked axes on Dynamic are rejected; removing a
  body wakes the bodies resting on it; teleporting a static floor wakes its sleepers; `SetGravity` wakes sleeping
  bodies; a full constraint buffer warns once; non-finite input is ignored and logged once; bulk creation keeps input
  order; an `EmptyShape` body falls; `DrawDebug` emits lines for every body (tests are never Dist).
- `PhysicsContacts`: a resting body that falls asleep sends no End; a woken body that leaves sends End; a touch inside
  one step gives Begin then End; `EndContacts` ends dormant pairs and ignores Jolt's later removal; bodies sharing a
  collision group never report; triggers report Dynamic, Kinematic and trigger bodies but not Static ones.
- `PhysicsQueries`: a ray that starts inside a collider ignores it; equal-distance hits break ties by owner UUID;
  sensors and masked layers are excluded; `OverlapSphere` results are unique and sorted.
- `PhysicsShapes`: scale adjustments are reported per child; a degenerate hull fails and is skipped; one child at the
  origin is `Single`, one posed child `Offset`, two `Compound`; mesh leaves are cached by `MeshKey`.
- `PhysicsSystem`: owners and membership follow Arch §10.4 (table-driven); a moving body never rebuilds or teleports;
  editing a dynamic `Transform` teleports it and keeps its velocity; editing a child collider's pose rebuilds once;
  post-sync writes parents first and keeps scale; a trigger follows its entity with its `RigidBody`'s layer and
  ignores that body; `BodyType` edits keep the body and its contacts; pending operations apply after creation in call
  order; start bodies exist in scene order before `OnCreate`; events are sorted by UUID pair and reach both sides;
  deactivation ends contacts and re-activation re-creates the body; a null `MeshCollider.Mesh` uses the
  `MeshRenderer` mesh; the `StateHash` readout follows scene order and excludes sensors.

**Integration** (WP 8.4): `ScriptServices: angular velocity is converted once` (Runtime.md §15: 90 deg/s turns a body
90° in 1 s; Static and Kinematic targets are errors); `Tests/Scenarios/Play/PhysicsDrop.jsonl` (`play.start {Paused:
true}`, `play.step {Frames: 120}`, then `physics.get_body` expects `IsSleeping` and y ≈ 0.5; in Edit it expects
`WrongMode`); `Tests/System/Parity/` stacked boxes give equal editor and player `StateHash` every frame. **Feature
Test** (WP 9.5): `Tests/FeatureTest/Assets/Tests/PhysicsTests.lua` calls every `RigidBody` method and `Physics`
function, receives all four callbacks, and writes and reads every field of `RigidBody` and the five colliders, so the
coverage gate (Arch §16.5) sees them all. **No GPU or golden tests:** physics renders nothing itself; collider-overlay
goldens belong to Editor.md. **Perf** (label `perf`, Phase 8 gate): the step time of 1,000 active boxes at 11 workers
goes into `docs/Performance.md` (a row the orchestrator appends at the Phase 8 gate from the helper's `PerfReport`;
the helper and its registration live in `Tests/Perf/Physics/`, WP 8.2), with a target of at most 2 ms on the dev box.
