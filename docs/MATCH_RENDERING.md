# Match rendering

Module `presentation/` (`f99_presentation`) rebuilds FIFA 99's in-match picture on the backend-neutral
renderer. RE evidence with addresses and confidence: [reverse/MATCH_CAMERAS.md](reverse/MATCH_CAMERAS.md),
[reverse/MATCH_STADIUM.md](reverse/MATCH_STADIUM.md), [reverse/MATCH_KITS.md](reverse/MATCH_KITS.md),
[reverse/MATCH_ANIM_HUD.md](reverse/MATCH_ANIM_HUD.md) (function names merged into `reverse/ghidra/names.csv`).
Confidence: **C** confirmed in code/data, **S** strong, **H** hypothesis.

## Pieces

| File | Contents |
|---|---|
| `snapshot.hpp` | `MatchSnapshot`: 22 players + officials {pos, facing (1024/turn), team, role, shirt number, skin tone, LOD override, MOAI clip + time in 60 Hz frames, mirror}, ball {pos, roll phase, heading}, possessor, attack directions, camera mode, time of day, pitch condition/size, HUD {score, clock, period, names, controlled players}. `interpolate(a, b, alpha)` (positions, shortest-arc angles, same-clip times, clock). |
| `camera.hpp` | `MatchCamera`: the 8 user cameras + replay orbit cam, stepped per 30 Hz tick in integer game units and 16-bit angles. |
| `model.hpp` | PCMD → meshes (static; skinned with per-influence joint-frame positions), pose sampling (16-step quantisation, mirroring, root travel), joint palettes. |
| `kits.hpp` | Kit selection from FCDB and the per-player 256-colour palette compositing. |
| `match_scene.hpp` | `MatchScene`: loads stadium/pitch/props/players/HUD art once; `build(snapshot, camera, enhanced, yaw)` → `render::Frame`. |
| `data.hpp` | Case-insensitive game files and BIG/VIV/PAK members. |
| `src/exe_tables.inc` | Exe data tables (kit clash/contrast/GK/referee colours, camera height tables, FOV table, ball frame table, HUD colours), generated once by `reverse/tables/gen_presentation_tables.py` — the exe is never read at run time. |

## Units and handedness
World = game units (1/16 ft; the exe draws in game units × 4). x across, y up, z along. The exe's view
space is left-handed (C, `View_buildRotation` 0x40ACA4, `Proj_setFocal` 0x47F8B0): `render::Camera::leftHanded`
uses `lookAtLH/perspectiveLH` and the backend flips the front face. SOFTIMAGE-exported models (bowl, pitch,
boards, nets) are right-handed with v pointing up: they are placed with x mirrored and v flipped — the only
combination under which every board and the stadium name sign reads correctly, and it puts the main stand
(and the TV cameras' +x side) together (**H**: the exe code doing it was not located). STADEX models (players,
corner flag) are used as stored.

## Stadium and pitch (C unless noted)
* Bowl `<S>___D/N.PC`, pitch `PITCH__D/N.PC`, boards `ADBD_(S|_)D/N.PC` (S for GEN2/GEN6), all × 415 render
  units = 103.75 game units, at the origin, never resized with the pitch size. Textures: `<S>__HF.FSH`, other
  stadiums' `__HF.FSH` as a shared pool, `PITCH_<chrsw><dn>.FSH` (patch `pitchm*` was Voodoo2-only), `ADBOARDH.FSH`.
  `*drawl*` floodlight-glow nodes are alpha-blended and drawn last.
* Everything is prelit vertex colour × texture, 1× modulate, alpha test > 0 (D3DA defaults); no dynamic lighting.
  The pitch is drawn first with the z buffer off (`FUN_004039B0` step 3, setstate(4,0)): the port gives its
  statics `Material::depthWrite = false`, so ground decals at y = 0 and the aim-arrow shadow below it show.
