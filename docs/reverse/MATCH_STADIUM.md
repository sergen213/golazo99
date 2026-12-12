# Stadium, pitch, lines, goals, flags, ad boards, ball, shadows, lighting, fog — FIFA99.EXE v1.1

Investigator: MatchRender.ReStadium. Sources: objdump of `FIFA99.EXE` (base 0x400000) and `thrash/D3DA.DLL`, the Ghidra
decompile, `DATA/BE/RPARMS.DAT`, game assets exported with the repo tools, and Unicorn emulation of `0x40803C`
(the line-point builder) run against the exe image.
Confidence labels: **confirmed** = read from code/data; **strong** = several consistent reads; **hypothesis** = guess.

## 0. Units and frames (confirmed)

* **Render space = game units × 4** (game unit = 1/16 ft). Evidence: the pitch fit `0x406654` passes
  `DAT_0065F324<<2`, `DAT_0065F328<<2`; ball `0x4025FC` stores `x<<2,y<<2,z<<2` as floats into `0x5A3208..10`;
  corner-flag height 384 render = 96 game units (6 ft); goal height `DAT_0065F340`(152)`<<2` = 608.
* x runs across the pitch (`DAT_0065F324` = width 3648 for size index 2), z runs along it (`DAT_0065F328` = 5088), y is up.
  Render-side copies come from `FUN_00402FEC` @0x403191: `0x5A3D94`=length, `0x5A3D98`=width, `0x5A3D9C`=pen-area depth 864,
  `0x5A3DA0`=pen-area width 2112, `0x5A3DA4`=goal-area depth 288, `0x5A3DA8`=goal-area width 960, `0x5A3DAC`=`0x65F358`=384.
* D3D vertex depth: `z = depth_render / 60000` (double `0x56C464` = 1/59999 in the line code; `0x56CC80..` 1/59999 for
  sprites/shadows), `rhw = 1/depth_render`. ReCameras agrees: the perspective setup uses near 1.0 and far 60000.
* Angles: sin/cos `0x44F300`/`0x44F370` take 65536 per turn and return 16.16. **x = R·sin(a), z = R·cos(a)**.

## 1. Stadium / pitch / ad-board model scale and placement

**Answer (confirmed).** Each PCMD model is scaled once at load by `FUN_0040FB98(model, s)`. That function multiplies
every vertex and node position by `s` (`0x40FAF0`/`0x40FB54`). The scale comes from the stadium table `0x57C688`
(20 entries, stride 0x30, index `DAT_0057CA48`):

| off | value (all 20 entries) | use |
|---|---|---|
| +0x00 | name ptr: gen1,manc,gen6,mila,gen5,gen3,muni,gen1,gen1,gen5,gen4,pari,gen3,gen4,gen1,gen2,gen3,gen2,gen2,prac | `data\stadium\%s` |
| +0x04 | 415.0f (0x43CF8000) | scale for the bowl `<S>___?.PC` and the ad boards `ADBD*.PC` (`0x41CC64`, `0x41CE5E`) |
| +0x08 | 415.0f | scale for `PITCH__?.PC` (getter `0x41C89C`, used in `0x406654`) |
| +0x0C | 1 | create goals and nets (`0x41CD1E`) |
| +0x10 | 0 | extra "goal back" draw pass (`0x41D596`, unused) |
| +0x14 | 1 | load the ad boards (`0x41CE21`) |
| +0x18/+0x1C | 9200 / 11600 | software-renderer turf rectangle only (`0x405FAC`) |
| +0x24 | 2, or 4 for gen6/gen2 (idx 2,15,17,18) | 4 → ad-board file `adbd__s?.pc` (entrance variant) and a different player-tunnel spot (`0x41C6F0`) |
| +0x28/+0x2C | 0 / 3 | texture page counts for "Stadium1" |

* There is no per-node transform. The model matrix is identity at the origin (`FUN_0041C938` with a zero vector at
  `0x41C308`). The bowl, pitch and ad boards are only scaled, never translated, rotated or stretched.
* **Other pitch sizes:** the pitch mesh is **not** resized to the pitch dimensions. `FUN_004060C0(model, W·4, L·4)`
  @0x406708 only builds a brightness lookup grid from the mesh (§6.2); it does not modify vertices. So the pitch
  mesh, bowl and ad boards are fixed. Only the generated lines (§3), goals (§4) and corner flags (§4) follow
  `0x65F324/0x65F328`.
  Check: pitch mesh ±23.756 × ±30.909 → ±9859 × ±12827 render = ±2465 × ±3207 game units. That leaves an equal
  margin of 641 / 663 units around the 3648×5088 pitch and still covers size 0 (4080×5664). Ad boards ±24.03 × ±31.16
  → ±2493 × ±3233 game units.
* Draw order: the boards and the bowl are drawn in `FUN_0041D604` with the z-buffer **on**. Bowl nodes are sorted
  at load: `FUN_0041BECC` sorts nodes by centroid, `FUN_0041BE60` moves nodes named `*drawf*` to the front,
  `FUN_0041BDA0` moves `*drawl*` (night floodlight glow nodes) to the end, and in the software path nodes named
  `sw*` are removed (`0x41CC2A`).

