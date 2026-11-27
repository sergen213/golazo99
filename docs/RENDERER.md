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

## Presentation modes
| | original | enhanced, `--aspect 4:3` | enhanced, `--aspect wide` |
|---|---|---|---|
| 3D resolution | 640x480 | largest 4:3 rect of the output | full output |
| Upscale | nearest blit (chunky pixels) | none (1:1) | none (1:1) |
| Scene target | RGB565 + 4x4 ordered dither (THRASH D3DA: 16-bit surface, DITHERENABLE at 0x60004358) | RGBA8 | RGBA8 |
| Output | 4:3 pillarbox/letterbox, black bars | 4:3 pillarbox | full width |
| MSAA | off | 4x if supported (`--no-msaa`) | 4x if supported |
| UI (640x480 virtual) | in the 640x480 target | whole 4:3 target | centred 4:3 area |

### Widescreen policy
Never stretch. The camera's vertical FOV is fixed; the horizontal FOV follows the viewport aspect
(Hor+), so 16:9 shows more of the pitch at the sides with identical object proportions
(`test_vulkan_offscreen` checks that a quad has the same pixel size at 640x480 4:3 and 854x480
wide). The 2D UI keeps its 4:3 layout centred. Original mode is always 4:3.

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
alpha blend/test, checkerboard texture, UI sprite, pillarbox, Hor+; all modes),
`test_vulkan_resources` (create/destroy churn, cache keys, 32-bit indices),
`test_vulkan_assets` (original scenes; needs `F99_GAME_DIR`), `fifa99_window_smoke` (swapchain
recreation through resize + fullscreen toggles). Vulkan tests force validation on and fail on
any message.

## Match extensions (see MATCH_RENDERING.md)
* GPU skinning: `MeshData::skin` (`SkinVertex`: 3 joint-frame positions, weights, joint bytes, optional 4
  light colours) on a second vertex stream; palettes in `Frame::joints` (per-frame storage buffer, set 0
  binding 1), `DrawItem::jointOffset`, `DrawItem::lightBlend`.
* `Material::colorScale`, `WorldBatch` (per-frame world triangles: billboards, shadows, markers, lines),
  `Frame::background` (no depth, drawn first), `Frame::fog` (linear eye-distance fog in the fragment shader),
  `Camera::leftHanded` (D3D-style view; front face flipped dynamically).

## Not yet
Deferred resource deletion, a memory sub-allocator.
