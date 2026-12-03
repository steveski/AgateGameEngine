# RHI and Shader Toolchain

Status: **v1 design**, Phase 1, 2026-12-01. Refines `docs/Architecture.md` (authoritative, cited `Arch §x`) and
`docs/Roadmap.md` Phase 5 (WPs 5.0, 5.2, 5.3, 5.5, 5.6) and never overrides them; a deviation needs a
`docs/Decisions.md` entry. `RHI`, `Assets`, `Rendering` = `docs/Research/*.md` (RHI D9 is superseded by Arch D22, RHI
D15 by Assets D12); `file:line` evidence is relative to `.cache/research/` and was verified for this document unless
cited from Research.

## 0. Decisions

| # | Decision | Rationale |
|---|---|---|
| R1 | `RHI/VulkanLoader.cpp` is the only TU that opens the Vulkan library and holds `VULKAN_HPP_DEFAULT_DISPATCH_LOADER_DYNAMIC_STORAGE` | One loader, one process-global dispatcher (RHI D3, §1.3) |
| R2 | Vulkan 1.3 + `timelineSemaphore synchronization2 dynamicRendering shaderStorageImageExtendedFormats`; optional features only via `GraphicsCapabilities` | NVRHI uses the first three unchecked (RHI §1.2); Rendering §1 #12 |
| R3 | One graphics queue, one device per process (asserted), static NVRHI with its validation wrapper in every non-Dist build | RHI D1, D4 |
| R4 | Submission only through `GraphicsDevice::Execute` and `Swapchain::Present`: main thread, one submit mutex | NVRHI semaphore lists are queue-global (RHI §3.3); Arch §6 |
| R5 | NVRHI calls that can throw after creation are made only in `O/RHI/` and wrapped; a caught `vk::SystemError` is device loss | Verified escape paths (§5.2); one recovery path |
| R6 | Frame bracket `BeginFrame`/`EndFrame` running the exact RHI §3.3 protocol | Verified validation-clean through live resizes |
| R7 | Textures, buffers and staging textures are created through `GraphicsDevice` (name asserted, null → `Result`); live `VkDeviceMemory` objects are counted by wrapping two dispatcher entries | NVRHI's wrapper invents names silently (`nvrhi/src/validation/validation-device.cpp:266`) and has no lifetime hook; one allocation per resource (RHI §3.4) |
| R8 | Khronos layer + `VK_EXT_layer_settings` `validate_sync` + instance-chained and persistent messengers + NVRHI callback → one `ValidationSink` | RHI §5.1; Arch D23 |
| R9 | Device-free `PipelineRegistry` + `PipelineCache` (prewarmed, no disk cache) | The binding-reflection test reads exactly what the app creates |
| R10 | `OnyxShaderTools` (glslang, no Onyx dependency) + `OnyxShaderCompiler` + `ox_add_shader_directory`; virtual paths only; warnings are errors; CMake validates `ShaderVariants` sidecars at configure time | Assets D2, G3–G5; Arch D8, §3.1; outputs must be known at configure time |
| R11 | ImGui backend per RHI §8.2 with Arch §13.3 bindings; window screenshots re-record the draw data offscreen | Arch §12.1 |
| R12 | Device loss is fatal: one callback, then every RHI call is a no-op or `GPUError` | Arch §7 |
| R13 | Vulkan C handle types shared by RHI `.cpp` files live in the module-private `O/RHI/Internal/VulkanTypes.h` (Arch D28); WP 5.2 owns it, WP 5.0 never freezes it | One convention for module-private headers across RHI, Physics, Audio and Script |

## 1. Scope, files, build

| Owns | Not in v1 |
|---|---|
| Loader, adapter selection, device, surface, swapchain, pacing, submission, device loss | Wrapping NVRHI: Renderer and editor use `nvrhi::` types (Arch §4); compute/copy queues, several devices or windows, ImGui multi-viewport (RHI D4, §8.3) |
| Validation, names, markers, timers, readback, uploads, binding conventions | Runtime GLSL, hot reload, disk pipeline cache, bindless set 3 (Arch D8, §1); SPIRV-Tools (Assets D3) |
| `ShaderLibrary`, pipelines, build-time GLSL → SPIR-V, the editor's ImGui renderer | Lua access: scripts never reach the RHI (Arch §11.3) |

- **Files.** `Onyx/Source/Onyx/RHI/`: `VulkanLoader.{h,cpp}` (per-OS candidates, the module's only platform `#if`s, Arch
  §4), `VulkanLoaderMacOS.cpp` (§2), module-private `Internal/VulkanTypes.h` (Vulkan C handles, R13), `GraphicsDevice`,
  `AdapterSelection`, `Swapchain`, `ValidationSink`, `Readback`, `Upload`, `GPUTimerPool`, `BindingConventions`,
  `BindingSetCache`, `PipelineCache` (WP 5.2), `ShaderLibrary` (5.3). Toolchain (5.3):
  `OnyxShaderTools/Source/OnyxShaderTools/ShaderCompiler`, `Tools/OnyxShaderCompiler/`, `cmake/OnyxShaders.cmake`,
  `Onyx/Shaders/{Include,Test}/`. ImGui (5.5): `OnyxEditor/Source/OnyxEditor/ImGui/ImGuiRenderer`,
  `OnyxEditor/Shaders/ImGui/`. Public headers (`O/RHI/*.h`) are frozen by WP 5.0; `Internal/` is WP 5.2's.
