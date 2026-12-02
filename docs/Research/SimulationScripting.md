# Research: Simulation and Scripting — Jolt Physics, EnTT, Lua 5.4.9 + sol2, miniaudio

Phase 1 research, 2026-12-01. Pins: Jolt v5.7.0, EnTT v3.16.0, Lua 5.4.9 (lua.org tarball, sha256 `2335b6c5…6fb8e6`
verified), sol2 v3.5.0, miniaudio 0.11.26, glm 1.0.3, stb `6b5799b` (stb_vorbis v1.25).

- **Evidence** paths such as `jolt/Jolt/Jolt.cmake:1009` are relative to `.cache/research/`. **[verified]** means a
  probe ran it here (GCC 16.2.1, Clang 23.1.2, CMake 4.4.3, 12 cores; probes in Appendix A).
- MSVC and Apple Clang claims come from upstream sources only. CI must confirm them (§6).

## 0. Decisions

| # | Decision | Rationale |
|---|---|---|
| D1 | Jolt via `add_subdirectory(Vendor/JoltPhysics/Build)` with the §1.1 option values | Upstream entry point. Its flags are directory-scoped; only `JPH_*` defines and ISA flags propagate |
| D2 | Jolt ISA baseline SSE4.2 (AVX, AVX2, AVX512, LZCNT, TZCNT, F16C, FMADD off) | Jolt's ISA flags are **PUBLIC** and reach every Onyx TU. x86-64-v2 runs on every 64-bit desktop CPU since about 2009 |
| D3 | `CROSS_PLATFORM_DETERMINISTIC=ON` | Same physics on Windows/macOS/Linux, x64/ARM64 and Debug/Release/Dist, so editor and exported game behave the same. Jolt quotes about 8% cost |
| D4 | Jolt GPU compute off (`JPH_USE_DX12/VK/MTL/CPU_COMPUTE=OFF`) | When on, `find_package(Vulkan)` and `dxc` make the build depend on the host SDK. Hair simulation is not needed |
| D5 | Jolt `CPP_RTTI_ENABLED=ON`, `CPP_EXCEPTIONS_ENABLED=ON` | Matches the engine. Onyx derives from Jolt interfaces, and a mismatch gives `typeinfo for JPH::…` link errors |
| D6 | Physics API is called only from the main thread, outside `PhysicsSystem::Update`, through the **locking** `BodyInterface`. Contact callbacks only enqueue | Callbacks run concurrently on Jolt workers and must not touch the ECS or Lua |
| D7 | Triggers are kinematic sensors with `mAllowSleeping=false` | A static sensor drops a sleeping body, producing a false "exit" [verified] |
| D8 | EnTT: views only, deferred structural changes, default 32-bit `entt::entity`. Script handles store `{entt::entity, UUID}` | A slot's version wraps after 4095 recycles and the stale handle becomes valid again [verified] |
| D9 | Play-mode copy uses one compile-time component list plus `dst.create(srcEntity)` | `create(hint)` reproduces index and version in a fresh registry [verified]. Runtime-only components are excluded |
| D10 | Lua 5.4.9 compiled **as C++** (`LANGUAGE CXX`) with `SOL_USING_CXX_LUA=1` | A Lua error or OOM that crosses a C++ frame runs destructors. With Lua as C they are skipped (UB) [verified] |
| D11 | sol2: `SOL_ALL_SAFETIES_ON=1`, `SOL_PRINT_ERRORS=0`, `SOL_DEFAULT_AUTOMAGICAL_USERTYPES=0`. `SOL_EXCEPTIONS_SAFE_PROPAGATION` stays **undefined** | When defined, C++ exceptions escape protected calls with garbage errors [verified] |
| D12 | One `sol::state` per runtime scene, per-script sandbox environments, memory limit, instruction and time budgets, text-only chunks | The editor and host survive any script, including AI-written ones. Stopping play mode tears everything down |
| D13 | All bindings go through one `ScriptApiBuilder` that binds via sol2 **and** records metadata | One source feeds `api.json`, LuaLS stubs and API-coverage tests (§3.7) |
| D14 | miniaudio is built from our own single C TU (stb_vorbis + implementation); its CMake is never used | Its CMake probes pkg-config, SDL2 and SteamAudio on the host, which is not reproducible |
| D15 | Audio uses `ma_engine` + `ma_sound`. Tests use a device-less engine with a thread-less resource manager | Offline rendering is bit-identical across runs [verified] |
| D16 | Fixed 60 Hz step shared by physics and `OnFixedUpdate`, at most 8 steps per frame, render-only interpolation | Jolt recommends fixed steps (5.7.0 release notes). Interpolation never alters simulation state |

## 1. Jolt Physics v5.7.0

### 1.1 CMake options

Set these as normal variables before `add_subdirectory` (CMP0077 honours them). `-Werror`, `/fp:*` and
`-ffp-contract` are added with `add_compile_options`, so they stay directory-scoped
(`jolt/Build/CMakeLists.txt:145-284`). `Jolt.cmake:1-4` forces C++17 for Jolt only.