* Lines are runtime geometry (`FUN_0040803C`, 105 points: circle/arcs R 384, arc centre L/2−572, corner arcs 48,
  boxes, halfway line, corner marks; integer points `fx(r, Math_sin16/cos16)` from the sine table 0x582EB4),
  drawn as screen-space quads like `0x409ACC`: half-width `focal·(c + (1−c)|sin θ|)/z` px with c = camY(render)/z,
  at least 0.6 px (both ends at the minimum: alpha halved), widened in x or y by the on-screen slope, colour
  rparms +0x6C; built in view space at y = 0 (`docs/reverse/MATCH_STADIUM.md`).
* Goals `net.pc` scaled to 152 high at ±L/2 (far end turned 180°), net shadows `netshado.pc` + `NETSHADO.FSH`,
  corner flags `cflag.pc` 96 high at (±W/2, ±L/2), all coloured from the 33×65 pitch-brightness grid through
  rparms lerp records (+0x9C goals, +0xC0 flags, +0x24 ball).
* Lights: day one sun (10800, {1440,1840,750,1440,750}[weather]·16, 8000), night four floodlights (±2160, 2400,
  ±1600). Planar shadows (shear ≤ 2) for players (`shmed`/`shhig`), flags and nets, colour rparms +0x1C.
* RPARMS.DAT record `(night?2:0)·0x49C + weather·0xEC`: sky +0xE0→+0xE4 gradient (`Frame::background`), ground
  +0xE8 clear colour, fog +0x8C (linear approximation of the 64-entry table; it starts near the far plane and is
  practically invisible, as in the original).

## Ball
`B08_90.FSH` frames; frame/mirror = table 0x581D34[roll phase][octant of heading + camera yaw]; billboard
half-size 8/9/10 game units by camera distance (> 1750 / > 2500), raised by 9–11; ground shadow `bsha` from the
first light, colour rparms +0x40.

## Players
* LODs slo/low/med/shi (3D path renames hig→shi) by projected height of a 112-unit object with hysteresis
  (0,50)(40,80)(70,150)(140,1000) and budgets ≤ 4 shi, ≤ 8 med. Scale 0.25, head joint × 1.03.
* GPU skinning: `render::SkinVertex` carries every influence's position in its joint frame (PCMD layout) — exact
  against `formats::skinMesh` (test). Parts: torso, hair group mesh per style, closed hands (GK open/gk hands).
