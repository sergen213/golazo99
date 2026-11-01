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
(`min_ssim`), regions `[x,y,w,h]`, and `golden` membership. All renders are 640x480.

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

## Native vs original (2026-11-01, build-visual, RADV 7900 XTX vs wine/llvmpipe)

| scene | PSNR dB | SSIM | notes |
|---|---|---|---|
| ui_legal / ui_title / ui_match_select | 30.8 / 32.2 / 35.6 | 0.988 / 0.993 / 0.992 | layout pixel-exact (framing fit 1.000, +0/+0); remaining error = animated logo / PRESS blink |
| ui_options | 21.9 | 0.910 | layout exact; value fields drawn darker/gradient (rows region 18.4 dB); native shows help text "MATCH OPTIONS" because its pointer stays on the tab |
| ui_friendly_team_select | 16.5 | 0.859 | see FE bugs |
| ui_stadium_select | 18.3 | 0.843 | see FE bugs |
| ui_controller_select | 18.2 | 0.828 | see FE bugs |
| match_* (8 cameras) | 17.4–21.9 | 0.58–0.65 | see below |

### Front end (owner: frontend area)
- **FTEAM:**
  - Country flags are wrong: Belgium is drawn for both England and Italy.
  - The kit swatch next to the team name is wrong: Man Utd gets a blue-white-red swatch instead of
    black-white-red.
  - The skill bars are nearly empty: stat_bars region SSIM 0.56.
  - Changing country to Italy selects **Piacenza**. The original selects the first team, **AC Milan**.
- **FSTADIUM:**
  - Title reads "Next Match:" instead of "Manchester Utd v AC Milan".
  - The default stadium is Liverpool instead of the home ground, Manchester (picture region SSIM 0.30).
  - The value icons differ: half length, weather and lights. The original shows 4 min (from Options), sun, day.
- **FCONTROL:**
  - Native draws gamepad icons in all four rows on both sides, plus "Team Mates" labels. The original
    shows only the keyboard icon, in row 1.
  - In the original the icon is not drawn while the keyboard sits in the centre, unassigned (`controller_select_empty`).
- **Pause menu / Camera Select:** no native counterpart yet (pause screens are excluded from the native FE).

### Match presentation (owner: presentation/matchrender — no agent assigned; act on these)
Measured on the kick-off frame, 640x480, both images on a 40 px grid. Ball screen position:

| camera | original ball px | native ball px | Δ |
|---|---|---|---|
| tele | (318, 250) | (300, 248) | (−18, −2) |
| sideline | (320, 240) | (308, 228) | (−12, −12) |
| action | (320, 238) | (405, 255) | **(+85, +17)** |
| end (goal) | (320, 238) | (472, 257) | **(+152, +19)** |
| stadium | (318, 238) | (382, 273) | **(+64, +35)** |
| shoulder | (320, 238) | (403, 255) | **(+83, +17)** |
| ball | (320, 345) | (318, 345) | (−2, 0) |
| tower | (318, 238) | (295, 232) | (−23, −6) |

1. **Kick-off look-at:**
   - What happens: at kick-off the original centres the ball exactly on screen in action/end/stadium/shoulder.
     Native shifts the view 64–152 px toward its controlled kicker.
   - Why: native applies the possession lead to the possessor, and the match-demo kicker stands about
     180 px (ball cam) to the right of the ball. In the original, the kicker stands at the ball and his
     partner beside it.
   - Fix: check the camera's lead / possessor term for a dead ball at kick-off, and the match-demo kick-off
     placement (G99KO).
   - The ball camera, which aims at the ball explicitly, matches to 2 px, and its stands/adboard horizon
     line matches (y ≈ 100–135 in both).
2. **Pitch scale / tilt:**
   - Tele centre circle: original x 117–520, y 175–348 (403×173 px). Native x 95–505, y 190–355 (410×165).
     Width +1.7 %, height −4.6 %: native is a slightly lower pitch angle / flatter ellipse, and its horizon
     shows a strip of stand.
   - Tower circle: radius 140 → 143 px (+2 %).
   - Sideline circle: same extents within about 10 px.
   - No FOV/height error larger than about 5 % was found. The look-at offset (item 1) dominates.
3. **HUD:**
   - Native draws the **radar** and the **shirt number above the controlled player**. The original options
     default to Radar Off and Player Numbers Off, and neither appears in the captures.
   - Scoreboard: native draws the period digit +15 px right (right-aligned), the clock +3 px, and the two
     scores +6/+8 px. The name band is darker / more opaque.
   - HUD region PSNR is 13.6–16 dB.
4. **Colour / gamma:**
   - Grass mean RGB: original ≈ (57, 81, 48), native ≈ (60, 79, 54). Native is about +3 R, −2 G, +6 B,
     i.e. less saturated and bluer.
   - Mid-tone gamma fit is 0.94–0.98 (native slightly darker).
   - The original framebuffer is RGB565 (32/64/32 levels). Native "original" mode outputs full 8-bit
     (≈250 levels per channel), so no 16-bit quantisation is emulated.
   - Caveat: the reference is wine + llvmpipe, not 1999 hardware. Filtering and colour may differ from a
     real D3D6 card.
5. **Players:**
   - Height matches: ball-cam kicker 155 px original vs 152 px native (0.98).
   - Shoulders are narrower: about 58 → 45 px (≈0.78).
   - Skin and limbs light pale lavender/grey, against tan in the original. Legs are much darker, and the
     overall shading is flatter.
   - Check the skin-tone curve/palette rows and the light-map directions (MATCH_RENDERING.md "Colour").
6. **Line-up:** the match-demo positions differ from the original kick-off formation. The original has the
   two home strikers at the spot, one behind the other, with the referee behind. This is a scene-content
   difference, not a renderer bug, but it affects every match-view SSIM.

## Files
`tools/visual-regress/{visual_regress.py,manifest.json,golden.json}`, `tools/visual-regress/oracle/*.sh`,
`tests/visual.cmake`.