| Option (default) | Onyx | Why it matters |
|---|---|---|
| `DOUBLE_PRECISION` (OFF) | OFF | Floats are accurate within about 5 km of the origin (`Docs/Architecture.md:754`). Doubles cost speed and change the API to `RVec3` |
| `CROSS_PLATFORM_DETERMINISTIC` (OFF) | **ON** | Adds `-ffp-contract=off` / `/fp:precise` and a PUBLIC `JPH_CROSS_PLATFORM_DETERMINISTIC`, and disables FMA (`Build/CMakeLists.txt:205,262`) |
| `INTERPROCEDURAL_OPTIMIZATION` (**ON**) | OFF | A non-LTO consumer fails with `file format not recognized`, and Apple bitcode breaks (`Build/README.md:258-281`) |
| `USE_SSE4_1`, `USE_SSE4_2` (ON) | ON | x86-64-v2 baseline |
| `USE_AVX/AVX2/LZCNT/TZCNT/F16C/FMADD` (**ON**) | OFF | `target_compile_options(Jolt PUBLIC -mavx2 -mbmi -mpopcnt -mlzcnt -mf16c …)` (`Jolt.cmake:1009`) or `/arch:AVX2` (`:979`) would make the whole engine Haswell+ ("Illegal instruction", `Build/README.md:310`). arm64 gets no flags (`:988`) |
| `CPP_RTTI_ENABLED` / `CPP_EXCEPTIONS_ENABLED` (OFF/OFF) | ON/ON | D5 (`Build/README.md:294-302`). An Onyx exception crossing `-fno-exceptions` Jolt frames would call `terminate` |
| `OBJECT_LAYER_BITS` (16) | 16 | The §1.3 table scheme needs 32 layers. 32 or 64 bits only help mask filters |
| `ENABLE_ALL_WARNINGS` (**ON**, `-Werror`) | OFF | Clean today on GCC 16 and Clang 23 [verified], but new compilers must not break vendor builds |
| `USE_STATIC_MSVC_RUNTIME_LIBRARY` (**ON** with MSVC) | engine's CRT | Sets `CMAKE_MSVC_RUNTIME_LIBRARY` for Jolt (`Build/CMakeLists.txt:116,151`). A mismatch is LNK2038 |
| `FLOATING_POINT_EXCEPTIONS_ENABLED` (ON, MSVC only) | OFF | Unmasks FP traps on Jolt workers for their lifetime (`Core/JobSystemThreadPool.cpp:360`), where Onyx callbacks run. Only MSVC would behave this way |
| `DEBUG_RENDERER_IN_DEBUG_AND_RELEASE` (ON) | ON | `JPH_DEBUG_RENDERER` only under `$<CONFIG:Debug,Release,…>` (`Jolt.cmake:922`), so it is off in `Dist`. The editor implements `JPH::DebugRendererSimple` |
| `PROFILER_IN_DEBUG_AND_RELEASE` (ON) | OFF | No consumer. `JPH_USE_EXTERNAL_PROFILE` can later feed `OX_PROFILE_*` |
| `ENABLE_OBJECT_STREAM` (ON), `ENABLE_INSTALL` (ON) | OFF, OFF | Onyx serializes to JSON. Builds and runs without either [verified] |
| `JPH_USE_DX12/VK/MTL/CPU_COMPUTE` (**ON**) | OFF | `find_package(Vulkan)` + `glslc`/`dxc` (`Jolt.cmake:723-786`). DX12 links `d3d12.lib` (`:896`) |

- **Configurations.** `JPH_DEBUG` (asserts) exists only for the `Debug` config name (`Jolt.cmake:843`), so Onyx's
  `Dist` gets neither asserts nor the debug renderer.
- **[verified] Build.** 131 objects with `-Werror`, 0 warnings: GCC 16 about 21 s, Clang 23 about 7 s. A consumer TU
  receives `-msse4.2 -mpopcnt -mfpmath=sse -pthread -DJPH_CROSS_PLATFORM_DETERMINISTIC -DJPH_DEBUG_RENDERER
  -DJPH_OBJECT_LAYER_BITS=16 -DJPH_USE_SSE4_1 -DJPH_USE_SSE4_2`.
- **Vendoring.** Keep `Jolt/`, `Build/CMakeLists.txt` and `LICENSE`. Strip `Samples`, `UnitTests`, `TestFramework`,
  `JoltViewer`, `PerformanceTest`, `HelloWorld`, `Assets` and `Docs`; only a top-level build uses them
  (`Build/CMakeLists.txt:381`).

### 1.2 Init and shutdown

**Process-wide, once** (Factory, allocator, Trace and custom shapes are global, `Docs/Architecture.md:857-871`):
1. `JPH::RegisterDefaultAllocator()`, before any other Jolt call.
2. `JPH::Trace` → `OX_CORE_TRACE`; `JPH_IF_ENABLE_ASSERTS(JPH::AssertFailed = …)` → `OX_CORE_ASSERT`.
3. `OX_CORE_VERIFY(JPH::VerifyJoltVersionID())` **before** `RegisterTypes()`, which `std::abort()`s on a define
   mismatch (`Jolt/RegisterTypes.cpp:70-95`). Then `Factory::sInstance = new JPH::Factory(); JPH::RegisterTypes();`.
4. `TempAllocatorImplWithMallocFallback(16 MiB)`. Never `TempAllocatorImpl`, which aborts when full
   (`Core/TempAllocator.h:66-70`).
5. `JobSystemThreadPool(cMaxPhysicsJobs, cMaxPhysicsBarriers, hardware_concurrency() - 1)`. The main thread also runs
   jobs while waiting. Name workers via `SetThreadInitFunction`.

**Per runtime scene.**
- `PhysicsSystem::Init(65536 bodies, 0 /*auto mutexes*/, 65536 pairs, 10240 contact constraints, bp, objVsBp, pairs)`.
  The filter objects are held **by reference** and must outlive the system.
- Bulk loads use `AddBodiesPrepare`/`AddBodiesFinalize`, or one `OptimizeBroadPhase()` afterwards. Adding thousands
  one by one can exhaust broadphase nodes and abort (`Docs/Architecture.md:42`).
- `Update` returns `EPhysicsUpdateError` flags (`ManifoldCacheFull`, `BodyPairCacheFull`, `ContactConstraintsFull`),
  meaning contacts were dropped: warn once.
- Shutdown: `RemoveBodies` → `DestroyBodies` → `PhysicsSystem` → layer tables and listeners. At process exit: job
  system and temp allocator → `UnregisterTypes()` → `delete Factory::sInstance`.

### 1.3 Layers, bodies and materials

