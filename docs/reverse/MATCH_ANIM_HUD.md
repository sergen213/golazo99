# AnimHud — animation playback, in-match HUD, kick-off positions (FIFA99.EXE v1.1)

Investigator: MatchRender.ReAnimHud. Sources: objdump of FIFA99.EXE, Ghidra decomp
(`generated/decomp/FIFA99.EXE.all.c`), data files under `original/iso/extracted/DATA`.
Confidence: **confirmed** (read in code + data agree), **strong** (code read, small gaps),
**hypothesis** (inferred). Units: game units (gu) = 1/16 ft, x across, y up, z along,
angle 1024/turn, angle 0 = +z, 256 = +x (`Ball_pushInDirection` uses v = (sin a, cos a)).
"Render units" (ru) = gu × 4 (the renderer shifts positions `<<2`, see §1.7).

---

## 1. Animation playback

### 1.1 Sequence table AISEQS.TBI → MOAI.VIV clips (confirmed)

`DATA/CMN/AI/AISEQS.TBI` (file entry 0x34) is the animation-id table. Loader
`AnimSeq_fixupTable` 0x4CBD9C: `DAT_0058ad84 = file+8`, `DAT_0058ad88 = file+u32[4]`;
pointer field +8 of every entry is relocated by `+file`.

```
header: u32 count = 0x1C4 (452), u32 nameTableOffset = 0x2358
entry[i] at 8 + i*0x14 (0x14 bytes):
  +0x00 u16 id (== i)
  +0x02 u16 nextSeq      sequence played when this one ends (0x166 = 358 = idle stand)
  +0x04 u16 groupSeq     base/alias sequence (shared by mirror pairs)       [hypothesis]
  +0x06 i16 turnAngle    facing delta applied at start (1024/turn), NEGATED when mirrored
  +0x08 u32 -> name record in the name table (relocated)
  +0x0C u16, +0x0E u16   8 typ. (4..10); clamped by AnimSeq_initClipLimits 0x4CBDD4 against
                         the clip's marks (header i16 @8 / @10 minus 2 ticks), forced even
                         — exit/transition window in ticks                    [hypothesis]
  +0x10 u16 flags        0x8000 = play mirrored; bit0 = cyclic/looping state (cycle clips
                         0x87/0x8F); bit1/bit2/bit4 copied into anim ctrl +0x37 bits 0/3/2
                         (0x4CC9BC); 0x20000 (in u32) selects callback 0x4CC520 vs 0x4CC408
  +0x12 u16              0x302 / 0xB02 on locomotion cycles               [unknown]
name table @0x2358: records of 0x18 bytes {char name[10]; u16 index @+0x0A; u8 flags @+0x0D
  (0x80 = not loaded); u32 @+0x10; u32 clip ptr @+0x14 (filled when the MOAI clip is loaded,
  0x45F8C0)}. Names are the MOAI.VIV entry names (case-insensitive: `fstnda1` = FSTNDA1).
```

AITMPS.TBI (same size, 6741 bytes differ) is the second (alternate) copy passed to
`Match_setupOptions`; not decoded further.

Locomotion / idle ids (decoded from the file, confirmed):

| seq | name | next | flags | use |
|---|---|---|---|---|
| **358 (0x166)** | **FSTNDA1** | 358 | 0x8F | **idle stand (default; `Anim_resetToIdle` 0x4CC918 plays 0x166)** |
| 362 | CBSTAA | 362 | 0x8F | stand (alt) |
| 442 | RLWLKA2 | 442 | 0x87 | walk cycle |
| 235 | LLJOGA3 | 235 | 0x87 | jog cycle |
| **324** | **LLRUNA3** | 324 | 0x87 | **run cycle** |
| 357 | LLSPRA3 | 357 | 0x87 | sprint cycle (turnAngle 6) |
| 398/399 | PLJOGZ2 (mirrored/normal) | self | 0x8087/0x87 | jog variant |
| 0 | AAAAAA | 358 | 0x80 | null/placeholder |

Static kick-off pose: **FSTNDA1** (seq 358), key 0 (33 keys, raw keys, flags 0x8003).

### 1.2 Engine and tick rate (confirmed)

Generic anim engine 0x45F3D0–0x460B20 (+ pose code 0x500600–0x5034F0). Global anim clock =
`PTR_DAT_00580a18 + 0x1C`. `Anim_advanceClock` 0x4CC8F4 is called from `Sim_frame` 0x4550C0
(@0x455160) with the frame's simDt (16.16 frames) and does `clock += simDt >> 8`, so the clock
counts **1/256 sim frame**; a 30 Hz tick (simDt 0x20000) adds 0x200.

Per controller (`Anim_update` 0x460050, called via 0x46041C from Motion 0x4CCD80/0x4CCFC0):

