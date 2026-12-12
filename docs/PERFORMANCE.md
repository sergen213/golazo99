# Performance (goal §21)

Measured 2026-11-26 on the match scene (`fifa99 --scene match`). Full matches, network play, replays,
commentary/audio and the front end were profiled on 2026-11-27: see "Full matches, network, replays,
audio and front end" at the end.

## Reading current `--perf-report` results

- On the match scene, **RT GPU pass** times acceleration-structure work, shadow/GI ray queries
  and filtering together, from GPU timestamps read after the normal frame fence. Frames with
  no ray dispatch have no sample. GPU passes can overlap; do not add this to GPU frame time.
  **Scene physics** is wall time inside the presentation physics step (including cloth and
  collider updates), not the authoritative flight model, which runs inside the simulation tick.

- **Average native FPS** counts intervals between the starts of successful renders, divided by their
  total elapsed seconds. This is the rate of real frames, not an assertion about internal resolution.
  Initial rendering hitches count. Failed presents and minimized iterations add no frames; their time
  remains in the gap until rendering resumes. Headless network batches have no rendering FPS.
- **Average generated FPS** counts only interpolated images produced in those same intervals.
  The last render has no following start, so neither it nor its extra image enters the rate.
  `presented images / frame` still counts both queued images on a camera cut or first frame,
  when the second is a copy, not an interpolation. Neither rate measures what the monitor displayed.
- **1% and 0.1% lows** are 1000 divided by the mean of the slowest 1% or 0.1% of native intervals
  in ms, rounding the sample count up. A one-interval low is just the worst frame; collect at least
  1000 intervals for a 0.1% sample and substantially more for repeatability. The budget table counts
  intervals strictly longer than 1000 / target FPS, before rounding. These are targets, not caps.
- Average rates cover the entire timed run. Metric rows, lows, budget misses and histograms use the
  first 262144 samples per metric. `frames` counts loop iterations including skipped renders.
  Offscreen match timing includes readback. A queued image, a CPU `present` duration and the network
  submit-to-execute counter are **not input-to-display latency**. The report has no physical display timestamp.

### 4K baseline (2026-12-12, before these reporting changes)

On the RX 7900 XTX (RADV), Release `6f93c30`, Enhanced 3840×2160, Jolt, seed `0xff27`,
60 ticks with SDL's offscreen video driver and immediate presentation requested: 343 real frames,
342 intervals in 2004.3 ms (**170.63 native FPS**), one queued image per render, no generation.
Mean main-thread CPU was 1.632 ms and GPU was 4.951 ms (341 samples). Even the GPU median
of 4.843 ms exceeded the 240 FPS budget of 4.167 ms. The worst interval was 281.935 ms;
command recording peaked at 244.556 ms. This short run includes startup, not physical scanout.
The historical results below use a different build and are not a before/after comparison with this run.

## Machine

AMD Ryzen 9 9950X3D (16C/32T), 30 GB RAM, AMD Radeon RX 7900 XTX (RADV NAVI31, Vulkan 1.4.363),
CachyOS kernel 7.3.6, KDE Plasma Wayland desktop at 160 Hz, OpenAL Soft output. RelWithDebInfo build (`-O2 -g`, GCC 16).
Other agents were compiling on the same machine during some runs, so wall-clock maxima carry noise;
the medians are stable across repeats.

## Instrumentation

