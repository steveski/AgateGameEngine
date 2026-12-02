# Research: RHI — Vulkan device layer, NVRHI, GLFW, Dear ImGui backend, MoltenVK

Phase 1 research, 2026-12-01. Pins: NVRHI `648f745`, Vulkan-Headers `vulkan-sdk-1.4.363.0`, GLFW 3.5.1, Dear ImGui v1.93.1-docking, ImGuizmo `5b473bc`, glslang 16.6.0, MoltenVK v1.4.2.

- **Evidence.** Paths like `nvrhi/src/vulkan/vulkan-queue.cpp:136` are relative to `.cache/research/`.
- **[verified]** = executed on this machine by a probe in `.cache/research/probes/` (Appendix A): GCC 16.2, Clang 23.1, lavapipe (Mesa 26.2.4), RADV (RX 9070 XT and iGPU), Khronos validation layer **with synchronization validation**. Every positive probe ended with **0 validation errors and 0 warnings**.

## 0. Decisions

| # | Decision | Rationale |
|---|---|---|
| D1 | NVRHI as **static** `nvrhi` + `nvrhi_vk`, Vulkan only, compiled as C++20; NVRHI validation wrapper on in Debug/Release and all tests, off in Dist. | Static path compiles and runs with 1.4.363; the shared path does not compile (§1.4). |
| D2 | Vulkan **1.3** floor; required features `timelineSemaphore`, `synchronization2`, `dynamicRendering`. | NVRHI uses all three without checking (§1.2). |
| D3 | Onyx loads the Vulkan loader itself, in one place; its `vkGetInstanceProcAddr` feeds the vulkan.hpp dispatcher and `glfwInitVulkanLoader`; `VK_NO_PROTOTYPES` in Onyx TUs; nothing links libvulkan. | Offline reproducible builds, one loader per process. [verified] |
| D4 | One graphics queue (graphics + compute + present); no NVRHI compute/copy queues in v1. | lavapipe and MoltenVK expose a single family; trivial sync. |
| D5 | The app owns instance, device, surface, swapchain and semaphores; NVRHI only wraps swapchain images. | NVRHI has no WSI (`nvrhi/doc/Tutorial.md`, "Creating the Swap Chain Textures"). |
| D6 | Present semaphore per swapchain image, acquire semaphore per frame slot, `MaxFramesInFlight = 2` paced by NVRHI event queries. | Khronos reuse rules (`web/swapchain_semaphore_reuse.adoc`). [verified] |
| D7 | Do **not** enable `VK_EXT_depth_clip_enable` or `swapchain_maintenance1` in v1. | The first silently disables depth clipping (§1.2); the second makes validation demand present fences (§3.3). |
| D8 | Clip space is Y-up (NVRHI flips the viewport): no projection Y-flip, GLM with `GLM_FORCE_DEPTH_ZERO_TO_ONE`, `frontCounterClockwise = true` for glTF (CCW). | [verified] (§4.3) |
| D9 | `registerSpaceIsDescriptorSet = true` everywhere with zero `VulkanBindingOffsets`; sets 0 View, 1 Pass, 2 Material, 3 reserved; one ≤128-byte push-constant range per pipeline. | §4. [verified] |
| D10 | Tests run on lavapipe with validation (sync on); any validation message or NVRHI warning/error fails the test. | Failure path proven by negative probes. [verified] |
| D11 | GLFW on Linux: X11 always; Wayland auto-detected (AUTO/ON/OFF), **ON** in release CI. | Default GLFW configure fails without Wayland dev packages. [verified] |
| D12 | Swapchain `B8G8R8A8_UNORM` or `R8G8B8A8_UNORM` + `SRGB_NONLINEAR`; tonemap writes sRGB-encoded values; FIFO by default. | ImGui expects a UNORM target; both formats occur in practice. [verified] |
| D13 | Custom ImGui renderer on NVRHI (`RendererHasVtxOffset` + `RendererHasTextures`) with `imgui_impl_glfw`; docking on, multi-viewport off. | §8 |
| D14 | ImGuizmo `5b473bc` used unpatched. | Compiles and runs against 1.93.1. [verified] |
| D15 | macOS: `.app` bundles the loader, MoltenVK and its ICD JSON. Windows: load `vulkan-1.dll` from System32 only. | §7 |

## 1. NVRHI Vulkan backend contract

### 1.1 What the app creates; `nvrhi::vulkan::DeviceDesc` (`nvrhi/include/nvrhi/vulkan.h:50-86`)

The app creates `VkInstance` (apiVersion `VK_API_VERSION_1_3`), picks the `VkPhysicalDevice`, and creates `VkDevice` and `VkQueue`. NVRHI creates a timeline semaphore per queue, pooled command buffers (each with its own `VkCommandPool`), a pipeline cache, and an empty descriptor-set layout used to fill set holes. It never destroys the app's Vulkan handles.

| Field | Onyx value | Notes |
|---|---|---|
| `errorCB` | **required**, non-null | Dereferenced without a null check (`vulkan-device.cpp:912-925`). |
| `instance`, `physicalDevice`, `device` | app handles | Plain `VkXxx`; vulkan.hpp handles convert implicitly. |
| `graphicsQueue`, `graphicsQueueIndex` | the one queue and its family | Required. `computeQueue`/`transferQueue` stay null/-1, so `Feature::ComputeQueue`/`CopyQueue` report false. |
| `instanceExtensions`, `deviceExtensions` | exactly the names enabled at creation | Parsed **by name only** to set flags; NVRHI enables nothing itself (`vulkan-device.cpp:76-123`). |
| `bufferDeviceAddressSupported` | `false` (v1) | Must mirror the enabled `Vulkan12Features::bufferDeviceAddress`. |
| `descriptorBindingUniformBufferUpdateAfterBind` | `false` | Only for constant buffers inside bindless tables. |
| `maxTimerQueries` / `vulkanLibraryName` | 256 / unused | Pool size at device creation / read only by the shared build (`vulkan-device.cpp:29-47`). |

### 1.2 Features and extensions NVRHI actually uses

| Requirement | Core | Evidence | Onyx |
|---|---|---|---|
| `timelineSemaphore` | 1.2 | Queue tracking semaphore and CPU waits (`vulkan-queue.cpp:42-47`, `:442-460`) | Required |
| `synchronization2` | 1.3 | `pipelineBarrier2` (`vulkan-state-tracking.cpp:260,289`) | Required |
| `dynamicRendering` | 1.3 | `beginRendering` and `PipelineRenderingCreateInfo` (`vulkan-graphics.cpp:412,521`) | Required |
| Negative viewport height | 1.1 core | `VKViewportWithDXCoords` (`vulkan-graphics.cpp:535-538`) | Nothing to enable |
| Descriptor indexing (`partiallyBound`, `*UpdateAfterBind`, `updateUnusedWhilePending`, `runtimeDescriptorArray`, non-uniform indexing) | 1.2 | Bindless layouts/tables only (`vulkan-resource-bindings.cpp:176-205`) | Optional (future set 3) |
| `samplerAnisotropy`, `fillModeNonSolid`, `independentBlend`, `depthBiasClamp`, `imageCubeArray`, `textureCompressionBC`, `samplerFilterMinmax` | 1.0/1.2 | Passed through from `SamplerDesc`/`RenderState` unchecked (`vulkan-texture.cpp:855-880`, `vulkan-graphics.cpp:316-331`) | Enable if supported; Onyx device caps gate every use |

