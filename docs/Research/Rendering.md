# Rendering: Research and Decisions (Phase 1)

Scope: the Onyx v1 real-time renderer (NVRHI on Vulkan everywhere, GLSL compiled to SPIR-V by glslang) for scenes of up to
~10k draws and tens of dynamic lights; target 1080p60 on mid-range discrete GPUs, correct (slower) output on iGPUs and on
lavapipe. Evidence paths are relative to `.cache/research/` (gitignored). Pinned sources are reused from the shared cache;
additional references were fetched on 2026-12-01: `xegtao/repo` @a5b1686c7e, `gltf-sample-renderer/repo` @bcc52965a7,
`khronos-tonemapping/repo` @180b1a7bdd, single files under `rendering-refs/`. References are cited for algorithms and
constants only; all Onyx shader code is original.

## 0. Decisions at a glance

| Topic | Decision | Rationale |
|---|---|---|
| Pipeline (Q1) | Clustered forward (Forward+) with a full depth prepass | One lighting path for opaque and transparent, MSAA works, per-material shaders |
| BRDF (Q2) | glTF Appendix B structure: GGX D, height-correlated Smith V, Schlick F, Lambert diffuse weighted by (1-F), multiscatter compensation | Matches the glTF reference look, energy-preserving rough metals, cheap |
| Units | Photometric (KHR_lights_punctual): lux, candela; environment scale in cd/m²; pre-exposed lighting | glTF interop, EV100 is meaningful, RGBA16F stays in range |
| IBL (Q3) | GPU at load: 1024² source cube, 512² GGX-prefiltered cube (6 mips, filtered importance sampling), 32² irradiance cube by exact convolution, 128² DFG LUT at init | Deterministic; no SH ringing from unclipped suns (measured, §1) |
| Shadows (Q4) | Stable 4-cascade CSM (2048², D32) + spot atlas (4096², 1024² tiles); gather-based tent PCF 5x5; no point-light shadows in v1 | Noise-free soft edges without TAA; portable; bounded cost |
| AO (Q5) | GTAO (XeGTAO algorithm, own GLSL), full resolution, 3 slices x 3 steps, 2 denoise passes, fixed noise, normals from depth | Radiometrically correct; ~0.56 ms at 1080p on an RTX 2060 |
| HDR (Q6) | RGBA16F scene color; EV100 manual + optional histogram auto-exposure; CoD:AW bloom; Khronos PBR Neutral (AgX optional); manual sRGB OETF + TPDF dither into a UNORM target | Authored colors survive (simple games), hue-preserving, no banding |
| AA (Q6) | MSAA 4x (setting 1/2/4/8) + tonemap-weighted resolve, alpha-to-coverage for MASK, geometric specular AA; no FXAA/SMAA/TAA in v1 | Natural fit for forward; no temporal artifacts; no extra post shader |
| Editor (Q7) | Analytic infinite grid, selection mask + edge detect, scissored R32_UINT picking, billboards, quad-expanded AA lines | Everything after tonemap on the 1x resolved depth |
| Text/UI (Q8) | Single-channel SDF glyphs from stb_truetype in an R8 atlas; world text after tonemap; screen UI last | One path for all sizes; MSDF is not in the pinned deps |
| Submission (Q9) | CPU culling, 64-bit sort keys, auto-instancing via firstInstance/gl_InstanceIndex, per-object SSBO, per-material binding sets | Simple, MoltenVK-safe, enough for ~10k objects |
| Tests (Q10) | Lavapipe golden PNGs (256² features, 640x360 feature scene), per-pixel tolerance + bad-pixel ratio + mean error, plus numeric GPU tests | Deterministic CPU device, cheap to review |

## 1. Verified facts that constrain the design