```
d = min(clock - ctrl.lastClock(+0x34), 0xC00)        // cap 12 frames
d = (d * ctrl.rate(+0x4C)) >> 16                     // rate 16.16, default 0x10000
ctrl.time(+0x28) += d                                // time unit: 1/256 frame
keyPos = (time >> (1 + (clip.flags & 1))) << 8       // 0x45FC30; MOAI flags bit0=1 -> /4
key = keyPos >> 16; frac = keyPos & 0xFFFF           // keys a = key, b = key+1
```

So with MOAI clips (`ticks = 4·keys`, flags bit0 = 1) **1 key = 4 sim frames at 60 Hz
= 15 keys/s; `ticks` in the header are 60 Hz frames** (ANIM.BIG clips: flags bit0 = 0, 1 key
= 2 frames). Duration `+0x3C` = clip ticks<<8 (scaled), 0 → 0x200. End: loop flag (+0x20
bit 2) wraps `time -= duration`; otherwise flag 0x10 and the "next" sequence is started.
Events: marks (clip header i16 @8 → `mark0*0x100`, i16 @10 → `mark1*0x100 - 0x200`) fire the
controller callback +0xA0 (kick contact etc., flags 0x14000/0x48000); the callback also fires
every 0x400 (= each key). Per-player rate: `player+0xB0` (= ctrl+0x4C, 0.9/0.966/1.033/1.1 by
rating, GameplayAI2) scales playback speed.

Cross-fade (0x460674): when a new sequence starts with blend time EBX ≥ 0x200, the old
controller is kept and weights ramp: `w_new += d*k>>8`, `k = 2^32/((EBX>>8)<<16)` (≥0x100),
old weight = 0x10000 − new; pose = 0x502338 (blend of two evaluated poses). EBX comes from
the caller (`Script actor event` 0x4CDB70: `ECX*0x100 + frac`, ECX = blend frames; normal
gameplay 0x4CC9BC: only the sub-frame fraction ⇒ effectively no blend unless 0x545530 sets it).

### 1.3 Interpolation for rendering (confirmed)

`Anim_evalPose` 0x501B58 (called by 0x460854, args: mirror, facing, frac):

- `t = frac >> 12` — **interpolation quantised to 16 steps** between key a and b.
- Triplets (positions): `p = a*0x1000 + ((b-a)*0x1000*t >> 4)` → channel/16 in 16.16
  (i.e. gu, see 1.7).
- Quaternions: **component-wise linear interpolation, no normalisation** in this function
  (`q = a*0x100 + ((b-a)*0x100*t>>4)`, 16.16 unit).
- Facing (channel 1): 0x45FC9C, shortest-arc lerp in 1024 units (wrap & 0x3FF), using full
  16-bit frac; negated when mirrored. Actor facing = `ctrl+0x50 (base) + lerp(ch1)` (0x4607EC).
- Root triplet is rotated by the facing (sin/cos table 0x582EB4, 256 entries per quadrant,
  1.0 = 0x10000) and the first (root) quaternion is pre-multiplied by the yaw rotation
  (half-angle sin/cos).

### 1.4 Root motion ch3/ch5, height ch4 (confirmed)

`Anim_updateRoot` 0x45FD24: `rx,ry,rz = lerp(ch3,ch4,ch5) << 12` (16.16, = channel/16 gu);
mirror ⇒ `rx = -rx`; delta vs previous (`+0x7C/+0x84`), masked by ctrl+0x21 bit 2 (x) / bit 4
(z); world `+0x70/+0x78 += R(facing) · (dx, dz)`. Accessors: 0x4607A0 root x/z, 0x4607CC
height, 0x4607EC facing.

- Normal movement (`Motion_update` 0x4CB510, anim ctrl+0x37 bit 3 clear): 0x4CCD80 runs the
  anim then `Motion_applyTurnAndRootPos` 0x4CB1E8 moves the player by the root delta.
- Steered movement (bit 3 set): 0x4CAED0 integrates a velocity (caps 0x58AD60 {12,5,5} u/f,
  per-flag caps 0x18000/0x40000/0x68000) and the clip only animates; 0x4CAB40 turns first if
  ctrl+0x37 bit 0.
- Player y = `max(0, ch4/16 − 80)` (0x4CAED0 tail: `height − 0x500000`) — standing clips
  (ch4 ≈ 1151 → 72) give 0; only jumps lift the player.
- Check: LLRUNA3 advances ≈262 ch-units/key → 16.4 gu per 4 frames ≈ 4.1 gu/frame, matching
  the run speeds 4.3–6.0 gu/frame of `Player_initMoveParams` (confirms /16).

Channels 6/7/8 (ANIM.md "unknown constant"): **ball/contact point** relative to the root
(0x45FEBC: lerp(ch6..ch8)<<12, mirrored x, y += EDX·0x30 − 0x30 (gu), rotated by facing into
world `+0x64..+0x6C`); used for ball attachment/contact (strong).

### 1.5 Mirroring (confirmed)