- **Other API usage.** Only Vulkan 1.0 image layouts are used (no `separateDepthStencilLayouts`). Submission is `vkQueueSubmit` + `VkTimelineSemaphoreSubmitInfo`, not `submit2`.
- **Recognised extensions** take effect only when listed in `DeviceDesc`: `VK_EXT_debug_utils` (names and labels, falls back to `debug_marker`), ray tracing, mesh shading, VRS, conservative raster, opacity micromaps, mutable descriptors, cooperative vectors, and `VK_EXT_depth_clip_enable`.
- **Pitfall:** `RasterState::depthClipEnable` defaults to `false` (`nvrhi/include/nvrhi/nvrhi.h:1149`), so listing `VK_EXT_depth_clip_enable` disables depth clipping in *every* pipeline (`vulkan-graphics.cpp:333-337`). MoltenVK lacks the extension, so behaviour would also diverge across platforms.
- **Onyx lists.** Instance: GLFW's required list + `VK_EXT_debug_utils` (if available) + `VK_KHR_portability_enumeration` (if available). Device: `VK_KHR_swapchain` (windowed only) + `VK_KHR_portability_subset` (whenever advertised, §7).

### 1.3 vulkan.hpp dynamic dispatcher and the runtime loader

- **No link-time dependency.** NVRHI TUs `#define VULKAN_HPP_DISPATCH_LOADER_DYNAMIC 1` before `<vulkan/vulkan.hpp>` (`vulkan-backend.h:33-34`). Every call goes through `VULKAN_HPP_DEFAULT_DISPATCHER`, which in 1.4.363 is `vk::detail::defaultDispatchLoaderDynamic` (`vulkan-headers/include/vulkan/vulkan_hpp_macros.hpp:316-325`). No C prototypes are called, so nothing links libvulkan. [verified: probes link without `-lvulkan`]
- **Static builds leave the dispatcher to the app.** NVRHI neither defines its storage nor initialises it; that code is compiled only under `NVRHI_SHARED_LIBRARY_BUILD` (`vulkan-device.cpp:29-47`). Init order [verified]:
  1. Put `VULKAN_HPP_DEFAULT_DISPATCH_LOADER_DYNAMIC_STORAGE` in exactly one always-linked engine `.cpp` (the loader TU).
  2. Load the loader: Linux `dlopen("libvulkan.so.1")`; Windows `LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)`; macOS `<bundle>/Contents/Frameworks/libvulkan.1.dylib` by absolute path, then `libvulkan.1.dylib`. Resolve `vkGetInstanceProcAddr`.
  3. `VULKAN_HPP_DEFAULT_DISPATCHER.init(getInstanceProcAddr)`, then `glfwInitVulkanLoader(getInstanceProcAddr)` **before** `glfwInit()`.
  4. Create the instance → `init(vk::Instance)`; create the device → `init(vk::Device)`; then `nvrhi::vulkan::createDevice`. Tear down in reverse and unload the loader last.
- **Pitfall:** don't use `vk::detail::DynamicLoader{}` on Linux. It tries the unversioned dev symlink `libvulkan.so` first (`vulkan.hpp:23347`), and the loader docs require the versioned SONAME (`web/LoaderApplicationInterface.md:209-216`).
- **ODR rule.** Every TU that includes vulkan.hpp uses the same configuration: only `VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1` globally. Never `VULKAN_HPP_NO_EXCEPTIONS` or `_NO_CONSTRUCTORS`, which change inline signatures and bodies that NVRHI also instantiates. `VK_NO_PROTOTYPES` in Onyx TUs is safe [verified].
- **One device per process.** The default dispatcher is process-global and its device-level pointers come from the last `init(Device)`. Assert this; tests create devices sequentially.
- **Exceptions.** vulkan.hpp throws by default. Use the pointer overloads `acquireNextImageKHR(..., &index)` and `presentKHR(&info)`, which return `vk::Result`; the enhanced overloads throw `vk::OutOfDateKHRError`. Catch `vk::SystemError` at the device-creation boundary and turn it into an Onyx error.
- **Compile cost.** `include/vulkan` is 22 MB: keep vulkan.hpp out of the PCH and out of public headers.

### 1.4 Vulkan-Headers compatibility

- NVRHI requires `VK_HEADER_VERSION >= 318` (`vulkan-backend.h:40-42`). Its FetchContent default is `v1.4.352` (`nvrhi/CMakeLists.txt:52`). No git submodules at this commit.
- **1.4.363 static [verified]:** builds and runs with GCC 16 (C++17 and C++20) and with Clang 23 (C++20, 0 warnings), clean on lavapipe, the RADV dGPU and the RADV iGPU.
- **1.4.363 with `NVRHI_BUILD_SHARED=ON` fails to compile [verified].** `vulkan-device.cpp:46` calls a 3-argument `DispatchLoaderDynamic::init(VkInstance, PFN, VkDevice)` overload that 1.4.363 removed (`probes/nvrhi-shared/build.log`). The fix, if ever needed, is to pass `vkGetDeviceProcAddr` as a 4th argument.
- vulkan.hpp `static_assert`s `VK_HEADER_VERSION == 363` (`vulkan.hpp:42`): the whole build uses one header copy.

## 2. NVRHI CMake and vendoring

| Option (`nvrhi/CMakeLists.txt:31-60`) | Default | Onyx | Why |
|---|---|---|---|
| `NVRHI_WITH_VULKAN` / `NVRHI_WITH_VALIDATION` | ON / ON | ON / ON | The validation wrapper compiles into `nvrhi`. |
| `NVRHI_WITH_DX12` | ON on WIN32 | **OFF** | Otherwise it FetchContents DirectX-Headers. |
| `NVRHI_WITH_DX11` | unset | OFF | `ON` is a `FATAL_ERROR`: the backend was removed. |
| `NVRHI_WITH_NVAPI` / `_RTXMU` / `_AFTERMATH` | OFF | OFF | |
| `NVRHI_BUILD_SHARED` / `NVRHI_BUILD_TESTS` | OFF | OFF | Shared is broken with 1.4.363. |
| `NVRHI_INSTALL` / `NVRHI_FETCH_VULKAN_HEADERS` | ON / ON | **OFF / OFF** | Offline builds; Onyx defines `Vulkan::Headers` first (checked at `:87-126`). |

- **Link order.** Link `nvrhi_vk` then `nvrhi`: `nvrhi_vk` doesn't link `nvrhi`, and GNU ld needs this order for static libraries. `nvrhi_vk` links the Vulkan headers **PRIVATE** (`:406`), so consumers add `Vulkan::Headers` themselves.
- **WIN32 leak.** `VK_USE_PLATFORM_WIN32_KHR` is **PUBLIC** on `nvrhi_vk` (`:397`), so every consumer TU that includes `vulkan.h` pulls in `<windows.h>` (`vulkan-headers/include/vulkan/vulkan.h:44-47`). Define `NOMINMAX` and `WIN32_LEAN_AND_MEAN` globally on Windows.
- **Compiler settings.** NVRHI forces `CMAKE_CXX_STANDARD 17` in its directory; override it with `set_target_properties(... CXX_STANDARD 20)` [verified]. On MSVC it rewrites flags to `/W4 /MP` (`:76-82`). Under GCC `-Wall -Wextra` it emits 19 warnings [verified], so vendor targets keep upstream flags: no `-Werror`, `SYSTEM` includes.
- **Vendor `Vendor/NVRHI`.**
  - Keep: `CMakeLists.txt`, `LICENSE.txt`, `ThirdPartyLicenses.txt`, `include/nvrhi/**`, `src/common/**`, `src/validation/**`, `src/vulkan/**`, and `tools/nvrhi.natvis` (a source on MSVC, `:234`).
  - Strip: `doc/`, `tests/`, `.github/`, `cmake/` (NVAPI and Aftermath only), `src/d3d12/`, `include/nvrhi/d3d12.h`, `src/common/dxgi-format.*`, `src/nvrhiConfig.cmake.in`, `CLA.txt`. Nothing else references DXGI.