- **Build** (Deps §5). `Vulkan::Headers` is an Onyx INTERFACE target defined before NVRHI; `Vendor/CMakeLists.txt` adds
  the edge NVRHI's CMake lacks, `target_link_libraries(nvrhi_vk PUBLIC nvrhi)` (`nvrhi_vk` uses `src/common/*.cpp`
  objects of `nvrhi`), so consumers may list the two in any order and GNU ld links them (Arch D83);
  only `NVRHI_WITH_VULKAN` and `NVRHI_WITH_VALIDATION` ON, `CXX_STANDARD 20`. glslang is library-only (`ENABLE_OPT`,
  `ENABLE_HLSL`, binaries OFF; RTTI and exceptions ON, Assets G1/G2) and linked only by `OnyxShaderTools`.
  `VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1 VK_NO_PROTOTYPES` (Arch §3.2) reach every TU that includes Vulkan headers (RHI,
  Platform's GLFW TU, their unit tests, GPU-test TUs, the vendor smoke source) as PRIVATE definitions of `Onyx`,
  `OnyxUnitTests`, `OnyxGPUTests` and `OnyxVendorSmoke`, inert elsewhere; never `VULKAN_HPP_NO_EXCEPTIONS` or
  `_NO_CONSTRUCTORS` (ODR with NVRHI, RHI §1.3).

## 2. Vulkan loading

| OS | Candidates, first that opens wins (through `Platform/DynamicLibrary`) | Failure text |
|---|---|---|
| Linux | `libvulkan.so.1`, `RTLD_NOW \| RTLD_LOCAL`, never the unversioned name (RHI §1.3) | `Vulkan loader libvulkan.so.1 not found; install a Vulkan 1.3 driver` |
| Windows | `vulkan-1.dll` from System32 only (`LOAD_LIBRARY_SEARCH_SYSTEM32`); never shipped (RHI §7) | `A Vulkan 1.3 driver is required` |
| macOS, non-Dist | `ONYX_VULKAN_LIBRARY` (absolute) → `libvulkan.1.dylib` (SDK/Homebrew loader with layers) → bundled MoltenVK | `No Vulkan implementation found (MoltenVK missing)` |
| macOS, Dist (exported players) | Bundled MoltenVK only; every Dist build ignores `ONYX_VULKAN_LIBRARY` | same |

- **Bundled MoltenVK** is `<exeDir>/../Frameworks/libMoltenVK.dylib` inside an `.app`, else `<exeDir>/libMoltenVK.dylib`
  (every dev executable: `ox_copy_moltenvk` copies the pinned dylib and `MoltenVK_icd.json` beside `OnyxEditor`,
  `OnyxPlayer` and each test executable, Arch D100, Deps §5).
- **API.** `VulkanLoader` (static, main thread): `Load() → Result<void>` (idempotent; `GPUError` with the failure
  text), `Unload()` (asserts that no device exists), `GetInstanceProcAddr()` returning the opaque
  `VulkanGetInstanceProcAddr = VulkanVoidFunction (*)(void*, const char*)` that `Platform/Window.h` declares once
  (Core.md §3.4; RHI sits above Platform, Arch §4, so both use one alias), so no public header names a Vulkan type.
- **Order** (verified, RHI §1.3): `Load()` resolves `vkGetInstanceProcAddr` → `VULKAN_HPP_DEFAULT_DISPATCHER.init`;
  windowed apps hand `GetInstanceProcAddr()` to Platform, which calls `glfwInitVulkanLoader` before `glfwInit`;
  `GraphicsDevice::Create`: instance → `init(vk::Instance)` → device → `init(vk::Device)` → allocation counter →
  `nvrhi::vulkan::createDevice`. Teardown runs in reverse; `Unload()` comes after `glfwTerminate()`.
- **Header hygiene.** vulkan.hpp appears only in `O/RHI/*.cpp` and GPU-test TUs, never in public headers, the PCH or
  `Internal/VulkanTypes.h` (C handles). Public RHI headers include `<nvrhi/nvrhi.h>`, never `<nvrhi/vulkan.h>`, which
  pulls in `vulkan.h`.
- **Beta extensions.** Only `VulkanLoaderMacOS.cpp` is compiled with `VK_ENABLE_BETA_EXTENSIONS`, set as a per-source
  compile definition in CMake (`set_source_files_properties(… COMPILE_DEFINITIONS VK_ENABLE_BETA_EXTENSIONS)`), so no
  Onyx source `#define`s an unprefixed macro (CodeStyle §1); the file includes only `<vulkan/vulkan.h>`: the
  dispatcher's layout is define-stable but its inline `init` bodies are not
  (`vulkan-headers/include/vulkan/vulkan.hpp:24022-24039,25561`). It returns every supported
  `VkPhysicalDevicePortabilitySubsetFeaturesKHR` feature in opaque, chainable storage.
- **Allocation counter.** After `init(vk::Device)` the loader TU replaces the dispatcher's `vkAllocateMemory` and
  `vkFreeMemory` with counting forwarders (atomic). NVRHI calls Vulkan only through `VULKAN_HPP_DEFAULT_DISPATCHER`
  (RHI §1.3), so the live count is exact; a GPU test fails if that ever stops being true.

## 3. Device

### 3.1 Requirements, extensions, capabilities

| Item | Rule |
|---|---|
| API, features | `apiVersion` ≥ 1.3 and R2's features; `samplerAnisotropy`, `fillModeNonSolid`, `depthBiasClamp` enabled iff supported; nothing else |
| Queue, formats | First family with `GRAPHICS \| COMPUTE` (+ surface support when windowed), one queue; `D32_SFLOAT` depth attachment + sampled; `R16G16B16A16_UNORM` with `SAMPLED_IMAGE \| SAMPLED_IMAGE_FILTER_LINEAR` optimal-tiling features (Arch D41: 16-bit linear PNGs upload unchanged); windowed: a §4.2 surface format |
| Memory | NVRHI takes the first type containing the requested flags (`nvrhi/src/vulkan/vulkan-allocator.cpp:38,108-113`). The `Write` type (first `HOST_VISIBLE` for a transfer buffer, `vkGetDeviceBufferMemoryRequirements`) must be `HOST_COHERENT` or the adapter is unsuitable, because upload chunks are never flushed (`vulkan-upload.cpp:49-57`). A non-coherent `Read` type (first `HOST_VISIBLE \| HOST_CACHED`) sets `TextureReadback = false`; `ReadBuffer` then invalidates via `getNativeObject(VK_DeviceMemory)` (RHI §5). lavapipe, RADV and MoltenVK 1.4.2 (Shared precedes Managed) are coherent (Arch §18) |
| Instance extensions | GLFW's list (windowed); `VK_EXT_debug_utils` when available; validation: `VK_LAYER_KHRONOS_validation` + `VK_EXT_layer_settings` (advertised by the layer); macOS: `VK_KHR_portability_enumeration` + `ENUMERATE_PORTABILITY_BIT` when listed |
| Device extensions | `VK_KHR_swapchain` (windowed); macOS: `VK_KHR_portability_subset` when advertised, its supported features chained (VUID-VkDeviceCreateInfo-pProperties-04451). Never `VK_EXT_depth_clip_enable` or `swapchain_maintenance1` (RHI D7). Elsewhere the loader hides portability drivers (no portability bit, Assets §6.4); an adapter advertising the subset anyway is unsuitable |
| NVRHI `DeviceDesc` | `errorCB` = sink adapter (dereferenced unchecked, RHI §1.1); exactly the enabled extension names; `maxTimerQueries` 1024 (one device-wide timer pool, §6; NVRHI allocates timer queries from one device-wide allocator and reports "Insufficient query pool space" through `errorCB` when it is full, `vulkan-queries.cpp:94-99`); no buffer device address. Non-Dist: `createValidationLayer`, raw device kept for the semaphore APIs |
| Creation errors | `vk::SystemError` caught at this boundary → `GPUError` naming the call and `VkResult` (Arch §7) |

### 3.2 Adapter selection

`--gpu` (OnyxEditor, OnyxPlayer) wins over `ONYX_GPU`, which wins over the caller's default (`auto`; GPU test fixture
`cpu`): one rule in `ResolveAdapterPreference()`. Parsing and selection are pure functions (`AdapterSelection.h`).

| Value | Selects | No match |
|---|---|---|
| `auto` | First suitable by type: discrete, integrated, virtual, cpu, other; enumeration order within a type | `GPUError` with every reason |
| `discrete`, `integrated` / `cpu` | First suitable adapter of that type / with `driverID` 13 (lavapipe) | `NotFound` (GPU tests then skip) |
| `none` | Nothing: `Create` returns `Unsupported` without loading Vulkan (Arch §12.2) | — |
| Decimal `<index>` / other text | Adapter at that `vkEnumeratePhysicalDevices` index / first suitable whose `deviceName` contains the text, case-insensitive (`"GTX 1080"`, not `1080`) | `NotFound`; an unsuitable index is a `GPUError` |

Every adapter is logged (index, name, type, `driverID`, `driverName`, `driverInfo`, API version, suitability reason),
then the choice, for example: `Selected adapter 2 ("cpu"): llvmpipe (LLVM 23.1.2, 256 bits), driverID 13, Mesa 26.2.4
(LLVM 23.1.2), validation on`.

### 3.3 Interface

```cpp
namespace Onyx {

	enum class AdapterType : uint8_t { Other = 0, Discrete, Integrated, Virtual, CPU };

	struct AdapterInfo
	{
		uint32_t Index = 0; // vkEnumeratePhysicalDevices order: the "--gpu <index>" value
		std::string Name, DriverName, DriverInfo; // DriverInfo is recorded in golden manifests (Arch §16.3)
		AdapterType Type = AdapterType::Other;
		uint32_t DriverID = 0, APIVersion = 0; // VkDriverId (13 = lavapipe); VK_MAKE_API_VERSION
	};

	struct GraphicsCapabilities // The only source of device-dependent feature decisions (Arch §1)
	{
		float MaxSamplerAnisotropy = 1.0f; // 1 = unsupported
		bool FillModeNonSolid = false, DepthBiasClamp = false;
		uint32_t ColorSampleCounts = 1, DepthSampleCounts = 1; // VkSampleCountFlags masks
		bool Timestamps = false;      // timestampValidBits > 0 on the graphics queue
		bool TextureReadback = false; // The HOST_CACHED readback type is coherent (§3.1)
		uint32_t MaxImageDimension2D = 0, MaxMemoryAllocationCount = 0;
		uint32_t ClampSampleCount(uint32_t requested) const; // Highest count <= requested for color and depth
	};

	struct GraphicsDeviceSpecification
	{
		std::string Adapter = "auto";   // Resolved §3.2 value
		bool EnableValidation = false;  // Layer + sync validation; unavailable = creation error
		Window* TargetWindow = nullptr; // nullptr = headless: no surface extensions, GLFW untouched
		std::function<void(const Error& error)> OnDeviceLost; // Required; main thread; at most once
	};

	// Owns instance, surface, VkDevice and NVRHI device; one per process. Main thread only, except the sink.
	class GraphicsDevice
	{
	public:
		// Unsupported ("none"), NotFound (preference unmatched), GPUError (loader, layer, no suitable adapter, creation).
		static Result<Scope<GraphicsDevice>> Create(const GraphicsDeviceSpecification& specification);
		~GraphicsDevice(); // §4.3 order, also after device loss

		nvrhi::IDevice* GetRHI() const; // The NVRHI validation wrapper in non-Dist builds
		const AdapterInfo& GetAdapterInfo() const;
		const GraphicsCapabilities& GetCapabilities() const;
		ValidationSink& GetValidationSink() const; // Thread-safe

		void BeginFrame(); // §4.1 step 2
		void EndFrame();   // §4.1 step 7: the only runGarbageCollection()
		uint64_t GetFrameIndex() const;
		bool IsFrameComplete(uint64_t frameIndex) const; // Never blocks
		void Execute(std::span<nvrhi::ICommandList* const> commandLists); // Holds the submit mutex
		void WaitForIdle();

		// debugName required (asserted); failure = GPUError naming it. *_SRGB textures are typeless (UNORM views, §9).
		Result<nvrhi::TextureHandle> CreateTexture(const nvrhi::TextureDesc& desc);
		Result<nvrhi::BufferHandle> CreateBuffer(const nvrhi::BufferDesc& desc);
		Result<nvrhi::StagingTextureHandle> CreateStagingTexture(const nvrhi::TextureDesc& desc,
			nvrhi::CpuAccessMode access);

		uint32_t GetLiveAllocationCount() const;
		bool IsDeviceLost() const;
		void SimulateDeviceLost(); // Tests only: the §5.2 device-lost path
	};

}
```