* Enhanced lit frames draw every player with `shi` (no LOD levels), rounded: `MatchScene::Impl::roundBody` builds
  the nodes of one (skin tone, hair group, goalkeeper) body as one surface and `refineSkinnedParts`
  (`model.hpp`) splits every triangle into 16 (`kRoundLevels` 2: 8700..9800 triangles per player, about 2 ms
  per body, made by `prewarm` in Enhanced mode) on its PN triangle (Vlachos et al. 2001): cubic edges through
  the corners, tangent to the corner normals, so heads, limbs and shoulders get round silhouettes. Original mode
  and LODs 0..2 keep the per-node flat meshes (`lodNode`).
  * Stance: the PCMD node transforms stack all limbs along x (a vertex's influences lie up to 177 units apart
    there), so corner positions and smooth normals are taken in `FSTNDA1` key 0 (`roundPose`), where the body
    stands.
  * Welding: corners within 0.01 units in the stance are one corner whatever their UVs, material or node. The
    arm and head nodes meet the torso in rings of vertices that skin to the same place (4e-4 units apart at most
    over all clips) from different influence lists; the first one seen (the torso's) stands for the ring. Corner
    normals come from the welded triangles, so shading does not break at those rings either.
  * No cracks: an edge's points depend on its two corners only and are made once for every triangle on it.
    Interior points use the three corners. Texture coordinates, vertex colours and the four `.lm` colours are the
    barycentric blend of the triangle's own corners, so seams in them stay where they were.
  * Skin of a new vertex: per joint, weight and joint-space position are the barycentric blends of the corners'
    (the flat skinned triangle's point in every pose); the three heaviest joints are kept and renormalised (one
    torso triangle has four), then the vector from that point to the PN point in the stance is added in every
    kept joint's frame, so it rides the blended limb. Source vertices keep their skin data; their normals are the
    stance's. A mesh keeps byte joint indices 0..14 and fewer than 65536 vertices.
  * Size of the change: an edge end leaves its corner's tangent plane by `kLift` · tanh(rise / `kLift`), `kLift`
    16 model units (the plain projection made barrels of the 94-unit back and seat panels, a hunch in profile).
    A point leaves its flat triangle by at most 4.2 model units, about 1 game unit (a player is 490 model units
    tall); short edges (heads, limbs) are not affected by the limit.
  * Open borders (neck, sleeves, hems) keep their vertices, stay open and curve along the border like any edge.
    A hem keeps a corner where its ring itself turns sharply (the shorts): border normals come from the faces of
    one side only. Sock tops and collars are texture.
  * Motion vectors, shadow maps and the ray-tracing BLAS take the same draw items (the previous pose skins the
    same refined mesh).
  * Cost at 3840x2160, FSR native, ray-traced shadows and GI, 2000 ticks of the seed-7 match offscreen: GPU frame
    p50 8.25 -> 8.38 ms, p95 9.8 -> 10.0 ms; scene build p50 1.1 ms, p95 1.8 ms either way; 796 -> 658 draw calls
    (one mesh per material and body instead of per node).
* Colour: `.lm` files are corner-major (4 light directions per corner, `docs/formats/CMAP.md` corrected), bytes
  B,G,R,A (D3DCOLOR; `Lm_convertColours` 0x40DF60 feeds byte 2 to the hue math as red); 4 skin
  tone variants through the SKIN.SHD HSV curves (gamma 205 at night or in rain/sleet, 235 otherwise); per frame two directions blended by
  heading (`SkinVertex::light` × `DrawItem::lightBlend`), × texture.
* Textures: per player palette rows 0..14 from `paljer.fsh` 16xx ramps (face skin, hair, jersey ×3, shorts ×2,
  socks ×2, body skin, crest, number contrast); shorts/socks/cleat aliases; face composite fa+hr+fh(+hr);
  jersey back + shirt number (mirrored for h/m). Home/away by Kit_selectHomeAway 0x4744B8 with the flag
  [0x57BA68] = 1 (its only reference is the read at 0x410D2E): the first non-clashing pair of (home, home),
  (home, away), (away, home), (away, away), else the last pair with team 1's colours from table 0x5814E8;
  special team-id pairs override. The front end's kit choice is not an input to it. GK kits GK01/GK02 with
  team shorts/socks, referee RK01/02 with black shorts/socks.
* Enhanced lit frames sample the `shi` pages magnified 4x (`upscale4x`, `upscale.hpp`; `texturesFor(..., sharp)`,
  separate scene-local cache by page content; Original mode and LODs 0..2 keep the composed pages). The
  pages are whole opaque images sampled with `Wrap::Repeat` (16x24 .. 128x128; none is an atlas with keyed
  borders), palette-dithered, with one-texel staircases on numbers, stripes, collars and crests.
  * Two 2x passes in the manner of Super-xBR (Hyllian 2015): source texels stay, the middle of every 2x2 is the
    4-tap filter (-0.13, 0.63, 0.63, -0.13) along the diagonal its 4x4 neighbourhood varies less along, and the two
    remaining texels come the same way from the diamond around them. The direction counts only where the two
    variations differ by more than 100..400 weighted levels and 10..40 % of their sum; elsewhere (cloth and skin
    gradients, dither) the mean of both diagonals is taken, which is a smooth interpolation. Every result is
    clamped to the four texels around it (no ringing). A last Catmull-Rom half-texel shift, clamped the same way,
    puts source texel x back on 4x+1.5.
  * The neighbourhood wraps around both axes. Values are the stored gamma-space bytes. Colour is filtered
    premultiplied, and every output alpha is the nearer extreme of the four source alphas around it: a cut-out
    stays 0 / 255 with a straight border, and a transparent texel's colour reaches nothing drawn.
  * Team-mates share most pages (skin, shorts, socks, boots), so a page is magnified and uploaded once per content:
    in the seed-7 match the 23 starters ask for 322 pages and 86 are made (23.7 MB of texels before mips), in
    370 ms (16 ms per player; 3.3 ms per 64x64 page).
  * Nothing of this is built during play: `prewarm` makes the pages and bodies of the players on the pitch and
    the referee, and `prewarmSquads` (`app/match_play.cpp`) those of every squad member in every slot of his team
    (a substitute is drawn with his slot's hair and face and his own number and skin tone). Seed-7 match: 313
    looks, 167 pages (44 MB of texels before mips), 20 bodies (about 1.2 MB each), 0.7 s more loading than
    without magnified pages and round bodies. Original mode builds none of it, and Enhanced mode none of the
    composed 1x pages and LOD meshes (`prewarm` builds one set per presentation; changing the presentation
    during a match builds the other on first use). The offscreen `--scene match-demo` and the front-end preview
    build on first use; the preview draws flat meshes and composed pages.
  * Both modes upload only tags used by their models and share identical pages within a match. The 4095
    texture slots (plus built-in white) limit **simultaneously live** resources, not successive matches.
    Closing or replacing the match releases its textures, descriptors, meshes and ray-tracing mesh data in
    one batch, including after a partial load. A new match cannot inherit a previous kit's colours, the
    wrong day/night prelight or another pitch's snow. The front-end editor keeps only its current preview
    pages; changing the look or closing the preview releases them independently.
* Animation: poses are the exe's own. `PlayerView::pose` carries the 16-slot pose buffer 0x6757FC as 0x468220
  leaves it: live play fills it from `sim::Anim_renderPose` (0x4609B4: newest clip, every older cross-fading
  instance at 1 − weight, normalise 0x5019F4, head yaw 0x502EDC / pitch 0x503084; or 0x460854, newest clip only,
  for LOD 0 per 0x416FBC), replays from the record by 0x504A18 / 0x504BBC (`recordPose`), then the body scale
  0x503220 (spine and lower legs × player +0xB0 when +0xB4 is set, root height × (0.6 + 0.4·scale); referee 1.0).
  Slots no MOAI clip writes (triplet mask 0x2491) keep clip AAAAAA key 0 (0x45F960), e.g. the neck 58.75 and head
  28.0 lengths. `exePalette` is 0x416F38 + the node hierarchy: slot quaternion and position (×4/65536) to the node
  named in table 0x57C1C0 (slot 10 LThigh, 13 RThigh; slots 6 and 9 unused, LowerTorso identity), composed like
  0x5032AC (matrix build 0x40AD24). The placement yaw is in the pose (slot 0), so the model matrix is translation
  and the 0.25 scale only. Snapshots without a pose (match-demo) evaluate their clip like 0x460854.
  `test_matchrender_pose` checks palette = exe FK, render pose = `Anim_evalSkeleton`, replay pose = live pose, and
  that the skinned, textured model's face rows look where its jersey front faces and its torso runs.
* Player UVs are v-up (as the SOFTIMAGE statics): the shoulder corners carry v≈1 while the jersey collar is texture
  row 0, and the Head's chin side (+y of the Head frame) carries v≈1 while the face page (0x413F0C) has the face in
  its top rows, so `buildSkinnedParts` samples 1−v. Unflipped, every face sat on the back of the head and the collar
  at the waist (the user-reported "reversed heads"; shirt numbers were also upside down). The original kick-off
  capture (`cam_1_tele`: partner's face and dark collar visible) now matches.
* Referee proportions: the player draw loop (0x411F64) runs 0x410040 at 0x41287F only for its third group
  (objects 0x5B2E04..0x5B2E10 = 22, the referee) while his LOD word +0x2C is >= 0. It multiplies row i of every
  node's composed world matrix (0x417FF8 output, row-vector convention: the node's local axis i) by component i
  of table 0x57BA70 indexed by node number — a per-node scale children do not inherit, so no joint moves. Table
  (PCMD node order): LowerTorso (1, 1.24, 1.15), UpperTorso z 0.95, Neck z 1.1, Head (0.97, 1, 1.02), lower arms
  (1, 0.9, 1.1), thighs z 1.1, lower legs (1.1, 1, 1.05), feet (1.05, 1, 1.1), the rest 1. `scaleRefereeBody`;
  team players are never scaled. The 1.03 head scale (0x416CA8 -> 0x40FAF0) scales the head's vertex data and
  commutes with it.
* Linesmen: the exe draws none. The draw list 0x468370 holds the two team lists (counts 0x2EA), the referee
  (+0x2D8) and the ball; 0x468220 accepts objects 0..0x16 (0x16 = referee).

## Cameras (C)
F1..F8 = Tele, Sideline, Action, Goal(End), Stadium, Shoulder, Ball, Tower; mode 8 replay orbit. Modes 0–5/7:
smoothed ball (half-average), eye = ball + offset in a box with half-average velocity, height tables, look-at
with possession lead, yaw/pitch windows by ball zone, loose-ball overrides, velocity follow `(diff/div+vel)/2`.
No lead at a kick-off: the director's camera mode 19 (0x4672C4, init 0x48C334) sets the gate 0x589EA0 =
frame + 60, cleared only once the frame passes it and the phase (`MatchSnapshot::phase`) is not 0, so the
ball stays centred while the kick-off waits.
Ball cam (`BallCam_update` 0x4E90B4): 960 behind the ball toward (0, ±0xC80), pitch 0xFA00. The side starts
from the phase team's side, follows the last toucher (else the possessor) whenever the phase is not 9; while the
focus average is low (y < 0x80) a timer runs, at 2.5 s the possessor's side is checked, past 4 s (> 0x40000)
a different side starts the swing (0x4E9FCC: 0x10000 per 4 s, direction from the ball's x side) round the ball
toward ±halfLength until the target yaw is passed. Replay orbit `OrbitCam_update` 0x48D18C is integer exact
(offset fitted onto ±(half + 0x140), height scaled by the horizontal distance, min 0xA0). All camera trig
is the exe's (sine table, octant atan 0x461A10, `Math_length` 0x479570, rounding fixmul); only the final view
converts to float. FOV = horizontal half-angle
(e.g. 3200/65536 turn → 26.7° vertical at 4:3); a camera key snaps the FOV; director modes glide it (1.5 s Hermite, `docs/reverse/MATCH_CAMERAS.md` §3b:
automatic set-piece, penalty, kick-off and stadium shots 12..24). Original 4:3
framing; widescreen keeps the vertical FOV (Hor+). The camera steps once per tick as in the exe. The exe
draws one picture per tick, but `MatchPlay::frame` interpolates the players, so it also lerps the render
camera (eye, target, FOV) from the previous tick's view. A camera stepped at 30 Hz pulled the moving
players back on screen every tick, which showed as stutter. Snaps are not interpolated:
`MatchCamera::takeCut()` reports a reset or mode change (0x589C50 |= 0x400002). The script camera of
a cut-scene is not interpolated either, since its shots may cut.

## HUD (C)
Friendly and Quick Start show the original PUTEAMS panel at first kick-off, with the FRND badge,
localized title, fitted team names and national flags or club colours. It slides in and out over
169 ticks, independently of the camera track and the score clock.

PUCONSCR layout rectangles/colours with TRIP8B.FFN (period "%d" / ET (1)(2), mm:ss, names, scores), every text
left-aligned at its layout x/y (the popup loader 0x42DF60 discards `align`); radar
`rpit` at (447,11) 180×120 with kit-ramp recoloured `rpl0/1` dots and `rsp` controller dots; shirt number above
the ball holder. Radar and shirt number are options (0x633014/0x633015), off by default (`HudView::radar/numbers`).

Indicators (`Indicator_drawGroundMarker` 0x412D34, 3D path; gate DAT_0057BA64: none in replays, while an
in-match menu is up (0x43D608), during cut-scenes and for 2 frames after them (0x4172F0, triggers 0x2D / 0x2E),
docs/reverse/MATCH_ANIM_HUD.md §2.3), ground quads at
y = 0, corners v0..v3 → texture BR, BL, TL, TR (0x42132C):
* controlled player: `sa00` under the ball holder, else `sb00`, diamond ±160 render units, tint 0x57BA4C[ctrl]
  with each channel × (100 − fatigue)/100 (fatigue 0x478FF8 = attr[0x3E]·100/attr[0x3D], at least 25; 25 when
  injured); the key player (team +0x1B8, team 0 first, when human controlled) blinks every > 20 counts of the
  100 Hz timer 0x65FAA4;
* `spt3` diamond ±200 under the off-ball runner DAT_0065F29C (Visual Indicators option +0x29);
* `spb0` square ±120 blinking per player while player +0x22C bit 21 is set;
* set-piece crosshair `tgt<controller>` ±192 at the aim point 0x65F2C4 in set-piece mode 3 (0x4133D4);
* off-screen arrows (`Indicator_drawOffscreen` 0x4131C8): controlled players the cull test dropped (box
  ±fx·400/z × ±fy·500/z centred on the feet, 0x411EA8) get `al0<c>` / `aul<c>` (32×32) clamped to the
  640×480 edge, shape/turn tables 0x57BC94 / 0x57BCB8; behind the camera: bottom centre pointing down.
  Enhanced widescreen culls and clamps against the Hor+ view (`MatchScene::setViewAspect`).

Set-piece aiming arrow (`SetPiece_drawAimArrow` 0x4021E8 / 0x402348, loader 0x402070): `3darrow.pc` (texture
`arro`) and `arroshad.pc` (flat 0x55000000) from MODELS2.PAK × 100, rooted at the ball (y 10, Rx −0x4000, yaw
`(angle − spin/2)·64 − 0x4000`), joints bent by `(spin·64)/5`, joints 2..5 spaced `(power/15)/5`, the 3D arrow
lofted by `−loft·64`; skinned on the CPU with the exe's 16.16 node matrices. Shown while DAT_00632F20 is set.

Players: `Player_prepareDraw` (0x411824, heading blend at 0x411918) selects two `.lm` directions and
`Model_setTint` (0x40E04C) sets the model's `cornerTintArgb` (+0x04) from the RPARMS +0x00 colour ramp
and `Pitch_sampleBrightness` (0x406604) under the player. `Model_blendCornerColours` (0x40E0C8)
truncates twice: per channel `weight = (directionWeight * tintByte) >> 8` for each direction, then
`diffuse = min(255, (weightA * lightA + weightB * lightB) >> 8)`. `skin.vert` applies that order before
interpolation. `Player_loadModels` asks `Stadium_getSelection` (0x41C818) for time (0x57CA4C) and
weather (0x57CA50); 0x4163B5–0x4163D6 and 0x416514–0x41653C select the gamma above.

## match-demo and verification
Kick-off line-up = the ported simulation's settled kick-off (SimRunner seed 1, tick 600, Manchester Utd 4-4-2
kicking off v AC Milan 3-4-3: `Formation_kickoffSlotPosition` 0x4CFA18 per team formation, kick-off taker /
partner at their State180/State181 targets), referee at (384, 0), all idle FSTNDA1, ball on the spot, phase 0,
at MANC. Camera framing vs `cam_5_stadium.png`: pitch lines and centre circle coincide exactly; the visible
difference was the demo's old 4-4-2 for both sides (AC Milan's back line / forwards), now fixed
(docs/VISUAL_REGRESSION.md "Kick-off line-up").
```sh
cmake -S . -B build-matchrender -G Ninja -DF99_GAME_DIR=/path/to/cd && ninja -C build-matchrender
ctest --test-dir build-matchrender -R 'matchrender|vulkan|renderer|platform'
export F99_GAME_DIR=/path/to/cd F99_VK_VALIDATION=1
build-matchrender/app/fifa99 --scene match-demo --camera tele --mode original --screenshot tele.png --width 1280 --height 960
build-matchrender/app/fifa99 --scene match-demo --camera ball --mode enhanced --aspect wide --screenshot ball.png --width 1920 --height 1080
build-matchrender/app/fifa99 --scene match-demo --stadium GEN1 --night --weather r   # window: F1..F8 cameras, F9 replay orbit
```
Tests: `test_matchrender_skin` (GPU vs CPU skinning, 3 clips; the rounded bodies of all 8 hair / hand sets: source
vertices kept, every vertex within 1e-3 units of the PN point of its corners in the stance, open edges = source
open edges x subdivision, bulge < 0.15 of the longest edge and < 5 units, welded vertices within 2e-3 units and no further apart
than the source's in one pose of each of the 636 clips), `test_upscale` (4x size; flat page within 1/255; 45 degree
and 1:2 two-colour edges: half-way crossing of every row within 0.5 output texels of one line (a 4x staircase: 1.5
and 3), rows monotonic, 10-90 % of the step within 4 texels per texel of run; cut-out alpha stays 0 / 255 with no
key colour in opaque texels; moving the source around the torus moves the result exactly; 4x4 block means within
2 levels of a smooth source), `test_matchrender_math` (interpolation, angle
helpers, camera conventions/state machine), `test_matchrender_demo` (all cameras, original + wide, zero
validation messages, scoreboard pixel, Original materials restored after switching profiles).
`F99_SCENE_CYCLES=100 ctest --test-dir build-matchrender -R '^test_matchrender_demo$' -V` also
loads and prewarms 100 Original line-ups from successive FCDB teams, alternating day and night. It checks
live mesh/texture counts and Vulkan buffer/image bytes after each unload against the same idle renderer
with an editor preview open. This is a load/unload test, not a full-match soak or a measurement of driver
memory. `test_vulkan_resources` checks the tinted corner blend at an interior pixel without RGB565 dithering.

## Replay
Auto replays render from the exe's per-tick record (`snapshotOfRecord` = FUN_00468370, positions interpolated
between records by the playback fraction) with camera mode 0 and the replay frame delta as camera time; see
docs/REPLAY_CUTSCENES.md.

