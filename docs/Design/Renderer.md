# Onyx Renderer Design

Status: Phase 1 design (WP 1.4), 2026-12-01. This document refines `docs/Architecture.md` (authoritative, cited
`Arch §x`) and `docs/Roadmap.md` Phases 6–7, and never contradicts them; deviations need a `docs/Decisions.md` entry
(Arch §17.6). Facts cite `docs/Research/Rendering.md` (`Rendering §x`), `docs/Research/RHI.md` (`RHI §x`) and pinned
sources in `.cache/research/` (NVRHI `648f745`). Scope: the `Renderer` module, the `RenderSceneBuilder` contract
(Runtime) and the `IOverlayPass` hook. The overlays themselves are specified in `docs/Design/Editor.md`.

## 1. Responsibilities and non-goals

| Responsibility | § |
|---|---|
| Render a plain-data `RenderScene` through a `RenderView` into `ViewportColor` (RGBA8_UNORM, sRGB-encoded). Techniques: clustered forward+ PBR, IBL, CSM and spot shadows, GTAO, HDR post-processing, MSAA | 5–12 |
| Own the GPU copies of cooked meshes, textures, materials, environments and glyph pages | 6, 9, 13 |
| Screen text and UI, debug lines, the overlay hook, debug views, stats, quality presets | 13–15 |
| `RenderSceneBuilder` (Runtime): the only code that turns a `Scene` into a `RenderScene` (Arch D9) | 16 |

**Non-goals for v1** (Arch §0–§1, D8):
- Lighting and effects: point-light shadows, PCSS, TAA/FXAA/SMAA, OIT, SSR, GI, emissive lighting of other surfaces.
- Resources: texture compression, bindless (set 3 stays reserved), a disk cache of IBL bakes.
- Geometry and text: skinning, morphs, particles, world-space text.
- Shaders: user shaders, runtime GLSL, shader hot reload.
- Execution: multi-threaded recording, async compute (D3, RHI D4).

**Owned elsewhere:**
- `Design/RHI.md`: device, swapchain, `ShaderLibrary`, `PipelineCache`, readback, timers.
- `Design/Assets.md`: cooked formats.
- `Design/Editor.md`: overlays, picking readback, ImGui.
- `Design/Automation.md`: command schemas.

## 2. Module layout and ownership (Roadmap; `O/` = `Onyx/Source/Onyx/`, `OSh/` = `Onyx/Shaders/`)

| Path | Contents | WP |
|---|---|---|
| `O/Renderer/**/*.h`: `Renderer`, `SceneRenderer`, `RenderScene`, `RenderView`, `RenderSettings`, `RendererStats`, `OverlayPass`, `DebugRenderer`, `ShaderInterop`, `BindingLayouts` (header-only tables, 1×1 set-2 placeholders), `Text/` | Frozen interfaces, C++ mirrors | 6.0 (7.0 amends `RenderSettings.h` and adds `DebugViews.h`) |
| `O/Renderer/{Assets,Materials}/` | `RenderAssetCache`, `RenderMesh`, `RenderTexture`, sampler cache, `RenderMaterial` | 6.1 |
| `O/Renderer/Submission/`, `Passes/{LightClusters,DepthPrepass,DepthResolve,OpaqueLit,Sky,Transparent,ColorResolve}` | Culling, sort keys, instancing, `ObjectData`, light selection, CPU cluster reference | 6.2 |
| `O/Renderer/Environment/` | `EnvironmentCache`, IBL bake, DFG LUT, `CubeMapping` (CPU mirror) | 6.3 |
| `O/Renderer/{Passes/{Tonemap,ScreenUI,DebugLines},Text,UI,DebugRenderer}` | Output, `FontLibrary`, shelf packer, `TextLayout`, UI batcher, lines | 6.4 |
| `O/Renderer/SceneRenderer*.cpp`, `O/Renderer/Renderer.cpp`, `O/Runtime/RenderSceneBuilder*.cpp` | Orchestration, shared state, builder | 6.0 writes the working frame skeleton (the §5 pass list over stub passes, so 6.1–6.4 run numeric GPU tests in their own WPs) → 6.5 → 7.4 (both renderer files; 7.0 adds the Phase 7 passes as neutral stubs); builder 6.5 → 8.4. The goldens of 6.1–6.4 and 7.1–7.3 carry `OX_TEST_PENDING` for 6.5 and 7.4 (Roadmap §0) |
| `O/Renderer/{Shadows,AmbientOcclusion}/`, `Passes/{Bloom,AutoExposure}`, `{RenderSettings,DebugViews}*.cpp` | Phase 7 features, presets, debug views | 7.1–7.4 |

Shader folders and their owning WPs:
- `OSh/Scene/` (prepass, lit, sky, resolves) and `OSh/{Lighting,Clusters}/`: 6.2.
- `OSh/Material/`: 6.1. `OSh/Environment/`: 6.3.
- `OSh/{Post,UI,Debug}/`: 6.4, except `Post/{Bloom,Exposure}*` (7.3) and `Debug/DebugView*` (7.4).
- `OSh/Shadow/`: 7.1. `OSh/AmbientOcclusion/`: 7.2.

Includes are referenced as `#include "Onyx/Include/<Name>.glslh"` (Arch §13.4):

| Include | Contents | After 6.0 |
|---|---|---|
| `Common` | π, exact sRGB EOTF/OETF, luminance, bit-pattern finite test (§20), fullscreen triangle | Complete |
| `Scene` | Set-0 blocks, vertex inputs, `GetObject()`, `ComputeClipPosition()` (shared by prepass and lit, `invariant gl_Position`), tint decode, `GetViewVector()` (perspective and ortho) | Complete |
| `Material`, `Brdf`, `Lighting` | Sets 1 and 2, UV transforms, `SampleMaterial()`; GGX, height-correlated V, Schlick, Lambert, roughness floor, specular AA, multiscatter; cluster lookup, light evaluation, `ShadeSurface()` calling the hooks below | Complete |
| `IBL`, `Shadows`, `AmbientOcclusion` | `EvaluateIBL()` and `SampleEnvironment()`; `GetDirectionalShadow()` and `GetSpotShadow()`; `GetAmbientOcclusion()` | Neutral stubs (0, 1, 1), handed to 6.3, 7.1, 7.2 |

## 3. Public interfaces

`CameraProjection`, `ExposureMode`, `Tonemapper`, `TextAlignment` and `QualityPreset` come from `Core/RenderTypes.h`
(Arch D30), shared with the Scene components and `ProjectSettings`; a record member named like its type uses the
qualified type (`Onyx::Tonemapper Tonemapper`, CodeStyle §1). `AlphaMode`, `ShadingModel` and the sampler enums come
from `MaterialAsset`.

The following records copy their Arch §10.3 component exactly: the same member names, units and defaults, with colors
left sRGB-encoded.

| Struct | Copied fields | Added by the builder |
|---|---|---|
| `DirectionalLightData` | `Color`, `Intensity` (lux), `CastShadows`, `ShadowDistance`, `ShadowDepthBias`, `ShadowNormalBias` | `Direction` (world unit −Z, the direction light travels) |
| `PunctualLightData` | `Type` {Point, Spot}, `Color`, `Intensity` (cd), `Range`, `InnerConeAngle`, `OuterConeAngle`, `CastShadows`, `ShadowDepthBias`, `ShadowNormalBias` | `Position`, `Direction` |
| `RenderEnvironment` (named apart from the asset type `EnvironmentData`, Assets.md §7) | `EnvironmentMap` (null = constant ambient, §9), `Intensity`, `Rotation`, `ShowSkybox`, `BackgroundColor`, `AmbientColor` | — |
| `PostProcessData` | `ExposureMode`, `EV100`, `ExposureCompensation`, `AutoExposureMinEV100`, `AutoExposureMaxEV100`, `Tonemapper`, `BloomIntensity`, `AmbientOcclusion`, `AmbientOcclusionRadius` | — |