| # | Fact | Evidence | Consequence for Onyx |
|---|---|---|---|
| 1 | NVRHI sets a negative-height viewport (D3D-style NDC, +Y up) | `nvrhi/src/vulkan/vulkan-graphics.cpp:535-538` | Y-up projections (`glm::perspectiveRH_ZO` family), no Y flip; glTF CCW front faces → `RasterState::frontCounterClockwise = true`; derive screen UVs from `gl_FragCoord` (top-left origin) |
| 2 | Comparison samplers hard-code `VK_COMPARE_OP_LESS` | `nvrhi/src/vulkan/vulkan-texture.cpp:868-869` | Shadow maps use standard Z (clear 1, LESS); the main camera uses reverse-Z (clear 0, GREATER) |
| 3 | Depth clamp is never enabled; `RasterState::depthClipEnable` defaults to false and, when `VK_EXT_depth_clip_enable` is enabled, disables clipping, so out-of-range depth becomes poison | `nvrhi/src/vulkan/vulkan-graphics.cpp:320-337`, `rendering-refs/vulkan-docs/fragops.adoc:1857-1902` | The Onyx pipeline builder always sets `depthClipEnable = true`; no shadow pancaking: fit each cascade's near plane to the caster bounds |
| 4 | Passes use `vkCmdBeginRendering` with LOAD/STORE ops; barriers use sync2; queues use timeline semaphores | `vulkan-graphics.cpp:56-112,496-521`, `vulkan-state-tracking.cpp:260`, `vulkan-queue.cpp:175` | Requires Vulkan 1.3 dynamicRendering/synchronization2/timelineSemaphore (MoltenVK 1.4.2 lists all: `moltenvk/MoltenVK_Runtime_UserGuide.md:251,321-322`); clear with `clearTextureFloat`/`clearDepthStencilTexture` |
| 5 | `setGraphicsState` ends the render pass whenever barriers are pending; non-volatile `writeBuffer` ends it too (`vkCmdUpdateBuffer` ≤ 64 KB, else upload + copy) | `vulkan-graphics.cpp:547-571`, `vulkan-buffer.cpp:444-504` | All uploads at frame start. Static textures/buffers: `setPermanentTextureState`/`setPermanentBufferState` after upload. Per-frame buffers: `enableAutomaticStateTracking(ShaderResource)` |
| 6 | No combined image samplers: Texture_SRV→SAMPLED_IMAGE, Sampler→SAMPLER, StructuredBuffer_SRV→STORAGE_BUFFER, ConstantBuffer→UNIFORM_BUFFER, VolatileConstantBuffer→UNIFORM_BUFFER_DYNAMIC | `vulkan-constants.cpp:840-865` | GLSL uses `texture2D` + `sampler`/`samplerShadow`; `texelFetch` via `GL_EXT_samplerless_texture_functions` (`glslang/glslang/MachineIndependent/Versions.h:198`) |
| 7 | Vulkan binding = per-type offset (SRV 0, sampler 128, CB 256, UAV 384) + slot; set = layout index, or `registerSpace` if `registerSpaceIsDescriptorSet` (holes get an empty layout) | `vulkan-resource-bindings.cpp:48-100,1031-1149`, `nvrhi/include/nvrhi/nvrhi.h` (VulkanBindingOffsets) | Onyx: all offsets 0, unique slots per set, `registerSpaceIsDescriptorSet = true` everywhere so GLSL `set = N` is fixed |
| 8 | One push-constant item per pipeline, ≤ 128 B, set after `setGraphicsState`; ≤ 6 volatile CBs per layout, rewritten in every command list before use | `nvrhi.h:79-81`, `nvrhi/doc/ProgrammingGuide.md:69-80,142` | Push constants only for pass-local params; per-view constants are volatile CBs |
| 9 | `resolveTexture` = `vkCmdResolveImage` (color only); `mapStagingTexture` waits for the last command list that used it | `nvrhi.h:3398-3404`, `vulkan-texture.cpp:582-606`, `vulkan-buffer.cpp:584-589` | Custom depth "resolve" pass; picking readback through a ring of `MaxFramesInFlight` staging textures |
| 10 | Input-layout locations are assigned in attribute-array order; line width is always 1.0; MoltenVK has `wideLines` only with private API | `vulkan-shader.cpp:174-194`, `vulkan-graphics.cpp:331`, `moltenvk/README.md:314` | GLSL `location` follows the NVRHI attribute array; thick/AA lines are expanded to quads |
| 11 | `gl_InstanceIndex` includes `firstInstance` | `rendering-refs/glsl/GL_KHR_vulkan_glsl.txt:569-582` | Per-draw data is addressed through `DrawArguments::startInstanceLocation` (no per-draw descriptors) |
| 12 | Mandatory formats: RGBA16F has filter/storage/color/blend; B10G11R11 has no mandatory color attachment; D32_SFLOAT has no mandatory linear filtering; sampled depth formats must support depth compare (1.3); R8/R16F storage needs `shaderStorageImageExtendedFormats` | `rendering-refs/vulkan-docs/formats.adoc:3641,3745,3784,4244-4250`, `features.adoc:535-560` | HDR/bloom targets are RGBA16F; PCF uses `textureGather` with compare (no FILTER_LINEAR need); require `shaderStorageImageExtendedFormats` at device selection (lavapipe: `rendering-refs/mesa/lvp_device.c:475`) |
| 13 | MoltenVK compiles MSL with position invariance when SPIR-V requests it; fast-math is on by default | `moltenvk/Whats_New.md:1173`, `moltenvk/MoltenVK_Configuration_Parameters.md:201-213` | Prepass + EQUAL depth test is safe when both passes declare `invariant gl_Position` and share the position code |
| 14 | `FramebufferAttachment::setReadOnly(true)` puts depth in DepthRead, so it can be sampled in the same pass | `nvrhi.h` (FramebufferAttachment), `nvrhi/src/common/misc.cpp:200` | Overlays depth-test against and sample the resolved depth simultaneously |
| 15 | Measured: Poly Haven `kloofendal_48d_partly_cloudy_puresky` 4k has peak 75,264 with 16 texels > 65,504 (FP16 max) and mean luminance 0.674; the 1k version peaks at 61,184 | `rendering-refs/polyhaven/*.hdr` (RGBE scan) | Clamp to 65,504 when converting to half; a ~10^5 peak/mean ratio is what makes SH9 ring |
| 16 | Lavapipe: 1/4/8 MSAA (Mesa main), `depthClamp`, BC formats, image gather extended | `rendering-refs/mesa/lvp_device.c:81-82,457,468,474` | Golden tests run at MSAA 4x (also valid on older 1/4-only Mesa) |

## 2. Pipeline: clustered forward (Q1)

- **Decision:** Forward+ with a full depth prepass, 3D light clusters, MSAA. Filament chose the same for MSAA,
  transparency and multiple material models (`rendering-refs/filament/Filament.md.html:3000-3056`).
- **Not deferred:** transparency needs a forward path anyway (two lighting paths); MSAA with a G-buffer is costly; a PBR
  G-buffer is 160-192 bits/pixel (`Filament.md.html:3014`); NVRHI exposes no subpasses, so there is no on-chip G-buffer on Apple GPUs.
- **Not plain forward:** per-object light lists break down for large objects such as floors and roads (`Filament.md.html:3016`).
- **Grid:** 16x9 screen tiles x 24 depth slices = 3456 clusters. Slices are exponential, with a special first slice `[near, 5 m]` (Filament
  froxel scheme, `Filament.md.html:3028-3056`) up to `ClusterFar` = min(500 m, camera far).
- **Light lists:** a 256-bit mask (8 x `uint`) per cluster indexes the view's punctual-light array (≤ 256 after CPU
  culling and priority sort; excess lights are dropped with a one-time warning). One compute thread per cluster tests each light's sphere
  (cone lights: bounding sphere) against the cluster's view-space AABB. There are no atomics, so the result is deterministic. Buffer size is 110 KB.
- **Fragment:** cluster = (`floor(gl_FragCoord.xy / tileSize)`, slice(view depth)); loop over the 8 words with `findLSB`.
  Directional lights (≤ 4; only the first casts CSM shadows) live in the Lighting constants, not in clusters.

## 3. Materials and BRDF (Q2)

| Term | Choice (α = perceptualRoughness²) | Source |
|---|---|---|
| D | GGX: `α² / (π·((n·h)²(α²−1)+1)²)` | glTF App. B, `Filament.md.html` |
| V | Smith height-correlated: `0.5 / (NoL·√(NoV²(1−α²)+α²) + NoV·√(NoL²(1−α²)+α²))` | Heitz 2014; glTF App. B discussion (`gltf-spec/Specification.adoc:4276`) |
| F | Schlick, `f0 + (1−f0)(1−VoH)^5`, f90 = 1; `f0 = mix(0.04, baseColor, metallic)` | `Specification.adoc:4254-4266` |
| Diffuse | Lambert `baseColor·(1−metallic)/π`, weighted by `(1−F)` with the dielectric F (f0 = 0.04) for punctual lights, `(1−E)` for IBL | `Specification.adoc:4239`; Filament `rendering-refs/filament/surface_light_indirect.fs:846` |
| Multiscatter | `Fr *= 1 + f0·(1/dfg.y − 1)` (direct and IBL) | `Filament.md.html:585-590` |
| Roughness floor | perceptual ≥ 0.045 (α ≥ 0.002025) | `rendering-refs/filament/surface_material.fs:6-7` |
| Specular AA | `k = min(2·0.15·(dot(dx, dx) + dot(dy, dy)), 0.2)` with `dx, dy = dFdx/dFdy(n_geom)`; `α² = saturate(α² + k)` | Tokuyoshi & Kaplanyan 2019 via `filament/surface_lighting.fs:102-128`; defaults `Materials.md.html:2311-2344` |