## Weather particles (`presentation/src/weather.cpp`, `f99::presentation::Weather`)
Exact port of the x87 code (single-precision FPU, float ops in exe order, built with `-ffp-contract=off`).
Init 0x421F70(weather): 2 → type 1 (0x186 streaks, D3D count), 3 → type 2 (0x177), 4 → type 3 (0x37 flakes);
500 particles spawned by 0x422CD8 (streaks) / 0x422ADC (flakes) into records of 0x24 bytes (0x626F60:
speed, colour, alpha, life, layer 0..4, x, y) in 640×480 screen space; rand = Watcom LCG 0x41C64E6D/0x3039
(private state, seed 1). Per frame 0x4221A4 shifts layer i by (lateral + Δyaw)/(4 + 0.75i) from the camera
deltas (0x5A3E50 yaw, 0x5A3E64/6C eye), moves by speed × frame ms (0x57D4E0, only when < 200: 0x41B84D;
replay screen speed >> 11, 0 at clip end: 0x41B7C9), wraps and respawns, direction table 0x57D578. Streaks:
0x423030 line pair (v0 alpha 0 → v1 alpha; type 2 adds a +1 px line); flakes 0x422934 with `WEATHER.FSH`
shapes 0000..0004 (10, 10, 8, 5, 3 px). Drawn after the ball and Goal_drawForeground 0x41D9E0, before the HUD
(0x403ABF / 0x403B5F), anchored to the central 4:3 area in wide mode. `SpriteBatch::quad` takes the 1-px line
quads. Test: `test_weather` (counts, spawns, layer shift, wrap). Init reads the camera at scene load and the
first frame's camera as "previous" (the exe reads stale camera globals there).