| Topic | Facts and Onyx rule |
|---|---|
| Filter pipeline | BP layer → object layer → `GroupFilter`/`BodyFilter` → shape filter → `ContactListener`. Each object layer maps to one `BroadPhaseLayer` tree (`Docs/Architecture.md:607-661`) |
| Onyx layer scheme | ≤16 named project layers plus a symmetric matrix. `ObjectLayer = userLayer*2 + moving`. Two BP layers: `Static`, `Moving`. Built on Jolt's `ObjectLayerPairFilterTable` (enable `matrix[a/2][b/2]` unless both static), `BroadPhaseLayerInterfaceTable` and the derived `ObjectVsBroadPhaseLayerFilterTable(bp, 2, pairs, 32)` [verified, `probes/jolt/JoltProbe.cpp:LayerSetup`] |
| Query layer masks | Custom `ObjectLayerFilter` testing `(1u << (layer >> 1)) & mask`. Queries **return sensors**: `NarrowPhaseQuery.cpp` has no `IsSensor` check, so filter with `BodyFilter::ShouldCollideLocked → !body.IsSensor()` |
| Lifecycle and IDs | `CreateBody` → `AddBody` → `RemoveBody` → `DestroyBody`. A `BodyID` carries a sequence number, so stale IDs fail to lock (`Docs/Architecture.md:126-151`). `mUserData` (uint64) = `entt::to_integral(entity)`; simulation never writes it, so callbacks may read it |
| Locking | Use the locking `GetBodyInterface()` (an uncontended mutex). Never use the `…NoLock` variants. A locking call from inside a callback deadlocks (`ContactListener.h:69-71`) |
| Motion | `EMotionType::Static/Kinematic/Dynamic`. A static body whose type changes later needs `mAllowDynamicOrKinematic`. `EMotionQuality::LinearCast` for small fast bodies. `mAllowedDOFs` freezes axes (`Plane2D` for 2D games); `None` crashes |
| Mass | Authored mass → `mOverrideMassProperties = CalculateInertia` + `mMassPropertiesOverride.mMass`. A dynamic `MeshShape` needs `MassAndInertiaProvided` (`Docs/Architecture.md:46-66`) |
| Defaults | Friction 0.2, restitution 0, damping 0.05/0.05, gravity factor 1, max velocity 500 m/s (`Body/BodyCreationSettings.h:107-113`). Combined friction √(f1·f2), restitution max(); override via `SetCombineFriction/Restitution` |
| Forces | `AddForce/AddTorque` last **until the next `Update`, then reset** (`Body/Body.h:179`). Continuous forces belong in `OnFixedUpdate`; from `OnUpdate` they hit one step of N. Use `BodyInterface` setters (they wake bodies), not `Body::Set*` |

### 1.4 Shapes and scale

| Collider | Jolt | Limits and pitfalls |
|---|---|---|
| Box | `BoxShapeSettings(halfExtent, 0.05)` | Negative extent → `Invalid half extent` [verified]. Convex radius clamped to the smallest extent (`BoxShape.cpp:58`). Any scale |
| Sphere | `SphereShape(r)` | Uniform scale only. `ScaleShape(1,2,3)` yields the uniform average (y extent 2.0) [verified] |
| Capsule | `CapsuleShapeSettings(halfHeight, r)` | Y axis. Half height 0 via settings → `SphereShape` [verified]; the raw constructor errors. Uniform scale only |
| Cylinder | `CylinderShapeSettings` | "Least stable of all shapes" (`Docs/Architecture.md:174`). XZ scale must be uniform |
| Convex mesh | `ConvexHullShapeSettings(points)` | ≤256 hull points (`ConvexHullShape.h:47`). Detailed meshes fail: raise `mHullTolerance` or simplify |
| Mesh | `MeshShapeSettings(verts, tris)` | Static by default. `Sanitize` drops degenerate and duplicate triangles. ≤32 materials (`MeshShape.h:212`). Dynamic mesh never collides with mesh or heightfield |
| Several colliders / offset | `StaticCompoundShapeSettings` (≥2 children) / `RotatedTranslatedShapeSettings` | Shapes recenter on their centre of mass. Use `Body::GetPosition` (shape origin), not COM APIs (`Docs/Architecture.md:317`) |

- **Creation and errors.** Always use `ShapeSettings::Create()` and check `HasError()`; data errors are logged, not
  asserted. `Create()` caches its result, so use fresh settings or call `ClearCachedResult()` after edits.
- **Scale.** Bodies have no scale. Bake the world scale with `shape->ScaleShape(worldScale)`, which returns the
  closest valid scale (`Collision/Shape/Shape.h:426-440`).
  - Runtime scale change: rebuild, then `BodyInterface::SetShape(id, shape, true, EActivation::Activate)`.
  - Parent non-uniform scale × child rotation produces shear, which is unrepresentable: warn once per entity.

### 1.5 Sensors, contact threading, events

- **Sensors [verified].** A box asleep in a **static** sensor gets `OnContactRemoved` (pair count 0). In a
  **kinematic** sensor with `mAllowSleeping=false` the contact persists (count 1). Sources:
  `Docs/Architecture.md:400-415`, `ContactListener.h:103-104`.
  - Triggers are `mIsSensor` + Kinematic + no sleep, moved with `MoveKinematic`.
  - Set `mCollideKinematicVsNonDynamic` only when a trigger must see static bodies; it is expensive.
  - `CharacterVirtual` reports sensor contacts to `CharacterContactListener`.
- **Threading.** Contact callbacks run **inside `Update`**, concurrently, on any job thread, including main while it
  helps (`ContactListener.h:64-76`). [verified] They arrived on 3–4 threads.
  - Only read the two `const Body&`: no locking interface, no writes, no ECS or Lua.
  - `OnContactRemoved` receives only a `SubShapeIDPair`; the bodies may be gone.
  - Callbacks for one pair are serialized: at most one Added/Persisted/Removed per sub-shape pair per collision step
    (`Discrete`). Order across pairs is nondeterministic (`Docs/Architecture.md:810`).
- **Onyx pipeline.**
  1. The listener appends `{BodyID a, b, SubShapeIDs, Added|Removed, isSensor}` to a mutex-guarded vector.
  2. After `Update`, the main thread maps `BodyID`→entity through its own table.
  3. `pairCount[{min,max}]` yields **Begin** at 0→1 and **End** at 1→0. (`WereBodiesInContact` is valid only inside
     callbacks, `PhysicsSystem.h:246-251`.)
  4. Events are sorted by `(entityA, entityB)` and dispatched as `OnCollisionBegin/End` or `OnTriggerBegin/End`. A
     destroyed entity's pairs are purged and the partner gets End (§6).

### 1.6 CharacterVirtual and queries

