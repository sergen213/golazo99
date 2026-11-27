# Performance (goal §21)

Measured 2026-11-26 on the match scene (`fifa99 --scene match`), the only part of the game with a
real per-frame load. Front-end screens are static 2D and were not profiled.

## Machine

AMD Ryzen 9 9950X3D (16C/32T), 30 GB RAM, AMD Radeon RX 7900 XTX (RADV NAVI31, Vulkan 1.4.363),
CachyOS kernel 7.3.6, KDE Plasma Wayland desktop at 160 Hz, OpenAL Soft output. RelWithDebInfo build (`-O2 -g`, GCC 16).
Other agents were compiling on the same machine during some runs, so wall-clock maxima carry noise;
the medians are stable across repeats.

## Instrumentation

`--perf-report FILE` writes a Markdown summary (n, mean, p50, p95, p99, max per metric, plus a
frame-interval histogram) and logs it. Code: `tools/perf` (`f99_perf`: `perf::Report`, `perf::Scope`,
`perf::AllocScope`, per-thread allocation counters), the hooks in `app/match_play.cpp`, and
`Renderer::stats()` in the Vulkan backend.

| metric | how it is measured |
|---|---|
| frame interval | steady clock between the starts of consecutive frames (pacing) |
| frame CPU | `CLOCK_THREAD_CPUTIME_ID` of the main thread over the frame (excludes blocking in present) |
| sim tick / audio / snapshot + camera | wall time of `SimRunner::tick`, the director + player update, `snapshotOf` + `MatchCamera::tick`, summed over the ticks in the frame |
| scene build | `interpolate` + `MatchScene::build`: pose sampling, joint palettes, LOD selection, draw list, HUD (skinning itself runs on the GPU) |
| present | `Renderer::present` (fence wait, acquire, record, submit, present) or `renderOffscreen` (also readback) |
| record cmds | CPU time of command-buffer recording inside present |
| GPU frame | two `vkCmdWriteTimestamp2` per frame (start, end of the command buffer), read after the fence wait the next use of the slot does anyway |
| draws / binds | `vkCmdDraw*`, `vkCmdBindPipeline`, `vkCmdBindDescriptorSets` counts of the last recorded frame |
| heap allocs | replacement `operator new` counting per thread (main thread only), total and inside scene build / present |
| streamed KB | host-visible per-frame uploads (UBO, sprite/world/background vertices, joint palettes) |
| image / buffer memory | sum of the `VkDeviceMemory` allocation sizes alive (textures + render targets / meshes + streams) |
| audio latency | OpenAL Soft `ALC_DEVICE_LATENCY_SOFT` (`ALC_SOFT_device_clock`), sampled once per frame |

`perf` and `heaptrack` are not installed (no root on this machine), and ptrace of a running process
is disallowed by Yama, so sampling profilers were not used. The load-time breakdown below comes from
temporary timers in a scratch copy of the tree.

## Methodology

`tools/perf/run_matrix.sh BUILD_DIR OUT_DIR 600` runs 600 ticks (20 s of game time, seed 1234,
Manchester Utd v AC Milan, Tele camera, no input) in 12 configurations:

- offscreen: `--screenshot` path, one rendered frame per tick, read back to host memory
  (640x480 `--mode original`; 2560x1440 `--mode enhanced --aspect wide`)
- windowed on the Wayland desktop with `--present fifo|mailbox|immediate`, same two resolutions/modes
- windowed through `SDL_VIDEO_DRIVER=offscreen` (headless surface, no display), fifo and immediate

Windowed runs use the real 30 Hz `TickClock` loop (`--smoke --windowed --match-ticks 600`) with audio.

Before/after builds were made from **the same source snapshot** (the tree was being edited by other
agents): "before" is the snapshot with `vk_renderer.cpp` and `match_scene.{cpp,hpp}` reverted to HEAD
and without the `prewarm` call; "after" is the snapshot as is. Both have the `--perf-report` hooks.
The before renderer has no `stats()` (GPU/draw columns empty) and ignores `--present` (always FIFO).
GPU times for the old renderer come from an earlier instrumented run on the same machine: 0.05 ms
(640x480 window), 0.19 ms (2560x1440 window), 0.15 / 1.27 ms (offscreen 640x480 / 2560x1440).

## Results

All times in ms. Allocations: main-thread `operator new` calls per frame.