## Shadow levels (`MatchScene::Impl::drawPlayer`)
Levels follow Lod_assignLevels 0x42596C with the detail-3 shadow budgets {23, 8, 6, 4, 3} (0x57D5D0).
Level 0 = Shadow_drawQuad 0x414EF8: the upright world-aligned rectangle x ±80, y −10..600 (render units)
sheared by Shadow_buildProjMatrix 0x4147F0, texture `lshd`, white (the rectangle spans world x, so it
narrows when the light lies along x — exe behaviour). Level 1 = Shadow_drawFeet 0x414958: rectangle x ±60,
y 300..560 with `mshd`, then three flat triangles (rparms +0x1C) between the sheared bottom corners, the
feet (`LFoot`/`RFoot` 0x57C0FC/0x57C100 of the pose, y = 0) and their centre; crossing leg lines swap the
feet (0x415668 intersection, 0x4156B8 / 0x415728 tests). Levels 2–4 as before (shmed / shhig / +arms).
Not modelled: the near-plane skip of 0x40AFFC (a level-0/1 shadow with a vertex behind the eye is dropped;
these levels only occur far from the camera) and the per-player PowerVR height step 0x4147DC.

## Night floodlights
Nothing beyond the ported pieces: the night model set, prelit floodlight pools in the pitch vertex colours
(and through them the brightness grid), the 4 floodlight shadow lights and the `glow` material of the
`drawl*` nodes drawn last with the default alpha blend (docs/reverse/MATCH_STADIUM.md §6.7). No flare code
was found: the time-of-day getter 0x41C818 is read only by file selection 0x41C3C8, Shadow_init 0x4145F3,
the skin grade 0x4163B5 (gamma 205 at night) and the match-info copy 0x40318C.