**Port recipe**
```
render_pos = game_pos * 4
stadium/pitch/adboard vertices: v_render = v_model * 415.0   // table +4 / +8, same for every stadium
place at origin, no rotation; never stretch with the pitch size
draw bowl nodes: drawf* first, other nodes far→near by centroid, drawl* last
```

## 2. Pitch textures (which FSH, UVs)

**Name construction (confirmed, `FUN_0041C3C8` 0x41C3C8).** Called with stadium = `DAT_0065EF14`, time =
`DAT_0065EF10`, weather = `DAT_0065EED4` (`0x43AEF4`).
* time char = `"ddnn"[time]` (table 0x41C2F0) → `PITCH__D/N.PC`, `<S>___D/N.PC`, `ADBD_?D/N.PC`. Time 0–1 = day
  models, 2–3 = night models. Practice ground (index 0x13) forces time 2/3 → 1. If a debug/cheat flag is set
  (`DAT_0063301A & DAT_0057E7A8`), the game uses weather 1 and time 3.
* weather char = `"chrsw"[w]` (0x41C2F4), w = `FUN_004256B4(weather)`. That function returns the weather unchanged
  unless `DAT_0062B724 != 0`, which forces 1. `DAT_0062B724` is only ever cleared (0x425320), so the weather is used
  as is. Options byte +0x2D gives 0..4, 5 = random 0..4 (`Options_applyHalfLength` 0x44E330).
  Texture means: c ≈ green (63,93,60); h = dry/yellow (80,91,63); r = darker (47,82,63); s = (57,86,66); w = whitish
  (120,141,118) = snow. Frontend weather art order is Hot, Rain, Sleet, Snow, Random. So the guess is **0 clear,
  1 hot, 2 rain, 3 sleet, 4 snow** (letters confirmed, names hypothesis).
* pitch file = `pitch%c%c%c.fsh` = `pitch` + (`DAT_00579D10` ? 'm' : '_') + weather char + time char, e.g.
  `pitch_cd.fsh` = `PITCH_CD.FSH` (8-bit palette 256²), or `pitchmcd.fsh` (patch 1.1 files in `rip/data/stadium`,
  rgb565 256² with 8 mip levels). `DAT_00579D10` is 1 **only for driver 7 (voodoo2a)** (0x40185E). `PITCH_DM/NM.FSH`
  are never referenced by v1.1.
* stadium texture file = `%.4s__%c%c.fsh` → `<S>__HF.FSH` on the 3D path (`DAT_005A30A8 != 0`), `<S>___F.FSH` in software.
* ad boards: `adboardh.fsh` on 3D, `adboard.fsh` in software; `adboard2.fsh` is loaded only when `DAT_00579D10` (see §4).
* `TURFS__?.FSH` (64² tile) is **software renderer only**: `FUN_00405ED0` uses file 0xE and the table at 0x57A578
  with turfs__c/h/r..., and the 3D path uses `FUN_00406654` instead.

**UVs (confirmed from the asset).** `PITCH__D.PC` and `PITCH__N.PC` are an 8 × 11 grid of quads, 176 triangles,
x lines at ±k·5.939, z lines at ±2.81+k·5.62, one material `gras`. Every quad has UVs 0..1, so the texture repeats
once per quad: tile ≈ 2465 × 2332 render = 616 × 583 game units. The mowing stripes are baked into the 256² `gras`
tile as a light/dark checker; nothing generates them at runtime. With the D3D driver, setstate 0xD,1 (texture
address WRAP) is enabled around the pitch draw (`FUN_004039B0`, only when `FUN_00401BA4` = driver 4). Vertex
colours are prelit (0.6..1.0 grey/pink on day).
Pitch draw `0x4067A8`: fog from rparms +0x60 (§6), z-bias setstate(0x66, 3000), setstate(0xCD,1), and
setstate(0xB,3) when mipmapping; then the model; then the states are restored.

**Port recipe**
```
w = "chrsw"[weather]; t = "ddnn"[timeOfDay] (practice: time>=2 -> 'd')
pitchTex = mipmaps ? "pitchm"+w+t : "pitch_"+w+t ; pitchMesh = "pitch__"+t ; stadium "<S>___"+t+".pc", "<S>__hf.fsh"
use the model UVs (0..1 per grid quad) with REPEAT addressing; texture × prelit vertex colour (§6.4)
```

## 3. Line markings — generated at runtime (confirmed)

Lines are neither in the texture nor in the pitch mesh. `FUN_00408E40` → `FUN_0040803C` builds a 105-point
polyline set in game units at y = 0 from the pitch globals. `FUN_004097E0` draws it every frame between the pitch
and the stadium, while the z-buffer is still off. The normal layout is used because `DAT_005B3758` is always 0
(0x41C67D). The point list below was emulated for 3648×5088 and checked again for 4080×5664.