- **Vendor `Vendor/VulkanHeaders`.** Keep `include/vulkan/**` and `include/vk_video/**` (`vulkan_core.h` includes `vk_video/`), plus `LICENSE.md` and `LICENSES/` (Apache-2.0 / MIT). Define our own INTERFACE target instead of using upstream's CMakeLists, which auto-enables C++23 module targets under import-std toolchains.

```cmake
add_library(Vulkan-Headers INTERFACE)                       # must exist before add_subdirectory(NVRHI)
add_library(Vulkan::Headers ALIAS Vulkan-Headers)
target_include_directories(Vulkan-Headers SYSTEM INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/VulkanHeaders/include")
foreach(option NVRHI_WITH_DX12 NVRHI_WITH_DX11 NVRHI_WITH_NVAPI NVRHI_WITH_RTXMU NVRHI_WITH_AFTERMATH
		NVRHI_BUILD_SHARED NVRHI_BUILD_TESTS NVRHI_INSTALL NVRHI_FETCH_VULKAN_HEADERS)
	set(${option} OFF CACHE BOOL "" FORCE)
endforeach()
set(NVRHI_WITH_VULKAN ON CACHE BOOL "" FORCE)
set(NVRHI_WITH_VALIDATION ON CACHE BOOL "" FORCE)
add_subdirectory(NVRHI EXCLUDE_FROM_ALL)
set_target_properties(nvrhi nvrhi_vk PROPERTIES CXX_STANDARD 20 FOLDER "Vendor")
# consumers: target_link_libraries(X PRIVATE nvrhi_vk nvrhi Vulkan::Headers)
#            target_compile_definitions(X PRIVATE VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1 VK_NO_PROTOTYPES)
```

## 3. Frame loop, swapchain, lifetime, headless

### 3.1 Wrapping swapchain images

Wrap each image with `createHandleForNativeTexture(nvrhi::ObjectTypes::VK_Image, nvrhi::Object(VkImage(image)), desc)`, where `desc = { width, height, format, isRenderTarget = true, initialState = Present, keepInitialState = true }` (as Donut does, `donut/DeviceManager_VK.cpp:1018-1029`).

- **First use is valid.** A fresh `keepInitialState` texture is tracked as `Common` → `UNDEFINED` until its first submission (`nvrhi/src/common/state-tracking.cpp:424`, `vulkan-constants.cpp:214-217`).
- **Every command list ends in `PRESENT_SRC`** (`vulkan-constants.cpp:278-281`). [verified, validation clean]

### 3.2 Swapchain parameters [verified on X11 and the GLFW Null platform with lavapipe]

| Parameter | Choice |
|---|---|
| Format | First of `B8G8R8A8_UNORM` / `R8G8B8A8_UNORM` with `SRGB_NONLINEAR` (the headless surface offered only RGBA) → `nvrhi::Format::BGRA8_UNORM` / `RGBA8_UNORM`. |
| Images | `caps.minImageCount + 1`, clamped by `maxImageCount` when non-zero (got 4 on X11, 5 on the headless surface). |
| Extent | `currentExtent`, unless it is `0xFFFFFFFF` (Wayland): then clamp `glfwGetFramebufferSize`. **0×0 ⇒ don't create.** |
| Usage | `COLOR_ATTACHMENT \| TRANSFER_DST` (`clearTextureFloat` uses `vkCmdClearColorImage`). |
| Alpha / transform | `OPAQUE` if supported, else the first supported bit (some Wayland compositors lack it); `currentTransform`; clipped. |
| Recreate | `waitForIdle`, then pass `oldSwapchain`, destroy the old swapchain after the new one exists, and recreate the present semaphores. |

### 3.3 Per-frame protocol (verified: 150 frames, 2 live resizes, sync validation on)

1. `glfwPollEvents()`. If the framebuffer is 0×0 (minimised), `glfwWaitEvents()` (editor) and skip rendering.
2. If `needsRecreate`: `waitForIdle`, drop the image wrappers, framebuffers and present semaphores, and recreate.
3. `slot = frame % MaxFramesInFlight`; `waitEventQuery(query[slot])` + `resetEventQuery`. The slot's acquire semaphore and per-slot CPU data are now reusable *before* acquiring.
4. Record and execute scene command lists **without** semaphores, so that acquire happens as late as possible.
5. `acquireNextImageKHR(acquire[slot])` with the pointer overload. `OUT_OF_DATE`: set `needsRecreate` and skip (the semaphore is untouched). `SUBOPTIMAL`: render and present, recreate afterwards.
6. On the `nvrhi::vulkan::IDevice`: `queueWaitForSemaphore(Graphics, acquire[slot], 0)`; record composite + ImGui into the image's framebuffer; `queueSignalSemaphore(Graphics, present[image], 0)`; `executeCommandList`. Both semaphores attach to *this* submit; NVRHI waits at `TOP_OF_PIPE` (`vulkan-queue.cpp:136`), and binary semaphores take value 0.
7. `setEventQuery(query[slot])`, then `vkQueuePresentKHR(wait = present[image])`. `OUT_OF_DATE` or `SUBOPTIMAL` sets `needsRecreate`.
8. If the framebuffer size differs from the extent, set `needsRecreate`: **X11 reported neither `OUT_OF_DATE` nor `SUBOPTIMAL` on resize** [verified]. Then `runGarbageCollection()`, once per frame.

- **Pitfall: semaphore lists are queue-global.** They are consumed by the *next* `executeCommandLists` on that queue from any thread (`vulkan-queue.cpp:122-128`). Only the render thread submits to the graphics queue, and `GraphicsDevice` does "wait, signal, execute" under one submit mutex.
- **Don't copy Donut here.** Donut uses an extra empty submit for the signal (`DeviceManager_VK.cpp:1361`), calls `presentQueue.waitIdle()` every frame on non-Windows (`:1381`), and on a `SUBOPTIMAL` acquire recreates and re-acquires with the already-signalled semaphore (`:1326-1337`).
- **Teardown without present fences.** Without `swapchain_maintenance1`, validation accepts `vkDeviceWaitIdle` before destroying swapchain resources. With it enabled, validation demands present fences (`web/swapchain_semaphore_reuse.adoc`, last section). This is why D7 keeps it off.