- **CharacterVirtual.** Not a body. It moves by queries in `ExtendedUpdate` on the calling thread and pushes dynamic
  bodies with impulses (`Docs/Architecture.md:705-731`).
  - Shape: `RotatedTranslatedShape(Vec3(0, halfHeight + r, 0), CapsuleShape)`, origin at the feet. Settings:
    `mMaxSlopeAngle` 50°, `mMass` 70, `mMaxStrength` 100, `mUp`.
  - Each fixed step, **before** `PhysicsSystem::Update`:
    1. `UpdateGroundVelocity()`.
    2. velocity = ground velocity (or previous vertical velocity) + input + `gravity*dt`. **Gravity is the caller's.**
    3. `SetLinearVelocity`, then `ExtendedUpdate(dt, gravity, {}, GetDefaultBroadPhaseLayerFilter(l),
       GetDefaultLayerFilter(l), {}, {}, temp)`, which handles stairs (0.4 m) and stick-to-floor (0.5 m).
    4. Read `GetGroundState()`. [verified] `OnGround` after 60 steps.
  - Rays and sensors ignore it unless `mInnerBodyShape` adds an inner kinematic body. Set it for players.
- **Ray casts.** `GetNarrowPhaseQuery().CastRay(RRayCast{origin, dir*maxDistance}, RayCastResult&, bp, layer, body)`;
  `mDirection` carries the length.
  - Hit point = `origin + mFraction*dir`; normal via `BodyLockRead` + `GetWorldSpaceSurfaceNormal(mSubShapeID2,
    point)` [verified]. Defaults: back faces ignored, convex shapes solid (`Collision/RayCast.h:78-84`). A ray along a
    shared mesh edge can miss; use a thin `CastShape` (`Docs/Architecture.md:577`).
- **Sweeps and overlaps.** `CastShape(RShapeCast::sFromWorldTransform(shape, scale, xform, dir), settings,
  baseOffset, collector)` and `CollideShape`. Collectors: `ClosestHit…`/`AllHit…`/`AnyHitCollisionCollector`.
  Multi-hit order is nondeterministic, so sort (`Docs/Architecture.md:809`).

## 2. EnTT v3.16.0

Header-only INTERFACE target on `Vendor/EnTT/src`; keep `src/entt/**`, natvis and `LICENSE`. Evidence is under
`entt/`.

| Topic | Facts | Onyx rule |
|---|---|---|
| Config | `src/entt/config/config.h`. `ENTT_USE_ATOMIC` makes type-id generation thread-safe (`docs/md/entity.md:2333-2370`) | Define `ENTT_USE_ATOMIC`. Keep `ENTT_ID_TYPE` uint32. Route `ENTT_ASSERT` → `OX_CORE_ASSERT` in one wrapper header `Onyx/Scene/EnTT.h`, included instead of `<entt/…>` |
| Identity | 20 index bits (≈1.05 M live entities) and 12 version bits; `next()` skips the tombstone version (`entity/entity.hpp:32-39,116-119`). [verified] After 4095 recycles of a slot the stale handle is equal and `valid()`. `valid()` accepts any id, including `null` (`registry.hpp:485`) | Script and RPC handles are `{entt::entity, UUID}`: valid iff `registry.valid(e) && get<IDComponent>(e).ID == uuid` |
| Views vs groups | Groups reorder owned pools, reject in-place-delete types and add iteration rules (`entity.md:2293-2331`) | Views only |
| Iteration order | Newest first: `begin()` = `packed.size()` and `++` does `--offset` (`sparse_set.hpp:39-40,650-653`). [verified] 4 3 2 1 0; entities added during iteration are not visited | Deterministic for an identical operation history. Never assume creation order |
| Structural changes while iterating | Adding is safe (paged storage). Destroying or removing anything except the current element is UB (`entity.md:2236-2290`) | `Destroy` and `RemoveComponent` are queued and flushed at phase ends (§5.2). `AddComponent` takes effect at once |
| Access | `get<T>` on a missing component asserts in Debug and is UB in Release. `remove<T>` tolerates absence; `erase<T>` asserts | Bindings use `try_get`/`all_of`, never `get` on unchecked data |
| Pointer stability | Pages are stable on **add**. Removal swap-and-pops the last element unless `static constexpr auto in_place_delete = true;` (`entity.md:1478-1513`) | Never keep component pointers across a structural change or a frame. Lua never sees raw component pointers (§3.6) |
| Signals | `on_construct` after, `on_destroy` **before** removal [verified]. `on_update` only via `patch`/`replace`/`emplace_or_replace`; writes through `get<T>()` are silent [verified]. Signature `void(entt::registry&, entt::entity)`. A listener may not add or remove its own type (`entity.md:339-410`) | Call `registry.clear()` before destroying a registry, so cleanup listeners see a valid registry (`entity.md:465-479`) |
| Play-mode copy (D9) | [verified] `for (e : src.view<entt::entity>()) dst.create(e)` reproduces ids (holes and versions included). Type-erased alternative: once `dst.storage<T>()` exists, `dst.storage(id)->push(e, srcPool.value(e))` copy-constructs through `const void*` (`sparse_set.hpp:776-799`, `storage.hpp:380-394`) | Typed `dst.emplace<T>(e, c)` over one `AllComponents<…>` list. The same list drives serialization, inspector and scripting. Runtime-only components (Jolt `BodyID`, `sol::` references, audio handles) are not in it. Runtime signals connect **after** the copy. `entt::snapshot` is not used: it is archive-oriented and needs the list anyway |

**API changes 3.13 → 3.16** (`notes/entt-releases.json`):
- **Renamed:** `storage<entity>().emplace()` → `generate()` (old name removed); `sparse_set::type()` → `info()`.
- **Narrowed:** empty-type `emplace`/`insert` take no arguments; `traits_type` is private.
- **Removed or replaced:** scoped iterators dropped; `observer` → `reactive_mixin`; `process`/`meta` redesigned;
  Hazel-era `registry.each()` → `view<entt::entity>()`.
- **Added:** `start_from` reserves ids.

## 3. Lua 5.4.9 + sol2 v3.5.0

### 3.1 Probe results [verified]

The suite (`probes/sol2/Probe.cpp`) passed on GCC 16 (Debug and Release, Lua as C++), GCC 16 Debug with Lua as C,
Clang 23 Debug, and Clang 23 with ASan+UBSan+LSan (clean).