## 4. Frames, swapchain, lifetime

### 4.1 Frame protocol (RHI §3.3; Arch §5's `device.BeginFrame()` and `device.EndFrame()`)

1. Events are polled. A 0×0 framebuffer makes `AcquireNextImage()` return `Skipped`; the editor then waits for events.
2. `BeginFrame()`: `slot = frame % MaxFramesInFlight`; `waitEventQuery(slot)` + reset; the slot's acquire semaphore and
   per-slot CPU data become reusable.
3. Scene command lists are recorded and run through `Execute()` **without** semaphores, so acquisition comes late.
4. `AcquireNextImage()`: if flagged, recreate first (`WaitForIdle`; drop wrappers, framebuffers and present semaphores;
   create with `oldSwapchain`; destroy the old one after the new exists). Acquire with `acquire[slot]` through the
   pointer overload: `OUT_OF_DATE` → flag and `Skipped` (semaphore untouched); `SUBOPTIMAL` → render, present, recreate.
5. `Present(list)` under the submit mutex: `queueWaitForSemaphore(Graphics, acquire[slot], 0)`,
   `queueSignalSemaphore(Graphics, present[image], 0)`, `executeCommandList`, `vkQueuePresentKHR` (pointer overload,
   waits `present[image]`). `OUT_OF_DATE`/`SUBOPTIMAL` → flag; `DEVICE_LOST`/`SURFACE_LOST` → §5.2.
6. Framebuffer size ≠ extent → flag: X11 reports neither error on resize (RHI §3.3).
7. `EndFrame()`: `setEventQuery(slot)` after the frame's last submission, `runGarbageCollection()`, allocation warning,
   `frame++`. An idle headless iteration without `BeginFrame()` calls neither.

### 4.2 Swapchain (parameter choices are pure functions, unit-tested)