```cpp
namespace Onyx {

	struct GraphicsDeviceSpecification
	{
		bool EnableValidation = false;     // Khronos layer + NVRHI wrapper; required in tests (missing layer = error)
		bool EnableSyncValidation = false; // VK_EXT_layer_settings "validate_sync"
		bool Headless = false;             // no VK_KHR_surface / VK_KHR_swapchain
		std::string Adapter;               // "", "cpu", "discrete", "integrated" or a name substring; ONYX_GPU overrides
	};

	// Owns the runtime-loaded loader, VkInstance, VkDevice and the NVRHI device. At most one per process
	// (vulkan.hpp's default dispatcher is global). Create/destroy on the main thread.
	class GraphicsDevice
	{
	public:
		// Returns nullptr (and logs why) if no adapter meets the Vulkan 1.3 requirements of §1.2.
		static Scope<GraphicsDevice> Create(const GraphicsDeviceSpecification& specification);
		~GraphicsDevice(); // waits for idle, then releases in the §3.4 order

		// NVRHI device; the validation wrapper when validation is enabled.
		nvrhi::IDevice* GetRHI() const;
		// Executes on the graphics queue with the optional binary semaphores attached to this submission only
		// (holds the submit mutex across queueWait/queueSignal/execute). Render thread only.
		uint64_t Submit(std::span<nvrhi::ICommandList* const> commandLists, VkSemaphore wait = VK_NULL_HANDLE,
			VkSemaphore signal = VK_NULL_HANDLE);
		// Vulkan + NVRHI messages of Warning severity and above since the last call. Thread-safe.
		std::vector<std::string> TakeValidationMessages();
	};

	enum class SwapchainStatus { Ready, Skipped };

	// App-owned VkSwapchainKHR presented through NVRHI. Render thread only; one per window.
	class Swapchain
	{
	public:
		// Acquires the next image. Returns Skipped while minimised or after OUT_OF_DATE; the frame must not use it.
		SwapchainStatus AcquireNextImage();
		// Framebuffer of the acquired image; valid until Present().
		nvrhi::IFramebuffer* GetCurrentFramebuffer() const;
		// Executes commandList with the acquire-wait and render-finished signal attached, then presents.
		void Present(nvrhi::ICommandList* commandList);
		// Deferred: applied at the next AcquireNextImage() after GraphicsDevice::WaitIdle().
		void RequestResize(uint32_t width, uint32_t height);
	};

}
```

### 3.4 Lifetime, present modes, headless

- **Deferred destruction.** NVRHI destroys anything referenced by in-flight command lists only after `runGarbageCollection()` sees completion (`nvrhi/doc/ProgrammingGuide.md:10`), so handles may be dropped at any time. Binding sets hold **strong** references: every cache of them needs eviction.
- **Command lists.** One `ICommandList` may be re-opened right after execute (it rotates its `VkCommandBuffer`s). Its upload and scratch managers **never shrink**, so bulk asset uploads use a dedicated, short-lived command list.
- **One allocation per resource.** Every texture or buffer is its own `VkDeviceMemory` (`vulkan-allocator.cpp:96-140`). The spec minimum `maxMemoryAllocationCount` is 4096; lavapipe and RADV report 2^32-1 [verified]. Pack geometry per asset and warn above ~2000 live resources.
- **Shutdown order:** `waitForIdle` → drop all NVRHI handles → `runGarbageCollection` → drop the NVRHI device (wrapper, then Vulkan) → semaphores, swapchain, `VkDevice`, surface, messenger, instance → `glfwTerminate` → unload the loader. [verified]
- **Present modes.** FIFO is always available and is the editor default. With VSync off, the player uses MAILBOX if supported, else IMMEDIATE. A mode change means swapchain recreation in v1.
- **Headless.** No surface, no `VK_KHR_surface`/`VK_KHR_swapchain`, and GLFW not initialised; offscreen targets with staging readback (§5). [verified]
- **Window tests without a display server.** `glfwInitHint(GLFW_PLATFORM, GLFW_PLATFORM_NULL)` makes GLFW request `VK_KHR_surface` + `VK_EXT_headless_surface` (`glfw/src/null_window.c:704-731`). The full acquire/present/resize loop ran clean on lavapipe with sync validation. [verified: `run-null.log`]

## 4. Binding model and GLSL convention

### 4.1 How NVRHI maps bindings to Vulkan (`vulkan-constants.cpp:836-876`, `vulkan-resource-bindings.cpp`)

| NVRHI item | Vulkan | GLSL |
|---|---|---|
| `Texture_SRV` | `SAMPLED_IMAGE` (NVRHI has **no** combined image-samplers) | `uniform texture2D t;` sampled as `texture(sampler2D(t, s), uv)` |
| `Sampler` | `SAMPLER` | `uniform sampler s;` |
| `ConstantBuffer` / `VolatileConstantBuffer` | `UNIFORM_BUFFER` / `UNIFORM_BUFFER_DYNAMIC` (offset = version × aligned size) | `uniform Name { ... };` (std140) for both |
| `StructuredBuffer`/`RawBuffer` `_SRV`/`_UAV` | `STORAGE_BUFFER` | `readonly buffer` / `buffer` (std430) |
| `TypedBuffer_*`, `Texture_UAV` | Texel buffers, `STORAGE_IMAGE` (`GENERAL` layout) | `textureBuffer`, `imageBuffer`, `image2D` + format qualifier |
| `PushConstants(slot, size)` | One range at offset 0; stages = the layout's visibility | `layout(push_constant, std430) uniform` |

- **Binding numbers.** Binding = `offset(type) + slot`. The default offsets (SRV 0, Sampler 128, CB 256, UAV 384; `nvrhi.h:2072-2083`) exist for DXC-compiled HLSL; with zero offsets the binding equals the slot.
- **Set index.** Legacy mode uses the layout's position in `bindingLayouts`. With `registerSpaceIsDescriptorSet` the set is `registerSpace`, holes get an empty layout, and bindless layouts are appended after the highest regular set (`vulkan-resource-bindings.cpp:1022-1100`).
- **Bindless.** Each `registerSpaces` item becomes binding 0, 1, … with count = `maxCapacity` and `PARTIALLY_BOUND | UPDATE_AFTER_BIND` (`:112-205`); write entries with `writeDescriptorTable(item.slot = index)`. Tables have **no lifetime or state tracking**, so referenced textures must be in a permanent `ShaderResource` state (`setPermanentTextureState`). [verified]
- **VCB.** Write with `writeBuffer` **before** `setGraphicsState`. Use `maxVersions >= writesPerFrame × (MaxFramesInFlight + 1)`. The version stride is padded to `max(minUniformBufferOffsetAlignment, nonCoherentAtomSize)` (`vulkan-buffer.cpp:86-100`). **Exhaustion goes to `errorCB` and the write is dropped** (`:345-357`).
- **Push constants.** One item per pipeline across all layouts, ≤128 B (`c_MaxPushConstantSize`), set with `setPushConstants` **after** `setGraphicsState`. The slot is a D3D `b#` register and must not equal any (Volatile)ConstantBuffer slot in the same layout; otherwise NVRHI validation rejects the layout ("duplicate bindings: b0") [verified]. The item consumes no Vulkan binding.
- **Binding-set cost.** Each `BindingSet` owns a `VkDescriptorPool` with `maxSets = 1` (`:316-346`). Create sets at load or resize time, never per draw.
- **NVRHI validation rules** (`validation-device.cpp:1040-1125`, `:1240-1425`). `registerSpaceIsDescriptorSet` must be equal across a pipeline's layouts; `registerSpace < 8` and unique; at most 6 VCBs per layout; no VCB, sampler or push constants in bindless layouts; a set must match its layout exactly. Duplicates are checked **per HLSL namespace only**: a `t0`/`s0` pair passes NVRHI but collides in Vulkan, so Onyx asserts unique slots per set.