Point generation (W = width, L = length, R = 384 (`0x5A3DAC`)):
| idx | element | formula |
|---|---|---|
| 0–32 | centre circle | a = k·0x800 (k = 0..31), p = (R sin a, 0, R cos a); point 32 = point 0 (closed) |
| 33–43 | penalty arc +z | centre (0, L/2 − 572 [0x23C]), a = 0x63B0 + k·0x5AA (k = 0..10): (R sin a, L/2−572 + R cos a) |
| 44–54 | penalty arc −z | point k mirrored: (−x, −z) of point 33+k |
| 55–58 | corner arc at (−W/2,−L/2) | a = 0x0000 + k·0x1555 (k = 0..3), r = 48: (−W/2 + r sin a, −L/2 + r cos a) |
| 59–62 | corner (−W/2,+L/2) | a from 0x4000, same step: (−W/2 + r sin, +L/2 + r cos) |
| 63–66 | corner (+W/2,+L/2) | a from 0x8000: (+W/2 + r sin, +L/2 + r cos) |
| 67–70 | corner (+W/2,−L/2) | a from 0xC000: (+W/2 + r sin, −L/2 + r cos) |
| 71–77 | boundary | (W/2,L/2)→(W/2,0)→(W/2,−L/2)→(−W/2,−L/2)→(−W/2,0)→(−W/2,L/2)→(W/2,L/2) |
| 78–81 | penalty box +z | (1056,L/2)→(1056,L/2−864)→(−1056,L/2−864)→(−1056,L/2) |
| 82–85 | goal area +z | (480,L/2)→(480,L/2−288)→(−480,L/2−288)→(−480,L/2) |
| 86–89, 90–93 | the same boxes at −z | z negated |
| 94–96 | halfway line | (W/2,0)→(0,0)→(−W/2,0) |
| 97–104 | 4 corner-distance marks off the goal lines | (±(W/2−480), ±(L/2+48)) → (±(W/2−480), ±L/2), 4 separate 2-point segments |

Polyline index lists: curves `0x57A65C` = {0,33,44,55,59,63,67,71,−1}; straights `0x57A61C` (relative to point 71) =
{0,7,11,15,19,23,26,26,28,28,30,30,32,32,34,−1}. Each pair of entries is one polyline, drawn as segments
(i, i+1) for i in [start, next−2]. There is no penalty spot or centre spot. The centre circle and arcs use R = 384
(24 ft), not 10 yd; the arc centre is at 572, not the sim's 576.

Defaults (3648×5088, game units): centre circle radius 384; arc end points (±246, 1677) and apex (0, 1588); corner
arcs from (−1824,−2496) to (−1776,−2544).

Per-segment rendering (3D, `0x409ACC` via `DAT_005AA8B4/B8`):
* Before the segments (`0x409A14`): `FUN_0042FA54(0)` (untextured, strong), setstate(7,0) (point filter),
  setstate(0x66, 2000) (z-bias), setstate(0xCE,1) and setstate(0xCD,1) (3dfx-only). Afterwards (`0x409A74`) these
  are restored.
* Camera space: `FUN_00409548` (curves) and `FUN_004093B8` (straights) clip against the near plane. Straights are
  drawn only if one endpoint has camera z > 100. Points beyond ±0xBB80000 (16.16) on screen are rejected.
* Half-width per endpoint, in pixels: `hw = 0.5 · F(·)/65536`, with
  `F = ((2<<16)/z) ·fx· focal(DAT_005B370C) ·fx· (c + (1−c)·|sin θ|)`, where `c = (camY_render<<16)/z` (`DAT_005A3E5C`
  over camera-space z) and θ is the on-screen segment angle (`0x461A10` atan2, `0x40906C`). Width constant = 2.
  So a line is about 2 units wide: full width for segments running up the screen, thinned by c for segments running
  across. Units caveat (strong): camY is render units while the line z is game units, so c ≈ 4·h/z.
* If both half-widths are below 0.6 px, both are set to 0.6 and the colour is `DAT_005AA8C0` (alpha halved).
  Otherwise each is clamped to at least 0.6 and the colour is `DAT_005AA8C4` (`0x409C0D..0x409E16`).
* Quad: if the segment is more vertical than horizontal on screen (|dy| > |dx|), offset in x:
  (x0−hw0,y0),(x0+hw0,y0),(x1+hw1,y1),(x1−hw1,y1); otherwise offset in y. Vertex `z = z_game·4/59999`,
  `rhw = 1/(z_game·4)` (PowerVR adds a minimum). Submitted through `FUN_00447710` → drawquad.
* Colour (`FUN_00408C7C`): `C = rparms[+0x6C]` ARGB. 3D: `5AA8C4 = C`, `5AA8C0 = C` with alpha `A>>1`; on PowerVR with
  weather 3/4 there is no halving. Clear day = 0x3CB4D3B4 (A 60, RGB 180,211,180); night clear = 0x5AA6D8A0;
  rain = 0x4694A1A6.

**Port recipe**
```
pts = build(W,L) per the table (game units, y=0); for each polyline segment (a,b):
  A=view(a*4), B=view(b*4); if both z<=near: skip (straights also need max(zA,zB)>100 game)
  project; theta=atan2(screen delta); c=min-free (camY/zGame); f=c+(1-c)*|sin theta|
  hw = focal*f/zGame  (px)   // = 0.5*2*focal*f/z
  if hwA<0.6 && hwB<0.6: hwA=hwB=0.6; col=C with A>>1 else clamp each>=0.6; col=C
  emit screen-space quad widened along x (|dy|>|dx|) or y; depth = zGame*4/60000; alpha blend, untextured,
  drawn after the pitch with depth test off (or the pitch depth bias), before the stadium
```

## 4. Goals, nets, net shadow, corner flags, ad boards

