# Renderer

## Modules
| Target | Path | Contents |
|---|---|---|
| `f99_platform` | `platform/` | SDL3 window (Vulkan, resizable, high-DPI pixel sizes), event pump, fullscreen toggle (F11 / Alt+Enter, borderless desktop), ESC = quit; XDG directories (`userDirs()`: config/data/state/log). |
| `f99_renderer` | `renderer/` | Backend-neutral interface (`f99/renderer/renderer.hpp`): `Image`, `MeshData`/`Vertex` (pos, normal, uv, rgba; 16/32-bit indices chosen automatically), `Material` (texture, opaque/alpha blend, alpha-test cutoff, double-sided), `DrawItem` (mesh + material + model matrix), `Camera` (look-at, explicit vertical FOV, aspect), `SpriteBatch` (virtual 640x480 UI), `RenderSettings`, `computeLayout()`. |
| `f99_renderer_vk` | `renderer/vulkan/` | Vulkan 1.3 backend (`createVulkanRenderer()`). |
| `f99_scenes` | `app/scenes.*` | Demo scenes from original assets (`pitch`, `ui`), shared by the app and tests. |
| `fifa99` | `app/main.cpp` | Executable: window mode or `--screenshot`. |

## Vulkan backend
* Requires Vulkan 1.3 with `dynamicRendering` + `synchronization2` (also enables the core
  `shaderDemoteToHelperInvocation`, which glslc emits for `discard`). Devices lacking them are
  listed with the reason in the error; no driver/device at all throws `NoVulkanDevice`
  (tests turn that into exit 77 = skip).
* Optional features: every supported Vulkan 1.1/1.2/1.3 feature is enabled except robustness and
  capture-replay; `VK_KHR_acceleration_structure` + `ray_query` + `deferred_host_operations` (and
  `ray_tracing_pipeline` when present) are enabled when usable, and mesh buffers then also carry
  `SHADER_DEVICE_ADDRESS` + AS-build-input usage. `Renderer::caps()` reports `rayQuery`,
  `rayTracingPipeline` and `hdrOutput` (surface offers HDR10; `VK_EXT_swapchain_colorspace` is
  enabled on the instance for window renderers). The launcher greys out RT options from its own
  extension query.
* Sources: `vk_renderer.cpp` (core: device, resources, forward frame, output, present),
  `vk_lit_pipeline.cpp` (lit pipeline), pass files `vk_ao.cpp`, `vk_rt.cpp`, `vk_upscale.cpp`,
  `vk_post.cpp`; internal headers `vk_backend.hpp`, `vk_passes.hpp` (hook contract), `vk_lit.hpp`.
  CMake globs `src/*.cpp` and the shader stages in `shaders/`, so new pass/shader files need no build edits.
* Device choice: discrete > integrated > virtual > CPU, one queue family with graphics (+present).
* Validation: `--vk-validation` or `F99_VK_VALIDATION=1` enables `VK_LAYER_KHRONOS_validation` and a
  debug-utils messenger (warnings + errors, also during instance create/destroy). Every message is
  logged and counted (`validationMessageCount()`, or a caller-owned `VulkanConfig::validationCounter`
  that outlives the renderer). The app exits with 3 and tests fail when the count is non-zero.
  Debug-utils labels (`scene`, `ui`, `output`, `upload`) are emitted whenever the extension exists.
* Frame: scene pass into an internal RGBA8 target (+ depth; 4x MSAA with resolve in enhanced mode
  when supported) → opaque draws, alpha draws sorted back to front, then the UI batch → output
  image cleared black and the scene target blitted into `Layout::dest` → present or read back.
  Window and offscreen output share this path, so screenshots show exactly what the window shows.
* All formats are UNORM (no sRGB conversion): the 1998 game blended in gamma space.
* Two frames in flight (fence, acquire semaphore, command pool, UBO and UI vertex buffer per
  frame); one render-done semaphore per swapchain image. The swapchain (FIFO, `TRANSFER_DST`
  usage) is recreated on `OUT_OF_DATE`, `SUBOPTIMAL` or a changed drawable size; a zero-sized
  (minimised) window skips frames.