### 4.2 Onyx convention (D9)

| Set | Name | Contents | Lifetime |
|---|---|---|---|
| 0 | View | VCB `ViewConstants`; global textures (shadow map, IBL irradiance/prefiltered/BRDF LUT, SSAO); shared samplers; the pipeline's single push-constant item (slot `b15`, 128 B) | Written per view per frame; set recreated on resize or IBL change |
| 1 | Pass | Pass inputs (HDR, G-buffer and post-process sources) | Per pass; recreated on resize |
| 2 | Material | `ConstantBuffer` `MaterialConstants` (static, `writeBuffer` on edit), material textures, sampler | Per material instance |
| 3 | reserved | Future bindless `DescriptorTable` (works on lavapipe and RADV today [verified]) | n/a |

**Rationale:**

- Four sets is the spec minimum `maxBoundDescriptorSets` (lavapipe reports 8, NVRHI caps at 8).
- Descriptors are built ahead of time, and NVRHI lifetime and state tracking keep working (tables bypass both).
- One layout serves lavapipe, RADV and MoltenVK argument buffers.
- Push constants carry per-draw data: model matrix, entity ID and flags.

```cpp
namespace Onyx {

	// Descriptor-set indices shared by C++ binding layouts (registerSpace) and GLSL `layout(set = N)`.
	enum class ShaderSet : uint32_t { View = 0, Pass = 1, Material = 2, Reserved = 3 };
	constexpr uint32_t MaxPushConstantSize = 128; // NVRHI c_MaxPushConstantSize; spec-guaranteed minimum
	constexpr uint32_t PushConstantSlot = 15;     // NVRHI b# register; never used by a constant buffer in set 0

}
```

```glsl
layout(set = 0, binding = 0, std140) uniform ViewConstants { mat4 ViewProjection; vec3 CameraPosition; float Time; } u_View;
layout(set = 2, binding = 1) uniform texture2D u_AlbedoMap;
layout(set = 2, binding = 2) uniform sampler u_MaterialSampler;
layout(push_constant, std430) uniform DrawConstants { mat4 Model; uint EntityID; } u_Draw;
// vec4 albedo = texture(sampler2D(u_AlbedoMap, u_MaterialSampler), v_TexCoord);
```

### 4.3 Orientation, vertex input, scissor [verified]

- **Orientation.** NVRHI always sets `vk::Viewport(minX, maxY, w, -h)`, so NDC +Y is the **top** row. A CCW triangle is visible with `frontCounterClockwise = true` and culled with `false`.
- **Layout offsets.** glslang push-constant offsets follow std430 (a `vec3` after two scalars lands at offset 80), and C++ mirror structs must match.
- **Vertex input.** `location` = the attribute's index in the `createInputLayout` array; arrays take consecutive locations and names are ignored (`vulkan-shader.cpp:173-195`). Vertex strides must be multiples of 4 (MoltenVK).
- **Scissor.** It comes only from `ViewportState::scissorRects` (`vulkan-graphics.cpp:594-603`), and `RasterState::scissorEnable` is ignored on Vulkan. Always use `addViewportAndScissorRect`.

## 5. Readback, queries, validation, lavapipe

- **Texture readback.** `createStagingTexture(desc, CpuAccessMode::Read)` → `copyTexture(staging, slice, tex, slice)` → execute → `mapStagingTexture(staging, slice, Read, &rowPitch)` → `unmapStagingTexture`. The map **blocks** until the last command list that used it completes (`vulkan-buffer.cpp:584-589`). Row pitch is tightly packed `widthInBlocks × bytesPerBlock` (`vulkan-staging-texture.cpp:76-84`), 244 for 61-px RGBA8 [verified]; always use the returned pitch.
- **Buffer readback.** `BufferDesc::cpuAccess = Read` → `copyBuffer` → `mapBuffer` [verified]. For non-blocking reads (editor picking), use a ring of staging resources and `pollEventQuery`.
- **Coherency pitfall.** Read memory is the first `HOST_VISIBLE | HOST_CACHED` type (`vulkan-allocator.cpp:38`), and NVRHI never calls `vkInvalidateMappedMemoryRanges`. On lavapipe and RADV that type is also `HOST_COHERENT` [verified]. `GraphicsDevice` checks at creation; if it isn't coherent, it invalidates buffers via `getNativeObject(VK_DeviceMemory)` and reports staging-texture readback as unsupported.
- **Timer queries.** `createTimerQuery`; `begin/endTimerQuery` in one command list; `pollTimerQuery` (non-blocking) or `getTimerQueryTime` (blocking, seconds); `resetTimerQuery` before reuse. Timestamps are written at `BOTTOM_OF_PIPE` and scaled by `timestampPeriod` (`vulkan-queries.cpp:128-180`). Requires `timestampValidBits > 0`. [verified]
- **Markers and names.** `beginMarker`/`endMarker` and `debugName` become debug-utils labels and object names **only if** `"VK_EXT_debug_utils"` is in `DeviceDesc::instanceExtensions` (`vulkan-device.cpp:81`, `vulkan-queries.cpp:213-255`). Names then appear in validation messages, e.g. `VkImage …[HazardTexture]` [verified].

### 5.1 Making any validation message fail a test

1. **Instance.** Enable `VK_LAYER_KHRONOS_validation` + `VK_EXT_debug_utils`. Chain a `VkDebugUtilsMessengerCreateInfoEXT` into `VkInstanceCreateInfo::pNext` (this catches create/destroy-instance messages), and also create a persistent messenger (`WARNING|ERROR`; `GENERAL|VALIDATION|PERFORMANCE`).
2. **Callback.** Atomic counters plus a mutex-guarded message list, since callbacks arrive on any submitting thread. Return `VK_FALSE`.
3. **NVRHI messages.** `nvrhi::IMessageCallback` feeds the same sink: Error/Fatal always, Warning in tests. Wrap the device with `nvrhi::validation::createValidationLayer`, and keep the raw `nvrhi::vulkan::DeviceHandle` for the semaphore APIs; the wrapper forwards `getNativeObject(Nvrhi_VK_Device)` [verified].
4. **Test fixture.** Each GPU test case snapshots the counters and `FAIL_CHECK`s with the messages. `ONYX_VALIDATION_ABORT=1` aborts on the first message for debugging. A missing layer in a test run is a **hard failure**.
5. **Layer settings** via `VK_EXT_layer_settings` (keys from `web/VkLayer_khronos_validation.json.in`): `validate_sync = true` (default **false**); `duplicate_message_limit` (default 10 per VUID); `message_id_filter` only for exceptions listed in `docs/KnownIssues.md`. Environment equivalents work, e.g. `VK_LAYER_VALIDATE_SYNC=1`.
6. **Negative probes [verified].** An invalid `pNext` gave 1 error; disabled automatic barriers gave a layout error; a write-after-write hazard was reported **only** with sync validation on.

### 5.2 lavapipe for deterministic tests

- **Selection.** In-app, select by `VkPhysicalDeviceVulkan12Properties::driverID == VK_DRIVER_ID_MESA_LLVMPIPE` (13) / `deviceType == CPU`, overridable through `ONYX_GPU` (env or CLI).
- **CTest isolation.** CTest also sets `VK_LOADER_DRIVERS_SELECT=*lvp*`, a manifest-filename glob available from loader 1.3.234 (`web/LoaderInterfaceArchitecture.md:760-790`), so GPU ICDs never load. Avoid `VK_DRIVER_FILES` (which replaces `VK_ICD_FILENAMES`) in portable scripts: it needs absolute manifest paths.