| Check | Result |
|---|---|
| Lua sources compiled as C++ (`-x c++ -std=c++20 -Wall -Wextra`) | 0 warnings, GCC 16 and Clang 23 |
| sol2 TU with `-Wall -Wextra -Wpedantic -Wshadow -Wconversion` | 0 warnings, except one GCC `-Wconversion` ("choosing … over …") on `sol::protected_function f = t["x"];`. Use `.get<sol::protected_function>()` |
| sol2 #1695/#1684 (`optional<T&>::construct`) | Already fixed in tag v3.5.0 (`sol2/include/sol/optional_implementation.hpp:2190-2196`) |
| sol2 #1700: `std::map`/`unordered_map` exposed as a container | **Compile error** on both compilers (`usertype_container.hpp:1192`). Use `sol::as_table(map)` [verified] or explicit accessors |
| Destructors when a Lua error or OOM crosses a C++ frame | Lua as C++: **run**. Lua as C: **skipped** (longjmp) |
| `SOL_EXCEPTIONS_SAFE_PROPAGATION=1` + a C++ exception from a binding | Escapes `safe_script` as `stack index 1, expected string, received function`: Lua's `catch(...)` sets status −1 (`lua/src/ldo.c:55-61,91-108`). Undefined: a clean Lua error with traceback |
| `lua.load(bytecode, name, sol::load_mode::text)` | Rejected with `attempt to load a binary chunk (mode is 't')` |
| 10 000 × `OnUpdate(self, dt)` via a cached `sol::protected_function` | **0** C++ heap allocations, **0** Lua allocations |
| 1000 × `v = v + Vec3(1,1,1)` | 2035 Lua allocations, ≈84 B userdata per temporary |
| 300 frames × 2000 `Vec3` temporaries, Release | Incremental GC: 149 ms, peak 6800 KiB. Generational: 166 ms, peak 190 KiB |

### 3.2 Building Lua and configuring sol2

- **Sources.** All of `lua/src` minus `lua.c`/`luac.c` (`CORE_O`+`LIB_O`, `lua/src/Makefile:36-37`), as a static
  target with `set_source_files_properties(… LANGUAGE CXX)` (CMake passes `-x c++` or `/TP` [verified]). Vendor
  `src/*.{c,h}`; the license text comes from the `lua.h` footer (the tarball has no LICENSE file).
- **Defines.**
  - PUBLIC `SOL_USING_CXX_LUA=1`: every includer needs C++ linkage, so `<lua.hpp>`'s `extern "C"` is never used.
  - PRIVATE `LUA_USE_POSIX` on Linux/macOS, for thread-safe `gmtime_r` in `os.date`. Windows is auto-detected.
  - MSVC: `_CRT_SECURE_NO_WARNINGS`.
  - Not defined: `LUA_USE_DLOPEN`, and `LUA_COMPAT_5_3` (which upstream `Makefile:10` adds; it re-enables
    deprecated `math.pow` and friends).
- **Module scanning.** CMake ≥ 3.28 + Ninja scans every C++20 source for modules (`CXX_SCAN` steps observed). Set
  `CMAKE_CXX_SCAN_FOR_MODULES OFF` project-wide.

sol2 defines must have numeric values, because the headers test them with `#if (X != 0)` (`sol/version.hpp:314-322`).
They are PUBLIC on an `OnyxSol2` INTERFACE target.

| Define | Value | Effect |
|---|---|---|
| `SOL_ALL_SAFETIES_ON` | 1 | Safe usertypes, references, calls, functions, numerics and getters. A bad argument becomes a Lua error |
| `SOL_PRINT_ERRORS` | 0 | Otherwise ON with safeties, printing to `std::cerr` (`version.hpp:623-636`) |
| `SOL_DEFAULT_AUTOMAGICAL_USERTYPES` | 0 | Only explicitly bound members exist, so the metadata is complete. The probe passed with this set |
| `SOL_USING_CXX_LUA` | 1 (from the Lua target) | Includes `<lua.h>` without `extern "C"` (`compatibility/lua_version.hpp:31-59`) and drops catch-all handlers (`:162-179`) |
| `SOL_EXCEPTIONS_SAFE_PROPAGATION` | **undefined** | The docs say it is auto-enabled for C++ Lua, but the code does not do so (`lua_version.hpp:127-158`). Enabling it breaks error reporting [verified] |
| `SOL_LUA_VERSION` | undefined | Auto-detected from `LUA_VERSION_NUM` (504) |

**Binding error rule.** A failing binding throws a `std::exception` subclass and never calls `luaL_error`. sol2's
trampoline catches `const char*`, `std::string` and `std::exception`, then calls `lua_error`
(`sol/trampoline.hpp:103-127`). Other exception types pass through it uncaught.

### 3.3 Sandbox (one environment per script asset)

| Item | Rule |
|---|---|
| Environment | `sol::environment env(lua, sol::create)` with **no fallback to `_G`**, filled by `raw_set` from a whitelist. Chunks: `lua.load(src, "@Scripts/X.lua", sol::load_mode::text)` + `sol::set_environment(env, fn)` [verified] |
| Opened libraries | base, math, string, table, utf8, coroutine, os. Never `io`, `debug` or `package` |
| Copied base globals | `assert error ipairs next pairs pcall xpcall select type tostring tonumber rawequal rawget rawlen rawset setmetatable getmetatable _VERSION`, `print` → engine log, and `_G = env` |
| Removed | `load loadfile dofile require collectgarbage string.dump`, `os.execute/exit/getenv/remove/rename/tmpname/setlocale`, all of `debug` (`debug.sethook` would remove the budget hook). `os` keeps `clock time date difftime`. A project-script `require` with the same rules comes later |
| Isolation | Libraries are shallow-copied per environment: `math.floor = nil` stays local [verified]. The string metatable gets `__metatable = false`. Engine API tables are read-only proxies (`__newindex` errors, `__metatable = false`) |
| Threat model | Protects the **host**: filesystem, OS, memory, time. Scripts in one scene share a state and are not isolated from each other |
| Determinism | Call `math.randomseed(sceneSeed)` at state creation; otherwise Lua seeds from time and address (`lua/src/lmathlib.c:628-632`). String hashes are randomized per state (`lstate.c:58-80`), so `pairs()` order is unspecified |

### 3.4 Memory and runaway protection

- **Memory.** Custom `lua_Alloc` via `sol::state(sol::default_at_panic, &Alloc, &budget)`.
  - Old size is 0 when `ptr == NULL` (`osize` is then a type tag); `nsize == 0` frees. Only *growth* past the limit
    fails, and a failed shrinking `realloc` returns the old block.
  - On failure Lua runs an emergency GC, retries, then raises `LUA_ERRMEM`. The message handler is not called for
    memory errors.
  - [verified] An 8 MiB cap stops a runaway table; the state stays usable and returns to its 53 KiB baseline.