`--perf-report FILE` writes a Markdown summary (n, sum, mean, p50, p95, p99, max per metric, a
frame-interval histogram, resident memory at every tenth of the run, the eight largest samples of the
per-tick work, and a per-thread CPU table) and logs it. It works for `--scene match` (offscreen, windowed,
`--net-host` / `--net-join`, headless or windowed) and for `--scene frontend --frames N` (windowed).
Code: `tools/perf` (`f99_perf`: `perf::Report`, `perf::Scope`, `perf::AllocScope`, per-thread allocation
counters, `rssMB`, `threadCpuTable`), the hooks in `app/match_play.cpp` and `app/frontend.cpp`, and
`Renderer::stats()` in the Vulkan backend. The report's storage (2^18 frames per metric) is touched when
it is created, so recording does not grow the resident memory it measures.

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
| commentary in sim tick | every `sim::CommentarySink` call the sim makes during the tick (the Director side of the detectors), timed by a forwarding sink; part of sim tick |
| audio player | `audio::match::Player::advance` (cues to OpenAL voices, sample decode); part of audio |
| replay record / replay step | trigger handling + the tick's replay record / one replay playback step + replay camera (ticks without a sim step) |
| resident memory | `/proc/self/statm` resident pages, once per frame |
| net latency | wall time from submitting this machine's record of tick T to running tick T (largest in the frame) |
| net queued / stalled | records submitted but not run; windowed: ticks the 30 Hz clock asked for that have not run yet (waiting for frames); headless batch: 1 ms idle waits |
| thread table | utime + stime and lifetime of every live thread (`/proc/self/task/*/stat`), written when the run ends (match: before its Mixer closes) |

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

- Startup and asset loading beyond the prewarm. `perf`/`heaptrack` call graphs (tools unavailable).
- A whole 90-minute match windowed in real time (the half-time screen waits for a button; the windowed runs
  below stop before it). The 90-minute match was measured offscreen; the live audio player in a 9000-tick window run.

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
- Front-end input latency (2026-11-28, 3840x2160 enhanced, vsync, nested KWin, input read to frame on screen via
  `vkWaitForPresentKHR`): 66.8 ms (4 refreshes, the Mesa Wayland FIFO queue) → 16.6 ms, or 33.3 ms when a 4K
  re-composite misses the refresh. `runFrontEnd` calls `Renderer::waitPresented()` before reading events.

## Full matches, network, replays, audio and front end

Measured 2026-11-27, same machine (desktop now at 60 Hz), RelWithDebInfo (`build-perf2`), `F99_CONFIG` = an
empty file, Manchester Utd v AC Milan. Other agents were building at times; medians repeat, single maxima
may not. Commands (F99_GAME_DIR set; `shoot.txt` presses shoot, pad bit 0x40, for 8 ticks every 60 ticks from
tick 27000 so the human side takes its penalties; without it the shoot-out waits for that kick forever):

```
fifa99 --scene match --seed 387276917 --half 0 --tie-break 1 --match-ticks 0 --match-input shoot.txt --no-audio \
       --mode original --width 640 --height 480 --screenshot o.png --perf-report off-etso-640.md   # (and 3840x2160 enhanced wide)
fifa99 --scene match --seed 1234 --half 5 --match-ticks 0 --no-audio --mode original --width 640 --height 480 \
       --screenshot o.png --perf-report off-90-640.md                                             # 45-minute halves
fifa99 --scene match --seed 387276917 --half 0 --smoke --windowed --match-ticks 9000 --perf-report win.md ...   # live audio
fifa99 --scene match --seed 7 --match-ticks 9000 --net-port 0 --net-host --perf-report h.md        # + --net-join 127.0.0.1:PORT
SDL_VIDEO_DRIVER=offscreen fifa99 --scene frontend --fe-start CREDITS --mode enhanced --aspect wide --width 3840 \
       --height 2160 --present immediate --fps-limit 0 --frames 1500 --perf-report fe.md
```

`--tie-break N` (new) sets `sim::Options::tieBreak` (0x65EEEC) for the `--scene match` friendly: a draw goes to
extra time and a shoot-out. Seed 387276917 with 4-minute halves ends 0-0: half time at tick ~10000, full time
~20000, extra time to ~27900, then the shoot-out to full time at tick 35946 (9 auto replays, all in the shoot-out).

### Whole matches, offscreen (one rendered frame per tick, read back)

All per-tick values in ms, p50 / p99 / max; sums over the whole run in brackets.

