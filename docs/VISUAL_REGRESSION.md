# Visual regression and original-game reference

Two jobs: (1) compare native renders with screenshots of the original game, (2) catch regressions between
native builds. **No original pixels go into the repo.** Captures, renders and reports stay in
`/mnt/2nd4TB/FIFA99/generated/{oracle,visual}`. The repo holds only scripts, the manifest, and hashes/metrics
(`golden.json`).

## Original reference captures (research only)

Wine is used as a research tool here and nowhere else. Scripts are in `tools/visual-regress/oracle/`:

```sh
tools/visual-regress/oracle/setup_prefix.sh   # copy rip -> generated/oracle/game (+ CD audio/video), wine prefix, registry
tools/visual-regress/oracle/capture_all.sh    # private Xvfb :77, runs FIFA99.EXE -d3d, XTEST input, writes generated/oracle/shots
```

- **Renderer:** THRASH **D3D**. The exe probes `voodoo2a/voodooa/powervra` and then loads `thrash\d3da.dll`
  (the `Thrash Driver` registry value `dxa` is not used for this). That runs on wine `ddraw`/wined3d →
  OpenGL → Mesa llvmpipe, inside a 640x480 wine virtual desktop on Xvfb. No window opens on the user's desktop.
  No software fallback was needed. The game renders into an **RGB565** surface: captures have exactly
  32/64/32 levels per channel.
- **Setup:** the install is a copy of the rip (patch 1.1, CD check already neutralised, no further patching).
  The rip's speech/music/video are stubs, so the CD versions are copied in. Drives: `F:` = game copy,
  `D:` = CD tree (cdrom). Registry keys are as in RESEARCH.md. Wine audio is set to the null driver.
- **Blocker found and fixed:** with wine's default `winebus.sys`, host HID devices show up as a phantom
  joystick. On Controller Select every mouse click and every key except the device arrows is then ignored:
  winedbg confirmed that the IC03 handler 0x465C08 was never reached. That made it impossible to start a
  match. `WINEDLLOVERRIDES=winebus.sys=d` fixes it.
- **Input:** the front end is mouse driven (WM_* messages, no DirectInput). `xdotool` mouse and key events
  reach the game under plain Xvfb. Kick-off views are taken with the human-controlled home side waiting at
  kick-off: Escape → Camera Select → camera row → Back → Resume Match → capture 1.5 s later. The clock reads
  00:00 in every camera capture. Some cameras may still be inside the exe's 1.5 s FOV glide.
- **Captured** (Manchester Utd v AC Milan, default stadium Manchester, default options, day, clear):
  legal, title, match_select, options, friendly_team_select, stadium_select, controller_select (keyboard on
  the home side), pause_menu, pause_camera_select, cam_1_tele … cam_8_tower. The game draws its own cursor,
  which is parked in a corner.
- **Status of the scripts:** each step of `capture_all.sh` was run and checked by hand. The final
  non-interactive end-to-end run was not repeated after the steps were consolidated into one script.

## Harness: `tools/visual-regress/visual_regress.py`

The manifest (`manifest.json`) lists, per scene: id, `fifa99` args, reference id, report threshold
(`min_ssim`), regions `[x,y,w,h]`, and `golden` membership. Original comparisons are 640×480.
`enhanced` entries have independent native sizes and signatures in `enhanced.json`. They cover day
at 3840×2160 with ray queries, a non-RT night stadium, rain with FSR, sleet, snow and live match
ticks for the HUD and replay. The exact hash uses the full frame; only the fallback grid is scaled.
Use `enhanced` instead of `golden` below for these entries on ray-query hardware. Inspect renders
before accepting new signatures. A PNG cannot validate HDR10 signalling or frame generation.

```sh
export F99_GAME_DIR=/mnt/2nd4TB/FIFA99/original/iso/extracted
python3 tools/visual-regress/visual_regress.py report --fifa99 build-visual/app/fifa99   # -> generated/visual/report.{html,md}
python3 tools/visual-regress/visual_regress.py golden --fifa99 build-visual/app/fifa99 [--update]
ctest --test-dir build-visual -R visual_golden
```

- **Report outputs:**
  - PSNR.
  - Luma SSIM (7x7 box window).
  - Mid-tone gamma fit (g < 1 means native mid-tones are darker).
  - Mean RGB per image.
  - Per-region PSNR/SSIM/MAD/mean RGB.
  - Edge-correlation framing fit (scale + shift). It is reliable for the UI (ncc > 0.75). For match views
    it is noise (ncc ≈ 0.2): grass texture dominates. Use the hand measurements below for match framing.
  - Images: `side/` (original | native | ×3 diff), `edges/` (green original, magenta native, white both).