| Property | lavapipe (llvmpipe 256-bit) | RADV RX 9070 XT |
|---|---|---|
| API / driverID | 1.4.354 / 13 | 1.4.354 / 3 |
| `maxBoundDescriptorSets` / `maxPushConstantsSize` | 8 / 256 | 32 / 256 |
| `minUniformBufferOffsetAlignment` / `timestampPeriod` | 16 / 1.0 ns | 4 / 10.0 ns |
| Memory types | One: `DEVICE_LOCAL\|HOST_VISIBLE\|COHERENT\|CACHED` | 7 types; the `CACHED` ones are also `COHERENT` |
| Queue families | One (G\|C\|T\|sparse), count 1 | Several |
| Probed extensions missing | `present_wait`, `present_id`, `conservative_rasterization`, `fragment_shading_rate` | `EXT_debug_marker` |

- **Limits.** lavapipe rasterises on the CPU, so keep test targets ≤ 256². The llvmpipe vector width depends on the host CPU, so compare images with a tolerance (±1 LSB here).
- **Formats.** D32, D24S8, D32S8, D16 and BC7/BC5 sampling are supported.

## 6. GLFW 3.5.1

- **Default configure fails here [verified].** `GLFW_BUILD_WAYLAND` defaults to ON on Linux, and without the dev packages `src/CMakeLists.txt:75-78` hits `FATAL_ERROR "Failed to find wayland-scanner"`. After that, `pkg_check_modules(... REQUIRED wayland-client wayland-cursor wayland-egl xkbcommon)` (`:155-162`) is also fatal.
- **X11 headers.** X11 needs the Xrandr, Xinerama, Xkb, Xcursor, Xi and Xext/Shape headers (`:176-213`). GLFW `dlopen`s these libraries at runtime (it uses only their include dirs), so there are no link dependencies.
- **Options.** `GLFW_BUILD_DOCS` defaults to **ON** and `GLFW_INSTALL` to ON: set both OFF. Examples and tests default OFF as a subproject. Keep `USE_MSVC_RUNTIME_LIBRARY_DLL=ON` (`/MD`).
- **Platform choice at runtime.** With both backends compiled, `XDG_SESSION_TYPE` + `WAYLAND_DISPLAY`/`DISPLAY` decide; otherwise GLFW tries Wayland, then X11 (`src/platform.c:85-100`). Override with `glfwInitHint(GLFW_PLATFORM, …)`.

```cmake
set(ONYX_GLFW_WAYLAND "AUTO" CACHE STRING "Wayland support in GLFW: AUTO, ON or OFF")
set(onyxWayland OFF)
if (UNIX AND NOT APPLE AND NOT ONYX_GLFW_WAYLAND STREQUAL "OFF")
	find_program(ONYX_WAYLAND_SCANNER wayland-scanner)
	find_package(PkgConfig QUIET)
	if (PkgConfig_FOUND)
		pkg_check_modules(ONYX_WAYLAND QUIET wayland-client>=0.2.7 wayland-cursor>=0.2.7 wayland-egl>=0.2.7 xkbcommon>=0.5.0)
	endif()
	if (ONYX_WAYLAND_SCANNER AND ONYX_WAYLAND_FOUND)
		set(onyxWayland ON)
	elseif (ONYX_GLFW_WAYLAND STREQUAL "ON")
		message(FATAL_ERROR "ONYX_GLFW_WAYLAND=ON but wayland-scanner or the Wayland pkg-config modules are missing")
	endif()
endif()
set(GLFW_BUILD_WAYLAND ${onyxWayland} CACHE BOOL "" FORCE)   # OFF: binaries still run on Wayland via XWayland
message(STATUS "Onyx: GLFW Wayland backend = ${GLFW_BUILD_WAYLAND}")
```

- **Vendoring.** Keep `CMakeLists.txt`, `CMake/{glfw3Config.cmake.in,glfw3.pc.in,cmake_uninstall.cmake.in,modules/}`, `src/`, `include/`, `deps/wayland/*.xml` and `LICENSE.md`. Strip `docs/`, `examples/`, `tests/`, the other `deps/`, the MinGW toolchains and `GenerateMappings.cmake`.
- **Vulkan.**
  - Call `glfwInitVulkanLoader` before `glfwInit`; otherwise GLFW `dlopen`s `libvulkan.so.1` itself (`src/vulkan.c:101`).
  - Include `vulkan.h` before `glfw3.h` (`GLFW_INCLUDE_NONE`), or GLFW's Vulkan functions are not declared.
  - `glfwGetRequiredInstanceExtensions` gives `VK_KHR_surface` + `VK_KHR_xcb_surface` on X11 (`GLFW_X11_XCB_VULKAN_SURFACE` defaults to true) and `VK_EXT_headless_surface` on Null [verified]. NULL means no window-system integration, i.e. headless only.
  - Then `glfwGetPhysicalDevicePresentationSupport(instance, gpu, family)` and `glfwCreateWindowSurface`, with `GLFW_CLIENT_API = GLFW_NO_API`.
- **HiDPI.** The swapchain extent comes from `glfwGetFramebufferSize` (pixels); input and ImGui `DisplaySize` use window coordinates. UI scale comes from `glfwGetWindowContentScale` on Windows and X11. `imgui_impl_glfw` reports a content scale of 1.0 on Wayland and Apple and a framebuffer scale of 1.0 on X11. Hints: `GLFW_SCALE_TO_MONITOR` (Windows/X11) and `GLFW_SCALE_FRAMEBUFFER` (macOS/Wayland, default true; replaces `GLFW_COCOA_RETINA_FRAMEBUFFER`).
- **Input.**
  - Cursor modes: `NORMAL`, `HIDDEN`, `DISABLED`, and `CAPTURED` (3.4).
  - Raw motion needs `DISABLED` and `glfwRawMouseMotionSupported()` (true on X11 [verified]).
  - Gamepads: `glfwJoystickIsGamepad` + `glfwGetGamepadState`, with SDL_GameControllerDB mappings embedded and extended via `glfwUpdateGamepadMappings`. The joystick subsystem initialises on first use.
  - All window and event calls are main-thread only.
- **3.5 vs 3.4.** 3.5.1 is the first real 3.5 release (the 3.5.0 tag was withdrawn).
  - New: `GLFW_UNLIMITED_MOUSE_BUTTONS`, `glfwGetEGLConfig`, `glfwGetGLXFBConfig`.
  - Removed: Windows XP/Vista and original MinGW (`docs/news.md`).
  - Baseline from 3.4: runtime platform selection and the Null platform, `glfwInitVulkanLoader`, `GLFW_CURSOR_CAPTURED`, `GLFW_SCALE_FRAMEBUFFER`, `GLFW_POSITION_X/Y`, mouse passthrough, libdecor, and `GLFW_BUILD_X11/WAYLAND`; the old `GLFW_USE_WAYLAND` is now a `FATAL_ERROR`.

## 7. macOS (MoltenVK v1.4.2) and Windows