- **Budget hook.** `lua_sethook(L, Hook, LUA_MASKCOUNT, 1000)` is installed right after state creation. Coroutines
  created later inherit the hook and the extra space (`lstate.c:306-312`); the hook finds its budget via
  `lua_getextraspace`.
  - Over budget: mark the call *tripped*, set `count = 1` on the current and main thread, then `luaL_error`. Firing
    every instruction defeats `while true do pcall(f) end`. Otherwise restore 1000.
  - [verified] A plain loop, a pcall-swallowing loop, an infinite coroutine and `coroutine.wrap` all stopped at a
    100 ms budget, and the state stayed usable.
- **Hook cost [verified, Release].** Any hook makes Lua 5.4 trap **every** instruction (`luaG_traceexec`): a
  3·10⁷-iteration loop runs in 66 ms without a hook and 129–137 ms with one, at count 1000 or 10⁶.
  - **Decision:** the hook stays on in all executables, because AI-written scripts must never hang the editor. A
    project setting may disable it for OnyxPlayer.
  - A watchdog thread calling `lua_sethook` (async-safe per `ldebug.c:124-134`) would be zero-cost, but it is a
    formal data race and needs coroutine tracking: deferred.
  - C functions cannot be preempted (patterns can be O(nᵏ)); the memory cap is the backstop.

Contract: `struct ScriptLimits { uint64_t MemoryLimitBytes = 256 MiB; uint64_t InstructionBudget = 100'000'000;
uint32_t TimeBudgetMilliseconds = 1000; }`. Memory is per runtime-scene state; the instruction and time budgets are
per top-level call. 0 disables a limit (tests set `TimeBudgetMilliseconds = 0`). Owned by `ScriptEngine`, main thread.

### 3.5 Errors, instances, hot reload