- **Golden test:** compares the SHA-256 of the decoded pixels. If the hash differs (e.g. on another
  Vulkan driver), it compares an 8x6 block-mean luma grid within 2.0 instead. Native rendering is
  bit-identical run to run on RADV.
  - Skips (77) without `F99_GAME_DIR`, Vulkan, or numpy/Pillow.
  - Re-baseline with `--update` after an intended visual change.

## Native vs original (2026-11-26, build-vfix, RADV 7900 XTX vs wine/llvmpipe)

| scene | PSNR dB | SSIM | notes |
|---|---|---|---|
| ui_legal / ui_title / ui_match_select | 30.8 / 32.2 / 37.4 | 0.988 / 0.993 / 0.998 | layout pixel-exact (framing fit 1.000, +0/+0); remaining error = animated logo / PRESS blink |
| ui_options | 26.4 (before 25.4, 21.9) | 0.974 (0.968, 0.912) | layout exact; tabs 49.2 dB / 1.000; value fields (rows) 23.4 dB after the 0x2A premultiplied blend. 2026-11-27: the scripts now park the pointer at (2,478) before the capture like `oracle/capture_all.sh` (`park`), and a moved pointer over nothing un-hilites (0x486D74), so the "MATCH OPTIONS" help text is gone as in the original |
| ui_friendly_team_select | 24.9 (before 24.4, 23.7) | 0.975 (0.971, 0.957) | flags 19.7 dB / 0.93; team rows 40.2 dB (before 33.0, 21.7); stat bars 25.0 dB / 0.96 |
| ui_stadium_select | 34.7 (before 29.6, 22.1, 18.3) | 0.996 (0.989, 0.952, 0.843) | picture 48.6 dB / 1.000; value icons 45.3 dB / 1.000 (before 24.5): FSTADIUM init runs 0x4ECE34 (OM_HIDE IL01..IL04, OM_UNHILITE IC01..IC04) and the parked pointer un-hilites STA1 (0x486D74), which the original shows without ARR1 / hilite |
| ui_controller_select | 29.1 (before 27.3, 28.7) | 0.991 (0.978, 0.979) | device rows 27.8 dB; the script now presses Left before parking, as the capture does (`key Left`) |
| match_* (8 cameras) | 18.2–25.2 (before: 17.4–21.9) | 0.67–0.78 (before: 0.58–0.65) | see below |

### Front end (owner: FrontEnd3, ui/)
Fixed 2026-11-26 (see the ui/ and gameplay/ sources for addresses): FTEAM league flags, club kit swatch, rating
bars (values, and step shapes anchored by DIRECTION, jump table 0x50D458), team list order (Italy now defaults
to AC Milan, checked by FrontEnd3 with `--fe-script 'click:FRBN;click:BTR1;click:BTR1;click:BTR1;shot:x.png'`);
FSTADIUM "home v away" title, home-ground default stadium and picture; FCONTROL icons only for assigned slots,
Team Mates labels hidden; buttons keep every `fname` shape set (0x50D930) and FSTADIUM value buttons start on
the set of their option value (0x4ECF58), so the icons read 4 min / sun / day; Options tabs get front/back sets by
msg 0x62 on page change (0x49285C, table 0x5866DC). Open:
- **0x2A palettes (re-baselined 2026-11-27, FrontEnd7; golden ui_options / ui_friendly_team_select /
  ui_controller_select):** 8-bit shapes with an ARGB palette store colour × alpha (Ehilite.fsh RGB = A, Hilites.fsh
  R ≈ G ≈ A, B 0). The exe's FE draws in software (0x4499E4 → 0x4B56B0 for ALPHABLEND objects, +0x4C bit 0x80
  from the ALPHABLEND / TRANSPARENT_50_PLUS_50 keys 0x48872A): on a 16-bit surface 8-bit shapes get the palette
  converted by 0x45E450 (565 RGB, alpha kept, no scaling) and blended by 0x4B5580, dst · (255 − A) >> 8 + RGB
  (nothing below A 0x10, copy from A 0xFC). `ui::composite` now does this for every 8-bit 0x2A shape (the
  options value fields fit it at 0.011 median error vs 0.18 straight alpha). Open: the FCONTROL HLnn highlight
  still fits straight alpha better (device rows −3.9 dB); the reference's surface depth / D3D path for that
  screen was not determined.
- **Pause menu / Camera Select:** no native counterpart yet (pause screens are excluded from the native FE).