Sequence flag 0x8000 → ctrl+0x20 bit 0. Effects: ch1 facing delta, seq turnAngle, ch3 root x,
ch6 ball x negated (engine); in the pose (0x501B58 mirror branch): root triplet x negated,
other triplets z negated, every quaternion `(x,y,z,w) → (−x,−y,z,w)` (stored values, before
ANIM.md's conjugation), and output slots remapped by table 0x58E4D8 =
`{0,1,2,3, 7,8,9, 4,5,6, 13,14,15, 10,11,12}` (16 pose slots: left/right arm and leg chains of
3 swapped). Foot-plant bits in ch0 swapped by 0x500650 (bit1↔bit2, 3-bit groups 3..5↔6..8).

### 1.6 Script actor events (strong)

`Script_execActorEvent` op 1 (0x4637B0) → 0x4CDB70(name index, mirror): index < 0x1C4 =
AISEQS id; ≥ 0x1C4 = per-script anim-name table `DAT_00675a10[(i-0x1C4)>>7] + ((i-0x1C4)&0x7F)*0x14`
(the .sci file's name list). Mirror flag toggles 0x8000 and negates turnAngle.

### 1.7 Scale model ↔ game units (strong)

Pose output triplets are channel×0x1000 (16.16) = channel/16 gu, while ANIM.md shows that
channel/4 = PCMD model units ⇒ **1 model unit = 1/4 gu = 1 render unit** (player height
≈ 441 model u ≈ 110 gu ≈ 6.9 ft). Consistent with the renderer's `<<2` (camera ints
DAT_005a3e64.. <<2, radar scale `180/(L*4)`, indicator quads ±160 ru = 40 gu).

### Port recipe (animation)

```cpp
// per 60 Hz frame (or per 30 Hz tick with dt=2):
time += (dtFrames*256 * rate) >> 16 (rate = 0x10000 * playerRateScale), cap dt 12 frames
keyF = time / 256.0 / (clip.flags & 1 ? 4 : 2);          // keys
if (seq.flags & 1 /*loop*/) keyF = fmod(keyF, keys) else if (keyF >= keys-1) start(seq.next)
k = floor(keyF); f = floor((keyF-k)*16)/16;               // 16-step quantisation (original)
pos_j = lerp(a,b,f)/16 [gu] (triplets); q_j = normalize(lerp(qa,qb,f)) (nlerp; original skips normalise)
facing = base + shortestLerp(ch1a, ch1b, f) (negate if mirrored)
root delta: d = (lerp(ch3,ch5)_now - prev)/16; if mirrored d.x=-d.x; world += R(facing)*d
y = max(0, lerp(ch4)/16 - 80)
mirrored: rootTriplet.x*=-1; other triplets z*=-1; q=(-x,-y,z,w); swap L/R limb joints
render: model vertices in model units * 0.25 = gu (or keep ru = gu*4 in the scene)
```
Kick-off pose: seq 358 FSTNDA1 key 0, facing per §3.

---

## 2. In-match HUD (640×480 reference)

### 2.1 Scoreboard / clock (confirmed)

Drawn as a "popup" layout: `HUD_drawScoreClock` 0x4379FC → popup draw 0x42D2C4 with text
callback 0x4376DC; layouts loaded by `HUD_loadPopups` 0x4375E0. Files
`DATA/POPUPS/PUCONSCR.LAY/.VIS` (always on), `PUSTOP` (added-time board, popup 0x1A, while
`DAT_0057ec24 > 0`), `PUCOUNT` (golden-goal/mode 6 counter), `PUTRNSCR`. Layout coordinates are
used as absolute screen pixels (text: `print(obj+0x2C, obj+0x30)`; no origin offset found).

PUCONSCR objects (x, y, w, h; type 12 = filled rect, 13 = rect, 1 = text):

| name | x,y,w,h | colour / text |
|---|---|---|
| DARK | 81,3,230,21 | 0x80000000 (50 % black) behind team names |
| BLK1 | 0,2,81,23 | 0xFF000000 frame |
| BOX1 | 1,3,79,21 | 0xFFA4A187 (light khaki box) |
| LINE | 37,6,1,15 | 0xFF3B3D2E divider |
| HI01/HI02 | 1,3,78,1 / 1,3,1,20 | 0xFFD4D3C7 highlight |
| SD01/SD02 | 2,23,78,1 / 79,4,1,19 | 0xFF3B3D2E shadow |
| HALF | 3,6,33,16 text, centred | half label (text ids 0x309/0x30A) colour 5 |
| TIM1 | 39,6,39,16 text, centred | `"%02d:%02d"` game time from `MatchClock_toGameSeconds` 0x437BF8, colour 5 |
| TMHM | 84,6,78,17 text, left | home team name fitted to 78 px (0x437EB8), colour 0 |
| SCRH | 165,6,24,17 | home score `"%d"` (DAT_0065e050), colour 0 |
| TMAW | 201,6,78,17 | away name, colour 0 |
| SCRA | 282,6,24,17 | away score (DAT_0065e054), colour 0 |

PUSTOP: DARK 62,25,209,21; BLK2 21,24,42,23; BOX2 22,25,40,21 (+HI/SD as above);
TIM2 25,27,34,17 (added minutes, colour 5); STOP 77,27,147,17 text id 5373, colour 0.

Font: `fontID=0` → font slot 0 = **TRIP8B.FFN** (`DATA/FE/TRIP8B.FFN`; table 0x57EB78 =
trip8b, trip10b, trip10bi, trip12b, trip7b, trip7b; loader 0x436E18).
Text colour = table 0x57EBA8[textColourID+1]: **colour 0 = 0xFFFFFFFF (white)**,
**colour 5 = 0xFF3B3D2E (dark olive)**. Full table: 1:FFFFFFFF 2:FFFFFF00 3:FFC896FF
4:FFDE7582 5:FF646478 6:FF3B3D2E 7:FF545741 8:FFD4D3C7 9:FFFAB700 10:FFFFD13D 11:FFFFFF9C
12:FF98D4F8 13:FF00D600 14:FF000000 15:FFBBBBBB 16:FF87BFD9 17:FFBC2D2E 18:FFBF3F3C
19:FF6089C8 20/21:FFC73B37 22:FFAAAAAA.

### 2.2 Radar (confirmed)

Load `Radar_load` 0x4173B0, draw `Radar_draw` 0x417720 (from the HUD pass). Art in
`BE/MISC16.FSH` (MISC32/MISC8/MISC832 variants for other colour depths):
`rpit` 180×120 pitch background, `rpl0`/`rpl1` 8×8 team dots (green, recoloured to the two kit
colours through the 16-entry ramp `cidx`, 0x413724; if both teams' colours equal the code
tries the secondary colours), `rsp0..rsp4` 8×8 controller dots (0 yellow, 1 green, 2 cyan,
3 red, 4 grey), `rbal` 8×8 ball.

```
W = screen width (640). Background rpit at (W-193, 11) = (447,11), size 180x120, flag 1.
sx = 180 / (L*4), sy = 120 / (Wp*4)    // L = pitch length (z), Wp = width (x), positions in ru
dot top-left = (W-107 + z_ru*sx, 67 + x_ru*sy)   // = centre (537,71) minus 4 (8x8 sprite)
for each player: if controlled -> draw rsp[controller] then always rpl[team] at the same spot;
ball: rbal at its position last.
```
Pitch length runs horizontally (180 px), width vertically (120 px); +z → right, +x → down.
Exits, in order (0x417729..0x4177A8): countdown `DAT_005B3400` non-zero → decrement it and draw nothing
(the post-cut-scene marker blackout, §2.3); radar option copy `DAT_005B33B0 != 1`; cut-scene `DAT_005B3404`;
phase 0x65F22C == 10 with a card 0x65E01C; status byte 0x65F228 & 8 or & 0x10 (period / match over); game
mode 0x65EEC8 == 2 or 3; period type 0x65F220 == 3; phase 6 or 4; game mode 1 (training) with drill type
0x62BA78 == 3. Port: `HudView::radarBlocked` (app, from the sim state; the drill type is
`MatchState::trainDrill`, the value the front end's 0x62BA78 block starts the drill with). Only frames that run
the HUD pass count the countdown down: the transition 0x4051B4 shows the captured picture without calling the
frame draw 0x403FDB, so the port's `build(…, redraw = true)` does not count.

### 2.3 Controlled-player indicator (confirmed) — ground marker, not an arrow

`Indicator_drawGroundMarker` 0x412D34 (per player, called from the player pass 0x411F64)
draws textured quads **on the pitch at the player's feet** (`pos` = 0x5B295C + i·12, ru):

| condition (flags = render rec 0x5AC140 + i·0x478) | sprite | quad (ru, around feet) |
|---|---|---|
| controlled (low 4 bits = controller 0..3; 0x20 ⇒ idx 4) | 3D card: `sb00` (or `sa00` if flag 0x40) tinted with controller colour; software: `sb0N`/`sa0N` | diamond, corners (x,z±160),(x±160,z) |
| 0x80: highlighted player (`DAT_0065f29c`, option 0x633013) | `spt3` (white 4 triangles) | diamond ±200 |
| 0x200: player bit 21 of +0x22C, blinks per player (> 20 counts of the 100 Hz timer 0x65FAA4, record +0x46C/+0x470) | `spb0` (white ring) | square ±120 |
| 0x100: team key player (team 0 +0x1B8 if set, else team 1's; only when human controlled) | main marker blinks (> 20 timer counts, 0x5B2E14/0x5B2E18) | — |
| 0x10 | hidden | — |

Controller tint table 0x57BA4C: 0 `0xFFFFFF50` (yellow), 1 `0xFF50FF50` (green),
2 `0xFF50FFFF` (cyan), 3 `0xFFFF5050` (red), 4 `0xFFFF50FF` (magenta); each RGB channel is
scaled by `max(25, 100 − fatigue)%` (fatigue from 0x478FF8(attr)), so tired players get a
darker marker. Marker sprites: `sa0N` = 3-blade "propeller", `sb0N` = 4 corner brackets
(32×32, MISC16.FSH).

Gate `DAT_0057BA64` (player pass 0x411F7C..0x411FA1, 0x412B1D): markers and off-screen arrows are drawn only
when none of these hold: `0x43D608` (an in-match menu: 0x62D4E4 / 0x57EC88 / 0x57EC80 non-zero), `0x44D734`
(replay), `0x4172F0(1)`. The last is the cut-scene gate of trigger handler `0x4172C0` (registered by 0x417622
for 0x2D / 0x2E): 0x2D sets `DAT_005B3404 = 1`; 0x2E clears it and sets `DAT_005B3400 = 2`, which
`Radar_draw` 0x417720 counts down once per frame (0x4177B4; no radar that frame), so the markers come back on
the third frame after the cut-scene. Radar_draw also returns while 0x5B3404 is set (0x417744). The set-piece
crosshair 0x4133D4 checks only the replay flag.

Off-screen arrows `Indicator_drawOffscreen` 0x4131C8 (from HUD 0x403B68): for controlled players (controller
≤ 3) the cull test skipped this frame (record +0x24 = 0: view z outside 44..65535, feet x or z ≥ 19200, or the
box of 0x411EA8 outside the viewport), the feet are projected; behind the camera →
X = (xmax−32)/2, Y = ymax−32, v = 2; else Y < ymin → ymin, v = 1; Y > ymax → ymax−32, v = 2; same for X with h.
`0x411EA8` (EAX = projected point 0x5B2B84 + i·8 of the player position 0x5B295C, EDX = view z, EBX = 0x190,
ECX = 0x1F4 from 0x4124DB): half extents rx = fx·400 / z, ry = −fy·500 / z (integer divides, 0x57F448 /
0x57F44C); culled when xmin 0x5B36FC > x + rx, xmax 0x5B3700 < x − rx, ymin 0x5B3704 > y + ry or ymax
0x5B3708 < y − ry, i.e. a box **centred on the feet**.
Sprite per controller `al0<c>` (shape table 0x57BC94[h][v] = 0) or `aul<c>` (= 1), turned clockwise by
0x57BCB8[h][v] quarter turns (0x4218B0 / 0x57D40C), drawn 32×32 at (X, Y). Clip rect = viewport 0..640 × 0..480
(the port's enhanced widescreen uses the Hor+ view 320 ∓ 240·aspect for the cull and the clamps).

Player name/number above the head (option `DAT_00633015 == 1`, 0x411B06..0x411E60): text
`"%d"` (shirt number, player rec +4) for the ball holder, or `"%s (%d)"` (string from
0x477F88(6, controller), number) for flagged players [hypothesis on which]; anchored at
world (x, y − 65 ru, z) (y-down render space), centred, drawn twice: shadow colour 5
(0xFF3B3D2E) at +1,+1 then white.

`LARROWS/RARROWS/UARROWS/DARROWS.FSH` are front-end buttons (`BTNN`/`BTNH` 11–12 px), **not**
in-match indicators. `3DARROW.PC` + `ARROSHAD.PC` (MODELS2.PAK file entries 11/12, loaded by
0x402070, scale 100.0, shadow colour 0x55000000) are the **set-piece aiming arrow**
(`SetPiece_drawAimArrow` 0x4021E8, enabled by `DAT_00632f20`, written by 0x44C3E0 for restart
phases; elevation 0x1C, 0x2B for goal kicks; 5 bend segments from curve `DAT_00632f30`).
`tgt0..tgt4` = set-piece target crosshair (0x4133D4: set-piece mode 3, ±192 ru at the aim point 0x65F2C4,
index = the possessor's controller); `arro` = the texture of `3darrow.pc`.

### Port recipe (HUD)

```
ScoreClock: draw PUCONSCR rects/texts at the listed absolute coords (scale x by W/640,
  y by H/480 if not 640x480); font TRIP8B.FFN; colours above; text = halfLabel,
  mm:ss, names (fit 78 px), scores. Added time: PUSTOP when stoppage minutes > 0.
Radar: blit rpit at (W-193,11); dots at (W-107 + z*180/L, 67 + x*120/Wp) [gu], rsp under rpl.
Indicator: ground quad (y=0+eps) at player feet, half-diagonal 40 gu (160 ru) diamond,
  texture sb00 (sa00 when flag 0x40), vertex colour = ctrlColour * max(25,100-fatigue)%.
```

---

## 3. Kick-off positions

### 3.1 Code path (confirmed)

`Formation_kickoffSlotPosition` 0x4CFA18 (positioning callback; the player state handler
0x557AD3, sub-state 2 at 0x557C39, passes it to the slot evaluator 0x4CF450 and walks the
player to the result via 0x4BE804; sub-state 4 (0x557C5E) warps players with `Motion_warpTo`
to the slot callback of state 0 — whether that is this table there is not verified):

```
k = (team.index == DAT_0065f24c /*kicking team*/) ? 0 : 1
ko = G99KO.FMT[slot*4 + k*2]  -> (i8 x, i8 z)          // GEN4TBLS.T member, 17 slots x 4 bytes
x = base[team][slot].x + ko.x ; z = base[team][slot].z + ko.z   // base = 0x6764DC+team*0x8C, 0 for
                                                                  // all standard formations
f = Formation_lineAdjust(player)            // 0x4CE7C8, 16.16, depends on line count & slot
if f: x += Formation_spread(x, mirrorX, f, roleClass, z)   // 0x4CE758, mirrorX = same calc for
                                                           // slot 0x58B06C[slot]
x += slotRec[1] >> 1 ; z += slotRec[2] >> 1    // user formation tweaks, 0 by default (0x49FDC8)
X = round16(x * 0x58B108) ; Z = round16(z * 0x58B10C)        // imul, >>16, +bit15
if team.side == 1: X=-X, Z=-Z, Z = clamp(Z, 16, halfL) else Z = clamp(Z, -halfL, -16)
X = clamp(X, -halfW, halfW); Y = 0
```
Scales (`Formation_initZoneScales` 0x4CE5EC): `W' = W>0xB2C ? max(0xB2C, W-(W-0xB2C)/4) : W`,
`0x58B108 = 32·W'/0xB2C`; same for L with 0x1504. Pitch idx 2 (3648×5088): W' = 3451,
**sx = 0x269CD2 (38.6126)**, L' = 5088, **sz = 0x1E4360 (30.2632)**.
`Formation_spread` 0x4CE758: `t = |z|*tblA[c]/72 + tblB[c]` (tblB 0x58AD8C = {0,0,16,16,11},
tblA 0x58ADA0 = {0,0,−8,−7,−3}, c = role class 2 def/3 mid/4 fwd), `dx = mirrorX − x`;
`|dx| ≤ t ⇒ 0`, else `sign(dx)·min((|dx|−t)/2, |dx|·f >> 17)`.
lineAdjust f for 4-4-2 (phase 0xC, no −0xB333 term): defenders outer (slots 2/6) 0x8000
(0x3333 if the team has possession bit), inner 0xC000; midfield outer 0x2E14 (0 with
possession), inner 0x4CCC; 2 forwards 0.

G99KO.FMT raw (slot: kicking x,z | defending x,z): 0 GK 0,−76|0,−78; 1 SW 1,−53|−1,−55;
2 28,−42|32,−46; 3 9,−42|9,−48; 4 0,−42|2,−43; 5 −10,−43|−8,−47; 6 −30,−42|−31,−46;
7 33,−20|30,−22; 8 11,−21|13,−25; 9 2,−25|1,−31; 10 −10,−24|−8,−24; 11 −33,−20|−32,−22;
12 35,−2|33,−4; 13 4,−1|9,−7; 14 0,−12|0,−12; 15 −4,−1|−7,−10; 16 −34,−1|−35,−3.

Slots used by a formation descriptor `{gk, sw, d, m, f, ., .}` (table 0x58AE70 / 0x592C4C,
4-4-2 = `{1,0,4,4,2,0,0}`): per line of 5 slots (right→left order of the data)
`used = {n>3, n>1, n&1, n>1, n>3}` (0x4CEE60). 4-4-2 → slots 0, 2,3,5,6, 7,8,10,11, 13,15.

### 3.2 Positions, pitch idx 2, 4-4-2 (computed with the exact integer arithmetic above)

Side 0 defends −z (attacks +z). Side 1 = (−X, −Z). Facing column = angle toward the ball at
the centre (0,0), 1024 units, 0 = +z — **hypothesis**: `Motion_warpTo` is called with
"face ball" = 0 here; idle players turn to the ball (+0x70 = angle to ball), and facing +z
(0) for side 0 / 512 for side 1 is the safe alternative.

Kicking team (k = 0), no possession bit:

| slot | role | X side0 | Z side0 | X side1 | Z side1 | face ball (side0) |
|---|---|---|---|---|---|---|
| 0 | GK | 0 | −2300 | 0 | 2300 | 0 |
| 2 | D0 | 541 | −1271 | −541 | 1271 | 958 |
| 3 | D1 | 232 | −1271 | −232 | 1271 | 995 |
| 5 | D3 | −270 | −1301 | 270 | 1301 | 33 |
| 6 | D4 | −618 | −1271 | 618 | 1271 | 74 |
| 7 | M0 | 1081 | −605 | −1081 | 605 | 851 |
| 8 | M1 | 309 | −636 | −309 | 636 | 950 |
| 10 | M3 | −270 | −726 | 270 | 726 | 58 |
| 11 | M4 | −1081 | −605 | 1081 | 605 | 173 |
| 13 | F1 | 154 | −30 | −154 | 30 | 799 |
| 15 | F3 | −154 | −30 | 154 | 30 | 225 |

(With the possession bit set: D0 888, D4 −965, M0 1274, M4 −1274; rest identical.)

Defending team (k = 1):

| slot | role | X side0 | Z side0 | X side1 | Z side1 | face ball (side0) |
|---|---|---|---|---|---|---|
| 0 | GK | 0 | −2361 | 0 | 2361 | 0 |
| 2 | D0 | 656 | −1392 | −656 | 1392 | 952 |
| 3 | D1 | 232 | −1453 | −232 | 1453 | 998 |
| 5 | D3 | −193 | −1422 | 193 | 1422 | 22 |
| 6 | D4 | −618 | −1392 | 618 | 1392 | 68 |
| 7 | M0 | 965 | −666 | −965 | 666 | 866 |
| 8 | M1 | 386 | −757 | −386 | 757 | 947 |
| 10 | M3 | −193 | −726 | 193 | 726 | 42 |
| 11 | M4 | −1043 | −666 | 1043 | 666 | 163 |
| 13 | F1 | 348 | −212 | −348 | 212 | 857 |
| 15 | F3 | −270 | −303 | 270 | 303 | 119 |

Facing for side 1 = (side-0 value + 512) & 1023. Ball at the centre spot (0,0,0)
(`Ball_placeRestart` 0x46F3EC restart 0 → `DAT_0065f38c`). The kicking forwards stand
±154 gu either side of the ball; which one steps onto the ball is decided by the kick-off
sequence (not traced, hypothesis: F1/the AI-chosen taker). Defending side keeps ≥ 212 gu
(≈ 13 ft) — inside the 10-yard circle rule is not enforced by these numbers.

4-4-2 is the example; for any formation use the recipe (e.g. 4-3-3 kicking adds slot 9 at
(77,−757), slot 14 at (0,−363)).

### Port recipe (kick-off)

```cpp
const int8_t KO[17][4] = {{0,-76,0,-78},{1,-53,-1,-55},{28,-42,32,-46},{9,-42,9,-48},
 {0,-42,2,-43},{-10,-43,-8,-47},{-30,-42,-31,-46},{33,-20,30,-22},{11,-21,13,-25},
 {2,-25,1,-31},{-10,-24,-8,-24},{-33,-20,-32,-22},{35,-2,33,-4},{4,-1,9,-7},{0,-12,0,-12},
 {-4,-1,-7,-10},{-34,-1,-35,-3}};   // G99KO.FMT (better: read GEN4TBLS.T at runtime)
pos = koSlotPosition(slot, kicking, side, formation)   // §3.1 exactly; sx/sz from pitch dims
anim = seq 358 (FSTNDA1) key 0; facing = atan2_1024(-X, -Z) (toward ball) or side*512
```

---

## Functions identified

```csv
address,name,confidence,description
0x004CBD9C,AnimSeq_fixupTable,confirmed,AISEQS.TBI: DAT_0058ad84=file+8 (452 x 0x14 entries) DAT_0058ad88=name table; relocates entry+8
0x004CBDD4,AnimSeq_initClipLimits,strong,per sequence: load clip; clamp entry +0xC/+0xE to clip marks (even ticks); sets flag 0x40
0x004CC6B0,Anim_initSystem,confirmed,anim engine init: 0x45 controllers; clock=0; load MOAI names/clips; seq tables; 0x4CBEA0 tables
0x004CC8F4,Anim_advanceClock,confirmed,EAX=simDt 16.16 frames -> anim clock += dt>>8 (1/256 frame units); from Sim_frame 0x455160
0x004CC918,Anim_resetToIdle,confirmed,optionally clears actor; plays sequence 0x166 (358 FSTNDA1 idle stand)
0x004CC984,Anim_resolveId,strong,returns seq id if loaded (flag 0x80) else entry+4 fallback sequence (name per SpAnim anim.hpp)
0x004CC9BC,Anim_play,strong,EDX=seq id: sets ctrl flags from entry+0x10, facing = entry turnAngle + base, starts clip via 0x460674 (name per SpAnim anim.hpp)
0x004CDB70,Anim_playScriptSequence,strong,cut-scene actor anim: idx<0x1C4 AISEQS else script name table; mirror toggles 0x8000 and negates turnAngle; blend ECX frames
0x0045FC30,Anim_selectKeys,confirmed,keyPos=(time>>(1+(clip.flags&1)))<<8; fetch keys a,b (+0xA4/+0xA8) frac +0x30
0x0045FC9C,Anim_lerpFacing,confirmed,shortest-arc lerp of channel 1 (1024/turn); negated when mirrored -> +0x60
0x0045FD24,Anim_updateRoot,confirmed,lerp ch3/ch4/ch5 <<12; mirror x; root delta rotated by facing into world +0x70/+0x78; height +0x74
0x0045FEBC,Anim_updateContactPoint,strong,lerp ch6/ch7/ch8 (ball/contact point) rotated by facing -> world +0x64..+0x6C
0x00460050,Anim_update,confirmed,advance ctrl time by clock delta (cap 0xC00) * rate +0x4C; loops; mark/key callbacks +0xA0; cross-fade weights
0x0046041C,Anim_updateChain,strong,runs Anim_update for every controller in an actor's chain
0x00460440,Anim_startClip,strong,binds clip name record, duration +0x3C, flags, base facing +0x50 (sin/cos via 0x46DDB0)
0x00460674,Anim_startWithBlend,strong,starts clip; if blend>=0x200 keeps old ctrl and ramps weights (+0x44/+0x48)
0x004607A0,Anim_getRootXZ,confirmed,returns world root x/z (+0x70/+0x78)
0x004607CC,Anim_getHeight,confirmed,returns lerp(ch4)<<12 (+0x74)
0x004607EC,Anim_getFacing,confirmed,base +0x50 + lerped ch1 (+0x60)
0x00460854,Anim_evalPose,strong,evaluates pose of a controller via 0x501B58 (mirror, facing, frac)
0x0046DDB0,Math_sinCos1024,confirmed,EAX angle 0..1023 -> sin/cos from quarter table 0x582EB4 (1.0=0x10000)
0x00500650,Anim_mirrorFootFlags,confirmed,swaps ch0 foot bits 1<->2 and 3-bit groups for mirrored clips
0x00501B58,Anim_poseFromKeys,confirmed,16-step lerp (frac>>12) of triplets (x0x1000) and quaternions (x0x100) no normalise; root yaw; mirror branch uses slot map 0x58E4D8
0x00502338,Anim_poseBlend,strong,pose evaluation blended with previous controller by weight
0x004173B0,Radar_load,confirmed,radar rect (W-193,11)-(W-13,131); scales 180/(L*4) 120/(W*4); loads rsp0-4 rpl0-1 (kit recolour) rbal rpit
0x00417720,Radar_draw,confirmed,rpit at (W-193,11); dots at (W-107+z*sx, 67+x*sy): rsp[ctrl] then rpl[team]; rbal
0x00410588,PlayerGfx_load,strong,loads player models/kits and indicator sprites sa%02d sb%02d al%02d aul%d spt3 spb0 tgt%d
0x00412D34,Indicator_drawGroundMarker,confirmed,ground quads at player feet: controller marker diamond 160ru tinted 0x57BA4C*fatigue; spt3 200ru; spb0 120ru blinking
0x004131C8,Indicator_drawOffscreen,strong,edge arrows (al/aul via table 0x57BCB8) for controlled players outside clip rect 0x5B36FC
0x004375E0,HUD_loadPopups,confirmed,loads puconscr/pustop (+pucount/putrnscr) layouts by game mode
0x004376DC,HUD_scoreClockText,confirmed,text callback: half label 0x309/0x30A, %02d:%02d clock, team names (fit 78px), %d scores, added minutes
0x004379FC,HUD_drawScoreClock,confirmed,draws PUCONSCR each frame; PUSTOP (popup 0x1A) while DAT_0057ec24>0; mode 6 counters
0x00436E18,PopupFonts_load,confirmed,loads 6 popup fonts from table 0x57EB78 (trip8b trip10b trip10bi trip12b trip7b trip7b)
0x0042D2C4,Popup_draw,strong,draws layout objects: type 1 text (font obj+0x1C colour 0x57EBA8[obj+0x20+1] at obj+0x2C/+0x30) types 12/13 rects
0x00402070,SetPieceArrow_load,confirmed,loads 3darrow.pc and arroshad.pc (file entries 11/12) scale 100 shadow colour 0x55000000
0x004021E8,SetPiece_drawAimArrow,strong,draws 3D aiming arrow at the ball when DAT_00632f20; angles from DAT_00632f24..f30
0x0044C3E0,SetPiece_initAim,strong,restart aiming state: DAT_00632f20 enable elevation 0x1C (0x2B goal kick) curve 0x4CCC
0x004CFA18,Formation_kickoffSlotPosition,confirmed,G99KO entry (kicking k=0/defending k=1) + spread + slot tweak scaled by 0x58B108/0x58B10C; mirror side 1; clamp own half |z|>=16
0x004CE758,Formation_spread,confirmed,lateral spread toward mirror slot: t=|z|*tblA/72+tblB; min((|dx|-t)/2,|dx|*f>>17)
0x0046F3EC,Ball_placeRestart,strong,restart ball position by restart type (0 kick-off centre 0x65F38C; throw/corner/goal kick/penalty/free kick) clamped; then Formation_ballZone
0x004CEE60,Formation_applyDescriptor,strong,builds team slot-used flags from {gk,sw,d,m,f,flags} (per line n>3,n>1,n&1,n>1,n>3) and special base offsets
```