| run | ver | frames | interval p50 / p99 / max | frame CPU p50 / max | scene build p50 / max | present p50 / p99 | GPU p50 | allocs/frame p50 | ticks/frame max |
|---|---|---:|---|---|---|---|---:|---:|---:|
| offscreen-640x480-original | before | 600 | 5.65 / 11.78 / 476 | 3.505 / 346.0 | 0.040 / 465.0 | 5.60 / 11.22 | - | 165 | 1 |
|  | after | 600 | 0.31 / 11.97 / 14 | 0.127 / 1.2 | 0.029 / 0.1 | 0.27 / 11.91 | 0.148 | 1 | 1 |
| offscreen-2560x1440-enhanced | before | 600 | 43.41 / 65.96 / 2358 | 40.012 / 385.5 | 0.049 / 2311.3 | 43.33 / 64.20 | - | 166 | 1 |
|  | after | 600 | 1.91 / 18.69 / 19 | 0.394 / 2.3 | 0.029 / 0.1 | 1.87 / 18.61 | 1.260 | 1 | 1 |
| window-640x480-original-fifo | before | 3046 | 6.25 / 6.96 / 2359 | 0.148 / 341.4 | 0.039 / 2357.6 | 6.20 / 6.83 | - | 158 | 15 |
|  | after | 3201 | 6.25 / 6.53 / 13 | 0.145 / 1.8 | 0.032 / 0.1 | 6.21 / 6.49 | 0.082 | 0 | 1 |
| window-2560x1440-enhanced-fifo | before | 3043 | 6.25 / 6.39 / 4999 | 0.152 / 347.7 | 0.039 / 4997.1 | 6.21 / 6.34 | - | 159 | 15 |
|  | after | 3205 | 6.25 / 6.35 / 7 | 0.162 / 1.7 | 0.035 / 0.1 | 6.21 / 6.31 | 0.190 | 0 | 1 |
| window-640x480-original-mailbox | before (=fifo) | 2924 | 6.25 / 7.10 / 3535 | 0.136 / 349.6 | 0.038 / 3533.6 | 6.20 / 6.90 | - | 158 | 15 |
|  | after | 16444 | 0.81 / 3.67 / 7 | 0.113 / 1.7 | 0.029 / 0.1 | 0.77 / 3.64 | 0.049 | 0 | 1 |
| window-2560x1440-enhanced-mailbox | before (=fifo) | 3124 | 6.25 / 6.34 / 359 | 0.164 / 348.3 | 0.041 / 358.5 | 6.20 / 6.29 | - | 165 | 11 |
|  | after | 11105 | 2.87 / 5.80 / 8 | 0.127 / 2.4 | 0.030 / 0.1 | 2.82 / 5.74 | 0.181 | 0 | 1 |
| window-640x480-original-immediate | before (=fifo) | 3046 | 6.25 / 6.36 / 1427 | 0.159 / 340.0 | 0.041 / 1425.5 | 6.21 / 6.31 | - | 158 | 15 |
|  | after | 16445 | 1.38 / 3.27 / 6 | 0.117 / 1.6 | 0.029 / 2.2 | 1.26 / 3.17 | 0.041 | 0 | 1 |
| window-2560x1440-enhanced-immediate | before (=fifo) | 3049 | 6.25 / 6.37 / 1587 | 0.158 / 348.3 | 0.041 / 1585.0 | 6.21 / 6.31 | - | 159 | 15 |
|  | after | 13916 | 1.58 / 5.44 / 8 | 0.119 / 1.9 | 0.029 / 0.1 | 1.52 / 5.41 | 0.183 | 0 | 1 |
| sdloffscreen-640x480-original-fifo | before | 9745 | 0.16 / 8.22 / 2207 | 0.113 / 343.6 | 0.036 / 2205.8 | 0.11 / 8.18 | - | 158 | 15 |
|  | after | 9073 | 3.03 / 6.98 / 12 | 0.103 / 1.2 | 0.028 / 0.1 | 2.98 / 6.94 | 0.041 | 0 | 1 |
| sdloffscreen-2560x1440-enhanced-fifo | before | 13841 | 0.95 / 7.18 / 3520 | 0.111 / 345.1 | 0.035 / 3518.7 | 0.91 / 7.12 | - | 159 | 15 |
|  | after | 151412 | 0.10 / 0.23 / 8 | 0.096 / 1.2 | 0.027 / 0.1 | 0.07 / 0.18 | 0.095 | 0 | 1 |
| sdloffscreen-640x480-original-immediate | before | 14029 | 1.65 / 3.79 / 2514 | 0.107 / 343.0 | 0.035 / 2513.1 | 1.59 / 3.73 | - | 158 | 15 |
|  | after | 23082 | 0.88 / 2.49 / 5 | 0.104 / 1.2 | 0.028 / 0.1 | 0.85 / 2.46 | 0.037 | 0 | 1 |
| sdloffscreen-2560x1440-enhanced-immediate | before | 7917 | 1.81 / 8.04 / 2513 | 0.111 / 344.4 | 0.035 / 2511.6 | 1.77 / 7.97 | - | 159 | 15 |
|  | after | 16399 | 0.95 / 4.34 / 8 | 0.109 / 1.4 | 0.029 / 0.1 | 0.92 / 4.31 | 0.102 | 0 | 1 |