**Goals (confirmed, `FUN_0040B88C`, called 8× from `0x41CD36..0x41CDF9`).** `EAX` = end (0/1), `ECX` = variant
0..3. File table `0x40B85C` = {8 net.pc, 0x38 net_b.pc, 0x39 net_l.pc, 0x3A net_r.pc}. The `innet*.pc` set
(`0x40B86C` = {9,0x3B,0x3C,0x3D}) is only used when `DAT_005B3758 != 0`, which never happens.
* Scale = `(goalHeight 152 ·4) / (ymax − ymin of the model)`. net.pc spans x ±2.36, y 0..1.6, z −0.09..1.52 →
  scale 380 → half width 897 render (224 game), depth 578 render (144 game).
* Placement: end 0 at (0, 0, +L·4/2) with yaw 0 (the net extends +z, behind the goal line); end 1 at (0, 0, −L·4/2)
  with yaw 0x200 (1024/turn = 180°) (`0x40B9B6..0x40BB97`, `FUN_0040A900` + `FUN_00417F5C`).
* Colour (3D): `FUN_0040E04C(model, lerpColor(rparms+0x9C, brightness(goalPos)))` sets every vertex diffuse (§6.2).
* Draw: `FUN_0041D604` / `FUN_0041D9E0` choose near/far goal parts from the camera z against `0x57CAA8/AC` and x
  against ±0.75·W·2 (`0x57CAB0/B4`). net_b/l/r are the back/side panels used for camera-relative ordering (strong).
  `FUN_0040BF88` builds two procedural meshes (materials "net2", "net3") with the callbacks 0x40C124/0x40C484 for
  net bulge (hypothesis).
* Net shadow: `FUN_0040BC48` loads `netshado.pc` (file 0xF) with `NETSHADO.FSH` (tag net3, argb4444 64²) as sheet
  "NetShadow1". Same height-normalising scale. It is drawn in `FUN_0040CA70` as a planar-projected shadow, once per
  light per goal (§5.3).

**Corner flags (confirmed, `FUN_00406F70`).** `cflag.pc` (file 0xA) is loaded 4×. Scale = `384/(ymax−ymin)`
(`0x56C3A0` = 384.0; model height 193.33 → 1.986). Position flag i: `x = ±(W/2)·4` (negative when i odd),
`y = −ymin·s`, `z = ±(L/2)·4` (negative when i/2 = 1). No rotation was found (hypothesis: all four flags point the
same way, flag cloth along +x). Colour = `lerpColor(rparms+0xC0, brightness(pos))`. Instance 3 gets the flat shadow
material (`FUN_004157E0`: colour rparms+0x1C, no texture). Shadows are drawn in `FUN_00407344` (§5.3).

**Ad boards (confirmed).** `adbd__%c%c.pc` (file 3) with first char 's' if table+0x24 == 4, else '_', second char
the time char. Textures: `adboardh.fsh` (3D) / `adboard.fsh` (sw) as sheet "AdBoard", 13 tags adda..addm.
Scale 415, at the origin. They are skipped if `DAT_0063301A & DAT_0057E7AC` (debug flag). On voodoo2 only
(`DAT_00579D10`): shape `addf` from `adboard2.fsh` (64² rgb888 grey noise) is attached to the model as a second pass
(`FUN_0040FADC`, +0x3C/+0x40). `FUN_0041858C` → `FUN_0041A008` draws it with blend mode 3 (`DESTCOLOR·src`, i.e.
multiply), so it acts as a detail texture (purpose: hypothesis). `FUN_0041DEEC` and `FUN_00481B40(0x41DF38)`
register per-node animation of the board model (rotating boards, strong).

**Port recipe**
```
goal: m=net*.pc; s=608/(ymax-ymin); T(end0)=translate(0,0,+2L) ; T(end1)=translate(0,0,-2L)*rotY(180°)
flag i: s=384/(ymax-ymin); pos=((i&1?-1:1)*2W, -ymin*s, (i&2?-1:1)*2L)        // render units (game*4)
boards: adbd_(s|_)(d|n).pc *415 at origin, adboardh.fsh
colour of goals/flags = lerpColor(rec+0x9C / rec+0xC0, pitchBrightness(x,z)), applied to all vertices
```

## 5. Ball sprite, ball shadow, other shadows

### 5.1 Files (confirmed)
* Sprite sheet "Misc1" = `misc16.fsh` on 3D (`FUN_0040336C`; software uses misc16 for drivers 1/2, otherwise
  misc8). It holds bl00..bl11 (white argb4444 discs) and `bsha` (32², centre 16,16).
* The ball pattern comes from `FUN_004023D0`: file 0x1C = `b08_?0.fsh` with '9' when `DAT_0062B71C == 0` (always,
  only cleared at 0x425320), '3' when it is 1 (brown leather), '1' when the debug flag is set. **Default
  `DATA/BE/B08_90.FSH`** (blue/white panels, 12 frames, 32², 8-bit). `FUN_00402418` copies each bl frame's sheet
  coordinates into the B08 shape headers, so the pattern from B08 is what gets drawn.