| run | ticks | sim tick | commentary in sim | audio (director) | snapshot + camera | replay record | replay step | scene build | GPU | frame CPU |
|---|---:|---|---|---|---|---|---|---|---|---|
| ET + shoot-out, 640x480 original | 35946 | 0.010 / 0.023 / 0.17 (354) | 0.000 / 0.001 / 0.02 (16) | 0.000 / 0.001 / 0.31 (8) | 0.009 / 0.017 / 0.04 | 0.001 / 0.002 / 0.03 (35) | 0.006 / 0.015 / 0.03 (2820 steps, 20) | 0.032 / 0.038 / 0.08 | 0.185 | 0.164 / 0.208 / 1.0 |
| ET + shoot-out, 3840x2160 enhanced | 35946 | 0.010 / 0.031 / 0.18 | 0.000 / 0.002 / 0.02 | 0.000 / 0.001 / 0.04 | 0.009 / 0.023 / 0.04 | 0.001 / 0.004 / 0.01 | 0.006 / 0.018 / 0.04 | 0.028 / 0.064 / 0.08 | 2.982 | 0.800 / 1.228 / 18.0 |
| 90 minutes (45-min halves), 640x480 original | 217602 | 0.004 / 0.014 / 0.34 (1102) | 0.000 / 0.001 / 0.33 (40) | 0.000 / 0.000 / 0.85 (18) | 0.007 / 0.015 / 0.08 | 0.000 / 0.002 / 0.02 (131) | 0.009 / 0.014 / 0.04 (7991 steps, 70) | 0.026 / 0.034 / 0.09 | 0.172 | 0.123 / 0.181 / 3.3 |

- The whole 90-minute match costs 1.1 s of simulation CPU, 0.04 s of commentary decisions and 0.13 s of replay
  recording: about 5 µs per tick against a 33 ms budget. Rendering dominates everything (present 0.29 ms at
  640x480, 3.9 ms at 4K offscreen including the 32 MB readback per frame, which only screenshots do).
- Half time, extra time and the shoot-out add no per-tick cost: the slowest ticks (0.17–0.34 ms) are period
  starts and restarts, still 100× under budget. Cut-scenes and replays are cheaper per tick than play
  (replay step 0.006–0.009 ms, no sim).
- 0-37 in the 90-minute run: the human home side has no input. It is a stress case for the director (65 682
  audio cues), not a realistic score.

**Memory over a whole match** (resident MB at 0 %, 10 %, .. 100 % of the run):

| run | start → end | trajectory |
|---|---|---|
| 90 minutes, 640x480 | 146.2 → 160.4 | 146.2 148.4 150.2 152.5 152.5 153.4 155.4 155.4 156.0 157.1 160.4 |
| 90 minutes, 64x48 (no large readback image) | 145.1 → 157.5 | 145.1 146.9 148.9 149.9 150.9 152.6 152.6 154.6 155.0 155.8 157.5 |
| ET + shoot-out, 640x480 | 146.3 → 150.0 | 146.3 146.5 147.3 147.3 148.5 148.5 148.5 149.7 149.9 150.0 150.0 |
| ET + shoot-out, 4K | 145.3 → 181.1 | 145.3 176.8 .. 181.1 (+31 MB in the first 10 %: 4K render targets and readback buffers) |
| windowed 2560x1440 + audio, 9000 ticks | 276.7 → 288.1 | 276.7 281.4 284.8 285.4 285.4 287.6 288.2 288.2 288.3 288.0 288.1 |

No leak: the growth is linear in match events, not time. It is the audio Director's timeline
(`Director::timeline()`, 144-byte entries with their `why` strings, append-only; 65 682 entries at the end of
the 90-minute run ≈ 9.5 MB plus vector slack) and the sim event list (5 032 events). The timeline is
the match's audio record (offline mixdown, tests, chant log), bounded by the match length: ~0.06 KB per
tick, ~12 MB for 90 minutes. Not changed. Device memory (image/buffer MB) is constant during every run.

### Live audio (windowed, 9000 ticks, OpenAL Soft on PipeWire)