* Resources: one `VkDeviceMemory` per buffer/image (`ponytail:` ceiling noted in code:
  sub-allocate past ~4096 allocations); uploads through staging buffers on a one-shot command
  buffer; textures get a full mip chain built with linear blits. Descriptor set 0 = per-frame UBO
  (view-projection, UI projection), set 1 = texture; push constants = model matrix + alpha cutoff.
  Pipelines (opaque, alpha, UI) are created on first use per sample count; cull mode is dynamic.
  `createTexture/createMesh` with a cache key return the existing resource for that key.
  Destroying a resource waits for the device to go idle (fine for load-time churn).
* Samplers: nearest (+ nearest mip) in original mode, trilinear + up to 16x anisotropy in enhanced;
  repeat or clamp per texture.
* Shaders: `renderer/vulkan/shaders/*.vert|*.frag`, compiled by `glslc -mfmt=num` at build time to
  SPIR-V word lists that `vk_renderer.cpp` `#include`s into arrays. No shader files at runtime.
  (`#embed` was not used: GCC 16 accepts it cleanly but Clang 23 warns "#embed is a Clang
  extension" in C++ mode, and it yields bytes where Vulkan wants aligned 32-bit words.)
* Shutdown: `vkDeviceWaitIdle`, then every object is destroyed; tests require zero messages.
* Profiling (`Renderer::stats()`, docs/PERFORMANCE.md): draws, pipeline/descriptor binds, command
  recording time, GPU frame time from two timestamp queries per frame in flight (read after the
  fence wait the next use of the slot does anyway), streamed bytes, live image/buffer memory.
  `VulkanConfig::presentMode` (FIFO default/fallback; `fifa99 --present mailbox|immediate`).
  `renderOffscreen` keeps its output image and readback buffer between calls of one size; the
  buffer is HOST_CACHED (CPU reads of write-combined memory cost ~45 ms per 2560x1440 frame).

## Enhanced menu artwork

Enhanced mode uses the bundled artwork even with `ui_upscale` off. That setting scales
menu controls and text from 1× to 4×. Original mode ignores bundled artwork and overrides.

The front end, pause and replay menus match shared artwork by bitmap content. Unmatched
images, video and palette edits keep the game's graphics. Names, scores and option values
are drawn live, not baked into the photos.

* `SCENES`: 65 full-screen photos. Each wide image is 3840×1080 with a 1440×1080 centre;
  each tall image is 720×1280 with a 720×540 centre. The original 4:3 area stays aligned
  with the controls. Only the margins stretch beyond 32:9 or 9:16.
* `SPRITES`: 4× artwork aligned to the original silhouettes. The restoration used GPT Image 2
  on 19 sprite sheets and retained source-derived lettering masks and small flags.

These two folders are bundle-only. The English licensing, title and Match Select screens
use separate layers. Their centre image fits the viewport at its own aspect ratio (16:9 for licensing,
4:3 for the title and main menu). Wider views reveal more of `EXT-LEFT.png` and `EXT-RIGHT.png`;
taller views reveal `EXT-TOP.png` and `EXT-BOTTOM.png` in the same screen folder. Beyond 32:9
or 9:16, only the extensions stretch. Buttons and click targets keep their original positions
relative to the centre image.

For [local overrides](INSTALL.md#enhanced-menu-artwork), put straight-alpha PNGs under `ui/`
in the user data folder, not in the game files. A missing or invalid override falls back to
the bundled PNG for that layer.

* `LEGALSCR/BACK-BACK.png`: 3840×2160. The whole image fits inside the selected aspect ratio.
* `TITLE/BKGD-BACK.png`: 2880×2160 including the copyright line. `TITLE/PRES.png` is the
  blinking prompt, 603×99 at (2106, 2025) within that image.
* `MATCHSEL/<object>-<shape>.png`: uppercase LAY object name and FSH tag. Include the background
  (`BACK-BACK.png`, 2880×2160), button states (for example `QKBN-BTNN.png`, `QKBN-BTNH.png`
  and `QKBN-BTNP.png`), navigation icons, heading, logo and animation frames. For dimensions,
  multiply each edge of the original bitmap on the menu by 4.5 and round halves up before
  subtracting left from right and top from bottom. `HELP-<focused object>.png` is the caption,
  828×85 at (216, 1967). Leave the side bars out of the images.
* `STADIUM/ADDA.png` through `STADIUM/ADDM.png`: 1024×128 advertising boards.
* `HUD`: 8× the original dimensions. `CLOCK.png` (648×184), `TRIP8B.png` (font atlas),
  `FRND.png` (Friendly badge), `TGT0.png` (shared target), `RPL0.png` (radar dot) and
  `RPIT`, `RSP0`, `RSP1`, `RBAL`, `AL00`, `AL01`, `AUL0`, `AUL1`, `SPT3`, `SPB0`, `SA00`,
  `SB00` with the same `.png` extension.

## Presentation modes
| | original | enhanced, `--aspect 4:3` | enhanced, `--aspect wide` |
|---|---|---|---|
| 3D resolution | 640x480 | largest 4:3 rect of the output × render scale | full output × render scale |
| Upscale | `output_filter`: nearest blit (default), integer, sharp bilinear, CRT | none at scale 1; area/bilinear resolve otherwise | same |
| Scene target | RGB565 + 4x4 ordered dither (THRASH D3DA: 16-bit surface, DITHERENABLE at 0x60004358) | RGBA8 | RGBA8 |
| Output | 4:3 pillarbox/letterbox, black bars | 4:3 pillarbox | full width |
| Anti-aliasing | off | MSAA 1/2/4/8 (clamped to the device), SSAA via render scale > 1, FXAA | same |
| Texture filter | nearest (exe) | nearest / bilinear / trilinear / anisotropic 2–16×, full mip chains | same |
| Shadows | planar, per body part (Player_drawShadow 0x415024), ball blob `bsha` | shadow maps (below), or planar with `shadows = off` | same |
| UI (640x480 virtual) | in the 640x480 target | output resolution | output resolution, HUD in the screen corners |
| Front-end / pause menus | 640x480 software composite | controls and text at 640·s × 480·s over restored photos where available | centred 4:3 layout; restored backgrounds fill the viewport |

Original mode never changes its 640x480 image: every option except `output_filter` applies to the enhanced
presentation only, and nothing here touches the simulation. Original-mode shots and the visual goldens are
byte-identical with the enhanced code in place (checked against a pre-change build: pitch, ui, title,
team select, match ticks 0/150/300 day 640x480 and night 1280x960).

### Options

Every key below except `device` / `validation` can also be changed in the game: Options → Audio/Visual → the four
"Graphics" rows (docs/FRONTEND.md FOPTION; the in-match pause options too, except in network play). Changes apply
at once: `app::applyGraphics` (app/graphics.cpp, also the start-up mapping) feeds `Renderer::setSettings`, which
rebuilds what the change needs on the next frame (MSAA targets, shadow map, FSR / TAA images, HDR10 swapchain) and
drops the temporal history (TAA / FSR / AO / GI / exposure) so the old look does not blend into the new one; vsync
and `fps_limit` go through `Renderer::setPresentMode` (swapchain recreated), window mode / resolution through
`platform::Window::setMode` (fullscreen = exclusive mode closest to the resolution, borderless = desktop; a game
started fullscreen still opens desktop fullscreen). The game writes settings.ini the way the launcher does (fresh
load, `[graphics]` replaced, atomic save).

| settings.ini `[graphics]` | CLI | launcher (Graphics page) | values |
|---|---|---|---|
| `msaa` | `--msaa N`, `--no-msaa` | MSAA | 1, 2, 4, 8 |
| `render_scale` | `--render-scale F` | Render scale | 0.5–2.0 (> 1 = SSAA) |
| `post_aa` | `--aa off\|fxaa` | Post anti-aliasing | off, fxaa |
| `filter`, `anisotropy` | `--filter nearest\|bilinear\|trilinear\|aniso`, `--anisotropy N` | Texture filtering, Anisotropy | 2–16 |
| `shadows`, `shadow_resolution` | `--shadows on\|off`, `--shadow-res N` | Soft shadows, Shadow resolution | 1024, 2048, 4096 |
| `hud_scale`, `hud_anchor` | `--hud-scale PCT`, `--hud-anchor on\|off` | HUD scale, HUD in the corners | 50–200 % |
| `ui_upscale` | `--ui-upscale on\|off` | High-resolution menus and text | |
| `output_filter` | `--output-filter nearest\|integer\|sharp\|crt` | Scaling (original) | |
| `vsync`, `fps_limit` | `--vsync on\|off`, `--fps-limit N` | Vertical sync, Frame limit | FIFO / MAILBOX; 0 = off, ≤ 1000 |

### Widescreen policy
Never stretch. The camera's vertical FOV is fixed; the horizontal FOV follows the viewport aspect
(Hor+), so 16:9 shows more of the pitch at the sides with identical object proportions
(`test_vulkan_offscreen` checks that a quad has the same pixel size at 640x480 4:3 and 854x480
wide). The 2D UI keeps its 4:3 layout centred, except the match HUD: `SpriteBatch::setAnchor(anchor,
pivot, scalable)` tags the following quads (vertex `pos.z` = edge, normal = pivot/scale flag) and `ui.vert`
moves Left/Right quads by the side-bar width and scales them by `hud_scale` around the pivot. The scoreboard
anchors left at (0,0), the radar right at (640,0); full-screen fades use `Stretch`. Original mode is always 4:3
and ignores anchors (`uiParams.y == 1`).

### Post pass (`Layout::post`)
Only used when needed, so the default paths stay a plain blit: original sharp/CRT, enhanced render scale ≠ 1
or FXAA. `post.frag` modes: 0 area resample (box-filtered downscale = SSAA resolve, bilinear when
undersampling), 1 FXAA (Lottes' 3.11 console variant) then area resample, 2 sharp bilinear (integer-nearest
prescale + bilinear for the fractional rest), 3 CRT (sharp bilinear + per-row gaussian scanlines + RGB aperture
mask). In enhanced mode the UI is drawn after the post pass at output resolution.

### Shadow maps (enhanced)
`MatchScene` turns each original shadow light (sun or up to 4 floodlights, rparms) into a `ShadowLight`: a
perspective frustum from the light position over the pitch (±dims/2 + 400 gu, y 0..250), colour and strength
from the planar shadow colour rparms +0x1C with strength 1 − (1 − a)² (the planar shadows blend each body part
separately, so overlaps darken twice). Players (skinned) and a shadow-only icosphere for the ball cast
(`DrawItem::kCastShadow`, `kShadowOnly`); the pitch, lines and markers receive (`Material::receiveShadow`).
The backend renders depth into a D32 2D array (one layer per light, `shadow_resolution`²) and
`textured.frag` samples it with a hardware-compare sampler and 16-tap rotated Poisson PCF. Planar shadows
and the `bsha` ball blob are skipped only when shadow maps are on.

### Enhanced lit pipeline (`Frame::lighting.enabled`)
Enhanced frames that enable `Frame::lighting` take the deferred path; everything else (original mode, front
end, tests, unlit scenes) keeps the forward path above unchanged. Single-sample (MSAA is forward-only; AA is
the upscale pass's job). Frame order (`vk_lit_pipeline.cpp`):
1. shadow maps (as above), then the **G-buffer** at the render extent: opaque draws and opaque world runs into
   albedo `R8G8B8A8_SRGB` (linear albedo = sRGB-decoded texture × `mix(1, vertex colour/.lm prelight,
   bakedLightMix)` × colour scale; a = emissive / 4), normal `RGBA16F` (octahedral world normal, roughness,
   F0 or −1 = unlit), motion `RG16F` (previous − current UV, unjittered) and `D32_SFLOAT` depth. Rigid normals
   use `mat3(model)` (normalised); skinned ones `Σ wᵢ·mat3(Jᵢ)·nᵢ` (`SkinVertex::normal`); double-sided
   materials flip the normal to the viewer. Zero normals or `Material::lit = false` are unlit (albedo out).
   `depthWrite = false` opaque draws (the 1998 pitch) do write G-buffer depth, slope-biased back so coplanar
   lines and decals still win. Motion uses `DrawItem::prevModel`, `Frame::prevJoints` and the last frame's
   view-projection. A cut, change of render or display extent, settings change or switch between offscreen
   and window rendering starts a new history: current camera, model and palette supply both sides of motion.
2. hooks **ao** then **rt** (ao, `vk_ao.cpp`: GTAO / SSAO traced at the render extent, or half of it above 1440
   rows, from depth + facet normals reconstructed from depth, radius 40 units ≈ 1 m with a distance falloff so far
   occluders leave no halo; a joint-bilateral 4×4 resolve (depth plane + normal weights) and motion-vector temporal
   accumulation (reprojected-depth disocclusion, history clamped to the local range, reset on `historyValid`);
   contact shadows: 16-step depth march of 16 units towards the key light — first directional light, else the
   strongest spot — with a 8-unit occluder thickness, on up-facing receivers only; `ao` g = its visibility); 3. the **HDR pass** (`RGBA16F`): fullscreen **composite**
   (GGX + Lambert per `LocalLight`: directional = colour; point/spot E = colour·(1000/d)²·saturate(1−(d/range)⁴)²,
   spot cone smoothstep(outerCos, innerCos); visibility from the RT shadow mask or the PCF shadow map of
   `shadowMap ≥ 0` lights; ambient = the environment's irradiance / π (`sky.glsl`: `Lighting::skyColor` at the
   zenith falling to `horizonColor` with (1 − y)², `groundColor` below) or the traced GI, × multi-bounce AO, plus for
   roughness < 0.8 the environment mirrored through the split-sum BRDF under specular occlusion; the key light ×
   contact shadow; emissive; linear fog; pixels without geometry show the sky with the first directional light's
   disc and aureole, so `Frame::background` is not drawn in lit frames), then forward-lit (shadow maps, no
   screen-space terms) the alpha world runs with `depthWrite = false` (ground layers: pitch lines, snow cover,
   puddles), the alpha draws back to front, and the other alpha world runs;
4. hooks **upscale** then **post** (below) into the RGBA8 output;
5. the UI into that output, then the usual output pass (blit or `post.frag`) and present / readback.

**Post chain** (`vk_post.cpp`, compute at display size, intermediates `RGBA16F` in `GENERAL`):
* auto exposure (`auto_exposure`): 256-bin log2-luminance histogram of every 2nd pixel (centre weighted),
  mean of the 40th–95th percentile, EV = 0.6 × (key − mean) clamped to `[auto_exposure_min, max]`, adapted
  exponentially at `auto_exposure_speed` per second (reset on lost history and for offscreen stills); `exposure`
  is the bias on top (the manual EV when off). The key is calibrated so the day rigs meter to about EV 0.
* depth of field (`depth_of_field`, frames with `Frame::post.dofFocus > 0`: replays and cut-scenes, focused on
  the player / ball nearest the view axis): signed CoC from depth (`dof_aperture`, grows with narrower FOV) at a
  ~540-line work resolution, 16×16 tile max, Gustafsson scatter-as-gather bokeh (background behind a sharp
  subject is clamped to its CoC: no haloes; near blur spills over), CoC-weighted upsample.
* motion blur (`motion_blur`): McGuire tile-max / neighbour-max (tile = height / 54) and a 15-tap
  reconstruction from `LitFrame::motion` and depth; shutter = rig `motion_blur`.
* bloom (`bloom`): 13-tap downsample chain from half size (exposed, soft threshold `bloom_threshold`, Karis
  average on the first level), tent upsample; energy-conserving: `bloom_intensity` of the above-threshold light
  is moved into the blur rather than added.
* output (`post_final.frag`): chromatic aberration, exposure, bloom, tint, contrast (log, around 0.18),
  saturation, vignette, tonemap (`tonemapper`: AgX with a slightly punchy look, Narkowicz ACES fit, luminance
  Reinhard, or off: the exposed colour clipped at white), film grain (per-frame value noise, weaker in highlights),
  1-step triangular dither, sRGB encode.
* HDR10 (`hdr_output`, `caps().hdrOutput`, present() only): `A2B10G10R10` + `VK_COLOR_SPACE_HDR10_ST2084_EXT`
  swapchain and `vkSetHdrMetadataEXT` (BT.2020, max = `hdr_peak_nits`); the tonemapper runs as
  P·T(x / s) with P = peak / paper white and s chosen so midtones match SDR, then BT.2020 PQ into the post pass's
  own `A2B10G10R10` image (published as `LitFrame::output`). The output shader always runs on that swapchain;
  unlit frames and the UI are converted from sRGB to PQ at `hdr_paper_white_nits`. Offscreen renders stay SDR.

Hook contract (`vk_passes.hpp`): each phase-2 file implements `LitPass::record(LitFrame&)` and owns its
resources. `LitFrame` carries the frame, settings, command buffer, frame slot, render/display extents,
jittered and unjittered matrices (Halton(2,3) jitter only when the upscale pass's `wantsJitter()`; it also picks
`renderExtent()`), `historyValid`, `sampleIndex` (the common phase for jitter, RT, AO, motion blur, grain and
dither; restarts at zero with history even without AA), and the named targets `depth, albedo, normal, motion, hdr` (core),
`shadowMask, ao, gi` (+ `shadowMaskLight[4]`, `giReplacesAmbient`; defaults 1×1 white/white/black),
`hdrDisplay` (upscale output) and `output` (post output). Every `Target` carries its layout; passes call
`transition()` and publish their own images by assigning the target. Helpers on the backend:
`createShader`, `createGraphicsPipeline(PipelineDesc)`, `createComputePipeline`, `createImage/Buffer`, `immediate`.

**Ray tracing** (`vk_rt.cpp`, `rt_*.comp`; `rt_shadows` / `gi = raytraced` with `RenderCaps::rayQuery`, no
ray-tracing pipeline needed). Acceleration structures: one compacted BLAS per static mesh (built on first use),
one per skinned draw (compute-skinned `Vertex` copy each frame, refit, rebuilt every 32 frames), a TLAS per frame
from `Frame::draws` (opaque lit draws, alpha-tested ones with the texture alpha test in the ray query; unlit and
plain alpha-blended draws are left out). Shadow rays only see `kCastShadow`/`kShadowOnly` items and skinned draws
(not the stadium; emissive surfaces never cast). Shadows: up to 4 lights with `castsRtShadow` (directional first,
then the brightest) get a mask channel; one cone/disk-sampled ray (`sourceRadius`) per texel and light, IGN + R2
noise, 4 rays on a history reset, temporal accumulation (motion-vector reprojection, distance-based disocclusion,
3×3 mean ± 1.25σ clamp, ≤ 24 frames), edge-aware à-trous (steps 1/2/4, skipped where the history is long).
GI: one cosine ray per texel at ¼ of the shadow resolution, 600 units long (miss = the environment along the ray;
hit = albedo × (direct light with a shadow ray for the mask lights + the environment's ambient) + emissive; hits
within ~16 units and in the far half of the ray fade to the environment, so GI adds local occlusion and bounce
while the picture's level stays that of the analytic ambient), the same denoise (≤ 32 frames), joint-bilateral
upsample, `giReplacesAmbient` (forward-lit transparents keep the analytic ambient). Shadows trace at full resolution up to 2.6 MP and half above (4K). RX 7900 XTX,
day / floodlit night: +0.9 / +1.0 ms at 1080p, +1.8 / +1.9 ms at 4K. `F99_VK_NO_RT=1` hides ray query (fallback
testing).

#### Upscale pass (`vk_upscale.cpp`)
- `taa`: native-resolution TAA (`taa.comp`): Halton(2,3) jitter (8 phases, restarted whenever history is
  invalid), motion of the closest-depth 3×3 neighbour, 5-tap Catmull-Rom history, YCoCg variance clipping
  (γ 1.25, inside the 3×3 min/max) on `c / (1 + max(c))`-tonemapped colour, per-pixel sample count (1/n blend
  up to 16), disocclusion when no previous linear depth around the reprojected point is within 5 % of the
  closest neighbour's (then a 1-2-1 tent of the current frame instead of the aliased sample). Then CAS
  (`cas.comp`, `sharpness`; 0 = copy).
- `fsr_*`: AMD FidelityFX FSR 3.1.4 (`renderer/vulkan/fsr`, SDK v1.1.4 in `third_party/FidelityFX-SDK`, SPIR-V
  blobs built by `tools/ffx_fsr3_blobs.py`; ported from IKV, see `F99-PROVENANCE.txt`). Render size from the
  quality mode (1×/1.5×/1.7×/2×), FSR's jitter phase count, HDR input, RCAS = `sharpness`, lit texture LOD bias
  `log2(render/display) − 1`. No reactive mask (transparents rely on FSR's own luma heuristics). Device or
  context failure falls back to TAA.
- `frame_generation` (window only): `afterPost` runs FSR 3.1.4 optical flow + frame interpolation (its own
  `ffxFrameInterpolationPrepare`, so it also works with `taa`/`off`) on the HUD-less LDR output; the UI is drawn
  into the generated and the real frame. A reset (including the first frame after resize or a gap in generation)
  shows the real frame twice. Generation uses real-frame intervals even when upscaling is off. `present()` then
  hands both images to a presenter thread (after IKV's present loop): it waits for the frame's fence, presents the
  generated image at once and the real one half the measured frame interval (− 0.5 ms) after it. Needs an output
  layout without the output shader (`render_scale` 1, no FXAA). `--perf-report` shows `presented images / frame`;
  the log prints the present cadence every 600 presents (fifo + `fps_limit` 30: 60.0 fps; mailbox + 60: 120.0 fps,
  p1/p99 7.8/9.2 ms).
- Offscreen stills (`renderStill`, `--screenshot` / `--match-shots`) render a lit frame 8 times at the same
  snapshot, the first as a camera cut with zero motion, so temporal history resets and converges deterministically.

| settings.ini `[graphics]` | launcher (Match lighting and effects) | values (default) |
|---|---|---|
| `upscaler` | Anti-aliasing / upscaling | off, taa, fsr_native, fsr_quality, fsr_balanced, fsr_performance (taa) |
| `sharpness` | Sharpening | 0–1 (0.3) |
| `frame_generation` | Frame generation (FSR 3.1.4, window only) | (off) |
| `ao` | Ambient occlusion | off, ssao, gtao (gtao) |
| `contact_shadows`, `rt_shadows` | Contact shadows, Ray-traced shadows (needs ray query) | (on, on) |
| `gi` | Global illumination | off, ambient, raytraced (raytraced) |
| `bloom`, `auto_exposure` | Bloom, Automatic exposure | (on, on) |
| `tonemapper` | Tone mapping | aces, agx, reinhard, off (agx) |
| `hdr_output`, `hdr_peak_nits`, `hdr_paper_white_nits` | HDR output, peak brightness, paper white | (off), 400–10000 (1000), 80–500 (200) |
| `film_grain`, `vignette`, `chromatic_aberration`, `depth_of_field`, `motion_blur` | same names | (off, on, off, on, off) |

The game also takes any of these as `--gfx KEY=VALUE` (repeatable, validated like the file).

### Frame pacing
`fps_limit` sets `VulkanConfig::frameLimit`; `FramePacer` (`frame_pacer.hpp`) runs after `vkQueuePresentKHR`:
`sleep_until` to 1.5 ms before the deadline, then yield-spin, and resynchronises when more than one period
late. Measured with `--present immediate` at 2560x1440: 120 fps limit → interval p50 8.333 / p99 8.72 ms,
60 fps → 16.667 / 16.682 ms (docs/PERFORMANCE.md).

## Demo scenes (original assets)
* `pitch`: `DATA/STADIUM/PITCH_NM.FSH` grass (`--pitch CD|HD|…` selects another variant) on a
  105 x 68 m quad plus a darkened run-off area, broadcast-style camera on the halfway line, and
  `titlscrn.fsh` from `DATA/FEART/TITLE/TITLE.BIG` as a small sprite overlay. The pitch size and
  the 10.5 m texture tile are provisional until the executable's own values are reversed.
* `ui`: the 640x480 title screen through the SpriteBatch (1:1 in original mode at 640x480, within one
  RGB565 step of the source, asserted by `test_vulkan_assets`).

## Verification
```sh
cmake -S . -B build-vulkan -G Ninja -DF99_GAME_DIR=/path/to/FIFA99/cd
cmake --build build-vulkan
ctest --test-dir build-vulkan -R 'vulkan|renderer|platform|smoke' --output-on-failure

# screenshots (offscreen, no window)
export F99_GAME_DIR=/path/to/FIFA99/cd F99_VK_VALIDATION=1
build-vulkan/app/fifa99 --screenshot pitch_original.png --scene pitch --mode original --width 1280 --height 960
build-vulkan/app/fifa99 --screenshot pitch_wide.png --scene pitch --mode enhanced --aspect wide --width 1920 --height 1080
build-vulkan/app/fifa99 --screenshot ui_original.png --scene ui --mode original --width 1920 --height 1080

# window mode without showing a window (SDL offscreen driver + VK_EXT_headless_surface)
SDL_VIDEODRIVER=offscreen build-vulkan/app/fifa99 --scene pitch --frames 150 --smoke
# interactive
build-vulkan/app/fifa99 --scene pitch --mode enhanced --aspect wide
```
Tests: `test_renderer_layout` (layout, Hor+, batching; no GPU), `test_platform_paths`,
`test_vulkan_offscreen` (synthetic scene: vertex colours, depth test, culling, double-sided,
alpha blend/test, checkerboard texture, UI sprite, pillarbox, Hor+; all modes; MSAA 8x, SSAA 2x + FXAA,
0.5x render scale, HUD right anchor, original integer/sharp/CRT output, shadow map umbra and lit area),
`test_renderer_layout` also covers output filters, render scale and `uiSupersample`; `test_ui` the Lanczos
upscale and `HiResCompositor`; `test_config` the new keys; `test_matchrender_demo` the left-anchored scoreboard,
`test_vulkan_offscreen` also compares the first two lit frames after a resize and an explicit cut with TAA,
AA off and FSR Quality (or its device fallback), including grain, AO and RT where supported;
`test_vulkan_resources` (create/destroy churn, cache keys, 32-bit indices),
`test_vulkan_assets` (original scenes; needs `F99_GAME_DIR`), `fifa99_window_smoke` (swapchain
recreation through resize + fullscreen toggles). Vulkan tests force validation on and fail on
any message.

## Match extensions (see MATCH_RENDERING.md)
* GPU skinning: `MeshData::skin` (`SkinVertex`: 3 joint-frame positions, weights, joint bytes, optional 4
  light colours) on a second vertex stream; palettes in `Frame::joints` (per-frame storage buffer, set 0
  binding 1), `DrawItem::jointOffset`, `DrawItem::lightBlend`.
* `Material::colorScale`, `WorldBatch` (per-frame world triangles: billboards, shadows, markers, lines; lit by their
  face normal, or by `setNormal`'s for particles: rain and snow are lit from above),
  `Frame::background` (no depth, drawn first; unlit frames only), `Frame::fog` (linear eye-distance fog in the fragment shader),
  `Camera::leftHanded` (D3D-style view; front face flipped dynamically).

## Not yet
Deferred resource deletion, a memory sub-allocator.