- **Lambert, not Burley:** the glTF reference and the Khronos Sample Renderer (`gltf-sample-renderer/repo/source/Renderer/shaders/brdf.glsl:152`)
  use Lambert, so goldens can be cross-checked visually; Burley costs more and is not energy-conserving either.
- **glTF inputs:** baseColor = factor x sRGB texture (SRGBA8/BC7_UNORM_SRGB view, decoded before filtering) x COLOR_0;
  metallicRoughness texture G = roughness, B = metallic (linear UNORM) (`Specification.adoc:2696-2723`); normal = `(rgb·2−1)·(scale, scale, 1)`,
  then normalize (`:2856-2862`); occlusion = `1 + strength·(r − 1)`, indirect only, "Direct lighting is not affected"
  (`:2866-2884`); emissive = sRGB texture x factor x `KHR_materials_emissive_strength`. MASK: `alpha ≥ alphaCutoff` is opaque
  (`:2923`); OPAQUE ignores alpha; `doubleSided` disables culling and negates the normal on back faces (`:2944-2948`). UV (0,0) is the
  upper-left of the image (`:2575`), which matches Vulkan sampling of top-row-first images (no flip).
- **Normal mapping (MikkTSpace contract, `mikktspace/mikktspace.h:117-139`):** the VS transforms N by the normal matrix and T by the
  world matrix and passes them **unnormalized**. The FS builds `B = w·cross(N, T)` and `n = normalize(t.x·T + t.y·B + t.z·N)`, with
  `w = tangent.w · sign(det(World))`. Back faces of double-sided materials negate T, B and N (as the Sample Renderer does,
  `gltf-sample-renderer/repo/source/Renderer/shaders/material_info.glsl:171-178`).
- **Pitfall (verified):** MikkTSpace on raw glTF UVs (v down) yields the opposite handedness. The Khronos renderer negates `w` after
  generation (`gltf-sample-renderer/repo/source/gltf/primitive.js:1636-1641`; sign rule `mikktspace/mikktspace.c:983-997`).
  Onyx generates tangents at import with `(u, 1−v)` (equivalent). MikkTSpace output is unindexed and must be re-welded
  (`mikktspace.h:86-88`). Test with the glTF sample models NormalTangentTest and NormalTangentMirrorTest.
- **Emissive is exposure-independent** (added after pre-exposure, 1.0 = display white before tonemapping), the same idea as Filament's
  EV-relative emissive (`Filament.md.html:2966`). Emissive does not light the scene in v1, so this is the intuitive choice for games.
- **Light evaluation:** point/spot `I[cd]·max(min(1−(d/r)^4, 1), 0)/d²` and spot `t = saturate(cd·scale + offset)`, `att *= t²`, with
  `scale = 1/max(1e-3, cos(inner)−cos(outer))` and `offset = −cos(outer)·scale` (`gltf-spec/KHR_lights_punctual.md:104-168`). Directional: E[lux]·NoL.
  Lights point down local −Z. Light, IBL and exposure values are fp32. The shader multiplies radiance by `Exposure`
  (pre-exposure, `Filament.md.html:1720-1760`) and clamps the final color to ≤ 65,000 with NaN rejection before writing RGBA16F.