### 5.2 Frame index (confirmed `0x468370`/`0x4755E8`; sim side from SimBall)
`frame = table[a*8 + oct] & 0xF`, mirror flag 0x80 when oct ∈ {1,5}:
```
oct = ((heading + (camYaw>>6) + 0x40) & 0x3FF) >> 7      // heading = ball+0x98 (DAT_006691E0, 1024/turn),
                                                         // camYaw = camera object +0x94 (65536/turn)
a   = ball+0x94 (DAT_006691DC) roll phase 0..3
table 0x581D34 (low nibble):  a0: 7 11 0 8 4 8 3 11
                              a1: 6 10 1 9 5 9 2 10
                              a2: 5  9 2 10 6 10 1 9
                              a3: 4  8 3 11 7 11 0 8
```
Roll phase update (SimBall, `Ball_consumeTrajectory` 0x47576C): when the ball is not held,
`rate = speed >= 0x8000 ? fx(speed,0x46E)+0x30E4 : fx(speed,0x61C8)`; `rollAcc(0x6691D8, 16.16) += rate·n`;
`phase = (rollAcc>>16)&3`; `heading = atan2_1024(vx,vz)` when moving. The replay snapshot stores these at record
+0x2E6/+0x2E8. Mirror flag 0x80: swap u0/u1 (`0x4027E4`).

### 5.3 Sprite size and projection (confirmed `0x40265C`, `0x402830`, `0x421184`)
* `d` = distance(ball_render, camera_render `0x5A3E58..60`) (`0x44EB90`). `r = d>10000 ? 44 : d>7000 ? 40 : 36` (render
  units, doubles at 0x56C240/0x56C248), stored in `DAT_005A32B4`.
* Transform the point `(bx, by + r, bz)` (render) to camera space with the camera 3×4 matrix (`0x40B39C`) → (cx,cy,cz).
  Draw only if `cz >= 1`.
* Billboard half-size `h = r − 4` (32/36/40 render = 8/9/10 game units). Corners `(cx∓h, cy±h, cz)` are projected with
  `sx = cx0 + fx·x/z`, `sy = cy0 + fy·y/z` (`0x40B270`, fx `0x57F448`, fy `0x57F44C` = −fx).
* Screen quad UVs from the shape, depth `cz/59999`, `rhw = 1/cz`, cull none (setstate 2,0). Diffuse on all 4
  vertices = `lerpColor(rparms+0x24, brightness(ball))` (rec +0x24 = {0,255,black,white} → grey = brightness),
  texture modulated (MODULATEALPHA).

### 5.4 Ball shadow (confirmed `FUN_00402948`)
For each light i < min(`DAT_0057C108` lights, `DAT_00579DAC` = 1): with the ball at (bx,by,bz) and light L,
`k = −by/(by−Ly)`; centre = (bx + (bx−Lx)·k, 0, bz + (bz−Lz)·k) (no offset when by == 0).
Axis-aligned ground square centre ± `DAT_005A32B4`. This runs before the ball is drawn in the frame, so the value is
the previous frame's r−4 = 32/36/40 render. Each corner is projected per vertex (`0x40AFFC` → `FUN_0042132C`: depth
`z/59999`, `rhw = 1/z`). Texture `bsha`, colour `rparms[+0x40]` (clear day 0xC8000000 = black, alpha 200; rain 0x46;
night 0x32), alpha blended.

Lights (`FUN_004145B4`, `FUN_0041476C`), render units:
* time == 2: 4 floodlights (±8640, 9600, ±6400) (table 0x414558).
* otherwise: 1 sun at (43200, Y, 32000) with Y = {1440,1840,750,1440,750}[weather]<<6 = 92160 / 117760 / 48000 /
  92160 / 48000 (0x414588, 0x41459C). Time 3 uses night models but the sun light (confirmed).

### 5.5 Planar shadows of flags, goals and players (confirmed `FUN_004147F0`)
The shadow matrix per light and object is a shear onto y = 0:
`X = (1,0,0)`, `Y = (k·sinφ, 0, k·cosφ)`, `Z = (0,0,1)`, `T = (objX, DAT_0057C104, objZ)`, with φ = atan2 of
(obj−light) in xz and k = |obj−light|_xz / Ly, clamped to ≤ 2.0 (0x56C738). Flags (`0x407344`) and goals
(netshado.pc, `0x40CA70`) are drawn through it once per light. Enabled by `DAT_0062B96C` / `DAT_0062B968` (detail
options). Material: flat rparms+0x1C colour for the flag/player shadow models; NETSHADO texture for the goal.
Player shadows: `FUN_00415024` (left to the players topic).

**Port recipe (ball)**
```
r = dist>10000?44: dist>7000?40:36 ; h=r-4                       // render units
c = view(ball + (0,r,0)); if c.z<1 skip
quad = project(c ± (h,h)) ; frame/mirror per 5.2 from B08_90 ; colour = grey(pitchBrightness(ball.xz))
shadow: for the first light: centre = ball + (ball-L)*(-by/(by-Ly)), y=0; square ±h on the ground, perspective
        projected, tex bsha, colour rec+0x40
```

## 6. Lighting, colour grading, fog, sky, night

### 6.1 No dynamic lighting on the 3D path (strong)
No code uses normals for the stadium, pitch, goals, flags or ball.
* Bowl and pitch use prelit PCMD vertex colours. At load, `FUN_0040DF80` passes each vertex colour through
  `FUN_0040DC0C` (HSV LUT colour grade). **In RPARMS.DAT every grade block (+0x44 pitch, +0x70 stadium) is
  {0,255,0,255,255,0,255} = identity**, so the port can use raw prelit colours.