```cpp
namespace Onyx {

	constexpr uint32_t MaxDirectionalLights = 4, MaxPunctualLightsPerView = 256, MaxShadowedSpotLights = 16;

	// One submesh of one visible MeshRenderer (a "renderable"). Assets are already resolved by the builder (§16).
	struct MeshInstance
	{
		AssetHandle Mesh, Material;
		uint32_t Submesh = 0;
		glm::mat4 World = glm::mat4(1.0f);
		uint32_t EntityID = 0;            // Entity index + 1; 0 = none (Arch §13.3)
		glm::vec4 Tint = glm::vec4(1.0f); // sRGB-encoded RGBA (MeshRenderer.Tint)
		bool CastShadows = true, ReceiveShadows = true;
	};

	enum class UIElementType : uint8_t { Image = 0, Text };

	struct PositionedGlyph
	{
		uint32_t Codepoint = 0;
		glm::vec2 Origin = glm::vec2(0.0f); // Pen position on the baseline, px
	};

	// A screen-space element already laid out in viewport px (origin top-left, +y down).
	struct UIElementData
	{
		UIElementType Type = UIElementType::Image;
		glm::vec2 Position = glm::vec2(0.0f), Size = glm::vec2(0.0f);                 // Top-left corner, size
		glm::vec4 Color = glm::vec4(1.0f), OutlineColor = { 0.0f, 0.0f, 0.0f, 1.0f }; // sRGB RGBA
		AssetHandle Texture, Font;                       // Image texture (null = solid color); text font
		float FontPixelSize = 0.0f, OutlineWidth = 0.0f; // Text; outline in em, ≤ 0.12
		uint32_t FirstGlyph = 0, GlyphCount = 0;         // Range in RenderScene::Glyphs
	};

	// One frame of renderable state (Arch D9): plain data in scene order, so tests build it by hand. Colors are
	// sRGB-encoded as authored (D15); the renderer linearizes each exactly once.
	struct RenderScene
	{
		std::vector<MeshInstance> Meshes;
		std::vector<DirectionalLightData> DirectionalLights; // The renderer applies the limits (§6)
		std::vector<PunctualLightData> PunctualLights;
		RenderEnvironment Environment;
		PostProcessData PostProcess;
		std::vector<UIElementData> UIElements;              // Draw order: (SortOrder, scene order)
		std::vector<PositionedGlyph> Glyphs;
		DebugDrawList DebugLines;                            // Core type: world-space segments, sRGB colors
	};

	// One camera rendering one output. Each view computes its own culling, clusters and cascades.
	struct RenderView
	{
		glm::mat4 CameraWorld = glm::mat4(1.0f); // Scale ignored; the camera looks along −Z
		CameraProjection Projection = CameraProjection::Perspective;
		float VerticalFieldOfView = 60.0f, OrthographicSize = 10.0f, NearClip = 0.1f, FarClip = 1000.0f;
		uint32_t Width = 0, Height = 0;          // px
		float DeltaTime = 0.0f;                  // s since this output's previous frame (exposure adaptation)
		bool HasCamera = true;                   // False: clear ViewportColor to opaque black, draw ScreenUI only
		bool DrawScreenUI = true, DrawDebugLines = true, DebugLinesXRay = false;

		glm::mat4 GetViewMatrix() const;
		glm::mat4 GetProjectionMatrix() const;   // Reverse-Z (near → 1, far → 0), Y-up, no Y flip (Arch §13.1)
	};

	enum class AmbientOcclusionQuality : uint8_t { Low = 0, Medium, High }; // Slices × steps 1×2, 2×2, 3×3
	enum class DebugView : uint8_t // Arch §13.5; DebugViews.h (WP 7.0)
	{
		Lit = 0, BaseColor, Normals, Roughness, Metallic, AmbientOcclusion, ShadowCascades, LightClusters, Wireframe
	};

	// Every quality knob of one SceneRenderer; FromPreset() returns a §15 row. WP 7.0 adds the fields after the
	// Environment* sizes.
	struct RenderSettings
	{
		QualityPreset Preset = QualityPreset::High;
		uint32_t MSAASamples = 4, MaxAnisotropy = 8;
		uint32_t EnvironmentSourceSize = 1024, EnvironmentPrefilterSize = 512, EnvironmentSamples = 256;
		uint32_t CascadeCount = 4, CascadeResolution = 2048, PCFKernelSize = 7;
		uint32_t SpotAtlasResolution = 4096, SpotTileResolution = 1024;
		AmbientOcclusionQuality AmbientOcclusion = AmbientOcclusionQuality::High;
		bool Bloom = true;
		DebugView View = DebugView::Lit;

		static RenderSettings FromPreset(QualityPreset preset);
	};

	// MSAA → largest supported count ≤ request; anisotropy → ≤ device max (1 without samplerAnisotropy); resolutions →
	// ≤ maxImageDimension2D; Wireframe → Lit without fillModeNonSolid. Each change is appended to outAdjustments.
	RenderSettings ClampToCapabilities(const RenderSettings& requested, const GraphicsCapabilities& capabilities,
		std::vector<std::string>* outAdjustments = nullptr);

	struct PassTiming
	{
		std::string Name;             // The pass's beginMarker name
		float GPUMilliseconds = 0.0f;
	};

	struct RendererStats // GPU times lag MaxFramesInFlight frames; TimersAvailable is false without timestamps
	{
		uint64_t TimingFrame = 0;
		bool TimersAvailable = false;
		std::vector<PassTiming> Passes; // Execution order; skipped passes are absent
		float GPUTotalMilliseconds = 0.0f;
		uint32_t DrawCalls = 0, Instances = 0, Triangles = 0, VisibleMeshes = 0, CulledMeshes = 0;
		uint32_t PunctualLights = 0, DroppedPunctualLights = 0, ShadowedSpotLights = 0, UIElements = 0, DebugLines = 0;
		uint64_t UploadBytes = 0, GPUMemoryBytes = 0; // Last Render(); this output's targets
	};

	// Device-wide state shared by every SceneRenderer (views share memory): asset cache, environment cache, DFG LUT,
	// fonts and glyph pages, samplers, fallback textures, pipelines. One per GraphicsDevice; main thread only.
	class Renderer
	{
	public:
		// Loads every engine shader and builds the DFG LUT; GPUError naming the file if SPIR-V is missing.
		static Result<Scope<Renderer>> Create(GraphicsDevice& device, ShaderLibrary& shaders, AssetManager& assets);
		~Renderer();

		// Once per application frame, after the frame slot is free (RHI §3.3 step 3) and before any Render().
		void BeginFrame(uint64_t frameIndex);
		// Fullscreen copy of RGBA8 into any 8-bit UNORM framebuffer (player present); never copyTexture (§12).
		void Blit(nvrhi::ICommandList* commandList, nvrhi::ITexture* source, nvrhi::IFramebuffer* target);
		FontLibrary& GetFonts();
	};

	// Renders RenderScenes into one output (editor viewport, player window, screenshot); owns its targets and per-view
	// history (exposure). GPU timers come from the device-wide GPUTimerPool (RHI.md §6, Arch D60), scopes named
	// "<Output>/<Pass>". Main thread only; at most one Render() per BeginFrame() (asserted).
	class SceneRenderer
	{
	public:
		static Scope<SceneRenderer> Create(Renderer& renderer, const RenderSettings& settings);

		// Submits pending asset uploads and IBL bakes on a short-lived list, then records every pass into commandList
		// (open, not executed). Size/settings changes recreate targets, not pipelines. Bad data falls back (§19).
		void Render(const RenderScene& scene, const RenderView& view, nvrhi::ICommandList* commandList);
		void SetSettings(const RenderSettings& settings); // Clamped to the device; applied at the next Render()
		const RenderSettings& GetSettings() const;       // Effective settings
		void AddOverlay(IOverlayPass* overlay);          // Non-owning; registration order (§14)
		void RemoveOverlay(IOverlayPass* overlay);
		nvrhi::ITexture* GetViewportColor() const; // RGBA8 sRGB-encoded, alpha 1, ShaderResource, valid to next Render
		nvrhi::ITexture* GetHDRColor() const;      // RGBA16F, pre-exposed, resolved (tests, tools)
		const RendererStats& GetStats() const;
	};

	// One visible item of the current view, for overlays that redraw geometry (selection mask, picking).
	struct OverlayDrawItem
	{
		uint32_t InstanceSlot = 0;                      // startInstanceLocation for a 1-instance draw
		uint32_t EntityID = 0;                          // Copy of ObjectData.EntityID
		bool AlphaMask = false, DoubleSided = false, Mirrored = false;
		nvrhi::IBindingSet* MaterialBindings = nullptr; // Set 1, for alpha-masked items
		const RenderMesh* Mesh = nullptr;
		uint32_t Submesh = 0;
	};

	// Everything an overlay may use; valid only inside IOverlayPass::Render.
	struct OverlayContext
	{
		nvrhi::ICommandList* CommandList = nullptr;
		nvrhi::IFramebuffer* Framebuffer = nullptr;      // ViewportColor + ResolvedDepth (read-only attachment)
		nvrhi::ITexture* ViewportColor = nullptr;        // RGBA8_UNORM, sRGB-encoded: blend in this space
		nvrhi::ITexture* ResolvedDepth = nullptr;        // D32_SFLOAT 1x reverse-Z, DepthRead and sampleable
		nvrhi::IBindingLayout* ViewLayout = nullptr;
		nvrhi::IBindingLayout* MaterialLayout = nullptr;
		nvrhi::IBindingSet* ViewBindings = nullptr;      // Set 0: ViewConstants, ObjectData, InstanceIndices
		const ViewConstants* Constants = nullptr;        // CPU copy of the uploaded constants
		std::span<const OverlayDrawItem> Items;          // Opaque, Mask and Blend items in sort order
		DebugRenderer* Lines = nullptr;
		const RenderView* View = nullptr;
		uint64_t FrameIndex = 0;

		void DrawItem(nvrhi::GraphicsState& state, const OverlayDrawItem& item) const; // Buffers + 1-instance draw
		nvrhi::IInputLayout* GetInputLayout(bool positionOnly) const;                  // Stream 0 or both (§4)
	};

	// Editor hook (Arch §13.5): grid, selection outline, picking and collider lines live in OnyxEditorLib.
	class IOverlayPass
	{
	public:
		virtual ~IOverlayPass() = default;
		virtual const char* GetName() const = 0;                // Marker and stats name
		virtual void Render(const OverlayContext& context) = 0; // Main thread
	};

	// AA world-space lines expanded to screen quads (no wideLines, Rendering §1 #10); owned by the SceneRenderer.
	// Draw() uploads with writeBuffer, which ends NVRHI's render pass (legal), so batch one list per frame. Segments
	// beyond 262,144 per frame are dropped with one warning.
	class DebugRenderer
	{
	public:
		void Draw(const OverlayContext& context, const DebugDrawList& lines, float widthPixels = 1.5f,
			bool xRay = false);
	};

	struct GlyphEntry // One packed SDF glyph; metrics at the 48 px base size
	{
		uint32_t Page = 0;
		glm::vec2 UVMin = glm::vec2(0.0f), UVMax = glm::vec2(0.0f); // Atlas rect
		glm::vec2 Offset = glm::vec2(0.0f), Size = glm::vec2(0.0f); // Quad offset from the pen, quad size
		float Advance = 0.0f;
	};

	// CPU font faces (stb_truetype) and SDF glyph pages (§13). Fonts load only through AssetManager (Builtin/ and the
	// project; stb_truetype is unsafe on untrusted files); a failure falls back to Builtin/Fonts/Default (one log line
	// from GetOrFallback, Assets.md §6). An empty FontAsset (the Default font's own fallback when its engine file is
	// missing) lays out and draws nothing and never reaches stbtt_InitFont.
	class FontLibrary
	{
	public:
		explicit FontLibrary(AssetManager& assets);
		float GetLineHeight(AssetHandle font, float pixelSize);
		float GetAdvance(AssetHandle font, uint32_t codepoint, uint32_t nextCodepoint, float pixelSize); // Kerned
		const GlyphEntry& GetGlyph(AssetHandle font, uint32_t codepoint); // Rasterized and packed on first use
		std::span<const uint8_t> GetPage(AssetHandle font, uint32_t page, uint64_t& outRevision) const; // R8 1024²
	};

	// UTF-8 (invalid → U+FFFD); '\n' breaks lines, no wrapping in v1; lines align inside the widest. Returns the size
	// in px (widest line × line count · line height); glyph origins are relative to its top-left corner.
	class TextLayout
	{
	public:
		static glm::vec2 Layout(FontLibrary& fonts, AssetHandle font, std::string_view text, float pixelSize,
			TextAlignment alignment, std::vector<PositionedGlyph>& outGlyphs);
		static glm::vec2 Measure(FontLibrary& fonts, AssetHandle font, std::string_view text, float pixelSize);
	};

}
```