- **Defaults** (the Filament viewer's values, `rendering-refs/filament/viewer_Settings.h:269-291`): camera f/16, 1/125 s, ISO 100
  (EV100 ≈ 15), sun 100,000 lux, environment intensity 30,000. Consistent with §1 #15: Poly Haven sky mean 0.674 x 30,000 x exposure(15) ≈ 0.51.

## 4. Image-based lighting (Q3)

| Product | Format / size | Method |
|---|---|---|
| Source radiance cube | RGBA16F, face = min(1024, equirectWidth/4), full mips | Compute; 2x2 supersampled equirect lookups, clamp ≤ 65,504; box-filtered mips |
| Specular prefiltered cube | RGBA16F 512², 6 mips (512→16) | Mip 0 = copy of the source (r = 0). Mip i: r = i/5 (linear, Khronos mapping); GGX importance sampling, 256 Hammersley samples, N=V=R; source mip from the PDF |
| Irradiance cube | RGBA16F 32² | Brute-force cosine convolution of the 32² source mip, weighted by texel solid angle (exact, noise-free) |
| DFG LUT | RG16F 128² (x = ∫Fc·DV, y = ∫DV) | Compute once at renderer init, 512 samples per texel (`Filament.md.html:2259-2306`) |

- **Filtered importance sampling** (GPU Gems 3 ch. 20, eq. 11-13): `Ωs = 1/(N·pdf)`, `Ωp = 4π/(6·w²)`, `pdf = D·NoH/(4·VoH)`
  (= D/4 with N=V=R), `lod = max(0.5·log2(Ωs/Ωp) + 1, 0)` (the +1 bias is the chapter's recommendation, `rendering-refs/gpugems3/ch20.html`).
- **Lookup:** `lod = perceptualRoughness·(mipCount−1)`. This is the Khronos mapping (`gltf-sample-renderer/repo/source/ibl_sampler.js:263,383-387`;
  they use 256², 5 mips, 1024 samples). Filament's quadratic mapping (`surface_light_indirect.fs:114-119`) is rejected because it needs a matching non-linear prefilter.
- **Evaluation:** `E = mix(dfg.xxx, dfg.yyy, f0)`; `spec = prefiltered(R, lod)·E·energyComp·specAO`;
  `diff = irradiance(N)·diffuseColor·(1−E)·diffAO` (irradiance already includes the 1/π). Multiply both by `Intensity·Exposure`.
- **Occlusion:** `diffAO = min(materialAO, gtao)`; `specAO = saturate(pow(NoV + diffAO, exp2(−16·α − 1)) − 1 + diffAO)` (Lagarde,
  `Filament.md.html:2575-2577`, Filament combines with `min` at `surface_light_indirect.fs:816-817`); multi-bounce
  `max(v, ((v·a+b)·v+c)·v)` with Jimenez's albedo fit (`filament/surface_ambient_occlusion.fs:181-188`); horizon fade
  `h = min(1 + dot(R, N_geom), 1); spec *= h²` (`Filament.md.html:2599-2601`).
- **Why not SH9:** an L2 projection of a sun with a ~10^5 peak/mean ratio rings to about −4% of the sun irradiance around 110-130° from the sun
  (truncated clamped-cosine expansion), which visibly darkens the shadowed sides of objects. The 32² cube costs one fetch and about 0.2 MB.
- **Equirect convention:** match Blender/Cycles (`rendering-refs/blender/projection.h:19-26,54`, `u = 0.5 − atan2(y,x)/2π` in Z-up)
  converted to Onyx Y-up: `u = 0.5 + atan2(d.z, d.x)/2π`, `v = acos(d.y)/π` (v = 0 is the top row). Cube faces are written in compute with the inverse of
  the Vulkan face table (`rendering-refs/vulkan-docs/textures.adoc:1418-1449`). Unit-test the round trip on the CPU.
- **When:** on environment-asset load, on the GPU, cached in memory per asset by the AssetManager and shared by scenes. There is no disk cache in v1
  (expected to be tens of ms on discrete GPUs; measured in the IBL milestone); add one only if timer queries show > 100 ms on min-spec. The DFG LUT is per-device, built at init. A test preset uses
  128² source/prefilter cubes with 64 samples so that lavapipe stays fast.

## 5. Shadows (Q4)

- **Directional CSM:** 4 cascades (setting 1-4), 2048² each in one `Texture2DArray` D32_SFLOAT, standard Z, depth-only pipelines
  (an FS only for MASK materials). Splits are PSSM with λ = 0.75 over `[near, ShadowDistance = 100 m]`.
- **Stabilization** (Valient, per MJP `rendering-refs/mjp/shadow-maps.html`): fit a bounding sphere per cascade slice (radius rounded up to 1/16 m)
  → fixed-size ortho `2r`; snap the light-space center to texel increments `2r/res`. Partitions must not change with camera rotation.
  Near plane: pull back to the light-space min of all caster AABBs (the replacement for pancaking, §1 #3); far = sphere far.
- **Selection and blending:** pick the cascade by view depth. In the last 10% of each cascade, lerp with the next cascade (two lookups only in
  the band) and interpolate the normal bias too (Castaño). Fade shadows out over the last 10% of `ShadowDistance`.
- **Bias:** raster `slopeScaledDepthBias ≈ 2.0` with `depthBiasClamp` and constant bias 0 (D32F). Receiver normal offset
  `p += N_geom · NormalBias · texelWorldSize_c · sqrt(1 − NoL²)`; slope bias ∝ tan θ, normal bias ∝ sin θ
  (`rendering-refs/castano/shadow-mapping-summary-1.html`, §Biasing). Golden scenes tune the defaults.
- **Filter: gather-based tent PCF.** 5x5 (9 `textureGather` compares, default), 3x3 (4) or 7x7 (16) by quality. Weights are computed in the shader
  from the sub-texel position, which matches Castaño's Gaussian-weighted box filter (`castano/shadow-mapping-summary-1.html` §Filtering; he measured gather 10-20% slower than
  bilinear PCF taps in 2013, which is negligible here). Rationale: noise-free without TAA, no FILTER_LINEAR dependency (§1 #12), exact float weights.
  The comparison sampler is nearest/clamp, standard Z (LESS).
- **PCSS: not in v1.** The blocker search plus a variable kernel is noisy without TAA or expensive, and inconsistent across cascades. Revisit
  with TAA, keeping the light's angular size as the parameter.
- **Spot lights:** a 4096² D32 atlas with a fixed 1024² tile per shadowed spot (≤ 16, nearest to the camera first); perspective
  `fov = 2·outerCone`, near 0.1 m, far = range, standard Z, same PCF. Excess lights are unshadowed (one warning).
- **Point lights: no shadows in v1.** That would mean 6 renders per light plus seam handling across face edges. Plan: 6 atlas tiles with a
  slightly > 90° FOV guard band; the atlas allocator is designed for variable tile counts now.

## 6. Screen-space AO: GTAO (Q5)

| Option | Verdict |
|---|---|
| Classic hemisphere SSAO | Rejected: noisy, over-darkens, not radiometrically based |
| HBAO+ | Rejected: closed NVIDIA library, no Vulkan |
| **GTAO (Jimenez 2016) per XeGTAO** | **Chosen:** cosine-weighted visibility, tuned against ray-traced ground truth (`xegtao/repo/README.md:52-57`) |

- **Passes** (`README.md:40-43`): PrefilterDepths (view depth + 5-mip chain, R32F) → MainPass (AO term R8_UINT + packed edges
  R8_UNORM, `Effects/vaGTAO.cpp:260-262`) → Denoise x N (5x5 depth-aware, ping-pong). One 8x8-thread group per tile (`XeGTAO.h:55-57`).
- **Settings** (`XeGTAO.h:107-158`, `Shaders/vaGTAO.hlsl:105-129`): High = 3 slices x 3 steps (Medium 2x2, Low 1x2), radius 0.5 m,
  radius multiplier 1.457, falloff 0.615, sample distribution power 2.0, final power 2.2, depth-MIP offset 3.30.
- **No TAA:** XeGTAO uses temporal noise whenever denoising is on (`XeGTAO.h:196`), assuming TAA. Onyx fixes `NoiseIndex = 0`
  (a stable spatial Hilbert-R2 pattern) and runs 2 denoise passes ("medium"; 1 = sharp, 3 = soft).
- **Inputs:** the 1x resolved depth (§11 pass 6); normals reconstructed from depth by XeGTAO's built-in generator. That generator is incompatible
  with the R16F working depth (`README.md:136-137`), hence R32F. No normal MRT in the prepass (it would need an MSAA target plus a resolve).
- **Resolution and cost:** full resolution. High costs 0.56 ms at 1080p on an RTX 2060, 1.4 ms at 4K on an RTX 3070, 2.39 ms at 1080p on an i7-1195G7 iGPU;
  Medium ≈ 2/3 of High (`README.md:17,147`). Half resolution needs a bilateral upsample, which XeGTAO does not provide (`:147`). Deferred to a 4K/iGPU preset.
- **Application:** indirect diffuse and specular only (§4), via `min(materialAO, gtao)`. Direct light is untouched (glTF rule). Transparent passes
  skip GTAO because their depth is not in the prepass.

## 7. HDR, exposure, bloom, tonemapping, output, AA (Q6)

- **Targets:** SceneColor RGBA16F (MSAA), HDRColor RGBA16F 1x after resolve. R11G11B10 is rejected because it has no mandatory color attachment (§1 #12).
- **Exposure** (Filament §Physically based camera, `Filament.md.html:2747-2885`): `exposure = 1/(1.2·2^(EV100 − EC))`. Manual EV100
  comes from the camera. Automatic: a compute pass builds a 256-bin log2-luminance histogram (shared-memory integer atomics, which are order-independent
  and deterministic, `rendering-refs/bruop/exposure.html`), averages bins between the 10th and 90th percentiles, sets `EV100 = log2(L·100/12.5)`,
  and adapts `EV += (target − EV)·(1 − e^(−dt·speed))` (up 3/s, down 1/s). Exposure lives in a 1-float GPU buffer written by the CPU (manual) or GPU (auto);
  the next frame's pre-exposure reads it, so there is no CPU readback. Golden tests use manual exposure.
- **Bloom** (Jimenez 2014, `rendering-refs/learnopengl/phys-based-bloom.html`): no threshold. 6 downsamples from half resolution, using a 13-tap filter
  (center box 0.5, four corner boxes 0.125). A Karis average (`1/(1+luma)` per 4-tap group) on the first downsample only, against fireflies. Upsample with a 3x3 tent
  and additive blending into the next-larger mip; `final = mix(hdr, bloom, 0.04)`. Fullscreen raster passes, RGBA16F.
- **Tonemapper: Khronos PBR Neutral by default.** It reproduces base colors in [0.08, 0.8] exactly (minus F90 = 0.04) under unit white light, has
  no hue shifts, and is analytically invertible (`khronos-tonemapping/repo/PBR_Neutral/README.md:27-58`; constants Ks = 0.76, Kd = 0.15). It is
  the default of the Khronos Sample Renderer "for best color reproduction" (`gltf-sample-renderer/repo/source/GltfState/gltf_state.js:144-145`).
  That matters for AI-authored, flat-colored games. **AgX** is available as the filmic option: Rec.709→Rec.2020, inset matrix, log2 encode over
  [−12.47393, 4.026069], polynomial sigmoid, outset, linearize, back to Rec.709 (`rendering-refs/filament/ToneMapper.cpp:691-760`). **ACES (fitted)
  is not offered:** its hue skews push saturated colors off-hue. Enum: `None`, `PBRNeutral`, `AgX`.
- **Output:** tonemap into `ViewportColor` RGBA8_UNORM holding **sRGB-encoded** values (exact piecewise OETF in the shader, not
  `pow(1/2.2)` as the Khronos renderer does, `tonemapping.glsl:28-31`). Add TPDF dither in [−1, 1) LSB, lerping to 1-LSB uniform noise near 0 and 1
  (`rendering-refs/papers/gjol_banding_in_games.pdf`, pp. "HINDSIGHT"), seeded by interleaved gradient noise of the pixel coordinate (deterministic).
  The swapchain is B8G8R8A8_UNORM + SRGB_NONLINEAR, the same choice as ImGui's Vulkan backend (`imgui/backends/imgui_impl_vulkan.cpp:2063-2067`), so
  ImGui (sRGB colors blended in gamma space) and the viewport image need no conversion. **Never `copyTexture` RGBA8 into a BGRA8 swapchain:**
  the copy does not swizzle. The Player composes with a fullscreen blit.
- **AA: MSAA 4x.** Forward shading makes MSAA free of G-buffer cost; there is no temporal ghosting and no motion vectors are needed, and it covers transparency.
  The color resolve is a fullscreen pass with the tonemap-weighted average `w = 1/(1+luma)` on pre-exposed samples, then its inverse (Karis, per MJP
  `rendering-refs/mjp/msaa-overview.html` §Working with HDR and Tone Mapping), which avoids aliasing at bright edges that a box resolve shows. MASK materials use alpha-to-coverage
  (`BlendState::alphaToCoverageEnable`) with alpha sharpened by `(a − cutoff)/max(fwidth(a), 1e-4) + 0.5` (Golus, see refs), and `discard` at 1x.
  Specular aliasing is handled by §3 specular AA. FXAA/SMAA would need new original implementations (SMAA also needs LUT textures);
  TAA needs motion vectors and history. Both are out of v1. The 1x setting is the iGPU fallback.

## 8. Editor overlays (Q7)

Editor builds only. Drawn after tonemap into ViewportColor, with ResolvedDepth bound read-only.

- **Infinite grid:** a fullscreen triangle intersects the view ray with y = 0, discards t < 0 and writes `gl_FragDepth` (reverse-Z, so depth testing
  works). It draws 1 m and 10 m lines with derivative-based coverage (`fwidth` line width, fading to average coverage as lines converge, Golus
  "best darn grid"), red X and blue Z axes, and fades with distance and grazing angle. Writing `gl_FragDepth` disables early-Z, which is acceptable for one triangle.
- **Selection outline:** the SelectionMask pass renders the selected meshes into R8_UNORM 1x without a depth attachment; the FS compares
  its depth to ResolvedDepth and writes 1.0 (visible) or 0.5 (occluded) with MAX blending. A fullscreen edge pass outlines pixels where
  mask = 0 and a neighbor in a 2-px ring (8 taps) is > 0: full opacity if visible, 35% if hidden. Jump flooding (Golus "very wide
  outlines") is only needed for outlines > ~4 px. Not in v1.
- **Picking:** on click, the PickingIDs pass renders pickable meshes and icons into R32_UINT (entity handle + 1, 0 = none) plus its own D32 at 1x,
  **scissored to a 5x5 rect** around the cursor (near-free). It copies 1 px to a staging texture and maps it `MaxFramesInFlight` frames later
  (§1 #9, no stall). Marquee selection uses the unscissored pass.
- **Billboard icons** (lights, cameras, audio): constant screen size camera-facing quads from an RGBA8 sRGB atlas, depth-tested and alpha-blended.
  They are also drawn alpha-tested into the PickingIDs pass.
- **Debug lines** (colliders, light volumes, camera frusta, bounds): `DebugRenderer` accumulates segments per frame into an SSBO. The VS expands
  6 vertices per segment (`gl_VertexIndex`) into a 1.5-px screen-space quad with analytic edge AA (no wideLines, §1 #10). A second
  draw with GREATER depth test at 30% alpha shows hidden parts when x-ray is enabled.
- **Gizmos:** ImGuizmo draws through ImGui draw lists, so it needs no renderer work.

## 9. Game text and UI (Q8)

- **Glyphs:** `stbtt_GetGlyphSDF(info, scale, glyph, padding = 6, onedge = 128, pixel_dist_scale = 128/6, ...)` at a 48 px base
  (`stb/stb_truetype.h:962-995`), packed by an Onyx shelf packer into an R8_UNORM 1024² atlas (ASCII + Latin-1 prebaked; other
  glyphs are added on demand). Shading: `a = saturate((d − 0.5)/fwidth(d) + 0.5)`; outline and shadow are extra thresholds (Green 2007).
  `stb_truetype` has "no security guarantee" on untrusted fonts (`stb_truetype.h:6`), so only project-shipped fonts are loaded.
- **Why not bitmap atlases or MSDF:** bitmaps need one atlas per size and look poor in world space; MSDF keeps sharp corners but is not in the pinned dependencies.
  Single-channel SDF is soft below ~12 px. Acceptable for v1; a `stbtt_PackFontRanges` bitmap path for tiny UI text can be added later.
- **UI:** batched quads (position, UV, color, texture slot, SDF flag) with premultiplied alpha; the batch breaks on texture change.
- **Placement:** world-space text after tonemap (depth-tested against ResolvedDepth, exposure-independent colors); screen-space UI after
  editor overlays (game view and Player only). Both blend in sRGB-encoded space like ImGui.

## 10. Draw submission and binding model (Q9)

- **Culling:** per view (camera, each cascade, each shadowed spot), world AABB vs frustum planes on the CPU. Bounds are stored SoA, and the loop is
  parallelizable later.
- **Sorting:** `std::sort` of 64-bit keys, with entity index as a total-order tie-break for determinism. Opaque: [bucket 4][pipeline 12][material 16][mesh 16][depth 16 front-to-back].
  Transparent: [bucket][depth back-to-front 32][material][mesh]. No OIT in v1.
- **Instancing:** consecutive items with equal (pipeline, material, submesh) merge into one `drawIndexed` with
  `instanceCount = run` and `startInstanceLocation = first`. The VS reads `ObjectData[InstanceIndices[gl_InstanceIndex]]`.
- **Per-object data:** one `ObjectData` SSBO per frame (all visible renderables) plus per-view `uint InstanceIndices[]`. There are no per-draw push constants.
  Negative-determinant transforms use a pipeline variant with `frontCounterClockwise = false` (keyed in the sort key).
- **Materials:** one immutable NVRHI binding set per material, created at load and recreated on edit (NVRHI reference counting keeps in-flight
  sets alive). Bindless descriptor tables are deferred because MoltenVK argument-buffer limits and NVRHI's update-after-bind requirements add risk.
- **Vertex streams:** position in its own stream (prepass and shadow passes fetch 12 B/vertex); normal, tangent, UVs and color in a second stream.

```cpp
namespace Onyx {

	// Descriptor-set indices shared by all scene shaders (GLSL `layout(set = N)`). NVRHI layouts use
	// registerSpace = set, registerSpaceIsDescriptorSet = true and all-zero VulkanBindingOffsets.
	enum class DescriptorSet : uint32_t
	{
		View = 0,     // Per view, per frame: ViewConstants (volatile CB), ObjectData, InstanceIndices
		Material = 1, // Per material, immutable: MaterialConstants, 5 textures, 5 samplers
		Lighting = 2  // Per view, lit passes only: lights, cluster masks, shadow maps, IBL, AO, exposure
	};

	// std430 mirror of ObjectData in Shaders/Include/Scene.glsl. Written once per frame for every visible renderable.
	struct ObjectData
	{
		glm::mat4 World;
		glm::mat3x4 NormalWorld; // Inverse-transpose of World's 3x3, columns padded to vec4
		uint32_t EntityID = 0;   // Editor picking and debug views
		uint32_t Flags = 0;      // ObjectFlags: Mirrored (det < 0), CastsShadows, ReceivesShadows
		uint32_t Padding[2] = {};
	};
	static_assert(sizeof(ObjectData) == 128);

}
```

| Set | Binding: content (NVRHI type) | Passes |
|---|---|---|
| 0 View | 0 ViewConstants (VolatileConstantBuffer); 1 ObjectData[] (StructuredBuffer_SRV); 2 InstanceIndices[] (StructuredBuffer_SRV) | shadow, prepass, lit, sky, transparent, ID, mask |
| 1 Material | 0 MaterialConstants (ConstantBuffer, static); 1-5 BaseColor, MetallicRoughness, Normal, Occlusion, Emissive (Texture_SRV); 6-10 their glTF samplers (Sampler) | lit, transparent; shadow/prepass/ID only for MASK |
| 2 Lighting | 0 LightingConstants (volatile: directional lights, CSM matrices/splits, IBL params); 1 PunctualLights[]; 2 ClusterMasks[]; 3 ShadowCascades (texture2DArray); 4 SpotShadowAtlas; 5 IrradianceCube; 6 PrefilteredCube; 7 DfgLut; 8 AmbientOcclusion; 9 Exposure; 10 shadow compare sampler; 11 linear-clamp sampler | lit, transparent |
| Pass-local | set 0 = own textures/buffers + push constants ≤ 128 B | clusters, depth resolve, GTAO, resolve, exposure, bloom, tonemap, overlays, UI |

Shadow maps appear only in set 2, which is never bound while they are render targets, so NVRHI state tracking never sees a read/write conflict.
GLSL sample: `layout(set = 1, binding = 1) uniform texture2D u_BaseColorTexture;` sampled as
`texture(sampler2D(u_BaseColorTexture, u_BaseColorSampler), v_TexCoord0)`.

## 11. Frame pass list (Q11)

Example: 1080p, MSAA 4x. "Sets" refers to the descriptor-set table in §10.

| # | Pass | Kind | Writes (format, size) | Reads | Sets |
|---|---|---|---|---|---|
| 1 | Upload | copy | ObjectData, InstanceIndices, PunctualLights, Exposure (manual) | CPU | – |
| 2 | LightClusters | compute 3456 threads | ClusterMasks (8 x u32/cluster) | lights, view | local |
| 3 | ShadowCascades | depth-only x 4 | D32_SFLOAT 2048² x 4 array, std Z, clear 1 | casters | 0, 1 (MASK) |
| 4 | SpotShadows | depth-only x n | D32_SFLOAT 4096² atlas | casters | 0, 1 (MASK) |
| 5 | DepthPrepass | depth (+FS for MASK, A2C) | SceneDepth D32_SFLOAT MSAA4, reverse-Z, clear 0 | opaque + MASK | 0, 1 |
| 6 | DepthResolve | fullscreen | ResolvedDepth D32_SFLOAT 1x (closest sample → `gl_FragDepth`); skipped at 1x | SceneDepth (texture2DMS) | local |
| 7 | GTAO | compute x 4 | ViewDepth R32F (5 mips), AO term + edges, AmbientOcclusion R8_UNORM 1x | ResolvedDepth | local |
| 8 | OpaqueLit | raster, depth EQUAL, no write | SceneColor RGBA16F MSAA4, clear 0 | all lighting | 0, 1, 2 |
| 9 | Sky | fullscreen at z = 0, EQUAL | SceneColor | source cube (mip 0) | 0 + local |
| 10 | Transparent | raster back-to-front, GEQUAL, no write, premultiplied | SceneColor | all lighting (no GTAO) | 0, 1, 2 |
| 11 | ColorResolve | fullscreen | HDRColor RGBA16F 1x (tonemap-weighted) | SceneColor (texture2DMS) | local |
| 12 | AutoExposure (opt.) | compute x 2 | Histogram 256 x u32 → Exposure | HDRColor | local |
| 13 | Bloom | raster 6 down + 5 up | BloomChain RGBA16F ½ … 1/64 | HDRColor | local |
| 14 | Tonemap | fullscreen | ViewportColor RGBA8_UNORM (sRGB-encoded, dithered) | HDRColor, Bloom | local |
| 15 | SelectionMask (editor) | raster | R8_UNORM 1x | ResolvedDepth | 0 + local |
| 16 | WorldOverlay | raster | ViewportColor; ResolvedDepth read-only | world text; editor: grid, lines, icons, outline | 0 + local |
| 17 | ScreenUI | raster | ViewportColor | UI batches, SDF text | local |
| 18 | Present | raster | swapchain B8G8R8A8_UNORM | ImGui (viewport = `ImGui::Image(ViewportColor)`) or Player blit | – |
| – | PickingIDs (on click) | raster, scissored | R32_UINT + D32 1x → staging | ObjectData | 0, 1 (MASK) |

- At 1x MSAA, passes 6 and 11 are skipped (SceneDepth/SceneColor are already 1x). Every target is cleared explicitly (NVRHI uses LOAD).
- Opaque and prepass shaders declare `invariant gl_Position` and share one position function (§1 #13). Resizing recreates targets and keeps pipelines.
- Approximate memory at 1080p/MSAA4: SceneColor 66 MB, SceneDepth 33 MB, shadows 128 MB, IBL ~84 MB, all other targets ~60 MB.

## 12. Golden-image tests on lavapipe (Q10)

- **Device:** pick the physical device whose `VkPhysicalDeviceDriverProperties::driverID == VK_DRIVER_ID_MESA_LLVMPIPE` (13,
  `vulkan-headers/include/vulkan/vulkan_core.h:6367`). In CI also set `VK_LOADER_DRIVERS_SELECT=*lvp*` (loader ≥ 1.3.234,
  `web/LoaderInterfaceArchitecture.md:763-784`) so GPU ICDs are not loaded. If lavapipe is missing, the test reports **skipped**
  (CTest `SKIP_RETURN_CODE`), never passed. Headless: no surface; read ViewportColor back via a staging texture.
- **Determinism, engine side:** fixed time and frame index, manual exposure, `NoiseIndex = 0`, deterministic dither, total-order draw
  sorting, no float atomics, every target cleared and every buffer initialized, validation layers on (any VUID error fails the test).
- **Determinism, lavapipe side:** output depends on the Mesa/LLVM version and on CPU features through JIT codegen (vector width, FMA).
  Pin `LP_NUM_THREADS` in CI and offer `GALLIUM_OVERRIDE_CPU_CAPS` (`rendering-refs/mesa/envvars.html`, LP_NUM_THREADS, GALLIUM_OVERRIDE_CPU_CAPS;
  `LP_NATIVE_VECTOR_WIDTH` in `mesa/llvmpipe.html`) to align machines. Record the lavapipe `driverInfo` string in the suite manifest and warn on mismatch.
- **Metric:** per pixel, the max absolute channel difference in 8-bit display-encoded space. A pixel is *bad* if > 4 (absorbs ±1 dither and float drift).
  Fail if bad pixels > 0.2% **or** mean absolute error > 0.5 (catches global shifts that the per-pixel threshold misses). Thresholds can be overridden
  per test, with a justification comment. FLIP (NVlabs, BSD-3) is more perceptual but is not a pinned dependency and is unnecessary for
  same-device comparisons; SSIM is less interpretable.
- **Sizes and storage:** 256x256 per feature, 640x360 for the all-features test scene, MSAA 4x, the "Test" quality preset (§4). RGBA8 PNGs
  (stb_image_write) in the test module's `Golden/<Suite>/<Name>.png` (`.gitattributes` already marks `*.png` binary). On failure, write
  `<Name>.actual.png` and `<Name>.diff.png` (|Δ| x 8 heat map) to `build/<preset>/TestOutput/Golden/`.
- **Safe update workflow:** `ONYX_UPDATE_GOLDENS=1 ctest -L golden` overwrites goldens only for failing tests and still reports them
  **failed** ("updated, re-run"), so an update run can never be green. The developer reviews the actual/diff PNGs and commits goldens separately with the reason
  and the Mesa version. CI asserts that the variable is unset.
- **Numeric GPU tests** (tolerance-based, no images): white furnace (rough metals ≈ background within 2% with multiscatter), DFG LUT
  vs a CPU reference, cube-face mapping round trip, irradiance of a constant environment = L, the cluster mask for analytic light placements,
  and picking readback of a known entity.
- **Golden coverage:** roughness x metallic sphere grid, NormalTangent(Mirror)Test, every alpha mode, IBL and sky, CSM (cascade
  boundaries), spot shadows, GTAO, bloom, each tonemapper, MSAA edges, transparency order, grid, outline, icons, lines, SDF text.

```cpp
namespace Onyx {

	// Golden-image comparison thresholds; values are in 8-bit display-encoded units.
	struct ImageDiffThresholds
	{
		uint8_t PixelTolerance = 4;            // A channel difference above this makes the pixel "bad"
		float MaxBadPixelRatio = 0.002f;       // Fraction of bad pixels allowed
		float MaxMeanAbsoluteError = 0.5f;     // Mean over all pixels and RGB channels
	};

	struct ImageDiffResult
	{
		uint32_t BadPixels = 0;
		float MeanAbsoluteError = 0.0f;
		uint8_t MaxError = 0;
		bool Passed = false;
	};

	// Compares two RGBA8 images of equal size. Fills outDiff (optional) with an amplified |delta| heat map.
	// Returns Passed = false with a logged error when sizes differ; never asserts on image data.
	ImageDiffResult CompareImages(const Image& expected, const Image& actual, const ImageDiffThresholds& thresholds,
		Image* outDiff = nullptr);

}
```

## 13. Risks and open items

- **Performance is unmeasured on Onyx code** (only published XeGTAO numbers exist). This is resolved in the first renderer milestone by NVRHI timer queries
  (`createTimerQuery`/`beginTimerQuery`/`getTimerQueryTime`) around every pass, against an initial 1080p mid-GPU budget: shadows 1.5 ms, prepass 0.5,
  GTAO 0.6, lit 3.0, post 0.7.
- **macOS cannot be tested here.** Every feature used is documented as supported by MoltenVK 1.4.2 (§1 #4, #13), and there are no geometry shaders, wide lines, depth
  clamp or bindless. Verified when a macOS runner or machine is available (planned with the CI work).
- MSAA 4x costs ~100 MB at 1080p; GTAO shows slight halos at MSAA edges (1x AO); fixed-kernel PCF penumbrae vary per cascade;
  emissive is display-referred (a deliberate deviation from fully physical units); SDF text is soft at small sizes.
- Lavapipe version drift can churn goldens. Mitigated by the tolerances, manifest warnings and the update workflow above.

## 14. References

- Filament PBR doc: https://google.github.io/filament/Filament.md.html · Materials: https://google.github.io/filament/Materials.md.html
  · shaders: https://github.com/google/filament/tree/main/shaders/src · tone mappers: https://github.com/google/filament/blob/main/filament/src/ToneMapper.cpp
- glTF 2.0 spec (Appendix B BRDF): https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html · KHR_lights_punctual:
  https://github.com/KhronosGroup/glTF/tree/main/extensions/2.0/Khronos/KHR_lights_punctual
- Khronos glTF Sample Renderer: https://github.com/KhronosGroup/glTF-Sample-Renderer · PBR Neutral:
  https://github.com/KhronosGroup/ToneMapping/tree/main/PBR_Neutral
- MikkTSpace: https://github.com/mmikk/MikkTSpace · Heitz 2014, masking-shadowing: https://jcgt.org/published/0003/02/03/
- Karis 2013, UE4 shading (split sum): https://cdn2.unrealengine.com/Resources/files/2013SiggraphPresentationsNotes-26915738.pdf
- Lagarde & de Rousiers 2014, Moving Frostbite to PBR:
  https://seblagarde.wordpress.com/wp-content/uploads/2015/07/course_notes_moving_frostbite_to_pbr_v32.pdf
- GPU Gems 3 ch. 20, GPU-based importance sampling:
  https://developer.nvidia.com/gpugems/gpugems3/part-iii-rendering/chapter-20-gpu-based-importance-sampling
- XeGTAO: https://github.com/GameTechDev/XeGTAO · Jimenez et al. 2016, GTAO:
  https://www.activision.com/cdn/research/Practical_Real_Time_Strategies_for_Accurate_Indirect_Occlusion_NEW%20VERSION_COLOR.pdf
- Castaño 2013, shadow mapping summary: http://the-witness.net/news/2013/09/shadow-mapping-summary-part-1/ · MJP, shadow sample:
  https://therealmjp.github.io/posts/shadow-maps/ · MJP, MSAA overview: https://therealmjp.github.io/posts/msaa-overview/
- Olsson et al. 2012, clustered shading: https://www.cse.chalmers.se/~uffe/clustered_shading_preprint.pdf
- Jimenez 2014, CoD:AW post-processing (bloom, interleaved gradient noise):
  http://www.iryoku.com/next-generation-post-processing-in-call-of-duty-advanced-warfare · LearnOpenGL bloom write-up:
  https://learnopengl.com/Guest-Articles/2022/Phys.-Based-Bloom
- Auto-exposure histogram: https://bruop.github.io/exposure/ · Gjøl 2016, banding and dithering: http://loopit.dk/banding_in_games.pdf
- AgX: https://github.com/EaryChow/AgX_LUT_Gen · https://iolite-engine.com/blog_posts/minimal_agx_implementation
- Golus: grid https://bgolus.medium.com/the-best-darn-grid-shader-yet-727f9278b9d8 · wide outlines
  https://bgolus.medium.com/the-quest-for-very-wide-outlines-ba82ed442cd9 · alpha to coverage
  https://bgolus.medium.com/anti-aliased-alpha-test-the-esoteric-alpha-to-coverage-8b177335ae4f
- Green 2007, SDF glyphs: https://steamcdn-a.akamaihd.net/apps/valve/2007/SIGGRAPH2007_AlphaTestedMagnification.pdf
- Vulkan spec: https://registry.khronos.org/vulkan/specs/latest/html/vkspec.html (chapters fetched from KhronosGroup/Vulkan-Docs)
- Mesa llvmpipe and env vars: https://docs.mesa3d.org/drivers/llvmpipe.html · https://docs.mesa3d.org/envvars.html · Vulkan loader:
  https://github.com/KhronosGroup/Vulkan-Loader/blob/main/docs/LoaderInterfaceArchitecture.md · FLIP: https://github.com/NVlabs/flip
- Cycles equirect mapping: https://github.com/blender/blender/blob/main/intern/cycles/kernel/camera/projection.h · Poly Haven HDRI:
  https://polyhaven.com/a/kloofendal_48d_partly_cloudy_puresky