* Detail 0 (`DAT_005A3DD4 == 0`) replaces the bowl prelight with white (`0x41CCC6`); setstate(6, detail ≥ 1)
  switches gouraud vs flat.
* Movable props (goals, flags, ball) get one constant colour from the pitch brightness grid (§6.2).

### 6.2 Pitch brightness grid (confirmed `FUN_004060C0`, `0x406290/0x406488/0x406604`)
33 × 65 samples over x ∈ [−2W, 2W] with step W·4/32 and z ∈ [−2L, 2L] with step L·4/64 (0x56C364..6C = 0.5,
1/32, 1/64; stored at 0x5A8428..3C, grid 0x5A8440, row stride 65). Each sample is the vertex colour of the
**nearest pitch-mesh vertex**. Query: bilinear interpolation inside the cell (clamped at the edges) → ARGB;
`brightness = max(R,G,B)`. `RenderParams_lerpColor(rec, b)` = c0 if b ≤ k0, c1 if b ≥ k1, otherwise a per-byte
lerp (alpha included).

### 6.3 RPARMS.DAT (confirmed for the listed offsets)
3548 bytes = 3 × 0x49C + 8. Record = `base + a·0x49C + b·0xEC` with a = (time == 2 ? 2 : 0) and b = weather
(`FUN_00402ED4` @0x403470). Block a = 1 is never selected. Record fields (`*` = read by code):
| off | content | user |
|---|---|---|
| +0x00* | lerp {k0,k1,c0,c1} (players?) | players (other topic) |
| +0x10* | fog {start,dens,ARGB} | players (`0x4122F5`) |
| +0x1C* | flat shadow colour (A < 50 → night flag `FUN_00414798`) | flag/player shadows |
| +0x24* | lerp ball colour {0,255,0xFF000000,0xFFFFFFFF} | ball sprite |
| +0x40* | ball shadow colour | ball shadow |
| +0x44* | pitch colour grade (identity) | `0x406714` |
| +0x60* | pitch fog | `0x4067BB` |
| +0x6C* | line colour | `0x408C89` |
| +0x70* | stadium colour grade (identity) | `0x41CC54` |
| +0x8C* | stadium/board/goal fog | `0x41D8F1`, `0x41DEDF` |
| +0x9C* | lerp goal colour | `0x40BBB8` |
| +0xC0* | lerp corner-flag colour | `0x407118` |
| +0xE0/+0xE4/+0xE8* | sky top / sky at horizon / ground clear ARGB | `FUN_0041C314`, `FUN_0041DCA4` |
| +0x34,+0xAC,+0xD0 | more fog triples; +0x98, +0xB8, +0xBC, +0xDC colours | no direct reads found |

Example (a = 0, b = 0, clear day): pitch fog (242, 25, 0xBEBDEEF1), stadium fog (239, 35, 0x5FBDEEF1), lines
0x3CB4D3B4, sky 0xFF80B8F1 → 0xFFFFFFFF, ground 0xFF4C7231. Night clear (a = 2, b = 0): pitch fog (255, 0) = off,
sky 0xFF000A32 → 0xFF737D7D.

### 6.4 Texture blending (confirmed, D3DA device init 0x60004377..0x600044FB)
Defaults: ALPHABLEND on, SRC = SRCALPHA, DST = INVSRCALPHA, ALPHATEST on with GREATER (ref 0), Z on with
LESSEQUAL, bilinear filtering, **TEXTUREMAPBLEND = 4 (MODULATEALPHA)**, TEXTUREADDRESS CLAMP, gouraud, dither on,
fog off, fog table mode LINEAR. The exe never changes TEXTUREMAPBLEND (no setstate 0x195/0x196 calls), so **prelit
× texture is a plain 1× modulate, alpha × alpha**.

THRASH setstate ids used by the match scene (D3DA mapping):
| id | value → effect |
|---|---|
| 2 | cull: 0 none, 2 → D3DCULL 2, 1 → 3 |
| 4 | z-buffer: 1 = ZENABLE + ZWRITE + LESSEQUAL; 0 = all off with ALWAYS |
| 6 | SHADEMODE flat (0) / gouraud (1); also controls whether diffuse is copied |
| 7 | MAG/MIN: 0 point, 1 linear |
| 0xA | ALPHABLENDENABLE: 0 off, 2 on (1 ignored) |
| 0xD | TEXTUREADDRESS: 1 wrap, 0 clamp |
| 0x15/0xF/0x69 | fog enable / colour / 64-entry table |
| 0x66 | z-bias |
| 0x68 | blend: 0 src/invsrc, 1 src/one, 2 zero/invsrc, 3 destcolor/zero |
| 0xB, 0xC, 0xC9, 0xCD, 0xCE | not handled by D3DA (3dfx / PowerVR only) |