## 4. Shader interface (Arch §13.3, §13.4)

| Set.binding | GLSL | NVRHI item | Content |
|---|---|---|---|
| 0.0 | `ViewConstantsBlock u_View` | VolatileConstantBuffer | One version per view and per shadow view |
| 0.1, 0.2 | `buffer { ObjectData Objects[]; } u_ObjectData`, `buffer { uint Indices[]; } u_InstanceIndices` | StructuredBuffer_SRV | `Objects[i]` ↔ `RenderScene::Meshes[i]`; one instance range per pass |
| 1.0 | `MaterialConstantsBlock u_Material` | ConstantBuffer (static) | `MaterialConstants` |
| 1.1–1.5, 1.6–1.10 | `texture2D u_BaseColorTexture` …, `sampler u_BaseColorSampler` … | Texture_SRV, Sampler | BaseColor, MetallicRoughness, Normal, Occlusion, Emissive |
| 2.0, 2.1, 2.2 | `LightingConstantsBlock u_Lighting`, `PunctualLightConstants Lights[]`, `uint Masks[]` | VCB, SRV, SRV | 8 mask words per cluster |
| 2.3, 2.4 | `texture2DArray u_ShadowCascades`, `texture2D u_SpotShadowAtlas` | Texture_SRV | D32_SFLOAT, standard Z |
| 2.5, 2.6, 2.7 | `textureCube u_IrradianceCube`, `u_PrefilteredCube`, `texture2D u_DFGLUT` | Texture_SRV | RGBA16F, RGBA16F, RG16F |
| 2.8, 2.9 | `utexture2D u_AmbientOcclusion`, `buffer { ExposureData } u_Exposure` | Texture_SRV, SRV | R8_UINT visibility × 255 (XeGTAO, `vaGTAO.cpp:246,300`); 16 B |
| 2.10, 2.11 | `samplerShadow u_ShadowSampler`, `sampler u_LinearClampSampler` | Sampler | Comparison LESS, nearest, clamp; trilinear clamp |

**Binding rules** (Arch §13.3):
- `registerSpaceIsDescriptorSet = true` with zero offsets, so GLSL `set`/`binding` equal NVRHI space/slot.
- Slots are unique per set across resource types (asserted).
- Pass-local pipelines use set 0 and may use the single push-constant item (≤ 128 B, slot `b15`).
- DebugLines and the overlays also bind View, so their own resources go in set 1; the selection mask and picking bind a
  material set in set 1 for Mask items only (alpha-tested like the prepass) and own no other resources.
- The debug-view pass binds sets 0–2, like OpaqueLit.

**C++ mirrors** are declared in `ShaderInterop.h`. Each has `static_assert`s on its size and on every member offset, and
a GPU test checks them against the glslang reflection of every shader (Arch §13.3). GLSL mirrors pad with scalars,
never arrays, because std140 strides every array element to 16 bytes.

```cpp
namespace Onyx {

	struct ViewConstants // std140, set 0 binding 0
	{
		glm::mat4 ViewProjection, View, Projection, InverseViewProjection, InverseProjection; // 0, 64, 128, 192, 256
		glm::vec4 CameraPosition, CameraForward;     // 320: xyz, w = 1 perspective, 0 ortho; 336: camera's −Z
		glm::vec2 ViewportSize, InverseViewportSize; // 352, 360 (px)
		float NearClip, FarClip;                     // 368, 372
		uint32_t DebugView, Padding;                 // 376, 380
	};
	static_assert(sizeof(ViewConstants) == 384);

	// std430 mirror of ObjectData in Onyx/Shaders/Include/Scene.glslh; one per visible renderable per frame.
	struct ObjectData // Verbatim Arch §13.3. Flags bits: Mirrored = 1, CastsShadows = 2, ReceivesShadows = 4
	{
		glm::mat4 World;
		glm::mat3x4 NormalWorld; // Inverse-transpose of World's 3x3, columns padded to vec4
		uint32_t EntityID = 0;   // Picking and debug views (entity index + 1; 0 = none)
		uint32_t Flags = 0;      // Mirrored (det < 0), CastsShadows, ReceivesShadows
		uint32_t Tint = 0;       // MeshRenderer.Tint as sRGB RGBA8
		uint32_t Padding = 0;
	};
	static_assert(sizeof(ObjectData) == 128);

	struct MaterialConstants // std140, set 1 binding 0
	{
		glm::vec4 BaseColorFactor;                                          //  0: linear RGB, alpha
		glm::vec3 EmissiveFactor; float MetallicFactor;                    // 16: linear × EmissiveStrength; 28
		float RoughnessFactor, NormalScale, OcclusionStrength, AlphaCutoff; // 32, 36, 40, 44
		uint32_t TexCoordSets, Flags, Padding0, Padding1; // 48: bit i = slot i uses TEXCOORD_1; Flags bit 0 = HasNormalTexture
		glm::vec4 UVTransforms[10];                                         // 64: slot i → rows 2i, 2i+1 (xyz)
	};
	static_assert(sizeof(MaterialConstants) == 224);

	struct DirectionalLightConstants // std140 array element
	{
		glm::vec3 Direction; float Illuminance; // World unit travel direction; lux
		glm::vec3 Color; int32_t ShadowIndex;   // Linear; 0 = uses the cascades, −1 = unshadowed
	};

	struct LightingConstants // std140, set 2 binding 0
	{
		DirectionalLightConstants DirectionalLights[MaxDirectionalLights]; //    0
		glm::mat4 CascadeShadowMatrices[4];                  //  128: world → (u, v, depth), standard Z
		glm::mat4 SpotShadowMatrices[MaxShadowedSpotLights]; //  384: world → atlas (u, v, depth), tile rect included
		glm::vec4 CascadeSplits, CascadeTexelSizes;          // 1408, 1424: far view depth; texel world size (m)
		glm::vec4 ShadowParams;  // 1440: ShadowDistance, blend band 0.1, depth bias, normal bias (shadowed sun)
		glm::vec4 ClusterParams; // 1456: tile width, tile height (px), slice scale, slice bias
		glm::vec4 ClusterRange;  // 1472: first-slice far (5 m), ClusterFar, FarClip, 0
		glm::vec4 Environment;   // 1488: cos and sin of −Rotation, Intensity (cd/m²), prefiltered mip count − 1
		glm::vec4 Background;    // 1504: linear BackgroundColor, ShowSkybox (1 or 0)
		glm::uvec4 Counts;       // 1520: directional, punctual, cascades, PCF kernel width
	};
	static_assert(sizeof(DirectionalLightConstants) == 32 && sizeof(LightingConstants) == 1536);

	struct PunctualLightConstants // std430, set 2 binding 1 (points: SpotScale 0, SpotOffset 1)
	{
		glm::vec3 Position; float Range;              //  0: world m; m
		glm::vec3 Direction; float SpotScale;         // 16: 1/max(1e-3, cos(inner) − cos(outer))
		glm::vec3 Intensity; float SpotOffset;        // 32: linear color × cd; −cos(outer)·SpotScale
		int32_t ShadowIndex; float ShadowTexelFactor; // 48: atlas tile or −1; 2·tan(outer)/tile (texel m per m)
		float ShadowDepthBias, ShadowNormalBias;      // 56
	};
	static_assert(sizeof(PunctualLightConstants) == 64);

	struct ExposureData // std430, set 2 binding 9; persistent per SceneRenderer
	{
		float Exposure, EV100, TargetEV100; // Pre-exposure in use; adapted EV100; last histogram target
		uint32_t Valid;                     // 0 until the first Automatic frame snapped to its target
	};
	static_assert(sizeof(ExposureData) == 16);

}
```

**Vertex input.** Locations follow NVRHI's attribute order (Rendering §1 #10).

| Stream | Attributes | Stride |
|---|---|---|
| 0 | `a_Position` RGB32_FLOAT | 12 B. Depth passes bind only this stream |
| 1 | `a_Normal` RGB32_FLOAT, `a_Tangent` RGBA32_FLOAT, `a_TexCoord0` and `a_TexCoord1` RG32_FLOAT, `a_Color` RGBA16_UNORM | 52 B, a multiple of 4 as MoltenVK requires |

`a_Color` is linear; RGBA16_UNORM is a mandatory vertex format (`rendering-refs/vulkan-docs/formats.adoc:3635`). Indices
are always `R32_UINT`, and cooked `.oxmesh` streams must match this layout byte for byte (§23).

## 5. Frame pass list (Rendering §11, adapted)