| run | audio p50 / p99 / max | audio player p50 / p99 / max | commentary in sim p50 / max | OpenAL output latency mean / p99 | OpenAL mixer thread (ALSoftP0) | main + stream pump threads |
|---|---|---|---|---|---|---|
| Wayland desktop 2560x1440 enhanced FIFO 60 Hz | 0.006 / 0.046 / **38.3** | | 0.001 / 0.03 | 26.7 / 31.9 ms | 0.85 s CPU in 300 s = 0.28 % of a core | 5.74 s in 300 s (3 threads) |
| SDL offscreen driver 2560x1440, `--fps-limit 120` | 0.004 / 0.039 / 2.24 | 0.004 / 0.038 / 2.24 | 0.001 / 0.03 | 26.6 / 31.9 ms | 0.40 % | (the SDL offscreen driver copies frames on the CPU: frame CPU 1.6 ms) |

Event-to-sound latency is unchanged from above: up to one tick (the director runs once per tick) plus the
~27 ms device latency. The audio thread load is negligible (0.3–0.4 % of one core for the OpenAL mixer;
the stream pump wakes every 10 ms and refills 8192-frame blocks).

**Fixed: first chant of a bank stalled the match thread (behaviour-neutral).** The 38 ms audio tick above is
the Player loading a chant bank (`Player::chantBank`, `CHANTS/*.BNK`, 20–60 KB) from disk the first time
that chant plays: decode takes 0.3–0.6 ms, but a cold read from the rotating data disk took 9–21 ms per
file in a micro-benchmark (`posix_fadvise(DONTNEED)` on the files first). With all chant files evicted from the
page cache, a 2500-tick windowed run measured:

| | audio max | largest audio ticks | frame interval max |
|---|---:|---|---:|
| before | 449.1 ms | 449.11 54.12 2.22 1.67 0.91 | 449.9 ms |
| after | 2.4 ms | 2.37 1.64 0.93 0.77 0.68 | 17.5 ms |

`AudioData::loadSamples` now starts a detached thread that asks the kernel to read every chant bank ahead
(`POSIX_FADV_WILLNEED`; nothing is kept in the process, the Player still reads and decodes the bank at the same
cue). Same state hash before/after (`224205493814a204`); chant bytes and cue timing are unchanged.

### Network lockstep on loopback (two processes, UDP 127.0.0.1)

| run | machine | ticks/frames | net latency submit→run p50 / p95 / max | queued records p50 / max | stalled ticks | sim tick p50 | CPU |
|---|---|---|---|---|---|---:|---|
| headless batch, 9000 ticks | host | 6629 batches, 4.3 s | 0.79 / 2.89 / 28.7 ms | 3 / 4 | 2411 1-ms idle waits | 0.003 | 1.8 s main thread |
| | client | 6627 batches, 4.3 s | 0.20 / 1.45 / 2.0 ms | 1 / 1 | 2374 1-ms idle waits | 0.003 | 1.8 s |
| windowed real time (SDL offscreen driver, 120 fps cap), 3000 ticks | host | 12047 frames | 141.7 / 150.0 / 375 ms | 4 / 5 | 11–12 (constant) | 0.011 | 1.64 ms/frame |
| | client | 12003 frames | 8.34 / 8.35 / 8.4 ms | 0 / 1 | 0–1 | 0.011 | 1.64 ms/frame |

- Both machines end on the same state hash (`654afc627a9b0ff1` headless, `a4df70380911059c` windowed); the
  headless pair also matches the build before these changes. Batch lockstep runs ~2 100 ticks/s (70× real time).
- Loopback itself costs nothing measurable: the client runs each tick one frame (8.3 ms at 120 fps) after
  submitting it. The **host** runs its ticks 142–150 ms after sampling them, permanently 11–12 ticks behind its
  own clock with the full lead (5 records) queued. Cause: its clock started at the lobby start while the client was
  still loading the match (375 ms on the first tick); after that both run at 30 Hz, nothing drains the backlog, and
  the host's extra samples are dropped at the lead. That is the lockstep's design (records at most `lead` = 5
  ticks ahead, docs/NETWORK_PROTOCOL.md) and does not desync anything, but the machine that starts first plays
  with ~5 ticks more input delay. Not changed here (network semantics; resetting the host's tick clock at its
  first frame would remove it).