## Grass tint (open)
The following measurements predate the integer player-light blend correction. That correction only changes
skinned colour arithmetic, not pitch shading. No per-channel compensation has been applied to match Wine.
Traced and matching the port: D3D (driver 4, the oracle's `dxa`) loads `PITCH_<w><t>.FSH` (`pitch%c%c%c` with
'_' because 0x579D10 is set only for driver 7), 8-bit `gras` with an ARGB palette (alpha 255 on every used
texel); prelit vertex colours of `PITCH__D.PC` are near grey (mean 222/218/219); the rparms +0x44 grade is
identity (0x40D890 hue 0, 0x40D8D4 curve 255/0/255); 0x40678A's constant white applies only to driver 5;
MODULATEALPHA 1×. Yet `cam_5_stadium.png` has less blue than the port in 3D only: grass B/G 0.55 vs 0.64
(texture mean 64/94/60), the white kits 202/202/182 vs 225/226/232, while the 2D HUD box matches within 3.
No step of the traced game code explains it (untraced candidates: THRASH dxa texture / vertex colour
conversion, or the Wine ddraw path used for the capture); the port is left at the traced values.
THRASH D3DA.DLL checked statically (base 0x60000000): `THRASH_talloc` 0x60003724 picks the DirectDraw surface
format from the enumerated table 0x60019AE8 (index 0x6001A118[fmt]); `THRASH_tupdate` 0x6000384C → 0x60006F00
hands the texels to SetSurfaceDesc unconverted and turns the ARGB palette into PALETTEENTRYs in R, G, B order
(formats 3/7 palettized). 565 vs 555 / 1555 storage does not change channel ratios; 4444 would raise R/G of
the grass mean (not seen); the fog colour is bluish. Nothing in the driver layer moves blue down, so there is
no exe-backed fix; the remaining suspect is the Wine/llvmpipe capture path.

## Not done / open
Linesmen.
(Automatic cameras 12–24, the cut-scene camera, the replay wipes and the fade-cut are ported.)
Animated crowd textures (`FUN_0041E954`, set up by 0x41E4EC from FSH shape comments `TANIM`, 0x56CC38): none of
the 416 shipped FSH files carries a `TANIM` comment, so nothing animates with the original data either.