- **Entry points.** Every C++→Lua call is a cached `sol::protected_function(fn, traceback)`, with a C `luaL_traceback`
  handler (as in `lua.c`'s msghandler; no debug library needed), plus `catch (const std::exception&)`. A Lua error
  outside any pcall reaches sol2's panic, which throws `sol::error`.
  - [verified] Output: `Scripts/Player.lua:1: kaboom` + `stack traceback:` with `file:line` frames (use `@path`
    chunk names).
- **On error.** Log once with the traceback and mark that **instance** faulted, stopping its callbacks for the session.
  Argument errors embed C++ signatures (`bad argument into 'float(const glm::vec<3, float, glm::packed_highp>&)'`);
  acceptable for v1, the metadata layer can rewrite them later.
- **Lifetimes.** [verified bug] `sol::load_result` and `protected_function_result` are stack-based: a `load_result`
  destroyed after a call shifted that call's results. Keep them LIFO and convert at once to C++ values or
  registry-backed `sol::object`/`sol::protected_function`. Destroy every `sol::reference` before the `sol::state`.
- **Script asset.** Returns a class table (`Class.__index = Class`) with `OnCreate`, `OnUpdate(dt)`,
  `OnFixedUpdate(dt)`, `OnLateUpdate(dt)`, `OnDestroy`, the collision/trigger callbacks, and optional `Properties`
  for editor fields.
- **Instance.** `inst = lua.create_table(); inst[sol::metatable_key] = cls;`, inject `self.Entity` and the field
  values, call `OnCreate`. One cached function per callback; calls allocate nothing [verified].
- **Hot reload [verified].** Load the new chunk in a fresh environment. Only on success, swap each live instance's
  metatable to the new class, re-cache callbacks, and call the optional `OnReload(self)`; fields survive. On failure,
  keep the old class.

### 3.6 Entity handles, components, glm

- **Entity.** `LuaEntity{registry*, entt::entity, UUID}` usertype. Each method validates and throws
  `std::runtime_error` ("Entity handle is no longer valid"): a Lua error, never a crash [verified].
- **Components.** Properties such as `e.Transform.Position` are proxies that `try_get` on each access. Never use
  `sol::make_object(L, &component)`, which dangles after swap-and-pop or destroy.
- **glm [verified].** `new_usertype<glm::vec3>("Vec3", sol::call_constructor, sol::constructors<glm::vec3(),
  glm::vec3(float), glm::vec3(float,float,float)>(), "x", &glm::vec3::x, …, sol::meta_function::multiplication,
  sol::overload(v*v, v*s, s*v), …)`. `Vec4`, `Quat` (`w,x,y,z`, `Quat(Vec3 euler)`, `q*q`, `q*v`) and `Mat4` (`m*m`,
  `m*v4`, factories) follow the same pattern. `&glm::vec3::x` works without `GLM_FORCE_XYZW_ONLY`.
- **Value semantics.** `e.Transform.Position.x = 5` edits a copy and has no effect; AGENTS.md and the stubs teach
  `p = t.Position; p.x = 5; t.Position = p`. Each temporary is one ≈84 B userdata, accepted for v1 (no number-tuple
  duplicate APIs).
- **GC.** Stay incremental (bounded pauses, the Lua default). Generational cut peak memory 36× here but has
  stop-the-world majors; it is a project setting, revisited with the test scene.

### 3.7 Contract sketch: binding layer with metadata (D13)

[verified prototype: `probes/sol2/Probe.cpp:ScriptApi` binds functions and emits LuaLS stubs.]

- **Recorded per binding:** `{Table, Name, Parameters{name, luaType}, ReturnType, Documentation, IsMethod, Since}`.
  `ScriptTypeName<T>` maps `float`→`number`, `int`→`integer`, `glm::vec3`→`Vec3`, …; a missing specialization is a
  `static_assert`, so nothing silently becomes `any`.
- **Outputs:** `api.json` (agents and RPC), `onyx.d.lua` (`---@meta/@class/@field/@param/@return`), and per-binding call
  counters. Each callable is wrapped as `[index, fn](Args... a) { ++s_Calls[index]; return fn(a...); }`, and the
  scripting test scene asserts every binding was called.

```cpp
namespace Onyx {

	// Binds C++ callables into a sol::state and records their metadata. The only sanctioned way to expose engine API
	// to Lua (direct set_function/new_usertype calls are rejected in review). Main thread; used during state setup.
	class ScriptApiBuilder
	{
	public:
		ScriptApiBuilder(sol::state& state, ScriptApiRegistry& registry);

		// Binds Table.Name; parameterNames.size() equals the arity. Records names, Lua types and documentation.
		template<typename R, typename... Args>
		ScriptApiBuilder& Function(std::string_view table, std::string_view name, R (*function)(Args...),
			const std::array<std::string_view, sizeof...(Args)>& parameterNames, std::string_view documentation);

		// Begins a usertype; members added through the returned builder are recorded the same way.
		template<typename T>
		ScriptUsertypeBuilder<T> Usertype(std::string_view name, std::string_view documentation);
	};

}
```

## 4. miniaudio 0.11.26

| Topic | Facts and Onyx rule |
|---|---|
| Build | `miniaudio.c` is just `MINIAUDIO_IMPLEMENTATION` + include; 0.12 moves to a real `.c/.h` split (CHANGES.md v0.11.22). Onyx compiles one C TU, `MiniaudioImpl.c`: `#define STB_VORBIS_HEADER_ONLY`, `#include "stb_vorbis.c"`, `#define MINIAUDIO_IMPLEMENTATION`, `#include "miniaudio.h"`, `#undef STB_VORBIS_HEADER_ONLY`, `#include "stb_vorbis.c"` (upstream pattern: `miniaudio/tools/audioconverter/audioconverter.c:10-11,298-299`). Vorbis exists only if `STB_VORBIS_INCLUDE_STB_VORBIS_H` is visible (`miniaudio.h:65546`). Use the **pinned stb** `stb_vorbis.c` v1.25; miniaudio ships v1.22 and the functions it uses are identical. Link `Threads::Threads`, `${CMAKE_DL_LIBS}` and `m` on Unix. [verified] 0 warnings at `-Wall -Wextra -Wpedantic` on GCC 16 and Clang 23; OGG decodes |
| Platform linking | Linux dlopens ALSA, PulseAudio and JACK, so no dev packages are needed. [verified] `ldd` shows no libasound or libpulse, no ALSA/Pulse headers are installed, and the runtime backend is PulseAudio. macOS: define `MA_NO_RUNTIME_LINKING` and link CoreFoundation, CoreAudio and AudioToolbox, because runtime framework loading can fail notarization (`miniaudio.h:478-500`). Windows: nothing to link |
| Engine and sounds | `ma_engine_config_init()` (`listenerCount` ≤ `MA_ENGINE_MAX_LISTENERS` = 4), `ma_engine_init/uninit`, `ma_engine_set_volume`. `ma_sound_init_from_file(&engine, path, flags, group, fence, &sound)` → `ma_sound_start/stop/uninit`, `set_volume/pitch/pan/looping`, `seek_to_pcm_frame`, `set_fade_in_milliseconds`. `ma_sound_group_init` provides buses (Music, SFX, UI). One `ma_sound` is one voice: pool sounds, or use `ma_sound_init_copy` (file-backed, non-stream only) |
| 3D | Coordinates follow OpenGL: +X right, +Y up, −Z forward, right-handed, matching glm and Jolt. Listener: `ma_engine_listener_set_position/direction/world_up/velocity/cone`. Sound: `ma_sound_set_position/direction/velocity/cone`. Attenuation models: `inverse` (default, AL INVERSE_DISTANCE_CLAMPED), `linear`, `exponential`, `none`; tune with `rolloff`, `min/max_distance`, `min/max_gain` (defaults 1, FLT_MAX, 1; `miniaudio.h:52255-52272`). Doppler: `doppler_factor` (default 1), which needs velocities and a pitched sound (not `MA_SOUND_FLAG_NO_PITCH`). Non-spatial sounds (UI, music) use `MA_SOUND_FLAG_NO_SPATIALIZATION`. [verified] A source at +X gives left/right energy 0.1/2.9; energy 8.3 at 2 m vs 0.021 at 40 m |
| Load modes | Flag `0` keeps the encoded file in memory and decodes on the audio thread. `DECODE` pre-decodes (use for SFX). `STREAM` decodes 1 s pages on the job queue and keeps about 2 s in memory (use for music). `ASYNC` loads in the background (wait with `ma_fence`). Looping streams need `MA_SOUND_FLAG_LOOPING`. Formats: WAV, FLAC and MP3 built in, Vorbis via stb_vorbis; Opus is not supported. Files are reference-counted by a 64-bit path hash. Exported games read through `pResourceManagerVFS` (an `ma_vfs` over the Onyx asset filesystem) |
| Threads | The resource manager has 1 job thread with a spinlock MPMC queue (`miniaudio.h:1843-1890`). `jobThreadCount=0` + `FLAG_NON_BLOCKING` lets the caller pump `ma_resource_manager_next_job`/`ma_job_process`. `MA_RESOURCE_MANAGER_FLAG_NO_THREADING` runs jobs inline [verified: streaming works synchronously]. The device has its own audio thread |
| Thread safety | `ma_sound_set_*` are atomic (`ma_atomic_vec3f_set`, `miniaudio.h:53068`) and safe from the game thread. `init`/`uninit` run on the game thread only. `ma_sound_set_end_callback` fires **on the audio thread**: set an atomic flag and handle it on the main thread. Node detach may wait for the audio pass (`miniaudio.h:2417-2460`) |
| Headless and tests | Tests: `noDevice = MA_TRUE`, `channels = 2`, `sampleRate = 48000`, plus our own resource manager (`NO_THREADING`, f32, 48 kHz); `ma_engine_read_pcm_frames` renders bit-identically (hash `040ac182801aab7f`, twice) [verified]. CI and headless editor: if the default context fails, retry `ma_context_init` with `{ ma_backend_null }`, which runs in real time [verified: 14 400 frames in 300 ms] |
| Pitfall | `ma_engine_get_time_in_pcm_frames` only advances while the endpoint has input. With nothing playing it stays 0, both device-less and on the null device [verified] (`miniaudio.h:75688`). Onyx keeps its own audio clock |

## 5. Onyx loop, update order, determinism

### 5.1 Fixed-timestep loop

```cpp
namespace Onyx {

	// Converts variable frame time into fixed simulation steps. The result depends only on the sequence of frame deltas
	// passed in (tests feed exact deltas, never the wall clock). Owned by the runtime scene; main thread only.
	class FixedStepper
	{
	public:
		FixedStepper(float fixedTimestep, uint32_t maxStepsPerFrame);

		// Adds frameDelta (clamped to MaxFrameDelta = 0.25 s) and returns the number of fixed steps to run now.
		// When the cap is hit, the backlog is dropped to one step and the drop is reported.
		uint32_t Advance(float frameDelta);
		// Presentation-only interpolation factor in [0, 1) between the last two fixed states.
		float GetAlpha() const { return static_cast<float>(m_Accumulator / m_FixedTimestep); }
		float GetFixedTimestep() const { return static_cast<float>(m_FixedTimestep); }
	private:
		double m_FixedTimestep;
		uint32_t m_MaxStepsPerFrame;
		double m_Accumulator = 0.0;
	};

}
```

- **Defaults** (project settings): `FixedTimestep = 1/60 s`, `MaxStepsPerFrame = 8`, `collisionSteps = max(1,
  ceil(FixedTimestep*60))` (stable at one collision step per 1/60 s, `Docs/Architecture.md:737-744`).
- **One fixed step:**
  1. Scripts `OnFixedUpdate(dt)`.
  2. Pre-sync: kinematic `MoveKinematic(worldPos, worldRot, dt)`; static `SetPositionAndRotationWhenChanged(…,
     DontActivate)`; user-moved dynamic `SetPositionAndRotation(…, Activate)` (teleport); rebuild shapes whose scale
     changed.
  3. `CharacterVirtual::ExtendedUpdate`, then `PhysicsSystem::Update(dt, collisionSteps, &temp, &jobs)`.
  4. Post-sync, parents first: `local = inverse(parentWorld) × bodyWorld`, keeping local scale. Cache the written value
     (to detect user edits) and the previous/current pose (for interpolation).
  5. Contact Begin/End dispatch (§1.5), then flush deferred destroys.
- **Interpolation.** Presentation only: `TransformComponent` holds the latest simulated state; renderer, listener and
  camera read `lerp`/`slerp(prev, curr, alpha)`, and scripts get `GetInterpolatedPosition()` for camera follow.

### 5.2 Per-frame order (runtime scene)

1. **Input.** Poll GLFW and build this frame's `InputState`; pressed/released edges stay valid for the whole frame.
2. **Scripts `OnUpdate(dt)`.** Read edge-triggered input here. Flush deferred destroys.
3. **World transforms.** Refresh dirty hierarchies; physics pre-sync reads world matrices.
4. **Fixed loop** ×N (§5.1). Intent set in `OnUpdate` (a "jump requested" flag) is applied in `OnFixedUpdate`.
5. **Scripts `OnLateUpdate(dt)`.** Camera follow sees post-physics state. Flush.
6. **World transforms + interpolation.**
7. **Audio.** Listener from the interpolated camera; emitters from world transforms plus velocity (doppler); script
   start/stop requests; end-of-sound flags.
8. **Render** (and editor UI), then present.

Spawned scripts get `OnCreate` immediately. Their first `OnUpdate` comes next frame, because EnTT skips entities
added during iteration. Destruction happens only at flush points, after `OnDestroy`.

### 5.3 Determinism strategy for tests

- **Clock.** `Scene::Simulate(frames, frameDelta = FixedTimestep)` with a fake clock; never the wall clock.
- **Physics.**
  - D3 makes results independent of worker count. [verified] The 200-body hash `0a7ecd10498f0e0e` matches for GCC 16
    Release, Clang 23 Release and Debug, with 0 or 11 workers.
  - Without D3 the x86 hash is stable but different; D3 is what covers ARM64 FMA and MSVC `/fp:fast`. Keep API call
    order identical (`Docs/Architecture.md:791-795`), snapshot with `SaveState`, sort contacts and multi-hit results.
- **Scripts.** `math.randomseed(sceneSeed)` plus a seeded engine `Random` API. No `os.time`/`os.clock`. Never rely on
  `pairs()` order. The instruction budget, not the wall clock, decides timeouts.
- **Audio and ECS.** Device-less engine + `NO_THREADING` resource manager, comparing render hashes. No
  `std::unordered_map` iteration in simulation code; `std::hash` varies by platform (`Docs/Architecture.md:838`).
- **Floating point (engine-wide).** No `-ffast-math`. Use `-ffp-contract=off` (GCC/Clang) and `/fp:precise` (MSVC):
  Jolt's flag covers only Jolt, and contraction differs between x64 and ARM64.
- **Test shapes.** Determinism tests compare two in-process runs (state hash after N steps) on every platform.
  Behavioural tests use tolerances. Golden hashes across platforms are optional (D3).

## 6. Open items

| Item | How and when it is resolved |
|---|---|
| Lua-as-C++, sol2, Jolt and miniaudio under MSVC 17.8+ and Apple Clang 16+ | Build phase: port these probes into CI unit tests on Windows and macOS |
| Count-hook cost on realistic (binding-heavy) scripts | Measure with the scripting test scene; set the OnyxPlayer default then |
| Contact semantics when an entity is destroyed mid-contact; need for a per-step "Stay" event | Design phase, in the physics component spec |

## Appendix A. Probes

Under `.cache/research/probes/`; rerun with `cmake -S <probe> -B <probe>/build -G Ninja && cmake --build <probe>/build`.

| Probe | What it covers |
|---|---|
| `jolt/` | `JoltProbe.cpp` consuming `jolt/Build` with the §1.1 options; `-DPROBE_CPD=OFF` toggles D3. Covers init and shutdown, determinism, sensor sleep, callback threads, scale, ray casts and `CharacterVirtual` |
| `entt/` | `EnttProbe.cpp`: version wrap, `create(hint)` copy, type-erased `push`, iteration order and signals |
| `sol2/` | `Probe.cpp` plus a Lua target (`-DPROBE_LUA_AS_CXX=OFF` builds Lua as C): every §3.1 row, glm bindings and LuaLS emission |
| `sol2-map/`, `sol2-propagation/` | Reproduction and workaround for sol2 #1700, and the `SOL_EXCEPTIONS_SAFE_PROPAGATION` failure |
| `miniaudio/` | `MiniaudioImpl.c`, `AudioProbe.cpp` and `NullProbe.cpp`: formats, device-less determinism, spatialization, streaming and the null backend |