- **Instance.** Enable `VK_KHR_portability_enumeration` and set `VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR`, or the loader hides MoltenVK (`moltenvk/MoltenVK_Runtime_UserGuide.md:452-458`). GLFW adds `VK_EXT_metal_surface`.
- **Portability subset.** If `VK_KHR_portability_subset` is advertised it **must** be enabled (VUID-VkDeviceCreateInfo-pProperties-04451). It is a beta extension, so `VkPhysicalDevicePortabilitySubsetFeaturesKHR` needs `VK_ENABLE_BETA_EXTENSIONS` (`vulkan.h:94-95`): define that only in the macOS-specific `.cpp`, query the features and chain them into device creation.
- **Values in 1.4.2** (`moltenvk/MVKDevice.mm:596-611`, `:2595`, `:2923`):
  - `pointPolygons` and tessellation isolines/point mode are false.
  - `samplerMipLodBias` is true only on Apple10 GPUs, so `SamplerDesc::mipBias` must stay 0.
  - `mutableComparisonSamplers` = `depthSampleCompare`, true on Mac: shadow comparison samplers are fine.
  - Swizzle and format reinterpretation are true.
  - `minVertexInputBindingStrideAlignment` is 4 (1 on Apple5+).
  - `maxPushConstantsSize` is 4 KiB.

| Item | MoltenVK 1.4.2 | Onyx consequence |
|---|---|---|
| Vulkan 1.4; dynamic rendering, sync2, timeline semaphores, `swapchain_maintenance1` | Supported (`MoltenVK_Runtime_UserGuide.md` extension list) | The 1.3 floor is met |
| `VK_EXT_depth_clip_enable` | Not supported (only `depth_clip_control`) | Never rely on disabling depth clip; shadow pancaking clamps in the vertex shader |
| Geometry and mesh shaders | Not supported | Not used |
| `D24_UNORM_S8_UINT` | Substituted by D32S8 or unsupported, per GPU (`MVKPixelFormats.mm:912,1488`) | Use `D32`, or `D32S8` when stencil is needed; check `queryFormatSupport` |
| Descriptor indexing | Via Metal argument buffers (`MVK_CONFIG_USE_METAL_ARGUMENT_BUFFERS=1` by default) | Set 3 bindless possible later; its limits are measured when a bindless table is designed, which is a post-v1 item (Arch §1 non-goals, D22: set 3 stays reserved in v1) |
| BC textures; pipeline statistics; `VkAllocationCallbacks` | GPU-dependent; unsupported; ignored | Query BC and fall back; the other two are not used |
| Validation layers | Need the Khronos loader + layers from the SDK | Development only |

```
OnyxPlayer.app/Contents/MacOS/OnyxPlayer
OnyxPlayer.app/Contents/Frameworks/libvulkan.1.dylib                  # Khronos loader
OnyxPlayer.app/Contents/Frameworks/libMoltenVK.dylib
OnyxPlayer.app/Contents/Resources/vulkan/icd.d/MoltenVK_icd.json      # "library_path": "../../../Frameworks/libMoltenVK.dylib"
```

- **Bundle discovery.** The loader searches `<bundle>/Contents/Resources/vulkan/icd.d` first (`web/LoaderDriverInterface.md:506-531`). A relative `library_path` resolves from the JSON's directory (`:736-742`). `VK_LOADER_SEARCH_ONLY_IN_BUNDLE` restricts discovery to the bundle. GLFW also finds `Frameworks/libvulkan.1.dylib` itself (`glfw/src/vulkan.c:93-97`).
- **Bundling policy.** Bundling the loader is required on macOS (there is no system loader) but "strongly discouraged" on Windows and Linux (`web/LoaderApplicationInterface.md:222-240`). Codesign every dylib and the app (hardened runtime). MoltenVK 1.4.2 needs macOS 12+.
- **Windows loader.** Use the driver-installed `C:\Windows\System32\vulkan-1.dll` (`web/LoaderApplicationInterface.md:190-198`). Load it with `LOAD_LIBRARY_SEARCH_SYSTEM32` (blocks DLL-search-order hijacking) and never ship it; on failure show "A Vulkan 1.3 driver is required".
- **MSVC (Onyx targets).** `/W4 /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8 /EHsc`; `/MD[d]` everywhere via `CMAKE_MSVC_RUNTIME_LIBRARY = MultiThreaded$<$<CONFIG:Debug>:Debug>DLL`; global `NOMINMAX` + `WIN32_LEAN_AND_MEAN` (the `<windows.h>` leak, §2).

## 8. Dear ImGui v1.93.1-docking renderer backend on NVRHI

### 8.1 Contract a custom renderer must implement

- **Flags.** Set `io.BackendRendererName` and `io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_RendererHasTextures`. Leave `RendererHasViewports` unset. Set `platform_io.Renderer_TextureMaxWidth/Height = maxImageDimension2D`.
- **Standard draw callbacks.** The backend supplies sentinel functions for `platform_io.DrawCallback_ResetRenderState`, `_SetSamplerLinear` and `_SetSamplerNearest` (`imgui.h:4398-4403`), and the render loop compares `pcmd->UserCallback` against them (reference `backends/imgui_impl_vulkan.cpp:611-613,725`). `ImDrawCallback_ResetRenderState` is obsolete since 1.92.8.
- **Texture protocol.** Every frame, iterate `draw_data->Textures` (`imgui.h:3797-3836`, `docs/BACKENDS.md:296-379`):
  - `WantCreate`: create the texture (RGBA32 → `RGBA8_UNORM`), upload all of it, then `SetTexID(id)` + `SetStatus(ImTextureStatus_OK)`, keeping the owned object in `BackendUserData`.
  - `WantUpdates`: upload `UpdateRect` (or `Updates[]`), then `SetStatus(OK)`.
  - `WantDestroy && UnusedFrames > 0`: drop the handle (NVRHI defers the real destruction), then `SetTexID(ImTextureID_Invalid)` + `SetStatus(ImTextureStatus_Destroyed)`.
  - Shutdown: destroy every `GetPlatformIO().Textures` entry with `RefCount == 1`.
- **Types.** `ImTextureID` is `ImU64`. `ImTextureRef` holds either an `ImTextureData*` (atlas) or an `ImTextureID` (user images), so always read `pcmd->GetTexID()`. `ImDrawVert` = `{ float2 pos, float2 uv, RGBA8 col }`, 20 B; `ImDrawIdx` is 16-bit. With `IMGUI_DISABLE_OBSOLETE_FUNCTIONS`, `ImDrawData::CmdListsCount` is gone; use `CmdLists.Size` [verified].

### 8.2 NVRHI implementation plan