`s` is the effective MSAA count; W×H is the view size. NVRHI always uses LOAD/STORE (Rendering §1 #4), so "clear" means
an explicit `clearTextureFloat`/`clearDepthStencilTexture`. Every target is cleared before its first read.

| # | Pass | Kind | Writes: format, size (clear) | Reads | Sets | Skipped when |
|---|---|---|---|---|---|---|
| 1 | Upload | copy | VCBs; ObjectData, InstanceIndices, PunctualLights; ExposureData (Manual); line segments, UI quads, changed glyph pages | CPU | – | never (asset uploads and IBL bakes are submitted before it) |
| 2 | LightClusters | compute, 1 thread/cluster | ClusterMasks 3,456 × 8 u32 | lights, LightingConstants | local | no punctual light (masks cleared to 0) |
| 3 | ShadowCascades | depth-only × CascadeCount | ShadowCascades D32, Res² × CascadeCount layers (1.0) | caster runs | 0 (+1 Mask) | no shadowed directional light |
| 4 | SpotShadows | depth-only per tile | SpotShadowAtlas D32 AtlasRes² (1.0, once) | caster runs | 0 (+1 Mask) | no shadowed spot |
| 5 | DepthPrepass | raster, GREATER, write | SceneDepth D32, W×H ×s (0.0) | Opaque + Mask runs | 0 (+1 Mask) | never |
| 6 | DepthResolve | fullscreen, ALWAYS, write | ResolvedDepth D32, W×H 1x (max sample = closest) | SceneDepth `texture2DMS` | local | s = 1 (ResolvedDepth is SceneDepth) |
| 7 | GTAO | compute × 4 | ViewDepth R32F (5 mips), AOTerm R8_UINT × 2, Edges R8_UNORM | ResolvedDepth | local | AO off (2.8 binds the 1×1 placeholder 255) |
| 8 | OpaqueLit | raster, EQUAL, no write | SceneColor RGBA16F, W×H ×s (0) | all of set 2 | 0, 1, 2 | debug view (the DebugView pass runs instead) |
| 9 | Sky | fullscreen at z = 0, EQUAL | SceneColor | PrefilteredCube mip 0, or BackgroundColor | 0, 2 | never |
| 10 | Transparent | raster back-to-front, GEQUAL, no write, premultiplied | SceneColor | set 2 except AO | 0, 1, 2 | no Blend item |
| 11 | ColorResolve | fullscreen | HDRColor RGBA16F, W×H 1x | SceneColor `texture2DMS` | local | s = 1 (HDRColor is SceneColor) |
| 12 | AutoExposure | compute × 2 | Histogram 256 × u32 → ExposureData | HDRColor, ResolvedDepth | local | Manual exposure; debug view |
| 13 | Bloom | raster, 6 down + 5 up | BloomChain RGBA16F ⌈W/2⌉×⌈H/2⌉, 6 mips | HDRColor | local | BloomIntensity = 0; preset off; debug view |
| 14 | Tonemap | fullscreen | ViewportColor RGBA8_UNORM W×H (sRGB-encoded, dithered, alpha 1) | HDRColor, BloomChain | local | never |
| 15 | DebugLines | raster, 6 vertices/segment | ViewportColor; ResolvedDepth read-only | RenderScene.DebugLines | 0 + 1 | no lines, or `DrawDebugLines` false |
| 16 | Overlays | `IOverlayPass::Render`, registration order | ViewportColor; overlays' own targets | §14 | 0 (+1) | none registered |
| 17 | ScreenUI | raster, premultiplied, alpha writes masked | ViewportColor | UI quads, glyph pages, UI textures | local | no element, or `DrawScreenUI` false |
| 18 | Present | `Renderer::Blit` (player) / `ImGui::Image` (editor) | swapchain image, B8G8R8A8_UNORM or R8G8B8A8_UNORM | ViewportColor | local | outside `SceneRenderer` |

- **No camera.** `HasCamera = false` skips passes 1–16 and clears ViewportColor to (0, 0, 0, 1). The player's error
  screen uses this path.
- **Pass names are data.** `GetFramePassNames()` (a read-only accessor that WP 10.0 adds by amendment) returns the
  table's names in order; the Feature Test harness reads it as the `Render:<Pass>` universe of `FeatureMatrix.json`
  (Arch D93, Testing.md §6.3), so a new pass fails the feature-matrix gate until a test of its behaviour is named.
- **Persistent targets** use `keepInitialState` with ShaderResource as the initial state, so ImGui, readback and tests
  always see a known state. A resize recreates targets but keeps pipelines.
- **Shadow maps** are allocated on first need. Until then, set 2 binds 1×1 placeholders at depth 1.0.
- **Memory** at 1080p, High, s = 4: SceneColor 66 MB, SceneDepth 33 MB, CSM 64 MB, spot atlas 64 MB, everything else
  about 60 MB.

## 6. GPU assets and submission

- **First-use order** (Arch §14). Each Render resolves the environment first. It then walks `Meshes` in order, taking
  each mesh, its material and the material's textures in slot order. UI textures and glyphs follow, in UI order. An
  `AssetHandle` gets a dense ID for sort keys on first use; IDs are never reused within a `Renderer`.
- **Cache entries.** `RenderMesh`: two vertex buffers, a u32 index buffer, submesh ranges, local AABBs. `RenderTexture`:
  every cooked CPU mip, as SRGBA8, RGBA8 or RGBA16 UNORM. `RenderMaterial`: a static constant buffer, plus one immutable
  binding set per anisotropy value in use. Samplers, cached by (WrapU, WrapV, Filter, MaxAnisotropy).
- **Uploads.** Uploads are recorded on a short-lived command list submitted before the frame's own, because upload
  managers never shrink (RHI §3.4). Static resources then get `setPermanent*State` (Rendering §1 #5).
- **Reload.** An `AssetManager` listener runs at frame end (Arch §9.3) and drops the entry and its dependents: a
  texture's materials, an environment's IBL entry. The next use recreates them; NVRHI keeps in-flight sets alive.
  Generation counters tell each SceneRenderer when to rebuild set 2.
- **Items.** A non-finite `World` skips the item, with one warning per EntityID. An item is Mirrored when det(World₃ₓ₃)
  < 0. Culling tests the world AABB against the camera, each cascade box extended toward the light, and each spot
  frustum.
- **Sort keys** (64-bit, Rendering §10). Opaque and Mask: [bucket 4 | pipeline 12 | material 16 | mesh 16 | depth 16,
  front to back]. Blend: [bucket 4 | depth 32, back to front | material 14 | mesh 14]. The pipeline ID encodes the
  variant, the cull mode and Mirrored (`frontCounterClockwise = false`). Items are sorted as (key, index in `Meshes`)
  pairs, which gives a total order.
- **Instancing.** Consecutive items with identical pipeline, material, mesh and submesh become one `drawIndexed`
  (instanceCount = run length, startInstanceLocation = first slot). Identity is compared directly, not through key bits.
  `InstanceIndices` holds [main opaque | main transparent | cascades | spot tiles], and the vertex shader reads
  `ObjectData[InstanceIndices[gl_InstanceIndex]]`.
- **Light limits** (per view; one warning per SceneRenderer and kind). Directional: the first 4. The first of those with
  `CastShadows` gets the cascades. Punctual: each light's bounding sphere is frustum-culled. For a spot of range R and
  outer angle θ ≤ 45°, the sphere has radius R/(2cos θ), centered R/(2cos θ) along the axis; otherwise radius R·sin θ,
  centered R·cos θ along the axis. Survivors are sorted by (distance to the sphere, RenderScene index), and the first
  256 are kept. Shadowed spots: kept spots with `CastShadows`, nearest first, one tile each, at most 16.
- **Determinism** (Rendering §12). On one device, identical inputs give identical commands and pixels. This follows
  from the rules above: no float atomics, fixed noise, a static dither, a total-order sort and first-use creation.

## 7. Materials and shading (Rendering §3)

| Slot | Space | Null slot binds | Load error or wrong color space |
|---|---|---|---|
| BaseColor | sRGB | `White` | `Checker` (Arch §9.4 error fallback) |
| MetallicRoughness (G roughness, B metallic), Occlusion (R) | Linear | `White` | `White` |
| Normal | Linear | `FlatNormal`, and `Flags.HasNormalTexture` = 0 skips normal mapping, so the normal is exactly unperturbed (Assets.md §7.1; sampling (128, 128, 255) would tilt it by about 0.3°) | `FlatNormal`, flag cleared |
| Emissive | sRGB | `White`: an undefined emissive texture samples 1.0 (`gltf-spec/Specification.adoc:2772`; Arch §9.4). Black would keep a factor-only emissive material dark | `White` |

- **Constants.** `BaseColor.rgb` and `Emissive` are linearized once with the exact EOTF (D15); alpha stays linear.
  `EmissiveFactor = linear(Emissive) × EmissiveStrength`. UV rows implement T·R·S
  (`gltf-spec/KHR_texture_transform.md:35-44`) with θ = radians(Rotation): Row0 = (cos θ·Sx, −sin θ·Sy, Ox), Row1 = (sin
  θ·Sx, cos θ·Sy, Oy). Each fallback for a texture in the wrong color space logs one warning naming the material, the
  slot, the texture and the fix, for example "set ColorSpace = Linear in its import settings"; a texture that fails to
  load is logged only by `GetOrFallback`, once per handle (Assets.md §6).
- **Variants** (sidecar, ≤ 8, Arch §13.4): lit {Opaque, Mask, Blend} × {Lit, Unlit}; depth {Opaque, Mask}. Cull Back,
  or None if `DoubleSided`; `frontCounterClockwise = !Mirrored`. Mask uses alpha-to-coverage at s > 1, with alpha
  sharpened to `(a − cutoff)/max(fwidth(a), 1e-4) + 0.5`, and `discard` at s = 1. The prepass and the lit pass both
  apply it, so coverage matches. Blend uses `One, OneMinusSrcAlpha` and outputs `((lit + emissive)·a, a)`.
- **Surface.** Base color = factor × texture × COLOR_0 × Tint. The tint's RGB is EOTF-decoded and its alpha multiplies
  alpha. Opaque forces alpha to 1. BRDF, glTF Appendix B: GGX D, height-correlated Smith V, Schlick F with f0 =
  mix(0.04, baseColor, metallic). Lambert diffuse, weighted by (1 − F) for punctual lights and by (1 − E) for IBL.
  Multiscatter: `Fr *= 1 + f0·(1/dfg.y − 1)`. Perceptual roughness ≥ 0.045. Specular AA:
  `α² = saturate(α² + min(0.3·(|dFdx n|² + |dFdy n|²), 0.2))` on the geometric normal.
- **Normal mapping** (MikkTSpace), skipped when `HasNormalTexture` is 0. N goes through `NormalWorld` and T through
  `World`; neither is normalized. `B = w·cross(N, T)` with `w = tangent.w·sign(det World)`.
  `n = normalize(t.x·T + t.y·B + t.z·N)` with `t = (rgb·2 − 1)·(NormalScale, NormalScale, 1)`. Back faces negate T, B
  and N.
- **Lights.** Point and spot: `I·max(min(1 − (d/r)⁴, 1), 0)/d²`. Spot cone:
  `t = saturate(cosθ·SpotScale + SpotOffset)`, applied as `t²`. Directional: `E·NoL`. Shadows scale direct light
  only, and are skipped when `ReceiveShadows = false`.
- **Indirect light** (§9). `diffAO = min(1 + strength·(occ − 1), gtao)`. Lagarde specular occlusion with the
  multi-bounce fit. Horizon fade `h = min(1 + dot(R, N_geom), 1)`, `spec *= h²`. Occlusion never touches direct
  light.
- **Output** = (direct + indirect)·Exposure + emissive. Unlit outputs the base color only, so Emissive and Unlit are
  exposure-independent. The value is clamped to ≤ 65,000, and NaN/Inf becomes 0 through a bit-pattern test (§20).

## 8. Light clusters (Rendering §2)

- **Grid.** 16 × 9 tiles (⌈W/16⌉ × ⌈H/9⌉ px) by 24 slices. Slice 0 is [near, 5 m]. Slices 1–23 are exponential up to
  ClusterFar = min(500 m, FarClip): `slice(z) = z < 5 ? 0 : min(23, 1 + floor(log2(z/5)·23/log2(ClusterFar/5)))`.
  Orthographic views use the same slicing. When FarClip ≤ 5 m, everything falls in slice 0.
- **Refinement.** For culling only, slice 23 extends to FarClip. Lights beyond 500 m are then culled coarsely instead of
  being lost.
- **Masks.** 256 bits (8 × u32) per cluster, 110,592 B in total. One compute thread per cluster tests each light sphere
  against the cluster's view-space AABB, built from the inverse projection. No atomics.
- **Lookup.** A fragment finds its cluster from `gl_FragCoord` and view depth, then walks the mask words with `findLSB`.
  `Submission/ClusterGrid` is the CPU reference and uses the same math.

## 9. Image-based lighting (Rendering §4)

| Product | Format, size | Method |
|---|---|---|
| Source cube (transient) | RGBA16F; face = clamp(equirect width/4, 32, EnvironmentSourceSize); full mips | Compute, 2×2 supersampled equirect lookups. Box-filtered mips (NVRHI has no blit). Values ≤ 65,504; NaN → 0 |
| Prefiltered cube | RGBA16F; min(EnvironmentPrefilterSize, source)²; mips = min(6, log2 size + 1) | Mip 0 copies the matching source mip and doubles as the sky. Mip i uses r = i/(mips − 1) and `EnvironmentSamples` Hammersley GGX samples, N = V = R. Filtered importance sampling: `lod = max(0.5·log2(Ωs/Ωp) + 1, 0)` |
| Irradiance cube | RGBA16F 32² | Exact cosine convolution of the 32² source mip, weighted by texel solid angle |
| DFG LUT | RG16F 128², 512 samples | Built in `Renderer::Create`: x = ∫Fc·DV, y = ∫DV |

- **Mapping.** `u = 0.5 + atan2(d.z, d.x)/2π`, `v = acos(d.y)/π`, with v = 0 at the top (Blender's convention in
  Y-up). Cube faces invert the Vulkan face table. `Environment/CubeMapping.h` is the CPU mirror the tests use.
- **Lookup.** `lod = perceptualRoughness·(mips − 1)`, `E = mix(dfg.xxx, dfg.yyy, f0)`. Diffuse:
  `irradiance(N)·diffuseColor·(1 − E)·diffAO`. Specular: `prefiltered(R, lod)·E·energyComp·specAO`. Both are scaled
  by Intensity × Exposure. Lookup directions are rotated by −Rotation about +Y. A null map uses a 32² constant cube of
  linear AmbientColor.
- **Sky.** Samples `PrefilteredCube` at LOD 0 (linear-clamp sampler), × Intensity × Exposure. `ShowSkybox = false`
  writes linear BackgroundColor without Exposure. In a pre-exposed target this is the exposure-independent value
  (Arch §13.1–§13.2), equivalent to "divided by exposure" when exposure is applied in the tonemap. Orthographic views
  see the environment along the view axis.
- **Cache** (in memory, in `Renderer`). Key: the map handle (or the AmbientColor bits), source size, prefilter size and
  sample count. The bake runs on first use, ahead of the frame's commands. The source cube is freed afterwards. Entries
  are freed after 120 `BeginFrame`s without use, or on asset reload. No disk cache (Rendering §4).

## 10. Shadows (Rendering §5)

- **Cascades.** The first shadowed directional light gets CascadeCount layers of CascadeResolution² D32, in standard Z
  (clear 1, LESS). NVRHI comparison samplers are LESS (Rendering §1 #2). The cascades are drawn with the prepass
  shaders and each cascade's own ViewConstants. Splits follow PSSM with λ = 0.75 over [NearClip, `ShadowDistance`].
- **Stable fit.** Each cascade is fitted as follows. The bounding sphere of the slice's 8 corners: centre = their mean,
  radius = the largest distance rounded up to 1/16 m. An ortho 2r × 2r projection, with the light-space centre snapped
  to 2r/res. The near plane is pulled back to the light-space minimum of caster AABBs that intersect the extruded box;
  far = the sphere's far side. `depthClipEnable = true` throughout, with no pancaking (Rendering §1 #3).
- **Selection.** The cascade is chosen by view depth. The last 10 % of each cascade blends with the next, each sample
  with its own normal offset. Shadows fade out over the last 10 % of `ShadowDistance`.
- **Bias (refinement).** Applied at the receiver in `Shadows.glslh`, before projection:
  `p' = p + N_g·(NormalBias·t·sinθ) + L·(DepthBias·t·min(tanθ, 10))`. t is the texel world size at p: 2r/res for
  a cascade, view distance × `ShadowTexelFactor` for a spot. θ is the angle between N_g and L. Casters render with no
  raster bias. NVRHI only enables depth bias when the integer `depthBias` ≠ 0
  (`nvrhi/src/vulkan/vulkan-graphics.cpp:327`), and bias is static pipeline state. Per-light `ShadowDepthBias`
  (Arch §10.3) would therefore need one pipeline per value.
- **Filter.** Gather-based tent PCF of support k ∈ {3, 5, 7} texels, chosen by preset: the shadow term at a sample
  position u (in texels) is Σ w(i)·w(j)·cmp(i, j) over the texels whose centres lie within k/2 of u on each axis, with
  the separable tent w(x) = max(0, 1 − |x − u|/(k/2)) normalized to sum 1, evaluated with ((k + 1)/2)² compare gathers
  (3×3: 4, 5×5: 9, 7×7: 16). Weights come from the sub-texel position, so no FILTER_LINEAR support is needed (Rendering
  §1 #12). **Softness, stated:** across a straight caster edge on a receiver perpendicular to the light, the shadow
  term follows the tent's cumulative distribution, whose 10–90 % width is 2·(1 − √0.2)·(k/2) ≈ 0.553·k texels: **1.66,
  2.76 and 3.87 shadow texels** for 3×3, 5×5 and 7×7 (t world metres per texel, below). No contact hardening (PCSS is a
  v1 non-goal, Arch §1).
- **Numeric tests** (`gpu`, WP 7.1, Arch D77; each reads the shadow term as the ratio of the HDR target
  (`GetHDRColor`) of a render with shadows to one without, a white Lambert receiver lit by the one light only, no
  environment, manual exposure, `Tonemap None`): (1) **no acne**: a receiver plane without other casters, lit at
  normal incidence and at 80°, has no pixel below 0.999 in any cascade, in every blend band, and in a spot tile; (2)
  **no peter-panning**: a box resting on the receiver under a 45° light casts a shadow whose first pixel below 0.5 lies
  within one texel world size t of the box's base edge; (3) **penumbra width**: a thin plate with a straight edge
  aligned with the shadow-map axes gives 10–90 % widths within ±0.5 texel of the three stated values, strictly
  increasing with k. Goldens then document appearance only.
- **Spot lights.** A SpotAtlasResolution² atlas of (atlas/tile)² = 16 tiles, assigned nearest-first and cleared once per
  frame. Each tile: perspective, fov = 2·OuterConeAngle, near 0.1 m, far = Range, standard Z. Same PCF, with its own
  viewport and scissor.
- **Casters.** Opaque and Mask items with `CastShadows` cast; Mask casters use `discard`. Blend items never cast. A
  shadowed light with no casters still clears its maps.

## 11. GTAO (Rendering §6; the XeGTAO algorithm in Onyx GLSL)

- **Passes** (full resolution, 8×8 groups): (1) PrefilterDepths: ResolvedDepth to linear R32F, 5 mips. (2) MainPass: AO
  term (R8_UINT) and edges (R8_UNORM). (3) Two depth-aware 5×5 Denoise passes, ping-ponging into `u_AmbientOcclusion`.
- **Settings.** Slices × steps come from the preset; radius = `AmbientOcclusionRadius`. Multiplier 1.457, falloff 0.615,
  distribution power 2.0, final power 2.2, depth-MIP offset 3.30. `NoiseIndex` = 0 because there is no TAA. Normals are
  reconstructed from depth.
- **Orthographic views (refinement).** Reconstruction drops the perspective multiply, and the view vector is (0, 0, 1).
  XeGTAO assumes perspective, but top-down puzzle cameras need ortho.
- **Use.** AO scales indirect light only, via `min(materialAO, gtao)`. Transparent passes ignore it, and
  `PostProcess.AmbientOcclusion = false` skips it.
- **Numeric tests** (`gpu`, WP 7.2, Arch D77; each reads visibility as the ratio of the HDR target of an AO-on render to
  an AO-off render of a white Lambert scene lit only by a constant environment): (1) a flat plane facing the camera and
  one tilted 60° have visibility ≥ 0.98 at every pixel, in perspective and orthographic views (no false
  self-occlusion from the reconstructed normals); (2) a 90° corner and a box on a plane, both analytic, match a CPU
  brute-force reference (cosine-weighted visibility within `AmbientOcclusionRadius`, 4,096 rays per evaluated pixel,
  with XeGTAO's falloff, multiplier and final power applied so both sides use the same units) with a mean absolute error
  ≤ 0.06 and a 95th percentile ≤ 0.12, excluding pixels within 2 px of a depth discontinuity; (3) with
  `AmbientOcclusion = false` the term is exactly 1. WP 7.2 may tighten these tolerances after measuring, never loosen
  them without a `docs/Decisions.md` entry.

## 12. HDR, exposure, bloom, output, MSAA (Rendering §7)

- **Exposure.** `E = 1/(1.2·2^(EV100 − ExposureCompensation))`. Manual: the CPU writes ExposureData every Render,
  and lighting reads `u_Exposure` (pre-exposure). Emissive, Unlit, background, debug views, lines, overlays and UI are
  exposure-independent.
- **Automatic exposure.** Histogram: 256 bins of log2 absolute luminance (luminance(HDR)/E). Bins 1–255 span [−13, 22],
  matching the EV100 field range −10..25. Bin 0 takes luminance < 2^−13 and, with the skybox hidden, background pixels
  (depth 0). Those are exposure-independent and would bias the result. L = mean of the 10–90 % band. Target =
  log2(L·100/12.5), clamped to [AutoExposureMinEV100, AutoExposureMaxEV100]. Adaptation:
  `EV += (target − EV)·(1 − e^(−dt·k))`, k = 3/s brightening and 1/s darkening, dt = `RenderView.DeltaTime`. The
  first Automatic frame starts at `PostProcess.EV100` and snaps to its target (`Valid` = 1). The result feeds the next
  frame's pre-exposure, with no CPU readback. Integer shared-memory atomics keep it deterministic.
- **Bloom** (CoD:AW). Six levels, ½ to 1/64. Downsample: 13-tap, with a Karis average on the first level. Upsample: 3×3
  tent, blended additively. Tonemap applies `mix(hdr, bloom, BloomIntensity)`.
- **Tonemap.** `PBRNeutral` (Khronos; compression start 0.76, desaturation 0.15), `AgX` (Filament), or `None` (clamp).
  Then the exact OETF and a ±1 LSB TPDF dither from interleaved gradient noise of the pixel coordinate. The dither is
  static (no frame index). Alpha is 1.
- **MSAA.** s ∈ {1, 2, 4, 8} after clamping (lavapipe supports 1, 4, 8). ColorResolve weights pre-exposed samples by
  `w = 1/(1 + luma)` and inverts the weighting afterwards. DepthResolve keeps the max sample, which is the closest
  in reverse-Z. Both resolves are skipped at 1x.
- **Present.** Never `copyTexture` RGBA into a BGRA swapchain. The player uses `Renderer::Blit`, a fullscreen triangle
  with `texelFetch` at equal size and linear filtering otherwise. The editor uses `ImGui::Image`.

## 13. Text and UI (Rendering §9, Arch §10.3)

- **Glyphs.** Rasterized by `stbtt_GetGlyphSDF` at 48 px, with padding 6, onedge 128 and pixel_dist_scale 128/6
  (`stb/stb_truetype.h:965`). Stored in R8_UNORM 1024² pages, at most 4 per font. An Onyx shelf packer (next-fit, 1 px
  gutter) places glyphs in first-use order. ASCII 0x20–0x7E and Latin-1 0xA0–0xFF are prebaked at font load; other
  glyphs are added on demand. A codepoint the font lacks draws glyph 0. Once the pages are full, new glyphs draw as
  U+FFFD, with one warning per font. A changed page is re-uploaded whole in pass 1, because `writeTexture` writes whole
  subresources (RHI §8.2).
- **Shading.** `a = saturate((d − t)/fwidth(d) + 0.5)`. Fill edge: t = 128/255. Outline edge: t −
  OutlineWidth·48·(128/6)/255. The 0.12 em outline cap keeps the outline edge ≥ 0.02, inside the 6 px padding. Fill is
  composited over outline, premultiplied.
- **Color.** UI blends in sRGB-encoded space, like ImGui. Samples are re-encoded with the OETF; colors stay sRGB.
  Blending is `One, OneMinusSrcAlpha` with alpha writes masked, so screenshots stay opaque.
- **Batching.** Quads are emitted in UI order. A vertex is 32 B: pixel position, UV, sRGB RGBA8 fill and outline,
  outline threshold, mode. A batch breaks on each texture change; solid images bind `White`. Beyond 262,144 quads per
  frame, the rest are dropped with one warning.

## 14. Debug lines, overlay contract, debug views

- **DebugLines.** Each segment uses 6 vertices: it is clipped to the near plane and expanded into a 1.5 px quad with
  analytic edge AA. Lines are depth-tested GEQUAL against ResolvedDepth. X-ray adds a second draw with LESS at 30 %
  opacity. Colors are sRGB.
- **IOverlayPass contract.** (1) Overlays run after Tonemap and DebugLines and before ScreenUI, inside the
  SceneRenderer's command list. The target is ViewportColor, and ResolvedDepth is attached read-only (DepthRead,
  sampleable, Rendering §1 #14). (2) An overlay may bind `ViewBindings` (set 0) and material sets (set 1), and redraw
  any `Items` entry with `DrawItem`. Shaders read `ObjectData[InstanceIndices[gl_InstanceIndex]]`, including `EntityID`.
  (3) An overlay may own, render and copy to staging its own targets: a selection mask (R8_UNORM), and picking
  (R32_UINT with its own D32, 1x, scissored to 5×5). It never writes the SceneRenderer's other targets. (4) Overlay
  pipelines follow Arch §13.3: View in set 0, own resources or a material set in set 1, at most one push-constant item.
  The editor's selection mask and picking pass draw Opaque and Blend items with View only and Mask items with View plus
  `OverlayDrawItem::MaterialBindings`, alpha-tested like the prepass, so cut-outs outline and pick exactly; picking
  writes `EntityID` = EnTT entity index + 1 (`Scene::GetEntityIndex`; readback ring in Editor.md).
- **Debug views** (Arch §13.5, WP 7.4). `Debug/DebugView` (variants Opaque and Mask; sets 0–2) replaces OpaqueLit and
  Transparent. Blend items are drawn opaque, with GEQUAL and no depth write. The sky is black. Tonemap is `None`, with
  no bloom and no auto exposure. Every value v except BaseColor is written as EOTF(v), so the displayed value is v.

| View | Output |
|---|---|
| BaseColor / Normals | Linear base color after tint / world normal after mapping × 0.5 + 0.5 |
| Roughness / Metallic / AmbientOcclusion | Perceptual roughness after the floor / metallic / `min(materialAO, gtao)` |
| ShadowCascades / LightClusters | Cascade color (red, green, blue, yellow; gray beyond) × shadow / cluster light count, black at 0 to white at ≥ 32 |
| Wireframe | Lit image plus every visible item drawn white with `fillMode = Wireframe`; needs `fillModeNonSolid` |

## 15. Quality presets, caps, stats, budgets

| Setting | Low | Medium | High (default) | Test (lavapipe goldens) |
|---|---|---|---|---|
| MSAA / max anisotropy | 1 / 1 | 4 / 4 | 4 / 8 | 4 / 1 |
| Cascades × resolution / PCF | 2 × 1024² / 3×3 | 3 × 2048² / 5×5 | 4 × 2048² / 7×7 | 2 × 512² / 3×3 |
| Spot atlas / tile (16 tiles) | 1024² / 256² | 2048² / 512² | 4096² / 1024² | 1024² / 256² |
| GTAO slices × steps / denoise passes | 1×2 / 2 | 2×2 / 2 | 3×3 / 2 | 2×2 / 2 |
| Bloom | off | on | on | on |
| IBL source / prefilter / samples | 256² / 128² / 64 | 512² / 256² / 128 | 1024² / 512² / 256 | 128² / 128² / 64 |
| Irradiance; DFG LUT | 32²; 128², 512 samples | same | same | same |

- **PCF kernels.** High uses 7×7, so every kernel belongs to a preset. Medium keeps Rendering §5's 5×5 default. The 7×7
  cost is checked against the Phase 7 budget.
- **Capability gating.** The preset comes from `ProjectSettings`, with the player's user override (Arch §15).
  `ClampToCapabilities` then checks these `GraphicsCapabilities` (Design/RHI.md): sample counts for RGBA16F, D32 and the
  framebuffer (a request becomes the highest count the masks report at or below it); `samplerAnisotropy` and its maximum
  (a request becomes at most `maxSamplerAnisotropy`); `fillModeNonSolid`; `maxImageDimension2D` (at least 4096 by spec);
  `timestampValidBits`. The pipeline registry lists exactly the sample counts the presets reach after clamping (1 and 4
  in v1's table), and `PrewarmAll` skips any the device lacks (RHI.md §7.2). lavapipe reports 1/4/8 and anisotropy 16 in
  Mesa main (`rendering-refs/mesa/lvp_device.c:81-82, 1055`) but only 1/4 in older releases, so device tests read the
  masks instead of hard-coding counts.
- **Stats.** Each pass has a `beginMarker` and a timer scope from the device-wide `GPUTimerPool` (Arch D60), named
  `<Output>/<Pass>`; each `SceneRenderer`'s `RendererStats` lists its own scopes. The timers are polled when their frame
  slot returns, so reading never blocks; a scope beyond the frame slice's 256 is untimed and counted, never an error, so
  any number of outputs (editor scene and game views, screenshots) share one device. `renderer.get_stats` returns
  `RendererStats` with PascalCase keys (D14), for example `{"TimingFrame": 1180, "TimersAvailable": true,
  "GPUTotalMilliseconds": 5.9, "Passes": [{"Name": "OpaqueLit", "GPUMilliseconds": 2.1}, …], …}`.

| Budget group (Rendering §13) | Passes | Budget (1080p High, RX 9070 XT) |
|---|---|---|
| Shadows / Prepass / GTAO | 3–4 / 5–6 / 7 | 1.5 / 0.5 / 0.6 ms |
| Lit / Post | 2, 8–10 / 11–17 | 3.0 / 0.7 ms |
| Median GPU frame over 600 frames | all | ≤ 6.3 ms |

**Perf project** (`Tests/Perf/`, WP 7.4). The scene has the Outdoor HDRI, a shadowed sun, 64 point lights and 8 shadowed
spot lights, ≥ 2,000 mesh instances over ≥ 100 materials, Blend items and 2 UIText elements. Run
`OnyxPlayer --project $TMP/perf --gpu discrete --frames 600 --report $TMP/perf.json`; it writes per-pass
medians, which are recorded in `docs/Performance.md`.

## 16. RenderSceneBuilder (Runtime) contract

```cpp
namespace Onyx {

	// Interpolated world pose of a dynamic body owner (Arch §5 step 6, Sim §5.1), computed once per frame by the
	// runtime in scene order; presentation only, never written to the ECS. Frozen in WP 6.0 (Runtime.md §10).
	struct PresentationPose
	{
		Entity Owner;
		glm::vec3 Translation = { 0.0f, 0.0f, 0.0f };
		glm::quat Rotation = { 1.0f, 0.0f, 0.0f, 0.0f };
	};

	// Rendering and audio world matrix of one entity: the nearest ancestor-or-self pose replaces that entity's world
	// translation and rotation (world scale kept) and descendants re-derive through their local transforms; without a
	// pose, WorldTransformComponent. Reads only. The builder applies the same rule in its single depth-first pass.
	glm::mat4 GetPresentationWorld(const Scene& scene, std::span<const PresentationPose> poses, Entity entity);

	struct RenderSceneBuildOptions
	{
		uint32_t ViewportWidth = 0, ViewportHeight = 0; // px; UI layout target
		float UIReferenceHeight = 1080.0f;              // ProjectSettings UI.ReferenceHeight
		std::span<const PresentationPose> Poses;        // Runtime scenes with interpolation; empty for edit scenes
		const DebugDrawList* DebugLines = nullptr;      // Copied into RenderScene::DebugLines
		bool IncludeScreenUI = true;                    // False for the editor's scene view
	};

	// Reads a Scene (edit or runtime) into a RenderScene; never modifies the scene. Main thread only.
	class RenderSceneBuilder
	{
	public:
		RenderSceneBuilder(AssetManager& assets, FontLibrary& fonts);

		// Clears outScene, keeping capacity. Build once per view: the UI layout depends on the viewport size.
		void Build(const Scene& scene, const RenderSceneBuildOptions& options, RenderScene& outScene);
		// The first active Camera with Primary = true in scene order, as a view of width × height; nullopt if none.
		std::optional<RenderView> FindGameView(const Scene& scene, uint32_t width, uint32_t height,
			std::span<const PresentationPose> poses = {}) const;
	};

}
```

1. **World matrices.** One depth-first pass in scene order computes parent world × local, using Scene's `Transform`
   matrix helper. An entity with a `PresentationPose` takes the pose's translation and rotation with its world scale,
   and its children inherit it (`GetPresentationWorld` gives the same matrix for single lookups: audio, cameras).
2. **Skipped:** entities inactive in the hierarchy (Arch §10.2); `MeshRenderer` or UI elements with
   `Visible = false`; empty `UIText.Text`; a null `Mesh`, with one warning per entity. A `Mesh` that fails to load
   renders as the empty-mesh fallback of `GetOrFallback`, which alone logs it, once per handle (Assets.md §6).
3. **Meshes.** One `MeshInstance` per submesh, in scene order and then submesh order. This order is the renderer's sort
   tie-break. Material i is the first that loads of: `Materials[i]` (when non-null), the submesh's own material, and
   `Builtin/Materials/Default`; one that fails to load is logged only by `GetOrFallback`, once per handle (Assets.md
   §6). `EntityID` = entity index + 1. `Tint`, `CastShadows` and `ReceiveShadows` are copied.
4. **Lights.** Every active light, in scene order. Direction = normalized world −Z, position = world translation, values
   as authored. The renderer applies the limits (§6).
5. **Environment and PostProcess.** The first active one in scene order; when absent, the component defaults
   (Arch §10.3).
6. **Camera.** Rigid world transform, interpolated when applicable. Without a Primary camera, the caller renders with
   `HasCamera = false` (UI only) and logs one warning per scene.
7. **UI.** Scale: s = ViewportHeight / UIReferenceHeight. Size: UIImage = `Size`·s. UIText = the `TextLayout` result at
   `FontSize`·s with its `Alignment`; `OutlineWidth` is copied. Top-left corner = `Anchor` ⊙ (W, H) + `Position`·s −
   `Pivot` ⊙ size. A stable sort by `SortOrder` keeps scene order for ties. Glyph origins are offset by the rect.
8. **Determinism.** The output depends only on the scene, the assets and the options. No unordered container is iterated
   (Arch §14).

## 17. Invariants

1. The Renderer includes only Core, Platform, RHI and Asset (Arch §4), and never reads the ECS (D9).
2. RenderScene colors are sRGB-encoded. Each is linearized exactly once, with the exact EOTF, when constants are filled.
3. Per-frame uploads happen only in pass 1.
4. Binding sets are created only at load, at resize or when the environment changes, and every set cache evicts
   (Arch §13.3).
5. Shadow maps live only in set 2, and set 2 is never bound while they are render targets.
6. HDR values are finite and ≤ 65,000.
7. `ObjectData[i]` belongs to `RenderScene::Meshes[i]`.
8. One Render per SceneRenderer per `BeginFrame`.
9. VCB `maxVersions` is 128 for ViewConstants (≤ 21 writes per Render × (MaxFramesInFlight + 1), RHI §4.1) and 8 for
   LightingConstants.
10. Every NVRHI resource has a `debugName` and every pass a `beginMarker` (Arch §13.5).

## 18. Threading

All renderer types are main-thread only (Arch §6, D3). Recording and submission go through one graphics queue via
`GraphicsDevice::Execute` (RHI.md R4). Reload callbacks arrive at frame end, on the main thread. Nothing in the renderer
starts a thread, and only the RHI validation sink is thread-safe.

## 19. Error handling (Arch §7)

| Condition | Behaviour |
|---|---|
| Missing or unreadable SPIR-V at `Renderer::Create` | `Result` error (GPUError, file named); the player exits 3 (Arch §15). Layout mismatches are caught by the reflection test |
| Asset missing, of the wrong type, or failing to load | Fallback (§7, §16); one log line per handle from `GetOrFallback` (Assets.md §6): a warning when missing, an error otherwise |
| Non-finite item or camera matrix | Item skipped, or the `HasCamera = false` path; one warning per entity |
| > 4 directional, > 256 punctual, or more shadowed spots than tiles | First 4 / nearest 256 / nearest that fit; one warning per SceneRenderer and kind |
| Glyph pages full, invalid UTF-8, or unloadable font | U+FFFD, replacement character, or `Builtin/Fonts/Default`; one warning each for the first two, and for a font one log line per handle from `GetOrFallback` (Assets.md §6) |
| `Width` or `Height` is 0 | Nothing is recorded; ViewportColor keeps its last image |
| Settings beyond the device caps | Clamped; one info line per adjustment |
| Programmer error: closed command list, a second Render in a frame, a double `AddOverlay` | `OX_CORE_ASSERT` |
| NVRHI error (e.g. VCB exhaustion) or validation message | Validation sink; fails every test (Arch §16.2) |
| Device loss | Fatal (Arch §7) |

## 20. Platform notes

| Platform | Notes |
|---|---|
| All | Vulkan 1.3 plus `shaderStorageImageExtendedFormats` (R8 storage, Arch §1). No wide lines, geometry shaders, depth clamp or `VK_EXT_depth_clip_enable` (Rendering §1 #3, #10). Cubes are written in compute through 2D-array views |
| macOS (MoltenVK 1.4.2) | Fast math is on by default (`MVK_CONFIG_FAST_MATH_ENABLED` = 2, Rendering §1 #13), so NaN/Inf rejection uses `floatBitsToUint` tests, never `isnan`. `mipBias` stays 0 (RHI §7). Sample counts come from the caps. Invariance and comparison samplers are honoured |
| Windows | No renderer-specific code. The swapchain may be BGRA or RGBA, and `Blit` handles both. UI scales with viewport height, not with DPI |
| Linux | Goldens run on lavapipe (`LP_NUM_THREADS=4`) in Mesa-pinned CI (Arch §16.3). Performance is measured on RADV |

## 21. Exposure to the editor, Lua and automation

- **Editor.** One SceneRenderer per output (scene view, game view, screenshots), all sharing one `Renderer`. The scene
  view registers the Editor.md overlays. Outputs are displayed with `ImGui::Image`. Entity icons are ImGui glyphs and
  are CPU-picked first (Arch §13.5).
- **Automation.** Handlers come from WPs 6.5, 7.4, 8.4 and 11.2; schemas are in Automation.md. `viewport.screenshot`
  renders offscreen at any size, then writes a PNG through RHI staging and a Core `Image`. The Game source uses
  `FindGameView` and includes UI; the Editor source uses the editor camera and includes the requested overlays: the grid
  through the editor's `GridOverlayPass` (6.5), colliders and physics bodies as debug lines (8.4; Arch D85).
  `viewport.pick` uses the picking overlay. `renderer.get_stats` returns `RendererStats`. `renderer.set_debug_view` sets
  `RenderSettings::View`. It returns `Unsupported` for Wireframe without `fillModeNonSolid`. A headless editor creates
  its device on the first render. With `--gpu none`, rendering returns `Unsupported` (Arch §12.2).
- **Lua.** There is no renderer table. Scripts reach rendering through components (Arch §10.3) and through `Debug`
  lines drawn into the runtime's `DebugDrawList` (Design/Scripting.md).
- **Player.** `Application` owns the device-wide `Renderer` (Runtime.md §2); the player creates one `SceneRenderer`,
  renders the running scene and presents with `Blit`. `--screenshot N:path` reads back ViewportColor.

## 22. Tests

- GPU tests run on lavapipe with validation; any validation message fails the test (Arch §16.2).
- Goldens: 256² per feature, 640×360 for scenes. They use MSAA 4x, the Test preset and manual exposure, and pass by the
  Arch §16.3 metric.
- Cases are named `"<Type>: <behaviour>"`.

| Label | Cases | Phase |
|---|---|---|
| `unit` | `RenderView`: reverse-Z maps near → 1, far → 0. `ClusterGrid`: slice bounds; the last slice reaches FarClip. `LightSelection`: keeps the nearest 256, warns once; spot bounding sphere. `SortKeys`: total order with the index tie-break. `Instancing`: merges only identical runs. `Culling`: AABB vs frustum. `MaterialConstants`: UV rows equal KHR_texture_transform; factors linearized once; a null Emissive slot binds White; a null or wrong-space Normal slot clears `HasNormalTexture`. `CubeMapping`: exact equirect and face round trip. `CascadeFitting`: PSSM λ 0.75 splits; bounds invariant under camera rotation; caster near plane. `SpotAtlas`: nearest-first tiles. `ExposureMath`: EV100 → exposure; percentile average. `ShelfPacker`: deterministic; full page. `FontLibrary`: prebaked ranges; a bad font falls back to Default; an empty font draws nothing. `TextLayout`: `\n`, alignment, kerning, invalid UTF-8. `RenderSettings`: presets equal §15; MSAA, anisotropy and resolutions clamp to fake caps | 6, 7 |
| `unit` (Runtime) | `RenderSceneBuilder`: skips inactive and invisible entities; uses the first Primary camera; uses the first Environment and PostProcess, defaults when absent; applies the material fallback chain; keeps scene and submesh order; EntityID = index + 1; an interpolated parent moves its children; follows the UI layout formula; sorts by (SortOrder, scene order); skips non-finite transforms | 6, 8 |
| `gpu` | `Shadows` (7.1): no acne at normal and 80° incidence in every cascade, blend band and a spot tile; contact within one texel; penumbra widths 1.66 / 2.76 / 3.87 texels ± 0.5, increasing (§10). `GTAO` (7.2): flat planes ≥ 0.98 in perspective and orthographic views; corner and box-on-plane against the CPU reference (MAE ≤ 0.06, p95 ≤ 0.12); off = 1 (§11). `Environment`: white furnace (rough metals in a constant L = 1 at exposure 1, read through `GetHDRColor`) within ±2 %; DFG LUT within 1e-3 of the CPU reference (same samples); GPU face directions exactly equal `CubeMapping`; constant-environment irradiance and prefiltered mips within 0.5 %. `LightClusters`: masks equal the CPU reference for analytic placements. `Renderer`: binding reflection equals the layout tables and offsets for every shader; two identical renders give identical bytes; bad data (missing assets, NaN matrix, 300 lights, 6 directional lights, 20 shadowed spots, zero size) stays validation-clean; stats name every pass with a timer; `Blit` into BGRA keeps the channels. `AutoExposure`: after a +4 EV step, within 2 % of target in ≤ 120 frames at dt = 1/60; a −4 EV step follows the analytic 1/s curve within 2 %; the background is excluded when the skybox is hidden; the target is within half a bin of the analytic value. `RenderSettings`: on lavapipe, MSAA and anisotropy requests become the highest supported count at or below the request and at most `maxSamplerAnisotropy`, both read from the device (Mesa releases differ; exact values are the unit tests' fake caps) | 6, 7 |
| `golden` | Phase 6 (suite = the calling directory under `Tests/Golden/`, Testing.md §4.2): `Renderer/Lighting/{SphereGrid, NormalTangentMirror, AlphaBlendMode, TextureTransform, EmissiveStrength, MSAAEdges, TransparencyOrder, TintedInstances}` (TintedInstances also checks for one instanced draw); `Renderer/Environment/{StudioSky, OutdoorSky, ConstantAmbient, BackgroundColor}`; `Renderer/Post/{TonemapNone, TonemapPBRNeutral, TonemapAgX}`; `Renderer/UI/{SDFTextSizes, AnchorsPivots}`; `Renderer/Debug/LinesXRay` | 6 |
| `golden` | Phase 7: `Renderer/Shadows/{CascadeBlend, SpotAtlas, PCF3x3, PCF5x5, PCF7x7}`; `Renderer/AmbientOcclusion/{GTAOOn, GTAOOff, GTAOOrthographic}`; `Renderer/Bloom/Bloom`; `Quality/Preset{Low, Medium, High, Test}`; `Quality/DebugView<Name>` for all 9 views (`Quality/` is 7.4's `Tests/Golden/Quality/`). The whole suite runs on lavapipe in < 5 min | 7 |
| `scenario`, `feature` | `Tests/Scenarios/Rendering/Screenshot.jsonl` (Game and Editor sources, the Editor grid on and off, three sizes, inline image); `OnyxPlayer --project $TMP/ps --headless --gpu cpu --frames 3 --screenshot 3:$TMP/s.png` (a copy of the static project `Tests/Data/Projects/PlayerStatic`, so later phases never change the image) equals `Scenes/PlayerStatic`; `renderer.get_stats` reports per-pass timers; `Renderer: four SceneRenderers share the timer pool` (one device, one frame, zero NVRHI messages, every output's passes timed) | 6 |
| `perf` (opt-in) | The §15 perf project on the RX 9070 XT: median ≤ 6.3 ms and every group within budget; results in `docs/Performance.md` | 7 |

## 23. Open risks and cross-cutting notes

| Risk | Mitigation |
|---|---|
| Mesa/LLVM drift churns goldens | Arch §16.3 tolerances, `driverInfo` warning, update runs that always fail, Mesa-pinned CI |
| The receiver-side shadow bias (§10) departs from Rendering §5 | Grazing-angle goldens; defaults revisited at the Phase 7 gate through `Decisions.md` |
| Renderer untested on MoltenVK: fast math, sample counts, cube storage views | Sample counts: caps gating (§15); from WP 12.3 the `macos` CI job runs the RHI cases of `Scripts/Ci/MacOSRHICases.txt` against the bundled MoltenVK (Design/Testing.md §12, Arch §16.7), and its capabilities and `PipelineCache` cases cover that gating. Renderer GPU tests do not run on macOS (Design/Testing.md §16), so fast math and cube storage views stay review items, backed by the bit-pattern finite tests that fast math cannot remove (§20) and by the cube writes through 2D-array views, which the GPU suite's `Environment` cases prove on lavapipe (§22) |
| Performance unmeasured | Per-pass timers from Phase 6; budgets enforced at the Phase 7 gate |
| Emissive and Unlit pixels still bias auto exposure | Manual is the default; the background is excluded; documented in the guides |
| ~300 MB per 1080p output; the editor has ≥ 2 outputs | Low preset, lazy shadow targets, `GPUMemoryBytes` in stats |
| Per-object transparency sorting, soft SDF below ~12 px, GTAO halos at MSAA edges | Accepted for v1 (Rendering §13) |
| Hostile fonts in stb_truetype; one `VkDeviceMemory` per resource (RHI §3.4) | Engine and project fonts only, validated at import; stats count resources and warn above 2,000 |

**Lead decisions** (settled by the WP 1.5 review, logged in `docs/Decisions.md`):
1. **Shared enums** live in `Onyx/Core/RenderTypes.h` (Arch D30) under the names `CameraProjection`, `ExposureMode`,
   `Tonemapper`, `TextAlignment` and `QualityPreset`. Members named like their type use the qualified type (CodeStyle
   §1), which GCC accepts, so the JSON field and its C++ type share one name.
2. **`O/Renderer/Renderer.cpp`** belongs to WP 6.5, then transfers to WP 7.4 (Roadmap).
3. **Cooked formats.** Assets.md §4 matches §4 here byte for byte (u32 indices); `.oxtex` records its color space, and
   a texture in the wrong space for its slot is replaced by the slot fallback with one warning (§7).
4. **Receiver-side shadow bias** (§10, Arch D44) and **White as the null Emissive slot** (§7, Arch §9.4).
5. **Views:** one `SceneRenderer` per output, all sharing one `Renderer`; per-view clusters, cascades and exposure
   history are never shared (Arch §13.5).
6. **Background:** the linear `BackgroundColor` is written into the pre-exposed HDR target unscaled, which equals the
   brief's "divided by exposure" under pre-exposure (§9).
7. **Auto exposure acceptance** is a +4 EV brightening step within 2 % in ≤ 120 frames plus a −4 EV step that follows
   the analytic 1/s curve (Roadmap Phase 7).
8. **PCF:** `High` uses 7×7 (Rendering §5 named 5×5 the default) so each kernel maps to a preset; its cost is checked
   against the Phase 7 budget.