Read the SDL offscreen-driver rows for CPU cost only. Its headless surface has no vblank, so its frame
rate swings between runs whatever the present mode.

### Steady-state breakdown (after, windowed FIFO)

| per frame / per tick | 640x480 original | 2560x1440 enhanced |
|---|---:|---:|
| sim tick p50 / p99 | 0.010 / 0.028 | 0.010 / 0.024 |
| audio director + player p50 | 0.001 | 0.001 |
| snapshot + camera p50 | 0.002 | 0.002 |
| scene build p50 / max | 0.032 / 0.097 | 0.035 / 0.092 |
| command recording p50 | 0.066 | 0.076 |
| main-thread CPU per frame p50 / p99 | 0.145 / 0.277 | 0.162 / 0.249 |
| GPU frame p50 | 0.082 | 0.190 |
| draws / pipeline binds / descriptor binds | 492 / 16 / 493 | 492 / 16 / 493 |
| streamed per frame | 48.4 KB | 48.4 KB |
| image memory (textures + targets) | 19.2 MB | 270.2 MB (MSAA targets at 2560x1440) |
| buffer memory (meshes + streams) | 2.3 MB | 2.3 MB |
| heap allocations | 0 | 0 |
| OpenAL output latency mean / p99 | 26.7 / 31.9 | 26.6 / 31.9 |

The game needs about 0.15 ms of CPU and 0.2 ms of GPU per frame, against a 33 ms tick and a
6.25 ms refresh. At FIFO the frame time is the display period: 99 % of frames fall in 4–6.5 ms
(160 Hz), and the worst frame after the fixes is 13 ms (before: 2.4–5 s). The time from an event to
the start of its sound is up to one tick (33 ms; the director runs once per tick) plus the
26.7 ms device latency.

## Problems found and fixed (all behaviour-neutral)

1. **Kick-off hitch and catch-up burst.** `MatchScene` created player kit textures and LOD meshes
   when they were first drawn. The first LOD changes after kick-off took 0.36–5 s in one frame.
   `TickClock` then ran 11–15 ticks in the next frame, so the match visibly jumped and up to
   0.5 s of wall time was dropped. Fix: `MatchScene::prewarm(snapshot)` creates the same
   resources (same cache keys) when the scene loads; `MatchPlay::attachRenderer` calls it.
   Prewarming all 4 LODs first cost 3.9 s of load time, almost all of it in `lodNode()`
   recomputing the skin-tone light table (`adjustLm`, which rebuilds three 256-entry curve tables
   per call) for every node. The table is now computed once per LOD and skin and memoised per
   distinct colour; prewarm takes about 0.8 s (LOD3 3045 → 247 ms, LOD2 549 → 218 ms in the scratch
   timing). After the fix: largest frame interval 13 ms, at most 1 tick per frame.
2. **Offscreen readback.** `renderOffscreen` created a new output image and a host buffer on every
   call, in `HOST_COHERENT` memory without `HOST_CACHED`, which is write-combined on RADV. The CPU
   copy out of it took ~40 ms at 2560x1440 and ~3.5 ms at 640x480. The image and buffer are now kept
   between calls of one size, and the buffer prefers `HOST_CACHED` memory. Present p50:
   43.3 → 1.87 ms (2560x1440), 5.6 → 0.27 ms (640x480).
3. **Per-frame heap churn.** 158–166 allocations per frame (8.4 KB; 1.2–14 MB offscreen, the result
   image), measured as 155–161 in scene build and 3–5 in present:
   - `texturesFor` built a `std::format` key for every player every frame. The result is now cached
     per draw slot with its integer key inputs.
   - `drawPlayer`'s node list and `want()` strings are now `partsFor()`, cached per (LOD, hair group, goalkeeper).
   - `build()`'s `items` vector is now a member, and `std::ranges::sort` with a slot tie-break replaces
     `stable_sort` (same order, no temporary buffer).
   - The renderer's draw-order vector is now a member, `std::sort` with a pointer tie-break replaces
     `stable_sort` (same order), and the scene barrier list is a `std::array`.

   After: 0 allocations per windowed frame. The offscreen path keeps 1, the `Image` it returns by value.