Frame order in `FUN_004039B0`:
1. `FUN_0041A258`; setstate(6), setstate(7) (point filter on drivers 1/2).
2. `FUN_0041E954`: animated textures (crowd/scoreboard frame cycling).
3. setstate(4,0): z-buffer off.
4. `FUN_0041DCA4`: sky.
5. Pitch (`DAT_005A8424` = 0x4067A8).
6. Lines (`FUN_004097E0`).
7. `FUN_00417248`.
8. setstate(4,1): z-buffer on.
9. `FUN_0041D604`: stadium, ad boards, goals; fog rec+0x8C; blending on.
10. setstate(2,0) and setstate(10,2).
11. `FUN_00411F64`: shadows, then sorted players and ball.
12. setstate(7,0) and setstate(6,1).
13. `FUN_0041D9E0`: foreground nets.
14. `FUN_004221A4`: weather particles (rain/sleet streaks in modes 1–2, snow sprites in mode 3; `weather.fsh`).

### 6.5 Fog (confirmed `FUN_00401C50` + D3DA `0x60002B20`/`0x600045AC`)
The exe builds a 64-entry table for drivers 4/6/7. `T[i] = 4i < start ? 0 : min(A, round((4i − start)·dens²/255))`,
where A = alpha of the fog colour (0xBE = 190 in most records). D3DA expands it to 256 entries:
`F[j] = 255 − lerp(T[floor(j·63/255)], next, frac)`. Each vertex's specular alpha = `F[round(z·255)]`, with
z = depth/60000. Fog colour = RGB of the triple; setstate(0x15,1), (0xF,colour), (0x69,table). Fog is set
separately for the pitch (+0x60), the stadium (+0x8C) and the players (+0x10).
**In practice fog barely shows:** start 230..255 means fog begins at depth ≳ 54 000 render units (≈ 13 500 game
units). Example: clear day pitch reaches 25/255 at the far plane; rain stadium reaches 138/255 at the far plane.

### 6.6 Sky and background (confirmed `FUN_0041DCA4`, `FUN_0041DB1C`)
* Horizon row = screen y of the ground point 21000 render units ahead of the camera along its yaw
  (`(sin·21000 − camX, −camY, cos·21000 − camZ)` → `0x40AFFC`); the debug flag adds 0x32.
* From the viewport top to the horizon: a gradient quad, top vertices colour rec+0xE0, bottom vertices rec+0xE4,
  z = 60000 (setstate 0xCE,1).
* Below the horizon: clear to rec+0xE8 (D3D: `FUN_0045D900`, skipped when `DAT_0057D110`; PowerVR fills black).

### 6.7 Night
Night = time 2/3 model set (`<S>___N.PC`, `PITCH__N.PC`, `ADBD_?N.PC`) with prelit floodlight pools in the pitch
vertex colours. Those pools feed the brightness grid, so the ball, goals and flags dim and brighten as they move.
Time 2 adds 4 floodlight shadow lights and rparms block 2. The floodlight `glow` (GEN* `__HF` tag `glow`, argb4444
128², blue-white star) has no special code: it is an ordinary alpha-blended textured material in `drawl*` nodes,
drawn last with the default SRCALPHA/INVSRCALPHA blend, MODULATEALPHA and z-test on.

**Port recipe (lighting/fog/sky)**
```
rec = rparms[(time==2?2:0)*0x49C + weather*0xEC]
vertex colour = prelit (ignore the identity grade); fragment = tex * vcol (rgb and alpha), alpha blend, alpha>0 test
props: vcol = lerpColor(rec+off, max(rgb(bilinear(grid, x,z))))
fog: f(z01) = interp(T,z01*63)/255 with T as above; colour=rgb(fog.argb); separate params for pitch/stadium/players
sky: gradient rec+0xE0->rec+0xE4 down to the horizon row, clear colour rec+0xE8 below; stadium drawn over it
```

## 7. Functions identified