### Match presentation (owner: presentation/renderer)
Before → after, whole frame (PSNR dB / SSIM), and the HUD region (0,0,320,24):

| camera | before | after | HUD before → after |
|---|---|---|---|
| tele | 20.50 / 0.589 | 23.77 / 0.707 | 13.6 / 0.44 → 17.4 / 0.71 |
| sideline | 19.91 / 0.619 | 22.03 / 0.732 | 15.9 / 0.60 → 17.4 / 0.69 |
| action | 20.82 / 0.606 | 23.25 / 0.763 | 15.8 / 0.57 → 16.9 / 0.65 |
| end | 20.44 / 0.609 | 23.10 / 0.781 | 15.7 / 0.56 → 17.0 / 0.69 |
| stadium | 20.42 / 0.601 | 22.85 / 0.766 | 15.1 / 0.54 → 17.2 / 0.70 |
| shoulder | 19.29 / 0.583 | 21.17 / 0.709 | 15.9 / 0.59 → 17.6 / 0.70 |
| ball | 17.35 / 0.649 | 18.16 / 0.665 | 15.0 / 0.61 → 16.0 / 0.69 |
| tower | 21.88 / 0.601 | 25.20 / 0.733 | 16.0 / 0.59 → 17.5 / 0.68 |

Kick-off ball screen position (blue ball pixels, 640x480): action/end/stadium/shoulder original (319–320,
233–235), native (318–319, 233–236), i.e. within 2 px (before: +64…+152 px off). The edge-correlation framing
fit now reports 1.000 / +0 / +0 for every camera (ncc 0.46–0.71, before 0.17–0.22).

**Kick-off line-up (re-baselined 2026-11-28, Presentation3; golden match_* all 9 entries).** The match-demo
assumed 4-4-2 for both sides; AC Milan plays 3-4-3, so its back line and forwards sat off the original capture
(cam_5_stadium overlay: pitch lines and centre circle coincide, players did not). `app/match_demo.cpp` now uses
the ported simulation's settled kick-off positions/facings (`--scene match --seed 1`, tick 600:
Formation_kickoffSlotPosition 0x4CFA18 per team formation, kick-off pair at their State180/State181 targets).
Reference report (PSNR dB / SSIM, before → after): tele 23.81/0.711 → 23.79/0.711, sideline 22.11/0.739 →
23.74/0.752, action 22.91/0.764 → 24.03/0.777, end 22.99/0.785 → 24.95/0.800, stadium 22.73/0.770 →
23.37/0.779, shoulder 21.15/0.715 → 21.83/0.726, ball 18.14/0.670 → 18.69/0.689, tower 25.17/0.736 →
25.34/0.738. Golden grid deltas of the change: sideline 20.4, end 16.9, shoulder 15.1, ball 14.0, tele /
tele_enhanced_wide 8.8, stadium 8.5, action 6.9, tower 2.8. The match-demo does not run the simulation, so
`simulation/` edits cannot move these entries.

1. **Kick-off look-at — fixed.** The exe applies no possession lead while a kick-off waits: on director event
   0x14 with restart type 0 the exe queues camera mode 19 (0x467268 → 0x4672C4), whose init 0x48C334 sets the
   lead gate 0x589EA0 = frame + 60 (0x48C37D); `FollowCam_computeLookat` 0x4C30D8 skips the lead until the frame
   passes the gate *and* the phase 0x65F22C is non-zero (0x4C3293..0x4C32B1). Phase 0 is the kick-off wait
   (`Match_resetPhase` 0x454CFC from `MatchSeq_takeRestart` 0x472ED8). Native: `MatchSnapshot::phase` + the gate
   in `MatchCamera` (armed when phase 0 is entered). match-demo kick-off pair moved to the exe's walk targets:
   taker ball + (±0x20, −6) (State180 0x535F4A), partner (∓0x80, −0x10) (State181 0x536088); referee at
   (goal width 384, 0) (`Referee_onPhase` 0x470C80 case 0); the two demo joggers are gone (everyone idles).
   The real-sim kick-off (`--scene match`) produces the same taker/partner positions and facings (798 / 236
   for side 0) — `app/match_play.cpp` has to fill `phase` for the gate to apply there.
2. **Pitch-marking proportions — not a line/projection error.** With the look-at fixed the tele centre circle
   is x 115–522, y 172–345 (original 117–520, 175–348) and the tower circle radius 143 vs 142 px: the
   +1.7 %/−4.6 % came from the lead-shifted aim, not from FOV, aspect or the line generator 0x40803C.