4. **No uncapped mode for measurement.** Added `VulkanConfig::presentMode` / `--present`, with FIFO as
   the default and as the fallback when the surface lacks the requested mode.

Not changed, as measured:
- Descriptor sets are bound once per draw (493 binds), because draws are not sorted by texture.
  Recording all of them takes 0.07 ms.
- Uncapped modes render 800–1200 frames/s for a 30 Hz simulation. FIFO stays the default; an optional
  frame limiter now exists (below).
- The offscreen p95/p99 of 12–19 ms against a median of 0.3–1.9 ms was not investigated here; see
  "Enhanced presentation" below — it does not reproduce on an idle machine.

## Verification

- **Simulation unchanged:** all 24 matrix runs (12 configurations × before/after, windowed and offscreen,
  every present mode) end at tick 600 with the same `sim::stateHash` `8ece6a9e5272148a`. Windowed
  runs now log the hash at the end. `--perf-report` on and off give the same hash.
- **Rendering unchanged:** offscreen PNGs at ticks 0, 1, 2, 17, 150, 300, 600 and 900 are
  byte-identical before/after in three configurations (640x480 original, 2560x1440 enhanced wide,
  1280x960 enhanced 4:3): 24/24 files, and the state hash at tick 900 is `a14c4834127f5324` in all of them.
- Tests on the after build with `F99_VK_VALIDATION=1`: test_matchplay (render-rate independence:
  hash `5cc860d34b4abe65` at 7/16/33/50 ms frames), test_matchrender_{skin,math,demo},
  test_net_match, test_renderer_layout, test_vulkan_{offscreen,resources,assets}: 9/9 pass. Window
  and offscreen `--perf-report` runs with validation exit 0 (no messages).

## Not covered

- Full matches (half time, extra time, penalties): matches reach full time (docs/MATCH_PLAY.md,
  docs/GAMEPLAY_VALIDATION.md), but a whole match has not been profiled; the numbers above are per frame.
- Replays and cut-scenes, network play, and the front end.
- Startup and asset loading beyond the prewarm. `perf`/`heaptrack` call graphs (tools unavailable).

## Enhanced presentation (shadow maps, post pass, frame limiter)

Measured 2026-11-26, same machine, RelWithDebInfo, `F99_CONFIG` pointing at an empty file (defaults:
MSAA 4, anisotropic 16, shadows 2048, render scale 1), seed 1234, 600 ticks, no validation.

| run | build | interval p50 / p99 / max | present p50 / p99 | record cmds p50 | GPU p50 |
|---|---|---|---|---|---|
| offscreen 2560x1440 enhanced wide | before (no shadow maps) | 2.59 / 3.05 / 4.4 | 2.55 / 3.00 | 0.080 | 1.245 |
| | after (shadow maps on) | 2.61 / 2.80 / 5.4 | 2.57 / 2.75 | 0.090 | 1.268 |
| offscreen 640x480 original | before | 1.16 / 1.31 / 2.0 | 1.12 / 1.27 | | 0.143 |
| | after | 1.17 / 1.34 / 3.6 | 1.13 / 1.29 | | 0.144 |
| SDL offscreen window 2560x1440, `--present immediate`, `--fps-limit 0` | after | 1.29 / 3.63 / 4.7 | | | |
| same, `--fps-limit 120` | after | 8.333 / 8.720 / 13.4 | | | |
| same, `--fps-limit 60` | after | 16.667 / 16.682 / 16.7 | | | |

- The shadow pass costs ~0.02 ms GPU and ~0.01 ms recording at 2048² (players + ball sphere into one layer
  per light). Simulation ticks per frame stay exactly 1 in every run (the limiter only sleeps after present).
- **Offscreen spikes:** the 12–19 ms p99 from the first matrix did not reproduce. Repeated before/after
  runs on an idle machine give p99 2.8–3.6 ms at 2560x1440 and 1.3 ms at 640x480, with maxima ≤ 7.6 ms, so
  the earlier tail was most likely contention from the parallel compiles noted above (not proven). An earlier run
  with `F99_VK_VALIDATION=1` left exported looked like a regression (record 1.9 ms, 3 800 allocations per
  present): the validation layer, not the code — keep it off for profiling.
- **Interpolation:** with the limiter, 97 % of 120 fps frames land in 8.3 ± 0.2 ms and every 60 fps
  frame within 16.6–16.7 ms; the render alpha follows `TickClock`, so motion stays even between the 30 Hz ticks.
- Hi-res front end: the composite (640·s × 480·s, s = 3 at 1080p, 4 at 2160p) is rebuilt only when the
  draw list or a bitmap changes (content hash), and the texture is kept otherwise; upscaled art and glyphs
  are cached by content.