```csv
address,name,confidence,description
0x0041C3C8,Stadium_selectFiles,confirmed,builds stadium/pitch/adboard archive names from stadium/time/weather ("ddnn"/"chrsw")
0x0041C988,Stadium_load,confirmed,loads bowl (scale tbl+4) textures goals nets netshadow adboards
0x0041C89C,Stadium_getPitchScale,confirmed,returns stadium table +8 (415.0)
0x0041C818,Stadium_getSelection,confirmed,returns stadium/time/weather selection 0x57CA48..50
0x0040FB98,Model_scale,confirmed,multiplies all model vertices/node positions by a float
0x00406654,Pitch_load,confirmed,loads pitch model/texture scales by tbl+8 builds brightness grid
0x004060C0,Pitch_buildBrightnessGrid,confirmed,33x65 nearest-vertex prelit colour grid over pitch W*4 x L*4
0x00406488,Pitch_sampleColour,confirmed,bilinear sample of the brightness grid at (x,z)
0x00406604,Pitch_sampleBrightness,confirmed,max(R,G,B) of Pitch_sampleColour
0x004067A8,Pitch_draw3D,confirmed,pitch fog (rec+0x60) zbias 3000 then draws pitch model
0x00405ED0,Pitch_init,confirmed,3D: Pitch_load + draw fn 0x4067A8; software: turfs tile
0x0040803C,PitchLines_buildPoints,confirmed,generates 105 line points (circle arcs corners boxes marks)
0x00408E40,PitchLines_init,confirmed,allocs line buffers builds points sets draw callbacks
0x00408C7C,PitchLines_setColour,confirmed,line colour from rparms+0x6C (thin-line alpha halved)
0x004097E0,PitchLines_draw,confirmed,iterates polyline lists 0x57A65C/0x57A61C per frame
0x00409ACC,PitchLines_drawSegment3D,confirmed,screen-space widened quad per line segment
0x0040906C,PitchLines_segmentWidth,confirmed,foreshortened line width from camera height depth and screen angle
0x00409A14,PitchLines_beginStates,confirmed,line render states (point filter zbias 2000)
0x00409A74,PitchLines_endStates,confirmed,restores line render states
0x0040B88C,Goal_load,confirmed,loads net*.pc scales to goal height places at +-L/2 sets colour
0x0040BC48,NetShadow_load,confirmed,loads netshado.pc + NETSHADO.FSH scaled to goal height
0x0040BF88,Net_buildDynamicMeshes,hypothesis,builds net2/net3 procedural meshes (net bulge)
0x0040C0C8,Net_drawPart,strong,draws net overlay mesh for goal side
0x00406F70,CornerFlag_load,confirmed,loads 4 cflag.pc height 384 render at pitch corners colour from rparms+0xC0
0x00407344,CornerFlag_drawShadows,confirmed,planar shadows of flags per light
0x0040CA70,Goal_drawShadows,confirmed,planar netshado shadows per light per goal
0x004147F0,Shadow_buildPlanarMatrix,confirmed,shear projection matrix onto ground from light (k<=2)
0x004145B4,Lights_init,confirmed,sun or 4 floodlights + shadow models
0x0041476C,Lights_set,confirmed,sets light count 0x57C108 and positions 0x57C10C
0x00414798,Lights_isNight,confirmed,rparms+0x1C alpha < 50
0x0040336C,Misc_selectFsh,confirmed,misc16.fsh on 3D (misc8 software)
0x004023D0,Ball_selectPatternFsh,confirmed,b08_90 / b08_30 / b08_10 ball pattern file
0x00402418,Ball_loadSprites,confirmed,binds bl00..bl11 + bshad shapes
0x004025FC,Ball_setRenderPos,confirmed,ball render position (game<<2) and frame code
0x0040265C,Ball_projectCentre,confirmed,distance LOD radius 36/40/44 camera-space centre
0x00402830,Ball_drawSprite3D,confirmed,billboard half-size r-4 projected
0x00402740,Ball_submitSprite,confirmed,frame&0xF + mirror 0x80 colour lerp rec+0x24
0x004028D0,Ball_draw,confirmed,ball draw entry (3D sprite / software)
0x00402948,Ball_drawShadow,confirmed,light-projected ground square bsha colour rec+0x40
0x004755E8,Ball_spriteFrame,confirmed,frame from roll phase and heading-vs-camera octant table 0x581D34
0x00421184,Sprite_drawScreenQuad,confirmed,screen-space textured quad depth/59999
0x0042132C,Sprite_drawProjectedQuad,confirmed,4 projected vertices textured quad
0x0042116C,Sprite_setDiffuse,confirmed,sets diffuse of the 4 shared sprite vertices
0x00402ED4,RenderParams_select,confirmed,rparms record a=(time==2?2:0) b=weather -> 0x5A3DDC
0x0041A550,RenderParams_applyColourGrade,confirmed,builds HSV LUTs from 7-int grade block
0x0041A584,RenderParams_applyFog,confirmed,fog from {start,dens,ARGB} or fog off
0x00401C50,Fog_setTable,confirmed,builds 64-entry fog table and enables fog
0x00401D24,Fog_disable,confirmed,setstate 0x15/0x69 off
0x00401D78,Fog_apply,confirmed,setstate 0x15,1 0xF colour 0x69 table
0x0040DF80,Model_gradeVertexColours,confirmed,applies colour LUTs to prelit vertex colours
0x0040E04C,Model_setConstantColour,confirmed,sets all vertex diffuse to one colour
0x0041C314,Sky_setColours,confirmed,sky/horizon/ground colours from rparms+0xE0..E8
0x0041DCA4,Sky_draw,confirmed,horizon row from ground point 21000 ahead; gradient + ground fill
0x0041DB1C,Sky_drawGradient,confirmed,2-colour gradient quad z=60000
0x0041D604,Stadium_drawScene,confirmed,stadium adboards goals with stadium fog and blending
0x0041D9E0,Goal_drawForeground,strong,near-camera goal/net parts after players
0x0041858C,Model_draw,confirmed,per-node bbox cull draw + optional multiply pass
0x0041A008,Model_drawMultiplyPass,confirmed,second pass with blend mode 3 (dest*src)
0x0041BECC,Model_sortNodesByCentroid,strong,sorts stadium nodes for painter's order
0x0041BE60,Model_moveNodesFirst,confirmed,moves nodes matching pattern (*drawf*) to list front
0x0041E954,TextureAnim_update,strong,cycles animated material frames
0x004221A4,Weather_drawParticles,strong,rain/sleet streaks and snow sprites
0x00402FEC,Highlight_captureMatch,confirmed,copies team and player records plus pitch dims (0x5A3D94..AC) and the scoreboard to highlightMatch
```

## 8. Open items / caveats
* Weather names for letters h/s/w (hot/sleet/snow) are a hypothesis based on frontend order and texture colour.
* Line width units: camY is in render units and the line z in game units. The formula above is exact to the code;
  verify visually.
* Corner-flag yaw per corner was not found (assumed none).
* `FUN_00417248` and the `adboard2` detail-pass purpose were not traced.