| Aspect | Choice |
|---|---|
| Shaders | GLSL `ImGui.vert` and `.frag` → SPIR-V via glslang at build time, embedded. |
| Layouts | Set 0: `Texture_SRV(0)` + `PushConstants(0, 16)` (scale/translate; `t0` vs `b0`, so no conflict). Set 1: `Sampler(0)`. Both use `registerSpaceIsDescriptorSet = true`. |
| Samplers | Two set-1 binding sets (linear clamp, nearest clamp), switched by the SetSampler callbacks. |
| Pipeline | Inputs `RG32_FLOAT` pos, `RG32_FLOAT` uv, `RGBA8_UNORM` col, stride 20. Color blend `SrcAlpha`/`InvSrcAlpha`, alpha `One`/`InvSrcAlpha`. Cull none, depth off. `FramebufferInfo` of the target (swapchain or editor RT). |
| Projection | **Y-up clip space:** scale = (2/w, −2/h), translate = (−1 − 2x/w, 1 + 2y/h) with (x, y) = `DisplayPos`. `imgui_impl_vulkan`'s Y-down constants would render upside down here. |
| Buffers | One vertex and one index buffer with `keepInitialState` (`VertexBuffer`/`IndexBuffer`), refilled by `writeBuffer` each frame (NVRHI orders the copy after the previous frame's reads), grown ×1.5 by recreating; index format `R16_UINT`. |
| Texture binding | `ImTextureID` = `(ImU64)(nvrhi::ITexture*)`. Cache `unordered_map<ITexture*, { BindingSetHandle, lastUsedFrame }>` and evict after `MaxFramesInFlight + 1` idle frames, because each set keeps its texture alive. |
| Per draw | Clamp the clip rect to [0, fb] as `imgui_impl_vulkan.cpp:739-743` does: NVRHI builds `Rect2D` with `abs()` extents, and negative offsets are invalid. `nvrhi::Rect` is `(minX, maxX, minY, maxY)`. Then `setGraphicsState` (only changed state is re-emitted), `setPushConstants` after it, and `drawIndexed({ ElemCount, startIndex = IdxOffset + idxBase, startVertex = VtxOffset + vtxBase })`. |
| Updates | `writeTexture` writes whole subresources only (`nvrhi.h:3396`). For `WantUpdates`: a write staging texture of `UpdateRect` size, then `copyTexture(dst, TextureSlice().setOrigin(x, y), staging, …)`. Unit-test this path; it is not probed yet. |
| Color | Atlas `RGBA8_UNORM` on a UNORM target. The editor viewport texture holds sRGB-encoded UNORM data; if a texture is SRGB, create it `isTypeless` and bind a UNORM view. |

### 8.3 Platform backend, multi-viewport, ImGuizmo

- **Multi-viewport: off in v1.** Each OS window would need its own surface, swapchain and semaphores behind `Renderer_CreateWindow`, Wayland cannot position windows, and the AI-driven or headless editor gains nothing. Docking inside the main window (`ImGuiConfigFlags_DockingEnable`) is enough.
- **`imgui_impl_glfw`.** Call `ImGui_ImplGlfw_InitForOther(window, true)` **after** Onyx's `Window` has installed its GLFW callbacks: the backend chains to them. Never re-install Onyx's callbacks afterwards.
  - Game layers check `io.WantCaptureMouse` and `io.WantCaptureKeyboard`.
  - Frame order: `ImGui_ImplGlfw_NewFrame` → `ImGui::NewFrame` → `ImGuizmo::BeginFrame`.
- **ImGuizmo [verified].** It compiled, linked and ran `Manipulate` in a headless frame against 1.93.1 with `IMGUI_DISABLE_OBSOLETE_FUNCTIONS`. GCC 16 gave 0 warnings; Clang 23 gave one `-Wnested-anon-types`.
  - **No patches needed.** Vendor `src/ImGuizmo.{h,cpp}` only.
  - It unprojects at z = 0 and z = 1 with a Y-up mouse NDC (`imguizmo/src/ImGuizmo.cpp:873-885`), which matches D8.
- **Vendoring ImGui.** Keep `imgui*.{h,cpp}`, `imstb_*.h`, `imconfig.h` (unedited), `backends/imgui_impl_glfw.*`, `misc/cpp/imgui_stdlib.*` and `LICENSE.txt`. `IMGUI_USER_CONFIG` points at an Onyx header that defines `IMGUI_DISABLE_OBSOLETE_FUNCTIONS`. ImGui's stb implementations are `static` (`imgui_draw.cpp:128,153`), so they don't clash with Onyx's stb pin.

## 9. Risks and open items

| Risk / open item | Impact | Mitigation / resolution |
|---|---|---|
| NVRHI officially lists Windows and Linux only (`nvrhi/README.md`); macOS works through MoltenVK but isn't vendor-tested. | Platform bugs | Portability caps in `GraphicsDevice` (§7). **Resolution:** the probes are ported to GPU test cases that the `macos` CI job runs against MoltenVK (Arch §16.7, §18; from WP 12.3); results go to known-issue files. |
| NVRHI is pinned to a `main` commit, and its API churns (DX11 removed, new `createInputLayout` signature). | Upgrade breakage | Bump only with a probe rerun and the full test suite. |
| Global vulkan.hpp dispatcher / one allocation per resource. | One device per process / the 4096-allocation spec minimum. | Assert in `GraphicsDevice`; pack geometry, warn on resource count, NVRHI heaps (`createHeap` + virtual resources) if needed. |
| Readback relies on `HOST_CACHED` memory being coherent. | Stale readback | Check at creation (§5). **Resolution:** verified in the MoltenVK 1.4.2 sources (Arch §18 row: `mvk_datatypes.h`, `MVKDevice.mm`); confirmed at the first macOS CI run (WP 12.3, U4). |
| Queue-global semaphore lists; VCB `maxVersions` exhaustion. | Wrong image presented; dropped constant writes. | Render-thread-only submission via one `SubmitFrame` (§3.3); size VCBs per §4.1, and NVRHI errors fail tests. |
| GLFW without Wayland in local builds. | Binaries use XWayland | `ONYX_GLFW_WAYLAND=ON` in release CI. |
| MSVC builds not verifiable here. | Unknown compile issues (NVRHI, ImGuizmo `_malloca`) | **Resolution:** from the Phase 2 gate the `windows` and `windows-min` CI jobs build every target, NVRHI and ImGuizmo included, and run `unit`, where the ported probes join as their owning WPs' unit tests (Arch §16.7, D108). |
| macOS loader binary is not in the pinned set. | Packaging gap | **Superseded** by Arch §0 "macOS Vulkan loading" (Assets D12): exported games bundle only MoltenVK and Dist builds load it directly, so no loader is pinned; non-Dist builds may use an SDK or Homebrew loader for validation. |

## Appendix A. Probe inventory (`.cache/research/probes/`)

| Probe | What it covers |
|---|---|
| `nvrhi/` (`probe_nvrhi.cpp`, `CMakeLists.txt`, `shaders/`) | Headless device; clear/readback; buffer readback; timer query; markers; binding convention (VCB + push constants, texture/sampler with zero offsets, bindless set) and winding; `PROBE_INJECT=core\|sync` negative tests. Builds `build-gcc`, `build-clang20`, `build-gcc-wall`; logs `run-*.log`. |
| `swapchain/` (`probe_swapchain.cpp`) | GLFW 3.5.1 (Wayland auto-disabled) + app-owned swapchain + resizes. Logs `run-cpu.log` (Xvfb :97), `run-sync-cpu.log`, `run-null.log` (GLFW Null platform). |
| `nvrhi-shared/build.log` | The shared-build compile error. |
| `imguizmo/probe_imguizmo.cpp` | ImGuizmo against ImGui 1.93.1. |
| `glsl/layout.frag` | std140/std430 offsets. |
| `bin/glslangValidator` | glslang 16.6.0, copied from `glslang-build/stripped`. |

References: `donut/DeviceManager_VK.cpp` (the NVIDIA swapchain reference the NVRHI tutorial links to); Khronos loader, validation and Vulkan-Guide documents in `web/`; MoltenVK docs and sources in `moltenvk/`.