### Front end (windowed, SDL offscreen driver, 3840x2160 enhanced wide, uncapped, 1500 frames)

"FE work" = `FrontEnd::tick` + jukebox + composite/texture build (`FrontEndScene::frame`), per frame in ms
(p50 / p95 / max; the max is the first frame's composite).

| screen | FE work before | FE work after | present p50 | GPU p50 | resident MB before → after |
|---|---|---|---:|---:|---|
| TITLE | 0.165 / 0.17 / 84 | 0.168 / 0.21 / 55 | 0.020 | 0.10 | 200 |
| MATCHSEL | 0.254 / 0.26 / 97 | 0.256 / 0.27 / 43 | 0.021 | 0.14 | 216 |
| FTEAM | 0.264 / 0.27 / 92 | | 0.021 | 0.15 | 214 |
| TMFORMA | 0.275 / 0.28 / 97 | | 0.021 | 0.15 | 222 |
| CREDITS (scrolling) | **22.6 / 43.5 / 65** | 8.1 / 16.4 / 28 | 0.04 | 0.20 | **1219 → 555** |
| PLYREDIT (3D player preview) | 12.8 / 13.7 / 600 | 12.8 / 13.8 / 1966 (one frame, cause not traced) | 0.13 | 0.10 | 215 |

Static screens cost 0.2–0.3 ms per frame: the 2560x1920 composite and its texture are reused while the draw
list's content hash is unchanged. Animated screens rebuild both every frame.

**Fixed: animated hi-res screens (behaviour-neutral, pixel-identical).** On CREDITS, 18.5 of 22.7 ms were
`ui::HiResCompositor::compose`: per-pixel bounds checks and divisions for every pixel of four full-screen
images, plus a Lanczos-3 upscale of each new bitmap (~16 ms at s = 4). Changes in `ui/src/composite.cpp`:
- the blit hoists the row and bounds work out of the pixel loop and copies opaque straight-alpha pixels
  (source-over with alpha 255 gives exactly the source);
- `lanczosUpscale` computes the clamped tap columns/rows once and runs both passes over up to 8 threads by
  rows (same arithmetic per pixel, so identical bytes);
- the upscale cache (256 MB budget) also drops entries the current frame did not use when the budget is still
  exceeded after the 300-frame rule; CREDITS made a new bitmap every few frames and grew it to 1.2 GB.
  A dropped entry is rebuilt identically when it returns.

CREDITS: 22.6 → 8.1 ms p50, 43.5 → 16.4 ms p95, resident 1219 → 555 MB. Offscreen screenshots of TITLE,
MATCHSEL, FTEAM, TMFORMA, CREDITS (after 120 and 900 frames), PLYREDIT and LEGALSCR at 3840x2160 wide (s = 4)
and 1920x1440 4:3 (s = 3) are byte-identical before/after (15/15).

Not changed: PLYREDIT renders the 3D player with `renderOffscreen` at the full 2560x1920 composite size
and reads it back every frame (6.7 ms CPU, the rest waiting for the GPU readback) to blend only the PLY1
rectangle; rendering just that rectangle would cut it, but changes the projection setup.

### Verification of this round

- **Simulation unchanged:** with the current tree, a copy built with the old sink wiring (the only change the
  sim can reach is the forwarding sink) and this build give the same state hash with and without `--perf-report`:
  ET + shoot-out `142bae46f6c54729`, 90 minutes `41028eba3950454a`, seed 99 / 6000 ticks `b7c35a7750cb8d41`; the
  90-minute run and the headless network pair also match the build before any of these changes.
- Tests: test_matchplay, test_replay*, test_highlight, test_match_audio*, test_match_chants, test_audio_mixer,
  test_net, test_net_match, net_two_process, net_frontend_two_process_{direct,lan}, test_ui, test_frontend_*,
  test_pause_screens: 22/22 pass. visual_golden: the UI cases pass; match_sideline/end/stadium/shoulder/ball exceed
  the 2.0 tolerance with or without these changes (the reference copy fails the same way): concurrent
  camera/renderer edits in the tree, not this work.