| Parameter | Rule |
|---|---|
| Format | First of `B8G8R8A8_UNORM`, `R8G8B8A8_UNORM` with `SRGB_NONLINEAR` → NVRHI `BGRA8_UNORM`/`RGBA8_UNORM` (RHI D12); never `copyTexture` between RGBA and BGRA (Arch §13.2) |
| Images, extent | `minImageCount + 1`, clamped to a non-zero `maxImageCount`; `currentExtent`, or the clamped framebuffer size when it is `0xFFFFFFFF` (Wayland); 0×0 → `Skipped` |
| Usage, alpha, transform | `COLOR_ATTACHMENT \| TRANSFER_DST`, no `TRANSFER_SRC` (hence §9's window screenshots); `OPAQUE` else the first supported bit; `currentTransform`; clipped |
| Present mode | VSync on: FIFO. Off: MAILBOX, else IMMEDIATE, else FIFO. A change recreates |
| Wrappers, semaphores | `createHandleForNativeTexture(VK_Image)`, `initialState = Present`, `keepInitialState`, name `Swapchain[i]` (RHI §3.1); binary `acquire[MaxFramesInFlight]` per slot and `present[imageCount]` per image |

API (main thread; created after and destroyed before its `GraphicsDevice`):
`Swapchain::Create(GraphicsDevice&, bool vsync) → Result<Scope<Swapchain>>`;
`AcquireNextImage() → SwapchainStatus { Ready, Skipped }` (on `Skipped`, render nothing into it and skip `Present`);
`GetCurrentFramebuffer()` (from a `Ready` acquire until `Present`); `GetFramebufferInfo()`;
`Present(nvrhi::ICommandList*)`; `SetVSync(bool)` (applied by recreation at the next acquire).

### 4.3 Lifetime

- NVRHI handles may be dropped at any time; destruction waits for `EndFrame()`'s garbage collection (RHI §3.4).
- Binding sets hold strong references, so every binding-set cache is a `BindingSetCache<Key>` that evicts entries idle
  for more than `BindingSetMaxIdleFrames`. Bulk uploads use an `UploadBatch` (a fresh command list per batch), because
  NVRHI upload memory never shrinks (RHI §3.4).
- `EndFrame()` warns once above 2,000 live allocations (re-armed below 1,800); the spec minimum of
  `maxMemoryAllocationCount` is 4,096 and NVRHI allocates once per resource.
- **Shutdown:** `Swapchain` (WaitForIdle → wrappers → garbage collection → semaphores, `VkSwapchainKHR`) → owners drop
  handles (Renderer, `PipelineCache`, `ShaderLibrary`) → `GraphicsDevice` (WaitForIdle → garbage collection → NVRHI
  wrapper and device → `VkDevice` → surface → messengers → instance) → `Window` → `glfwTerminate` →
  `VulkanLoader::Unload`.

## 5. Validation and errors

### 5.1 Validation

| Aspect | Rule |
|---|---|
| Enabled by | `--validation` (OnyxEditor, OnyxPlayer, every build) and always in GPU tests; the NVRHI wrapper is on in every non-Dist build regardless |
| Settings | `VkLayerSettingsCreateInfoEXT` in the instance chain: `validate_sync = true` (default false, `web/VkLayer_khronos_validation.json.in:88`); `message_id_filter` only from a table in `ValidationSink.cpp` whose entries each cite a known-issue file `docs/KnownIssues/KI-<WP>-<n>.md` (Arch D67; empty in v1) |
| Messengers | One chained into `VkInstanceCreateInfo` (create/destroy-instance messages) plus a persistent one; `WARNING \| ERROR` × `GENERAL \| VALIDATION \| PERFORMANCE`; return `VK_FALSE`; created whenever debug utils is on, so loader warnings are always logged |
| Loader notices (Arch D81) | `VK_LOADER_DRIVERS_SELECT` and `VK_LOADER_LAYERS_DISABLE` make the loader report each ignored driver and each disabled implicit layer as a WARNING of type GENERAL with `pMessageIdName` "Loader Message" and `messageIdNumber` 0 (measured on the dev box with `.cache/research/probes/swapchain` and a loader probe: `Driver "radeon_icd.x86_64.json" ignored because not selected by env var 'VK_LOADER_DRIVERS_SELECT'`, `Layer "VK_LAYER_MESA_device_select" forced disabled because name matches filter of env var 'VK_LOADER_LAYERS_DISABLE'`, the same for `VK_LAYER_MESA_anti_lag`; none without the variables). `ValidationSink` logs a message at Info and does not count it exactly when its type is GENERAL only, its ID name is "Loader Message", and its text matches an entry of the `ExpectedLoaderNotices` table in `ValidationSink.cpp` (`ignored because not selected by env var 'VK_LOADER_DRIVERS_SELECT'`, `forced disabled because name matches filter of env var 'VK_LOADER_LAYERS_DISABLE'`); each entry names the environment variable that causes it and applies only while that variable is set in the process environment, and the table never holds validation-layer messages. Every other loader warning counts and fails a test |
| NVRHI | `IMessageCallback`: Info → trace log only; Warning, Error, Fatal → sink |
| Sink | Thread-safe: `Report(source, severity, messageID, text)`, `GetMessageCount()` (monotonic), `GetMessagesSince(count)` (last 256 `ValidationMessage {Sequence, Source, Severity, MessageID, Text}`). Logs each on the `Onyx` logger (`[Vulkan] <VUID>: <text>`, `[NVRHI] <text>`), so `log.read` and `NewErrorCount` see it; `ONYX_VALIDATION_ABORT=1` aborts after the first |
| Missing pieces | Validation requested without the layer or `VK_EXT_layer_settings` → `GPUError`: tests fail (Arch D23), `--validation` runs exit 3 |
| GPU tests (Arch §16.2) | CTest sets `VK_LOADER_DRIVERS_SELECT=*lvp*`, `VK_LOADER_LAYERS_DISABLE=~implicit~`, `LP_NUM_THREADS=4` and unsets `VK_LAYER_SETTINGS_PATH`, `VK_LAYER_VALIDATE_SYNC` (Testing.md §2.3; set after discovery, Arch D82). Fixture: `cpu` (or `ONYX_GPU`), validation on, one lazy headless device per process; per case: snapshot the count, `WaitForIdle()` at the end, `FAIL_CHECK` every new message. `NotFound` → exit 77; `--ci` and gates make skips fail |

### 5.2 Errors and device loss

| Situation | Behaviour |
|---|---|
| No loader, no suitable adapter, creation failure | `Result` error; executables exit 3 with one stderr line; GUI-subsystem players also show a native dialog (§13) |
| An NVRHI create returns null (non-throwing overloads, `nvrhi/src/vulkan/vulkan-texture.cpp:357-359`) | `GPUError` naming the debug name; callers use fallbacks (Arch §7). Corrupt SPIR-V: `ParseError` (§7.2) |
| Submit hits `DEVICE_LOST` | NVRHI catches it and reports `Error "Device Removed!"` (`vulkan-queue.cpp:195-201`) to the sink; the next wait or collection throws |
| `vk::SystemError` from `runGarbageCollection`, event polls and waits, map waits (enhanced `getSemaphoreCounterValue`/`waitSemaphores` throw: `vulkan-queue.cpp:313,457`, `vulkan-headers/include/vulkan/vulkan_funcs.hpp:9297`) or `executeCommandLists` (other errors pass through, `vulkan-queue.cpp:196`); `DEVICE_LOST`/`SURFACE_LOST` from acquire or present | Device-lost state: critical log; `OnDeviceLost(error)` once on the main thread (editor: recovery scenes, exit 3; player: exit 3; Arch §7); afterwards frames and submissions are no-ops, creation and readback return `GPUError`, acquisition returns `Skipped`; destruction completes |
| Programmer errors: missing name, slot clash, second device, wrong thread | `OX_CORE_ASSERT`; the checks are pure `Validate…()` functions that tests call directly |

**Lint** (`CheckLayering.py` `ForbiddenCalls`, Arch D34, §13): outside `O/RHI/` (tests exempt), no calls to
`executeCommandList(s)`, `runGarbageCollection`, `waitForIdle`, `waitEventQuery`, `pollEventQuery`, `mapBuffer`,
`mapStagingTexture`, `queueWaitForSemaphore`, `queueSignalSemaphore`, `createTexture`, `createBuffer` or
`createStagingTexture`.

## 6. Readback, uploads, timers, names

| Facility (main thread) | Contract |
|---|---|
| `ReadTexture(device, texture, slice) → Result<TextureReadback>` | Blocking: staging texture → `copyTexture` in its own list → `Execute` → map (waits) → rows copied with the returned pitch (244 B for 61 px RGBA8, RHI §5) into `{Format, Width, Height, Buffer Pixels}`, tightly packed. `Unsupported` for compressed formats or `!TextureReadback`. Screenshots, goldens, numeric tests |
| `ConvertToImage(readback) → Result<Image>` | RGBA8_UNORM or SRGBA8_UNORM only (PNGs); BGRA is never swizzled silently |
| `ReadBuffer(device, buffer, offset, size) → Result<Buffer>` | Blocking `cpuAccess = Read` copy; invalidates when `Read` memory is non-coherent |
| `ReadbackRing`: `Enqueue(list, texture, region) → Result<uint64_t>`, `TryRead(ticket) → std::optional<Result<TextureReadback>>` | `MaxFramesInFlight` staging textures; the copy is recorded into the caller's frame list; `TryRead` maps only once `IsFrameComplete(frame)`; a full ring is `Busy` (picking, Rendering §1 #9) |
| `UploadBatch(device, name)`: `GetCommandList()`, `Submit()`; `WriteTextureRegion(device, list, texture, region, pixels, rowPitch)` | Bulk uploads (§4.3). Sub-rectangles use a fresh write staging texture + `copyTexture`, because `writeTexture` writes whole subresources (`nvrhi/include/nvrhi/nvrhi.h:3396`); a fresh staging texture never blocks on map |
| `GPUTimerPool` (one per device, owned by `GraphicsDevice`, `GetTimers()`; Arch D60): `BeginFrame()` (called by `GraphicsDevice::BeginFrame`), `BeginScope(list, name)`, `EndScope(list, scope)`, `GetLatestResults() → span<{Name, Milliseconds}>`, `GetDroppedScopeCount()` | All timer queries are created once: a ring of `MaxFramesInFlight + 1` = 3 frame slices × 256 scopes (768 ≤ `maxTimerQueries` 1024), so no `createTimerQuery` happens after startup and NVRHI's allocator can never overflow. Every output (`SceneRenderer`, ImGui backend) takes scopes from the current frame's slice and names them `<Output>/<Pass>`; an exhausted slice returns an untimed scope (markers still emitted) and counts it, never an error; `pollTimerQuery` only; results 2–3 frames old; inert when `timestampValidBits == 0` |
| Names, markers | Every texture, buffer, staging texture, shader (module path) and pipeline has a `debugName`; every pass opens one RAII `GPUPassScope(list, timers, name)` (`beginMarker`/`endMarker` + timer); names appear in validation messages (RHI §5) |

## 7. Bindings, shaders at runtime, pipelines

### 7.1 `BindingConventions.h` (Arch §13.3, final)

| Set | Name | Bound by | Contents |
|---|---|---|---|
| 0 | View | shadow, prepass, lit, sky, transparent, debug lines, debug views, overlays (picking, selection mask, collider lines) | 0 `ViewConstants` (volatile CB), 1 `ObjectData[]`, 2 `InstanceIndices[]` (SSBOs) |
| 1 | Material | lit, transparent, debug views; depth passes, picking and the selection mask for Mask items only (alpha-tested like the prepass) | 0 `MaterialConstants` (static CB), 1–5 textures, 6–10 their samplers |
| 2 | Lighting | lit, transparent, sky, debug views | 0 `LightingConstants` (volatile), 1 punctual lights, 2 cluster masks, 3 CSM array, 4 spot atlas, 5 irradiance cube, 6 prefiltered cube, 7 DFG LUT, 8 AO, 9 exposure, 10 shadow-compare sampler, 11 linear-clamp sampler |
| 3 | Reserved | — | Future bindless table |
| 0–1 | Pass-local | fullscreen, compute, UI, ImGui, debug lines, overlays | Own resources in set 0, or in set 1 when the pipeline also binds View and no Material set (debug lines, grid); ImGui: texture in set 0, sampler in set 1 (RHI §8.2). The sky binds View + Lighting (prefiltered mip 0 is the source) |

Material textures and samplers follow Rendering §10: BaseColor, MetallicRoughness, Normal, Occlusion, Emissive.
`ObjectData` and all other std140/std430 mirrors are Renderer types: the RHI knows no scene layout.

```cpp
namespace Onyx {

	enum class DescriptorSet : uint32_t { View = 0, Material = 1, Lighting = 2, Reserved = 3 };
	constexpr uint32_t MaxPushConstantSize = 128; // NVRHI c_MaxPushConstantSize
	constexpr uint32_t PushConstantSlot = 15;     // NVRHI b# register; never used by a constant buffer
	constexpr uint32_t MaxFramesInFlight = 2;
	constexpr uint32_t BindingSetMaxIdleFrames = MaxFramesInFlight + 1;
	// Versions of a volatile CB written `writes` times per frame; exhaustion drops writes with an NVRHI error.
	constexpr uint32_t GetVolatileBufferVersions(uint32_t writes) { return writes * (MaxFramesInFlight + 1); }

	struct ViewSlots { static constexpr uint32_t ViewConstants = 0, ObjectData = 1, InstanceIndices = 2; };
	struct MaterialSlots { static constexpr uint32_t MaterialConstants = 0, FirstTexture = 1, FirstSampler = 6; };
	struct LightingSlots // Constants 0 ... LinearClampSampler 11, in the table's order
	{
		static constexpr uint32_t LightingConstants = 0, PunctualLights = 1, ClusterMasks = 2, ShadowCascades = 3,
			SpotShadowAtlas = 4, IrradianceCube = 5, PrefilteredCube = 6, DFGLUT = 7, AmbientOcclusion = 8, Exposure = 9,
			ShadowCompareSampler = 10, LinearClampSampler = 11;
	};

	// registerSpace = set, registerSpaceIsDescriptorSet = true, zero VulkanBindingOffsets: GLSL binding == slot.
	class BindingLayoutBuilder
	{
	public:
		static BindingLayoutBuilder ForScene(DescriptorSet set, nvrhi::ShaderType visibility);
		static BindingLayoutBuilder ForPass(uint32_t set, nvrhi::ShaderType visibility); // Pass-local: set 0 or 1
		BindingLayoutBuilder& Add(const nvrhi::BindingLayoutItem& item);
		BindingLayoutBuilder& AddPushConstants(uint32_t size); // ForPass only; b15; <= 128 B, multiple of 4
		nvrhi::BindingLayoutDesc Build() const;                // Asserts ValidateBindingLayout()
	};

	// Slots unique per set across resource types (NVRHI checks per type only, RHI §4.1); <= 6 volatile CBs;
	// push-constant rules. Per pipeline: distinct sets <= 3, at most one push-constant item.
	Result<void> ValidateBindingLayout(const nvrhi::BindingLayoutDesc& layout);
	Result<void> ValidatePipelineLayouts(std::span<const nvrhi::BindingLayoutDesc> layouts);

}
```

### 7.2 `ShaderLibrary`, `PipelineRegistry`, `PipelineCache`

- **`ShaderLibrary(GraphicsDevice&, VirtualFileSystem&)`**, main thread:
  `GetShader(const ShaderReference&, nvrhi::ShaderType) → Result<nvrhi::ShaderHandle>` reads each module once, lazily,
  from `Engine/Shaders/<Root>/<Area>/<Name>[.<Variant>].<vert|frag|comp>.spv` (Arch §13.4, §8.1) and caches it. With a
  sidecar only the variant files exist, so an empty variant is `NotFound`. Before `createShader`: size a non-zero
  multiple of 4, magic `0x07230203`, version ≤ 1.6, an `OpEntryPoint` `main` of the stage's execution model; otherwise
  `ParseError`; a failed creation is a `GPUError`.
- **Pipelines.** Each subsystem (Renderer, `ImGuiRenderer`, overlays, tests) describes all its pipelines in a
  `PipelineRegistry` without a device: `Register(GraphicsPipelineDescription or ComputePipelineDescription) → uint32_t`
  asserts `ValidatePipelineLayouts()` and unique `DebugName`s. A describe function also registers itself for the
  `ShaderBindings` test with `OX_REGISTER_PIPELINES(DescribeFunction)` at namespace scope (a static registrar frozen by
  WP 5.0 in `PipelineRegistry.h`), so a later WP's shaders join the test without editing it; a registration the linker
  drops shows up as an unregistered module and fails that test loudly (§15). `PipelineCache` interns identical layouts
  into one `nvrhi::BindingLayout`, creates pipelines through one get-or-create path, and `PrewarmAll()` at init creates
  every key (description × listed targets), so frames create none. A description lists exactly the sample counts its
  presets and settings can reach (Renderer.md §15); `PrewarmAll` filters each listed target through the device's
  `ClampToCapabilities` and skips (and counts, in its log line and `renderer.get_stats`) the keys whose sample count the
  device lacks, so prewarming never creates a pipeline the device cannot use. A later creation logs a warning and
  increments a counter that tests require to be 0. No disk cache: drivers keep their own; the prewarm time is logged and
  checked at the Phase 7 gate (> 1 s on the RX 9070 XT → `Decisions.md` entry).

```cpp
namespace Onyx {

	struct ShaderReference
	{
		std::string Name;    // "Onyx/Scene/DepthPrepass"
		std::string Variant; // "Mask"; "" when the stage file has no sidecar
	};

	struct GraphicsPipelineDescription // ComputePipelineDescription: DebugName, ComputeShader, BindingLayouts
	{
		std::string DebugName;                                    // Unique in the registry
		ShaderReference VertexShader, FragmentShader;             // Empty fragment Name = depth only
		std::vector<nvrhi::BindingLayoutDesc> BindingLayouts;     // From BindingLayoutBuilder
		std::vector<nvrhi::VertexAttributeDesc> VertexAttributes; // GLSL location = index; strides multiple of 4
		nvrhi::RenderState RenderState;                           // depthClipEnable must be true (asserted)
		nvrhi::PrimitiveType Primitive = nvrhi::PrimitiveType::TriangleList;
		std::vector<nvrhi::FramebufferInfo> Targets;              // Every format and sample count it renders to
	};

	struct PipelineKey
	{
		uint32_t Pipeline = 0;              // Registered description: variants, render state, input layout, layouts
		nvrhi::FramebufferInfo Framebuffer; // Formats and sample count (default for compute)
		bool operator==(const PipelineKey& other) const = default;
	};

	class PipelineCache // Main thread
	{
	public:
		PipelineCache(GraphicsDevice& device, ShaderLibrary& shaders, const PipelineRegistry& registry);
		Result<void> PrewarmAll(); // Logs the pipeline count and elapsed time
		Result<nvrhi::IGraphicsPipeline*> GetGraphicsPipeline(const PipelineKey& key);
		Result<nvrhi::IComputePipeline*> GetComputePipeline(uint32_t pipeline);
		nvrhi::IBindingLayout* GetBindingLayout(uint32_t pipeline, uint32_t set) const;
		uint32_t GetCreatedAfterPrewarmCount() const;
	};

}
```

## 8. Build-time shader toolchain

### 8.1 GLSL conventions

| Rule | Detail |
|---|---|
| Files | `<RootDir>/<Area>/<Name>.{vert,frag,comp}`, exactly one area level, PascalCase; `#version 460`; entry point `main` |
| Includes | `.glslh` with `#ifndef OX_<AREA>_<NAME>_GLSLH` guards (glslang ignores `#pragma once`, Assets G3, and its warning fails the build). Only `#include "<Root>/<path>.glslh"`: `Onyx/` → `Onyx/Shaders/`; `OnyxEditor/` → `OnyxEditor/Shaders/` (editor shaders); `OnyxTest/` → `Onyx/Shaders/Test/` (test shaders). Relative, `<…>` and `..` includes are errors |
| Bindings | Explicit `layout(set, binding)` everywhere; separate `texture2D` and `sampler` (no combined samplers, RHI §4.1); std140 uniform blocks, std430 buffers and `push_constant` blocks; C++ mirrors carry `sizeof`/`offsetof` `static_assert`s |
| Names | `a_` attributes (`location` = NVRHI attribute index), `v_` varyings, `u_` uniforms, textures and samplers, `o_` outputs (CodeStyle §6); defines `OX_UPPER_SNAKE`. Enforced by tools: the binding-reflection test asserts the prefix of every reflected input, output, uniform block, sampler and texture, and `CheckFiles.py` F12 checks PascalCase function names (Testing.md §9.5) |
| Position, extensions | Prepass and lit shaders (and any EQUAL-depth pass against them) declare `invariant gl_Position` and share one position function (Rendering §1 #13). Extensions beyond `GL_EXT_samplerless_texture_functions` need a `Decisions.md` entry checking MoltenVK 1.4.2 |

### 8.2 `OnyxShaderTools`

Contract (Assets §1.2): process init once (refcounted); preamble `#extension GL_GOOGLE_include_directive : require` +
defines; Vulkan 1.3 client, SPIR-V 1.6 target, `EShMsgSpvRules | EShMsgVulkanRules`; any warning fails. Debug info
(`generateDebugInfo`, non-semantic debug info and source) holds virtual names only (G4), so SPIR-V is identical across
machines and worktrees. Reflection: `TProgram::buildReflection()` (`glslang/glslang/Public/ShaderLang.h:952-963`).

```cpp
namespace Onyx {

	enum class ShaderStage : uint8_t { Vertex = 0, Fragment, Compute };
	enum class ShaderResourceKind : uint8_t { UniformBuffer = 0, StorageBuffer, SampledImage, Sampler, StorageImage };

	// OnyxShaderTools has no Onyx dependency (Arch §3.1), so it uses std::filesystem directly; lint L9 allows it in
	// OnyxShaderTools/ and Tools/OnyxShaderCompiler/ only (Testing.md §9.4).
	struct ShaderCompileRequest
	{
		std::filesystem::path SourcePath; // Real path
		std::string VirtualName;          // "Onyx/Scene/Lit.frag"; diagnostics and debug info use only virtual names
		ShaderStage Stage = ShaderStage::Vertex;
		std::vector<std::string> Defines; // "OX_NAME" or "OX_NAME=VALUE"
		std::vector<std::pair<std::string, std::filesystem::path>> IncludeRoots; // {"Onyx", <repo>/Onyx/Shaders}
		bool GenerateDebugInfo = false, GenerateReflection = false;
	};

	struct ShaderResourceBinding
	{
		std::string Name;
		uint32_t Set = 0, Binding = 0, ArraySize = 1;
		ShaderResourceKind Kind = ShaderResourceKind::UniformBuffer;
		bool Writable = false; // Storage buffer or image without readonly
	};

	struct ShaderCompileResult
	{
		bool Success = false;
		std::vector<uint32_t> SpirV;
		std::vector<std::filesystem::path> Dependencies; // Source, then includes (real paths)
		std::vector<std::string> Diagnostics;            // "Onyx/Include/Lighting.glslh:42: error: …"
		std::vector<ShaderResourceBinding> Bindings;     // Statically used only, sorted by (Set, Binding)
		uint32_t PushConstantSize = 0;
	};

	// Thread-safe between Initialize() and Shutdown(); bad source is reported in the result, never thrown or asserted.
	class ShaderCompiler
	{
	public:
		static void Initialize();
		static void Shutdown();
		static ShaderCompileResult Compile(const ShaderCompileRequest& request);
		// gcc style: escapes space, '#' and '$'; forward slashes; drive colons kept (Assets G5).
		static std::string FormatDepfile(const std::filesystem::path& output,
			std::span<const std::filesystem::path> dependencies);
	};

}
```

### 8.3 `OnyxShaderCompiler`, `ox_add_shader_directory`, sidecars

```
OnyxShaderCompiler --stage vert|frag|comp --input <file> --name <Root/Area/Name.stage> --output <file.spv>
                   [--depfile <file.d>] [--include-root <Root>=<dir>]... [--define OX_NAME[=VALUE]]... [--debug-info]
```
Exit 0: outputs replaced atomically (temp + rename; the depfile only on success). Exit 1: diagnostics on stderr, outputs
untouched. Exit 2: usage (unknown flag, malformed define). A depfile (format verified with Ninja and Makefiles, Assets
§1.4), one logical line:

```
/abs/build/linux-clang-debug/bin/Resources/Shaders/Onyx/Scene/DepthPrepass.Mask.vert.spv: \
 /abs/Onyx/Shaders/Scene/DepthPrepass.vert /abs/Onyx/Shaders/Include/Scene.glslh
```

```cmake
ox_add_shader_directory(OnyxShaders Onyx ${PROJECT_SOURCE_DIR}/Onyx/Shaders EXCLUDE Test)
ox_add_shader_directory(OnyxEditorShaders OnyxEditor ${PROJECT_SOURCE_DIR}/OnyxEditor/Shaders) # OX_BUILD_EDITOR
ox_add_shader_directory(OnyxTestShaders OnyxTest ${PROJECT_SOURCE_DIR}/Onyx/Shaders/Test)       # OX_BUILD_TESTS
```

- Globs `<dir>/<Area>/*.{vert,frag,comp}` and `*.variants.json` with `CONFIGURE_DEPENDS` (Arch §2); a stage file at
  another depth or in `Include/`, or a sidecar without its stage file, fails configure. Include roots: `Onyx` and
  `<root>`. `CONFIGURE_DEPENDS` reruns CMake only when the set of globbed files changes, but a sidecar's variants and
  defines are configure-time data, so every sidecar read is also added with `set_property(DIRECTORY APPEND PROPERTY
  CMAKE_CONFIGURE_DEPENDS <sidecar>)`: editing a variant list reconfigures, creating new variants and regenerating
  `ShaderModules.inc`.
- Per module one `add_custom_command`: `OUTPUT <bin>/Resources/Shaders/<root>/<Area>/<Name>[.<Variant>].<stage>.spv`,
  `MAIN_DEPENDENCY` the source, `DEPENDS OnyxShaderCompiler` + sidecar, `DEPFILE <build>/ShaderDeps/<same>.d` (never in
  the packed `Resources/`), `$<$<CONFIG:Debug>:--debug-info>`, `VERBATIM`; `OX_SHADER_COMPILER` overrides the tool for
  the depfile test. Every module is also listed in `<build>/Generated/ShaderModules.inc` (root, area, name, stage,
  variant, source, defines) for the reflection test only (D25). Test shaders use the `OnyxTest` root and never ship;
exports pack only the `Onyx` root (Arch §13.4, §15).
- **Stale outputs.** A post-build step of each shader target prunes `<bin>/Resources/Shaders/<Root>/` to exactly the
  modules `ShaderModules.inc` lists (a removed shader or variant leaves no `.spv`), and the exporter and `Package.py`
  copy only the listed modules, so paks and `RuntimeManifest.json` never depend on build-directory history (Export.md
  §11's byte-identity rule).
- **Sidecar** `<Name>.<stage>.variants.json` (Type `ShaderVariants`, Arch §8.2), read with `string(JSON)`: exactly
  `FormatVersion` (1), `Type`, `Variants` (1–8 objects of exactly `Name`, unique `^[A-Z][A-Za-z0-9]*$`, and `Defines`,
  each `^OX_[A-Z0-9_]+(=\S+)?$`). Errors name the file and pointer (`/Variants/1/Nmae: unknown key`); a newer
  `FormatVersion` fails. CMake offers no did-you-mean suggestion: the one documented exception to Arch §8.2's reader
  rules, because `OnyxShaderTools` has no Onyx dependency and outputs must be known at configure time.

```json
{
	"FormatVersion": 1,
	"Type": "ShaderVariants",
	"Variants": [
		{ "Defines": ["OX_ALPHA_MASK=0"], "Name": "Opaque" },
		{ "Defines": ["OX_ALPHA_MASK=1"], "Name": "Mask" }
	]
}
```

## 9. ImGui renderer backend (`OnyxEditorLib`)

| Aspect | Rule (RHI §8 with the Arch §13.3 bindings) |
|---|---|
| Flags | `BackendRendererName = "Onyx NVRHI"`; `RendererHasVtxOffset \| RendererHasTextures`, never `RendererHasViewports`; `Renderer_TextureMaxWidth/Height` = `MaxImageDimension2D`; RGBA32 textures only (asserted) |
| Bindings, pipeline | `ForPass` set 0 = `Texture_SRV(0)` + push constants (b15, 16 B: scale, translate); set 1 = `Sampler(0)`. RG32F position, RG32F UV, RGBA8_UNORM color, stride 20; color `SrcAlpha/InvSrcAlpha`, alpha `One/InvSrcAlpha`; no culling or depth; registered for BGRA8 and RGBA8 1x |
| Projection, buffers | Y-up: scale (2/w, −2/h), translate (−1 − 2x/w, 1 + 2y/h), (x, y) = `DisplayPos`. One vertex and one `R16_UINT` index buffer (`keepInitialState`), refilled by `writeBuffer` before `setGraphicsState`, grown ×1.5 by recreation |
| Texture protocol (`imgui.h:3797-3836`) | `WantCreate`: `CreateTexture` RGBA8_UNORM (automatic state tracking: updates need CopyDest), whole `writeTexture`, `SetTexID`, `SetStatus(OK)`, handle in `BackendUserData`. `WantUpdates`: `WriteTextureRegion(UpdateRect)`, `SetStatus(OK)`. `WantDestroy` with `UnusedFrames > 0`: drop handle and cached set (NVRHI defers destruction), `SetTexID(ImTextureID_Invalid)`, `SetStatus(Destroyed)`. Shutdown: destroy `Textures` entries with `RefCount == 1` |
| Texture IDs | `ImTextureID` = the `nvrhi::ITexture*` value; per-texture sets in a `BindingSetCache` (a cached set keeps its texture alive, so the key cannot be recycled meanwhile). `*_SRGB` textures bind a UNORM view: the target holds sRGB-encoded UNORM data |
| Draw | Clip = (`ClipRect` − `DisplayPos`) × `FramebufferScale`, clamped to [0, framebuffer]; empty → skip; `addViewportAndScissorRect` (`scissorEnable` is ignored on Vulkan, RHI §4.3); `setGraphicsState` on change, `setPushConstants` after it; `drawIndexed(ElemCount, IdxOffset + indexBase, VtxOffset + vertexBase)` |
| Callbacks | `DrawCallback_SetSamplerLinear`/`Nearest` switch the set-1 binding set; `DrawCallback_ResetRenderState` restores linear sampling and all state; `DrawCallback_SetSamplerFromTex` stays null (`imgui.h:4399-4402`) |
| Window screenshot | At frame end the same `ImDrawData` is re-recorded into a cached RGBA8_UNORM framebuffer of window size and read with `ReadTexture` (Arch §12.1); textures were handled by the first `Render`, so the second only draws; a 0×0 window → `Unsupported` |
| Order | `ImGui_ImplGlfw_InitForOther` after Onyx installs its GLFW callbacks; `ImGui_ImplGlfw_NewFrame` → `ImGui::NewFrame` → `ImGuizmo::BeginFrame` (RHI §8.3) |

```cpp
namespace Onyx {

	// Main thread; one per ImGui context; the device, shader library and pipeline cache outlive it.
	class ImGuiRenderer
	{
	public:
		ImGuiRenderer(GraphicsDevice& device, ShaderLibrary& shaders, PipelineCache& pipelines);
		~ImGuiRenderer(); // Destroys ImGui-owned textures and clears their IDs
		static void DescribePipelines(PipelineRegistry& registry);
		// Handles drawData->Textures, then records the draw lists into framebuffer (one BGRA8 or RGBA8 attachment).
		void Render(nvrhi::ICommandList* commandList, ImDrawData* drawData, nvrhi::IFramebuffer* framebuffer);
		void EndFrame(); // Evicts binding sets idle for more than BindingSetMaxIdleFrames
		static ImTextureID GetTextureID(nvrhi::ITexture* texture); // The caller keeps it alive through the frame
	};

}
```

## 10. Threading

- **Main thread:** creation, recording, `Execute`, `Present`, the frame bracket, readback, timers, `ShaderLibrary`,
  `PipelineCache`, ImGui; `GraphicsDevice` asserts the creating thread in every frame and submission call (Arch §6).
- **Any thread:** `ValidationSink::Report` (mutex + atomics; loader, driver and layer callbacks) and the allocation
  counter (atomic).
- **Tools and tests:** `ShaderCompiler::Compile` is thread-safe between `Initialize()` and `Shutdown()` (Assets §1.2).

## 11. Platform notes

| Topic | Windows | macOS | Linux |
|---|---|---|---|
| Loader, WSI | System32 only; `nvrhi_vk`'s PUBLIC `VK_USE_PLATFORM_WIN32_KHR` pulls `<windows.h>`: global `NOMINMAX WIN32_LEAN_AND_MEAN` (Arch §3.2) | §2 order; portability enumeration + subset; `VK_EXT_metal_surface` via GLFW; the pinned dylib already carries `@rpath/libMoltenVK.dylib` and is copied unchanged, then codesigned in exports (Arch D100, Deps §5) | X11; Wayland when built (`OX_GLFW_WAYLAND`); GLFW Null + `VK_EXT_headless_surface` in tests |
| Extent, DPI | Framebuffer pixels (GLFW per-monitor DPI) | Retina framebuffer ≠ window size | X11 resizes by size compare; Wayland `0xFFFFFFFF` extent |
| Rules all platforms obey | — | `SamplerDesc::mipBias` 0; D32 or D32S8, never D24S8; vertex strides multiple of 4 (RHI §7) | lavapipe is a CPU rasteriser: tests ≤ 256² or 640×360 |
| Validation | SDK layers | Only through the SDK or Homebrew loader (non-Dist); the bundled path has no layers, so `--validation` fails there; CI's `macos` job installs the LunarG SDK pinned in `ToolVersions.json` and points `VK_DRIVER_FILES` at the bundled MoltenVK, so the RHI cases run the pinned MoltenVK with validation (Testing.md §12) | Distro layers |
| Verified here | No: CI (Arch §16.7) | No: CI; bring-up reruns `probes/nvrhi`, `probes/swapchain` | Yes: GCC 16.2, Clang 23.1, RADV, lavapipe |

## 12. Exposure to editor, automation, Lua

| Surface | Provided by the RHI |
|---|---|
| Flags, environment | `--gpu`, `--validation` (OnyxEditor every mode, OnyxPlayer); `ONYX_GPU`, `ONYX_VULKAN_LIBRARY` (macOS non-Dist), `ONYX_VALIDATION_ABORT` (Arch §3.2); no new variables |
| `editor.get_status`, `renderer.get_stats` | `GPU {State: Lazy \| Ready \| Disabled \| Failed, Adapter?, Validation}`: `get_status` never creates the device, so a headless editor reports `Lazy` until its first rendering request (Phase 5 acceptance) and the adapter afterwards (Phase 6 acceptance, after `viewport.screenshot`); `--gpu none` reports `Disabled` (Arch §12.2); per-pass timers, live allocations, post-prewarm pipeline count (Phase 6) |
| `log.read`, `NewErrorCount`, `viewport.screenshot` | Adapter list, choice and every validation message; `ReadTexture` → `ConvertToImage` → PNG, `Source: Window` via §9 |
| Errors | `GPUError` (1013); `Unsupported` (1008) with `--gpu none`; exit 3 on GPU startup failure and on device loss |
| Lua | Nothing: scripts reach rendering only through components |

## 13. Requirements on other modules

| Module | Requirement |
|---|---|
| Platform windowing, `Window` (5.0) | Provided by Core.md §3.4: `WindowSpecification::VulkanGetInstanceProcAddr` (`glfwInitVulkanLoader` before `glfwInit`), the Null platform for tests, `GetRequiredVulkanInstanceExtensions()`, `GetPresentationSupport(…)`, `Result<uint64_t> CreateVulkanSurface(void* instance) const` (the RHI destroys it), `glm::uvec2 GetFramebufferSize() const`. The GLFW TU includes `<vulkan/vulkan.h>` (`VK_NO_PROTOTYPES`) before `glfw3.h`, which declares its Vulkan API only then (`glfw/include/GLFW/glfw3.h:2324,6392`; allowed by Arch §4) |
| Platform `DynamicLibrary`, dialogs | Core.md §3.3: bare names load from System32 only on Windows (`LibrarySearch::System`), absolute paths exactly, POSIX `RTLD_NOW \| RTLD_LOCAL`; `ShowErrorDialog` for pre-device failures of GUI-subsystem players (Arch §15) |
| Runtime `Application` | Startup: loader → windowing → `Window` → `GraphicsDevice` → `Swapchain` → `ShaderLibrary` → registry → `PipelineCache::PrewarmAll()`; §4.1 bracket (`BeginFrame` at the start of `OnRender`, `EndFrame` after present, Arch §5); §4.3 shutdown; `OnDeviceLost` → exit 3 |
| Renderer, exporter | The Renderer registers every pipeline and owns the mirror structs; the exporter packs `Engine/Shaders/Onyx/**` only (never `OnyxEditor/`, `OnyxTest/`) |
| Tooling | `CheckLayering.py` carries the §5.2 call lint (Arch D34) and treats `O/RHI/Internal/**` as module-private (Arch D28: Vulkan C headers allowed, never included outside `O/RHI/` and its unit tests) |

## 14. Risks and open items

| Risk | Mitigation and resolution |
|---|---|
| macOS: NVRHI is untested on MoltenVK; `VulkanLoaderMacOS.cpp` cannot be compiled here | Small C-only TU; the `macos` CI job compiles it from the gate of the Phase 5 WP that adds it (Arch D108); the bring-up that reruns the RHI probes and confirms memory coherency is the job's explicit RHI case list against the bundled MoltenVK, which joins with WP 12.3 (Arch §16.7, §18); a failure is fixed at its gate or recorded in a `KI-N-<n>` file that the user accepts as `NotVerified` |
| Windows: MSVC, System32 loading, depfile drive letters (G5) | The `windows` and `windows-min` CI jobs build every target and run `unit` from the Phase 2 gate; the shader CLI, depfile and sidecar tests join when their Phase 5 WP merges (Arch D108); a failure is fixed at that gate or recorded in a `KI-5-<n>` file that the user accepts as `NotVerified` |
| The probes enabled sync validation through environment variables only | The Phase 5 write-after-write meta-test must fail with the application-defined setting alone (CTest unsets the overrides) |
| The allocation counter assumes NVRHI uses the default dispatcher | A GPU test fails when counting stops; every NVRHI bump reruns it |
| Device loss surfaces one wait after NVRHI swallows it at submit; prewarm cost unmeasured (lavapipe JITs per test process) | At most one frame late, fatal anyway; `PrewarmAll()` logs its time (Phase 7 gate) and tests register only the pipelines they draw with |
| ImGui `WantUpdates` staging path not yet probed (RHI §8.2); no lavapipe on Windows and macOS CI | Dedicated GPU test (WP 5.5); GPU labels run on Linux, WP 12.3 evaluates lavapipe for Windows (Arch §18) |

## 15. Tests

Suites `RHI`, `Shaders`, `ImGui`; cases `"<Type>: <behaviour>"` (Arch §16.1). Windowed cases and the GPU shader cases,
`ShaderBindings` included, belong to WP 5.2, which merges after 5.1 and 5.3 (Roadmap Phase 5); 5.3 keeps the
compiler-side reflection unit tests in `T/Unit/Shaders/`. GPU cases run on lavapipe and fail on any validation message
(§5.1).

| Test cases | Label | Proves (Roadmap Phase 5 acceptance) |
|---|---|---|
| `AdapterSelection: parses keywords, indices and names` · `auto prefers discrete, integrated, virtual, cpu` · `unsuitable adapters are skipped with reasons (missing RGBA16_UNORM filtering, a portability subset outside macOS)` · `--gpu wins over ONYX_GPU` (in `T/Unit/RHI/`, WP 5.2) | unit | §3.2 |
| `SwapchainPolicy: format preference` · `image count clamp` · `0xFFFFFFFF extent uses the framebuffer` · `0x0 skips` · `present-mode and composite-alpha fallbacks` | unit | §4.2 |
| `BindingLayout: a slot shared by two resource types is rejected` · `push constants only pass-local, b15, <= 128 B` · `pipelines use distinct sets and one push-constant item` · `ValidationSink: counts and logs reports from 8 threads` | unit | §7.1, §5.1 |
| `ShaderCompiler: compiles each stage with defines` · `diagnostics use virtual paths` · `relative, system and parent includes fail` · `warnings fail` · `debug info has no absolute path` (two checkouts → identical SPIR-V) · `output is deterministic` · `depfile escaping` · `reflection reports sets, bindings, kinds, push-constant size` · `OnyxShaderCompiler: exits 0, 1, 2` | unit | virtual-path diagnostics |
| `ShaderBindings: every compiled module matches its registered pipeline layouts` (all roots from `ShaderModules.inc`, recompiled with reflection, against every pipeline registered through `OX_REGISTER_PIPELINES`). **Subset rule:** `buildReflection()` reports only statically used resources, while a pipeline binds whole shared set layouts, so every reflected binding must exist in that pipeline's layout for its set with the same kind and array size, its stage must lie inside the layout entry's visibility, and the push-constant size must match; layout bindings a module does not use are allowed. Every reflected input, output, uniform block, sampler and texture carries its `a_ v_ u_ o_` prefix; an unregistered module fails (the probe modules under `Onyx/Shaders/Test/BindingProbes/` excepted: the next case checks them). Device-free, in `OnyxGPUTests` because that executable links `OnyxEditorLib` (Arch §13.3); `T/GPU/Shaders/`, WP 5.2 · `BindingProbes: each shared set include's probe equals its layout table` (WP 6.0, `T/GPU/Shaders/BindingProbes*` and `Onyx/Shaders/Test/BindingProbes/`: one test shader per shared include, `Scene.glslh`, `Material.glslh` and `Lighting.glslh`, statically uses every binding, and its reflection must equal `BindingConventions`/`BindingLayoutBuilder` for that set exactly, so a wrong kind or slot that no production shader uses still fails) | gpu | binding reflection |
| `DepfileRebuild` (CTest script, scratch project): touching one `.glslh` makes `ninja -n` list only its dependant; a sidecar edit rebuilds only its variants; adding a variant to a sidecar yields its `.spv` and a regenerated `ShaderModules.inc` without a manual reconfigure; removing a shader removes its `.spv` from `Resources/` · `ShaderVariantsSidecar`: unknown key, 9 variants, bad name, bad define each fail configure with the pointer | unit | depfile rebuild |
| `GraphicsDevice: headless device is created and destroyed twice` · `windowed device on GLFW Null` · `cpu selects driverID 13 and logs every adapter with driverInfo` · `none returns Unsupported and loads no Vulkan library` | gpu | device; `--gpu` |
| `GraphicsDevice: capabilities and coherency match the physical device` · `live allocation count follows creation and garbage collection` · `simulated device loss calls OnDeviceLost once and disables the device` · `GPUTimerPool: four outputs time scopes in the same frames with zero NVRHI messages, while an exhausted slice counts untimed scopes` | gpu | §3.1, R7, §5.2, §6 |
| `Readback: cleared RGBA8 and RGBA16F textures 61 px wide read back exactly` · `buffer readback returns the written bytes` · `ring results arrive within MaxFramesInFlight frames without blocking` · `Upload: WriteTextureRegion changes only the sub-rectangle` · `GPUTimerPool: scopes report non-negative times` | gpu | clear and buffer readback; timers |
| `Swapchain: 150 frames with 2 live resizes on GLFW Null` · `VSync off recreates with MAILBOX or IMMEDIATE when offered` · `PipelineCache: PrewarmAll creates every registered test pipeline and skips and counts targets with a sample count the device lacks` (fake caps without 8x) · `ShaderLibrary: modules load once, while corrupt, truncated and wrong-stage modules return ParseError` | gpu | swapchain resizes; §7.2 |
| `ValidationProbe: invalid pNext` · `missing barrier` (automatic barriers off) · `write-after-write hazard`: each fails the fixture (child `OnyxGPUTests --onyx-helper <probe>` exits 1 with the VUID or hazard; Testing.md §3) · `VK_LOADER_LAYERS_DISABLE=*validation* fails` · `no lavapipe returns 77` · `clean probe passes under the CTest environment, the loader's driver-filter and layer-filter notices logged at Info` (on the dev box, where RADV and the Mesa implicit layers are installed, so the notices occur) · `another loader warning still fails` (a seeded GENERAL "Loader Message" warning outside the table) · `ONYX_VALIDATION_ABORT=1 aborts` | gpu | negative meta-tests |
| `Triangle` golden (256², `OnyxTest/Triangle`, asymmetric CCW triangle: Y-up and winding) · `ImGui` golden (demo window, 640×360, Roboto-Medium, fixed 1/60 s, frame 3) | golden | triangle and ImGui goldens |
| `ImGuiRenderer: textures are created, sub-rect updated and destroyed` (readback equals CPU pixels; status, ID and cache checked) · `clip rects clamp` · `sampler callbacks switch filtering` · `sRGB samples through a UNORM view` · `buffers grow` · `idle sets are evicted` · `offscreen re-record reuses uploads` | gpu | ImGui texture updates; backend rules |
| `Shell: OnyxPlayer --project <copy of Tests/Data/Projects/Empty> --headless --frames 10 --report writes a valid PlayerReport` (the `--project` argument keeps the command valid after WP 6.5's data discovery) · `OnyxEditor --headless --rpc-stdio --gpu cpu reports GPU.State Lazy and creates no device until a rendering request` · `--gpu none reports Disabled and creates no device` (the llvmpipe adapter after `viewport.screenshot` is a Phase 6 scenario check) | feature | shells |

Manual (Roadmap Phase 5 verification): `OnyxPlayer --validation` opens and resizes a window on X11/RADV without
messages; `ONYX_GPU=discrete build/linux-clang-debug/bin/OnyxGPUTests` passes on the RX 9070 XT outside CTest (cases
that need their own device release the fixture's shared one first, so one process can run every case).