3. **HUD — fixed.** Radar and the shirt number above the ball holder are options +0x2A/+0x2B (working copy
   0x633014/0x633015), both 0 in the defaults 0x44E294; `HudView::radar/numbers` now default off. Scoreboard
   texts: the popup loader 0x42DF60 stores xposition/yposition at obj+0x2C/+0x30 and only zeroes obj+0x24 for the
   VIS `align` key, and `Popup_draw` prints at obj+0x2C/+0x30 (0x42D3A5) — every text is left-aligned at its
   layout x. Native digits now sit on the original's pixels. Name band (DARK 0x80000000): 0x421790 fills the
   quad, calls 0x42FA54 with EAX = 0 (0x421826) → `THRASH_settexture(0)` (import 0x6300A8) — untextured — and
   brackets the draw with `THRASH_setstate(0xCE, 1/0)` (0x6300DC), which D3DA's `_THRASH_setstate`
   (0x60002C48: 0x6A < 0xCE < 0x190 → 0x60002C7B) ignores and returns 0. The band is therefore drawn with the
   blend state left by earlier draws. D3DA enables blending once (0x60004358: ALPHABLENDENABLE 0x1B = 1,
   SRCBLEND 0x13 = 5 SRCALPHA, DESTBLEND 0x14 = 6 INVSRCALPHA) and its blend-mode setter (0x600033F0..0x60003470
   through SetRenderState wrapper 0x60005970) only switches between (SRCALPHA, INVSRCALPHA), (SRCALPHA, ONE),
   (ONE, INVSRCALPHA) and (DESTCOLOR, ZERO). For a black quad with a = 0x80 the first and third both give
   dst·(1 − 0x80/255) — native's src·a + dst·(1−a) is exact; ONE or ZERO destinations would leave the grass
   untouched or black, which the capture rules out. Measured band/grass directly below (rows 14–21 vs 26–31):
   original 0.51–0.57, native 0.44–0.48 (≈ 2 RGB565 steps in G): the residual is the 565 quantisation and the
   native dither applied before blending (shortcut in textured.frag) vs wine's undithered, bit-replicated capture.
4. **Colour.** Original mode now renders into an **RGB565** scene target (32/64/32 levels, like the THRASH D3D
   surface) with a 4x4 ordered dither: D3DA sets `D3DRENDERSTATE_DITHERENABLE` (26) = TRUE at 0x60004358. The
   dither is applied in the fragment shader before blending (D3D dithers the blended value; exact for opaque
   draws). Enhanced mode keeps RGBA8. Reference artifact: the wine/llvmpipe captures are *undithered*
   (e.g. the khaki BOX1 is a single colour 165,162,132) because llvmpipe ignores GL_DITHER, so native shows
   dither noise the capture lacks; and wine expands 565 by bit replication (165) where the Vulkan blit
   rounds (164). Still open: grass mean RGB original (55, 79, 46) vs native (60, 76, 53) — bluer/less
   saturated; mid-tone gamma fit now 1.00 (0.96 ball cam).
5. **Players — skin fixed; shoulders are an orientation artifact.** The `.lm` corner colours are stored as
   D3DCOLOR bytes **B,G,R,A**: `Lm_convertColours` 0x40DF60 passes byte 2 as red to `Rgb_toHsv` 0x40D9E0 and
   repacks A<<24|R<<16|G<<8|B (0x40DD2E). Native read them as RGBA, which turned the warm light map blue and
   the skin lavender, and kept the skin-hue window of the SKIN.SHD curves from matching. Swapped at load: arms,
   legs and faces are tan. The "0.78 shoulders" compared the original's kicker seen from behind with the
   native kicker in profile; players in the same orientation have the same width and height (0.98).
   Kicker facing: the real-sim kick-off (`--scene match`, tick 99) shows the taker with his back to the tele
   camera like the original capture; only the static match-demo pose (facing 798) shows him in profile.
6. **Line-up:** taker, partner and referee now match (item 1). The defending side's forwards and both keepers
   still differ slightly from the real-sim kick-off (e.g. keeper z 2186 in the sim vs 2300/2361 from G99KO).
7. **Replay / cut-scenes:** no original capture exists. Native auto replay screenshots (replay from tick 8691
   with the current sim, back to the kick-off by 8920; command in docs/REPLAY_CUTSCENES.md) were checked by eye:
   replay frames show the recorded players/ball in Tele with the frozen clock, ending on the goal again.
   The visual golden (match-demo) is unaffected.

## Files
`tools/visual-regress/{visual_regress.py,manifest.json,golden.json}`, `tools/visual-regress/oracle/*.sh`,
`tests/visual.cmake`.
