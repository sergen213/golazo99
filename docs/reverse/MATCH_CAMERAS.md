# FIFA 99: in-match cameras and projection (RE findings)

Exe: FIFA99.EXE v1.1 (image base 0x400000, Watcom regcall EAX,EDX,EBX,ECX). Every address below was checked
in the disassembly, not only in the Ghidra decomp. The decomp drops register arguments, so it is wrong for most
of these functions.
Confidence labels: **confirmed** = read in the disassembly; **strong** = well-supported reading of the disassembly; **hypothesis** = not verified.

Conventions used throughout:
- Game units: 1/16 ft. x runs across the pitch, y is up, z runs along the pitch. Ball position is the int triple `DAT_00669148/4c/50`.
- **Camera angles use 65536 units per turn**, not 1024. The sin/cos table `0x582eb4` is indexed by `angle>>6` with 64-step interpolation (`0x44f300` sin, `0x44f370` cos, `0x460bd0` both).
- `atan2_16(y,x)` = `0x461a10(EAX=y, EDX=x)` returns a signed 16-bit angle (`-0x8000..0x8000`). Its octant table is at `0x4619f0`. Confirmed.
- `hdist(dx,dz)` = `0x479570(EAX=dx, EDX=dz)` returns the horizontal length sqrt(dx²+dz²). It computes this through `Math_atan2_1024` and the sine table.
- Time: game tick = 30 Hz (`MatchLoop_tickTimerCallback` 0x41b704, `DAT_0057c5fc`=30). Each tick advances the sim by `DAT_0065f1e0` 60-Hz frames, normally **2**.

---

## 0. Architecture (confirmed)

| piece | where |
|---|---|
| camera object pointer | `DAT_005a3e4c` = `FUN_0045a21c()` (created in `Match_run` 0x40a664). 0x1d0-byte object, initialised by 0x45a128. Table of cameras at `0x65f954`, count `0x57fb10` |
| per-tick update | `MatchLoop_stepTick` 0x41b8ac → `FUN_0045a64c(dt)` with dt = tick length in **seconds, 16.16** (0x20000/60 = 0x888). → `FUN_0045a578` (applies a pending mode change) → `update[mode]` = table `0x57fb88`. The update runs once per game tick, not per render frame |
| mode init (generic) | table `0x57fb20[mode]` = 0x45a52c for modes 0..11 (sets the per-mode FOV, see §1.3) |
| render | `FUN_00403c94` per render frame. Reads cam+0x94 yaw, +0x98 pitch, +0x9c/a0/a4 eye xyz (game units), +0xa8 FOV through `FUN_0045a400` into `0x5a3e54/50/64..6c/70`. No interpolation between ticks |
| camera output fields | cam+0xf4 working block {+0 yaw, +4 pitch, +8/+c/+10 eye x,y,z, +0x14 fov, +0x20.. aux}. `0x4e8880` copies it to cam+0xc4.. then cam+0x94.. (`0x4e98cc/0x4e98f4/0x4e9820/0x4e985c`) |
| mode switch | `FUN_0045a4c4(EAX=mode, EDX=?, EBX=delay, ECX=cam)` queues the mode change. `0x45a578` applies it when the delay (cam+0x4c, decremented by dt) runs out. It then sets `DAT_00589c50 |= 0x400002` (reset/snap request) and calls `FUN_00468094(DAT_00666e98..ea0)`. Mode 0xb is sticky: `0x45a4c4` ignores any new mode other than 0xb while 0xb is active |

---

## 1. User camera modes (Q1)

### 1.1 Ids, keys, names (confirmed)

| id | key | name (README `SETUP/ENGLISH/README.TXT`) | update `0x57fb88[id]` | rot-param init | pos-param init | FOV `i16 0x57fad8[id]` (half-angle, 65536/turn) | full hFOV | full vFOV @4:3 |
|---|---|---|---|---|---|---|---|---|
| 0 | F1 | Tele Cam | 0x4e9640 | 0x4c3bac | 0x544fac | 3200 (0xc80) | 35.16° | 26.73° |
| 1 | F2 | Sideline Cam | 0x4e9688 | 0x4c413c | 0x5450d0 | 3264 | 35.86° | 27.28° |
| 2 | F3 | Action Cam | 0x4e9718 | 0x4c43bc | 0x54517c | 3264 | 35.86° | 27.28° |
| 3 | F4 | Goal (End) Cam | 0x4e9760 | 0x4c4598 | 0x545214 | 2700 | 29.66° | 22.47° |
| 4 | F5 | Stadium Cam | 0x4e95b0 | 0x4c4778 | 0x5452b8 | 3264 | 35.86° | 27.28° |
| 5 | F6 | Shoulder Cam | 0x4e95f8 | 0x4c4a68 | 0x545338 | 2176 | 23.91° | 18.04° |
| 6 | F7 | Ball Cam | 0x4e90b4 (custom, §1.6) | – | – | 2752 | 30.23° | 22.91° |
| 7 | F8 | Tower Cam | 0x4e96d0 | 0x4c3ee0 | 0x545058 | 3900 | 42.85° | 32.80° |
| 8 | – | replay orbit cam (§3) | 0x48d18c | – | – | -5 → cam+0x78 = 0xe28 (3624) | 39.81° | 30.39° |
| 9,10 | – | grid-table cams (§1.7) | 0x4e97a8 / 0x4e97dc | – | – | 3264 | | |
| 11 | – | locked/external (update = `ret` 0x4e9810) | | | | -4 → cam+0x108 | | |
| 12..24 | – | automatic presentation cams (set pieces/director, not decoded) | 0x48c0b4… | | | see table dump below | | |
| 25 | – | scripted cut-scene camera (§3) | 0x4e821c, init 0x4e7e94 | | | | | |

Evidence for the key → id mapping:
- Keyboard handler `0x41af54` maps key codes 2..9 to modes 0..7 through `FUN_0040a2ec(mode)`.
- The pause-menu items `CAM1`..`CAM8` map to modes 0..7 (`0x4297b5..0x429904`; tag compares 0x43414d31.. = 'CAM1'..).
- The modes match the README F1..F8 order. Each mode's parameters fit its name (Tower is high and steep, Action looks down the pitch, and so on).

Front-end default camera: option `DAT_00633018` (0..7) is mapped by `0x40a414` to mode {0→0 Tele, 1→7 Tower, 2→1 Sideline, 3→2 Action, 4→3 Goal, 5→4 Stadium, 6→5 Shoulder, 7→6 Ball}. The result goes into `DAT_0057b8e8` (current user mode).

Full FOV table `0x57fad8` (ids 0..25): 3200, 3264, 3264, 2700, 3264, 2176, 2752, 3900, -5, 3264, 3264, -4, 4352, -1, 4736, 4736, 2176, -5, 5440, 3648, 4736, 5440, 3840, 2300, 3264, 3264.
- -5 means use cam+0x78 (default 0xe28).
- -4 means use cam+0x108.
- -1 means a switch on `DAT_00580df4`: 1→0x1280; 2→0x1280 if `DAT_00666f1c>=0` else 0xff8; 3→0x1980 if cam+0x10==3 else 0x1100; else 0x1540.

The resolver is `FUN_0045a0a8`. Confirmed.

FOV change on a mode switch (`0x45a52c`): if the mode was queued with glide (cam+0x14 = queue glide, set by `0x45a578` on a mode change; user camera keys queue with glide 0, so they snap) and the FOV differs, the FOV glides over **0x18000 = 1.5 s**. The glide uses the Hermite helper `0x4e9cec`/`0x4e9974`/`0x4e99bc` with zero tangents, which is a smoothstep: `fov = f0 + (f1-f0)*(3s²-2s³)`, `s = t/1.5`. Otherwise the FOV snaps. Confirmed.

**No zoom or pitch-size option** exists for the user modes. The clamp boxes and tables are absolute game-unit constants. Only Ball Cam (half-pitch clamp of the ball) and the table cams 9/10 read the pitch half-dimensions `DAT_00666e40` (half length) and `DAT_00666e44` (half width), which `0x4679cc` copies from `0x65f36c/0x65f368`.

### 1.2 Common solver for modes 0-5 and 7 (confirmed)

Stub (e.g. 0x4e95b0), executed per tick:
```
fovGlideStep(cam, dt)                         // 0x4e9e8c
if (DAT_00589c50 & 2)  { rotInit[mode](); posInit[mode](); }   // only on mode change / reset request
FUN_004c37a0(&cam->work /*cam+0xf4*/)         // position + look angles
FUN_004e8880                                  // publish to cam+0x94..
```
`FUN_004c37a0` works as follows. `S` is the struct {ptrEye, ptrTarget, d.xyz, hdist, yaw, pitch}. `frames = DAT_0065f1e0` (0x4c2e90; in replay, replay-speed based).
1. **Position** `0x544858` → `0x5448b8(dt = frames<<16)`. Details in §1.4.
2. `ball` = raw ball position (`0x4c2e64`; replay: interpolated replay frames).
3. If the reset bits are set (`flags & 0x42`): snap. `yaw0=angles(eye,ball).yaw` goes to `DAT_00589c7c`, `pitch0` goes to `DAT_00589c80`, and the angular velocities `0x673878` (yaw) and `0x67386c` (pitch) are zeroed.
4. **Look-at point** (`0x4c344c` then `0x4c30d8`), §1.5. Then `S = angles(eye, lookat)` (`0x4c2f04`):
   ```
   d = eye - target;  hd = hdist(d.x,d.z)
   pitch = (0x10000 - atan2_16(d.y, hd)) & 0xffff        // looking down => 0xF000-ish (negative)
   yaw   = (0x18000 - atan2_16(d.x, d.z)) & 0xffff        // = 0x8000 - heading(eye-target)
   ```
5. Angle **clamps**. If the box-grid flag 0x800 is set, use `0x4c356c` instead (no user mode sets it). Otherwise:
   - yaw: unless flag 0x100 (yaw locked), clamp `yaw` with `clampYaw(yaw, A, B)` (`0x4c3548`). (A,B) = (`c8c`,`c90`), or the zone limits (`e08[i]`,`de4[i]`) when flag 0x400 is set.
   - pitch: unless flag 0x80, clamp with `clampPitch(pitch, A, B)` (`0x4c351c`). (A,B) = (`c84`,`c88`), or the zone limits (`d44[i]`,`d20[i]`) when flag 0x200 is set.
   - Zone index: `i` = number of thresholds passed. Yaw zones use entries 1..n-2 of table `0x589d6c` (stride 12, {x,?,z}); the key is ball z (`+8`), or ball x if flag 0x8000. Count is `0x589d68`. Pitch zones use table `0x589ca8`, count `0x589ca4`; the key is ball z, or ball x if flag 0x4000. In both cases zone `i` = (number of entries k = 1..n-2 with key >= table[k]).
   - Box exceptions:
     - flag 0x20000: yaw zones apply only **outside** the box x∈(e2c,e38), z∈(e34,e40). Inside it the fixed c8c/c90 apply.
     - flag 0x10000: the same rule for pitch, with box x∈(e44,e50), z∈(e4c,e58) and fixed c84/c88.
   ```
   clampYaw(a,A,B):   if A<B { if a<0x8000: a=min(a,A) else a=max(a,B) }   // window wraps through 0
                      else    { if a>A: a=A; if a<B: a=B }
   clampPitch(a,A,B): if A<B same as above; else { if a<0x8000: a=A; else { if a>A: a=A; if a<B: a=B } }
   ```
6. **Loose-ball overrides** `0x4c3634` run only if nobody possesses the ball (`DAT_00669254==0`). Let `P = ball`.
   - If `P.y > e60` (high ball): `P += (e74,e78,e7c)`.
     - If flag 0x100000 is already set: `S.pitch = clampPitch(angles(eye,P).pitch, e6c, e68)`.
     - Otherwise: if `angdiff(atan2_16(dy,hd) /*un-negated, original quirk*/, S.pitch) > e64`, set `S.pitch = clampPitch(that, e6c, e68)` and set flag 0x100000. With A=e6c > B=e68 this clamps to e6c in practice.
   - Else (low ball): clear flag 0x100000.
   - Then compute `d = angdiff(angles(eye,P).yaw, S.yaw)` (`0x4c2f80`, shortest wrapped absolute difference).
     - If flag 0x200000 is set: clear it when `d < e84`.
     - Else if `d > e80`: set `S.yaw = clampYaw(angles(eye,P).yaw, e8c, e88)` and set flag 0x200000.
   - If the ball is possessed: clear 0x100000|0x200000.
7. **Smoothing** `0x4c2fc4` follows the target angle with a velocity:
   ```
   follow(cur, target, div, &vel, frames):
      diff = shortest signed (target-cur) in 16-bit wrap
      vel  = trunc((trunc(diff/div) + vel) / 2)          // C integer division, toward zero
      new  = cur + vel*frames, but never past target (wrap-aware); 0..0xffff range
   pitch (unless 0x80): c80 = follow(c80, S.pitch, div = (flag 0x100000 ? e70 : c98), &v67386c, frames)
   yaw   (unless 0x100): c7c = follow(c7c, S.yaw,  div = (flag 0x200000 ? e90 : c94), &v673878, frames)
   ```
   On reset the angle snaps (step 3). Output: work.yaw = `c7c`, work.pitch = `c80`. Then `flags &= ~0x1046`.
   Units: `frames` = 60-Hz frames of this tick (2), so smoothing is per 30-Hz tick with frames=2.

### 1.3 Per-mode rotation parameters (confirmed: values from executing the init bodies symbolically)

Angles are 65536/turn (degrees in brackets). Pitch is negative when looking down. Yaw 16384 (90°) means looking toward -x, from the +x side of the pitch; yaw 0 means looking toward +z.

| param (addr) | M0 Tele | M1 Side | M2 Action | M3 Goal | M4 Stadium | M5 Shoulder | M7 Tower |
|---|---|---|---|---|---|---|---|
| flags `0x589c50` set bits (after `&0x400042`) | 0x14600 | 0x4200 | 0x200 | 0x200 | 0x34600 | 0 | 0x6000 (0x2000: no reader found) |
| yaw A/B fixed `c8c/c90` | 24576/8192 [135/45] | 19200/14000 [105.5/76.9] | 1000/64500 [5.5/-5.7] | 1500/64000 [8.2/-8.4] | 13500/6000 [74.2/33.0] | 10500/3000 [57.7/16.5] | 17600/15000 [96.7/82.4] |
| pitch A/B fixed `c84/c88` | 62500/61900 [-16.7/-20.0] | 63000/58000 [-13.9/-41.4] | 62000/60000 [-19.4/-30.4] | 63000/58000 | 62000/59500 [-19.4/-33.2] | 63000/62000 [-13.9/-19.4] | 57500/56500 [-44.1/-49.6] |
| yaw div `c94` / pitch div `c98` | 50/48 | 40/30 | 50/50 | 50/50 | 50/40 | 50/50 | 65/50 |
| yaw zones (0x400) key z: thresholds; max e08[i] / min de4[i] | -2000,2000; max 16768,18768,24576; min 8192,14000,15500 | – | – | – | -2000,-750,750,2000; max 12250,12000,11750,11500,11250; min 7000×5 | – | – |
| yaw-zone box (0x20000) e2c,e38 / e34,e40 | – | – | – | – | x(-2000,1600) z(-3250,3500) | – | – |
| pitch zones (0x200) key (x if 0x4000): thresholds; max d44[i] / min d20[i] | key x: -1000,-500,500,1000; max 60900,61050,61200,61350,61500; min 60500,60700,60900,61100,61300 | key x: same thresholds; max 61750×5; min 61400×5 | key z: -1000,-500,500,1000; max 61500×5; min 60000×5 | key z: -1500,-500,500,1000; max 63000,63000,63000,62000,62000; min 59700×5 | key x: -1000,-500,500,1000; max 61500×5; min 59000,59400,59800,61000,61000 | – | (0x4000 set, but zones are off) |
| pitch-zone box (0x10000) e44,e50 / e4c,e58 | x(-2000,2000) z(3000,3500) | – | – | – | x(-2000,1000) z(-4000,4000) | – | – |
| high-ball y `e60` / trigger `e64` | 240/100 | 100/100 | 240/100 | 160/100 | 240/100 | 160/100 | 200/100 |
| high-ball pitch B/A `e68/e6c` | 59500/62000 | 32768/63500 | 32768/62500 | 32768/63200 | 32768/62200 | 32768/63500 | 49152/58500 |
| high-ball pitch div `e70` | 30 | 30 | 40 | 30 | 25 | 30 | 30 |
| high-ball target offset `e74,e78,e7c` | 0,-100,0 | 0,-75,0 | 0 | 0 | 0 | 0 | 0 |
| loose-ball yaw trigger on/off `e80/e84` | 100/5 | 50/1 | 100/5 | 50/1 | 100/5 | 50/1 | 150/5 |
| loose-ball yaw window B/A `e88/e8c` | 13000/20000 | 12000/21000 | 62000/3000 | 61000/3500 | 4500/10500 | 3000/8200 | 13500/19500 |
| loose-ball yaw div `e90` | 20 | 20 | 20 | 20 | 20 | 20 | 25 |
| lead count `6737fc`; thresholds `673800+4k` (k=1..n-2, key target z) | 6; -1750,-250,250,1750 | 6; same | 2; – | 2; – | 1; – | 2; – | 5; -1750,-250,250 |
| lead L side0 `673818[i]` / side1 `67382c[i]` | 100,100,200,300,300 / 300,300,200,100,100 | 100×5 / 100×5 | 300 / 300 | 200 / 200 | 200 / 200 | 150 / 150 | 500×4 / 500×4 |
| lead "+z instead" bits `673840/673854` | 0 | 0 | 0 | 0 | 0 | 0 | 0 |

Tower also presets `c7c=16384`, `c80=0` at init; the reset snap overrides them on the first update.
The table above holds the entries the solver actually reads. Raw writes, including unused slots, are dumped in the appendix.

### 1.4 Per-mode position solver `0x5448b8` (confirmed)

Parameters `0x59f610..0x59f63c`:

| param | M0 Tele | M1 Side | M2 Action | M3 Goal | M4 Stadium | M5 Shoulder | M7 Tower |
|---|---|---|---|---|---|---|---|
| `f610` mode (1 = follow, 0 = static `589c70`, 4 = capture) | 1 | 1 | 1 | 1 | 1 | 1 | 1 |
| `f614` flags (2 = height table, 4 = table keyed by eye x instead of z, 8 = possession lead) | 2 | 2 | 0 | 2 | 0 | 0 | 0 |
| offset x `f618` | 1700 | 1200 | 0 | 0 | 1000 | 950 | 1600 |
| height `f61c` (fixed, or reset value) | 650 | 550 | 700 | 700 | 700 | 600 | 1520 |
| offset z `f620` | 0 | 0 | -1500 | -1350 | -1100 | -1650 | 0 |
| x/z follow divisor `f624` | 24 | 20 | 20 | 20 | 32 | 24 | 24 |
| height divisor `f628` | 64 | 64 | (64) | 64 | – | – | – |
| eye x box = `f62c ± f638/2` | [50,3350] | [-200,2800] | [-1800,1800] | [-1800,1800] | [0,2900] | [-750,2750] | [-150,3150] |
| eye z box = `f634 ± f63c/2` | [-2500,2500] | [-2700,2700] | [-3800,800] | [-3900,900] | [-3450,1350] | [-3850,2450] | [-2550,2550] |
| height table (side0 `6a3ac4`/side1 `6a3ac8`, counts `6a3abc/ac0`) | 0x59f65c / 0x59f6a4 (6) | 0x59f6ec / 0x59f734 (6) | 0x59f77c (5, unused) | 0x59f7b8 (5) | – | – | – |

Height tables (static data, entries {x_add, y, z_key}):
- M0 side0: (0,800,-3000) (0,800,-1750) (0,800,-1000) (150,800,1000) (300,800,1750) (300,800,3000). Side1 is the mirror: x_add 300,300,150,0,0,0.
- M1 both sides: y=450 at z = -3000,-1250,-800,800,1250,3000. x_add 0.
- M2 (unused): (0,900,-4400) (0,700,-3200) (0,650,-1450) (0,600,-400) (0,600,700).
- M3: y=700 at z = -4150,-2000,-1400,-300,700.

Algorithm, run per tick:
```
B = smoothedBall                       // 0x544574: on flag 0x400000 B=ball (snap) else B=trunc((B+ball)/2) per component
lead = 0  (0x5446d0: only if f614&8; no user mode sets it)
gx = B.x + f618 + lead.x ;  gz = B.z + f620 + lead.z
if f614&2:   side = (possessor? (teamDir[possessor team] >= 0) : previous side)   // 0x59f80c
    tab = heightTable[side]; key = (f614&4)? eye.x : eye.z
    s = first k in [1, n-1) with key < tab[k].key, else n-1 ; t = (key - tab[s-1].key)/(tab[s].key - tab[s-1].key)  (16.16, not clamped)
    yT = lerp(tab[s-1].y, tab[s].y, t)
    if !(f614&4): gx += lerp(tab.x_add) else gz += lerp(tab.z ... the other coordinate)
    // height approach (per tick): q = trunc((yT-eye.y)/f628); if q: eye.y += q*frames
    //                             else eye.y moves toward yT by min(frames,|rem|) where rem=(yT-eye.y)%f628
else eye.y = f61c
if reset (flags&0x42): eye.x = B.x+f618; eye.z = B.z+f620; eye.y = (flags&0x40 && f614&2)? yT : f61c;
                       vx=vz=0; clamp eye.x/eye.z to box; return
clamp gx, gz to box
vx = trunc((vx + trunc((gx-eye.x)/f624)*frames)/2);  eye.x += vx     // 0x59f7f4
vz = trunc((vz + trunc((gz-eye.z)/f624)*frames)/2);  eye.z += vz     // 0x59f7fc
```
Note the order differs from the angle filter: here `frames` multiplies before the averaging. In replay, `frames` is `fixmul(step<<16, dt)`.

### 1.5 Look-at point (confirmed, `0x4c344c`, `0x4c30d8` case 1/2)
- Ball loose (`DAT_00669254 == 0`): type 1, lookat = raw ball.
- Ball possessed by player `p`: type 2, lookat = ball. If `p+8 == 0`, lookat = player position `p+0xd4/0xd8/0xdc` instead.
- Possession lead (all user modes set `6737bc` bit0):
  - zone `i` = count of thresholds k=1..n-2 with `lookat.z >= 673800[k]` (key is x if `6737bc` bit1, never set by user modes)
  - side = 1 if `teamDir(p) >= 0` (`DAT_0065f3e4[team]`) else 0
  - L = `*(0x673818 + side*0x14 + i*4)`
  - If flag 0x1000 is set (set by `0x4c344c` when the possessor is the team's special player `p == *(p->team+0x1e4)`, probably the keeper): lookat.z -= L if p.z > 0 else += L.
  - Else, if the bit `*(0x673840 + side*0x14 + i*4)&1` is set (always 0): lookat.z += L.
  - Else: `lookat.x += L*sin(h); lookat.z += L*cos(h)` with h = `p+0x130` (player facing, 1024/turn) `<<6`. This leads L units ahead in the facing direction.
  - Gate: no lead while `DAT_00589ea0 > frameCounter` (init leaves it 0).
- Types 3/4 (look at the goal, z = ±0xf0 from team goal z `0x65f3e4[...]`) exist but `0x4c344c` never selects them.

### 1.6 Ball Cam (mode 6, `0x4e90b4`, confirmed; state init `0x4e88a0` once from Cam_init 0x45a128)
```
B = smoothedBall (0x544574), clamped to |x|<=halfW, |z|<=halfL (0x4e8984); when z had to be clamped and
    0x46797c (status 0x65f228 & 0x18 and 0x65f279 & 8) holds outside a replay (0x580dfc -> 0x44d734), B = 0
side (word cam+0x1bc, -1 at init): -1 -> DAT_00666e24[DAT_00666ebc]; else when phase 0x666ec0 != 9:
    last toucher's side (0x666f40/44) if set, else the possessor's (0x666ec4/d8), else unchanged; then & 1
G = (0, 240, side==0 ? +3200 : -3200)          // look-from goal point, 3200 = 0xc80
a = atan2_16(B.z-G.z, B.x-G.x)                 // polar angle from +x toward +z
eye = (B.x + 960*cos a, 240, B.z + 960*sin a)  // 960 = 0x3c0, fixmul with rounding
yaw = (atan2_16(eye.z-G.z, eye.x-G.x) + 0x4000) & 0xffff   // stored in cam+0x1c4
pitch = 0xfa00 (-8.44°)
```
- No smoothing beyond the half-average ball; steady frames step the FOV glide and publish (0x4e8880).
- Side switch (timer cam+0x1b8, orbit word cam+0x1be, direction cam+0x1c0):
  1. Steady (timer <= 0x40000): timer += dt while the focus average y (`DAT_00666e84`) < 0x80. At >= 0x28000
     (2.5 s) the candidate (`666ec4`→`666ed8`, else `666f40`→`666f44`, else the side) is compared: equal →
     timer 0, else the orbit word is cleared.
  2. Timer > 0x40000, not orbiting: the same candidate; equal → timer 0 (no publish). Else side = candidate & 1,
     dir = (B.x > 0) == side ? +1 : -1, `0x4e9fcc` arms the position glide (target = work block, 0x40000 long,
     inv 0x4000), orbit word = 1, no publish this frame.
  3. Orbiting: target yaw from G' = (0, ±halfLength 0x67949c) as above; ends (orbit 0, timer 0) when the glide
     is inactive or would overrun this frame. Else `0x4ea0b4` steps it (prog = elapsed·inv, 0x10000 per 4 s =
     90°/s), polar = ((cam+0x1c4 − 0x4000) + dir·prog) & 0xffff, eye = B + 960·(cos, sin)(polar) at height 240,
     yaw = atan2 toward B + 0x4000, published by `0x4ea144` (eye and angles snap, angle glide finished, the
     position glide kept); ends when the yaw distance to the target (in dir) is <= prog.

### 1.7 Grid-table cams 9/10 (strong; usage hypothesis)
- `0x4e89e8` with table `0x58dcbe` (mode 9) or `0x58de80` (mode 10). The grid is 5 (x) × 9 (z) entries of 10 bytes {i16 x, i16 y, i16 z, u16 yaw, u16 pitch}.
- Lookup is bilinear on the ball position. Cell sizes are halfW/2 and halfL/4.
- x/z are corrected by `-(1 - half/1824)` and `-(1 - halfL/2544)` × position, where 1824/2544 = half of the 3648×5088 reference pitch.
- Then the yaw is pulled toward the ball (`0x4e8fb0`). Not a user mode.

---

## 2. Projection (Q2)

### 2.1 View matrix (confirmed: `0x403c94`, `0x40aca4`, `0x46de60/0x46dec0/0x46df80`, `0x40b39c`)
- Render units = **game units × 4** (`DAT_005a3e58.. = cam int <<2`).
  - Every object and pitch submission also uses `<<2`: pitch dims `FUN_004060c0(W<<2, L<<2)` line ~0x4060c0, object positions `0x5b295c = 0x5b27e8<<2`.
  - `0x56c268 = 0.25` converts back to game units for an auxiliary output.
- Rotation matrix (row-vector convention, `v' = v·M + t`, row-major 3×3 in 16.16 then `×(1/65536)`, double const `0x56c49c`):
  ```
  Rx(p) = [1 0 0; 0 c s; 0 -s c]      (0x46de60, angle in EDX)   p = pitch = cam+0x98
  Ry(y) = [c 0 -s; 0 1 0; s 0 c]      (0x46dec0)                 y = yaw   = cam+0x94
  Rz(r) = [c s 0; -s c 0; 0 0 1]      (0x46df20, r=0 here: ECX=0 → skipped)
  M = Ry(yaw) · Rx(pitch)             (0x46df80(A=Ry, B=Rx): out[i][j]=Σk A[i][k]B[k][j])
  t = (-eyeRender) · M                (0x40b39c count=1), stored in M[9..11] by 0x417f5c
  view = worldRender · M + t
  ```
  So yaw is applied first, then pitch. With the solver's angle definitions, the forward vector maps to +z_view. Check: yaw = -heading(target-eye), pitch = -elevation.
- y_view is up; x_view is right.

### 2.2 Perspective (confirmed: `0x41a7a0`, `0x47f6a0`, `0x47f8b0`)
- `FUN_0041a830(fov)` → `FUN_0041a7a0(EAX=vx,EDX=vy,EBX=vw,ECX=vh, stack fov)`, triggered when cam+0xa8 changes.
  - fov==0 means default `0xc80`.
  - Viewport = full screen: `0x41a600/0x41a6f8` set `0x5b36e0/e4` = resolution `0x57f390/394`, and `0x41a854` centres it.
- `0x47f8b0(EAX=fovH, EDX=fovV=0, EBX=w, ECX=h)`:
  ```
  cx = vx + w/2 (0x57f440) ; cy = vy + h/2 (0x57f444)
  fx = (w/2)*cos(fovH)/sin(fovH)       (0x57f448, int)   — fovH is the HORIZONTAL HALF-angle, 65536/turn
  fy = -(fx * aspect16)>>16 , aspect16 = 0x57f45c = 0x10000  (0x57f44c)   — square pixels, y flipped
  ```
  640×480 with fov 3200: fx = 1010, fy = -1010, centre (320,240).
- Point projection (`0x408f9c`, `0x4095fc`, `0x40affc`, `0x40b270`):
  - `sx = cx + fx*x/z`, `sy = cy + fy*y/z`.
  - **Rejected when z <= 0**. Off-screen marker 0x8000000 / 1.3421773e8.
  - Integer paths also reject |s| >= 0x8000.
- THRASH perspective `0x47fba0(near=1.0f, far=60000.0f /*0x476a6000*/, fovH turns = fov/65536)` → `0x47f980`.
  - Clamps fov between 0.00278 and 0.2472 turns.
  - Stores tanx `0x590918`, tany `0x59091c`, near `0x590920`, far `0x590924`, 1/near `0x590928`, 1/far `0x59092c`, 1/(far-near) `0x590930`, pixel scales `0x590934/0x590938`.
  - No other EXE code reads these.
  - Pitch-line quads write D3D `sz = z/60000`, `rhw = 1/z` (peer finding at 0x409acc). So near = 1 render unit (0.25 game unit) and far = 60000 render units (15000 game units, 937 ft). Strong.
- Cut-scene FOV conversion: script degrees → `(deg*65536+180)/360` (`0x46312c` op 0xd). The script degree value is therefore the **horizontal half-angle** (react1 "FOV 20" = 40° full horizontal).

### 2.3 Vulkan mapping (port recipe)
```
renderPos = gamePos * 4                      (or keep game units; the projection is scale-invariant except near/far)
hHalf = fov16 * 2π/65536                     (e.g. 3200 → 0.30680 rad)
vFov  = 2*atan(tan(hHalf) * H/W)             (480/640 → 26.7° for 3200)
proj  = perspective(vFov, W/H, near=0.25 game (1 render), far=15000 game (60000 render)) ; Vulkan: flip y
view  = column-vector form: view = (Ry(yaw)·Rx(pitch))ᵀ · (p - eye)   (pitch/yaw as signed 16-bit → radians)
        world-space camera basis = columns of M = Ry·Rx (derived, consistent with the solver's angle defs):
        right   = ( cos y, 0, sin y )
        up      = ( sin y·sin p, cos p, -cos y·sin p )
        forward = ( -sin y·cos p, sin p, cos y·cos p )      // y=16384 → forward = -x ; pitch<0 → looking down
```

---

## 3. Replay camera, orbit cam and cut-scene camera (Q3)

- **Replay**: playback (`MatchLoop_stepTick` modes 1/2) runs the same camera modes on replay data.
  - `0x4c2e64`/`0x4c2e90` read the replay ball (`DAT_00632f4c/58 +0x2de..`, lerp by `DAT_0057f5e4`) and replay frame deltas (`0x544630`) when `DAT_0057f5d4 != 0`.
  - A replay jump (`DAT_0057f5e8 & 2`) forces `flags |= 0x400040`, a snap.
  - The replay screen (`0x42a1c0`, writes `DAT_0057d880`) selects CAM1..8 → modes 0..7, and any value > 7 → **mode 8**. Confirmed.
- **Mode 8 replay orbit cam** (`0x48d18c`, strong):
  - Parameters: yaw = cam+0x6c (default 0), dist = cam+0x70 (0x460 = 1120), elevation = cam+0x74 (0x500 = 7.03°), FOV = cam+0x78 (0xe28).
  - The target is the raw ball, clamped to |x| <= halfW-128, |z| <= halfL-128.
  ```
  off = (dist*sin(yaw), 0, -dist*cos(yaw));  eyeY = ball.y + dist*sin(elev)
  if |ball.x+off.x| > halfW+320 or |ball.z+off.z| > halfL+320: scale off (and eyeY proportionally) to fit
  eye = ball + off, eyeY >= 160 ; yaw_cam = yaw ; pitch = atan2_16(ball.y - eyeY, hdist(off))
  ```
  No writer of cam+0x6c..0x78 was found besides `0x45a128` (defaults). How the user rotates or zooms it is **unresolved**. Searches for `+0x6c/+0x70/+0x74/+0x78` stores on the camera pointer in 0x401000..0x4d0000 came up empty. Provisional: the defaults are fixed.
- **Cut-scene camera** (mode 25 update `0x4e821c`, script events `Script_execCameraEvent 0x46312c`). Confirmed.
  - Event layout: `{i16 x, i16 y, i16 z, i16 ?, i16 glide, u16 op}`. Positions are relative to the script origin `0x6633cc/d0/d4`, with x mirrored by `i16 0x6633c2` and z by `0x6633c4` (±1).
  - Glide duration = `glide*65536/15` camera-seconds, i.e. glide counts frames at 15 fps.
  - Op 9/10 eye: glide=0 cuts (`0x66330c`); otherwise linear lerp from the current eye to the new one: `eye = start + (end-start)*clamp((now-t0)/dur, 0, 1)` (`0x4e8018`, `0x4e835c`).
  - Op 0xb/0xc target `0x6632ec` (+offset op 0x1e `0x6632f8`): glide=0 cuts; otherwise the look direction (yaw/pitch) is interpolated (`0x4e7eac`).
  - Op 0x19/0x1b track the player (shirt slot) at `+0xd4`, 0x1a clears it, 0x1c sets a fixed target.
  - Op 0xd FOV: lerp over the glide.
  - Each frame: yaw/pitch = `angles(eye, target)` (`0x4c2f04`), with no clamps or smoothing.
  - Init `0x4e7e94` saves the gameplay FOV into `0x679478`. `0x4e8860` restores it.
  - When the cut-scene ends, the match sequence returns to the user mode. The `MatchSeq_*` handlers call `Motion_warpTo(camera…)` and set the reset flags, so the gameplay camera snaps rather than blends (strong).

## 3b. Camera director and automatic modes 12..25 (confirmed, ported in `presentation/src/camera_director.cpp`)

Presentation triggers (SeqTrigger_fire 0x474D40, called through `[0x581BB0]`) run the director handler
`0x467268` immediately (registered by `0x467128` for ids 0, 0x14..0x20, 0x25, 0x26, 0x2D, 0x2E). The port
gets them through the simulation hook `World::triggerHook` (end of SeqTrigger_fire) and calls
`MatchCamera::onTrigger(id, DirectorView)`. The handler first refreshes the snapshot `0x467A44`
(`0x666E24..0x666F48`; possessor/partner/taker fields only while the pointer is set, the taker's side
`0x666F14` only when he is in slot 0), then queues a mode with `Cam_queueMode 0x45A4C4` (one slot:
count = 1, mode, glide, delay).

Director globals: `0x580DE8` return glide (init 1), `0x580DEC` return delay (0), `0x580DF0` return
pending (1), `0x580DF4` remembered phase, `0x580DF8` ring reset (0).

| id | effect |
| --- | --- |
| 0 | back to the user camera: mode < 0x14 (except mode 16 with restart type 6 or game mode 1) and 0x580DF0 → queue user mode with glide 0x580DE8 and delay 0x580DEC; mode 0x14/0x16 → clear cam flag 0x10, queue user mode; then DF0 = DE8 = 1, DEC = 0 |
| 0x14 | clear cam flag 4; by restart type: 0 → 19 (glide 1, if not already 19), 1 → 15, 2 → 14 (DE8 = 0), 3 → 12 (DE8 = user == 6, DEC = 0x13333), 4 → 16 (DEC = 0x10000; game mode 1: DF0 = 0), 5 → 21 (glide 1, DEC = 0x3333), 6 → 16 (DF0 = 0) |
| 0x15, 0x1D | → 16 |
| 0x16 | clear flags 0x30; phase 3 → 13 (DF4 = 3); phase 9 nothing; humans on the phase team or phase 2/5 → 13 (glide unless current is 0x14, DF4 = phase); else DF0 = 0, user mode (glide unless user == 6) |
| 0x17 | phase != 9: DF4 = phase, flag 0x20 → 20 |
| 0x18 | phase != 9: DF4 = phase, flag 0x10; throw-in with humans: DE8 = DEC = 0; phase != 1 → 20, phase 1 → 24 (glide when current is 15) |
| 0x19 | clear flag 0x40; in mode 20 set byte1 flag 4 (`0x48CDE8`: aim at the restart spot) |
| 0x1F | focus ring step `0x467E5C` (focus `*0x65F2B4` → 20-entry ring `0x666D2C`, average `0x666E80`) |
| 0x20 | ring reset next tick; clear the hold flag (byte1 bit 2) on every camera; phase 5 → 13 |
| 0x25 | in mode 25 with restart type 0 → 19 (glide 1), else re-queue the pending/current mode (`0x45A50C`) |
| 0x26 | → 23 (glide 1, DE8 = DEC = 0) |
| 0x2D | ring cleared to 0 (`0x4679A0`), focus = 0, → 25 |
| 0x2E | `0x4E8860` restores the FOV saved by the cut-scene init; reset flags 0x400000 |

`Cam_tickAll 0x45A64C` (dt = frames · 0x10000 / 60): snapshot, ring reset, `Cam_applyPendingMode 0x45A578`
(delay −= dt; on a mode change: ring refill with the focus, cam+0x14 = glide, reset flags 0x400002;
then the init table `0x57FB20`), then the update table `0x57FB88` unless cam flag 4.
A user camera key queues with glide 0 (`0x40A2EC`), so the user mode init `0x45A52C` snaps the FOV;
it glides (1.5 s Hermite) only when the director queues with glide.

| mode | init / update | shot |
| --- | --- | --- |
| 12 goal kick, 14 corner, 15 throw-in, 21 free kick | `0x48C068` / `0x48C0B4` | held (byte1 bit 2) until trigger 0x20; then 960 units from the focus at yaw `u16 0x58338C[variant]` (variant cycles 2,3,4 = 0x2000/0x4000/0x5FF7), pitch 0xF000, FOV 0x7B8, height dist·tan + 0x30; goal kick (phase 3): yaw 0x244C/0x5BAB by restart z |
| 13 human set piece | `0x48C49C` / `0x48C62C` | shot tables `0x583438..0x583598` by DF4 and ball quadrant; throw-in orbit with yaw clamps, corner/goal-kick/free-kick keyframe shots; free-kick record rewritten at runtime (`0x48C58F`) |
| 16 penalty / shoot-out | `0x48C290` / `0x48C2D0` | keyframe shot `0x5833B0`/`0x5833DC` around the penalty spot, 2.5 s glide (cut when not started) |
| 19 kick-off | `0x48C334` / user update | FOV starts 0x5DC wider and glides 2.5 s; possession-lead gate frame + 60 |
| 20 aim | `0x48CDF0` / `0x48CE70` | 0x480 behind the aim point (partner / aim marker / restart spot), pitch 0xEB58 |
| 23 stadium pan | `0x4E7DA8` / `0x4E7E3C` | 10 s glide to the centre spot (eye height 0xA0, pitch 0x4AA, FOV 0x120C), then yaw += 300·dt |
| 24 throw-in partner | `0x48C8E8` / `0x48CA18` | 2 s glide, then averaged partner/restart framing (the angle average `0x4E7D60` result is discarded by the exe) |
| 25 cut-scene | `0x4E7E94` / `0x4E821C` | app ScriptCam |
| 17, 18, 22 | `0x48D18C`, `0x48D3B0`, `0x48CF90` | never queued by any caller of `0x45A4C4`/`0x45A4E8`; not ported |

Keyframe shot engine `0x45A734` (flags 0x800 start, 0x1000 run, 0x2000 stop), records of 0x2C bytes:
`+0 wait, +4 duration (0 = cut), +9 flags (2 hold until 0x20, 4 track the target, 0x40 explicit angles,
0x80 last), +0xA eye xyz, +0x10 position tangents, +0x16 target xyz, +0x1C yaw, +0x1E yaw tangent,
+0x20 pitch (dword), +0x24 pitch tangent, +0x26 FOV, +0x28 FOV tangent`. Eye and target x/z are relative
to the origins passed in. Glides use `Hermite_coeffs 0x4E9974` / `Hermite_eval16 0x4E99BC`; angle glides
wrap the target to within half a turn (`0x4E9B88`). Leftover time after a record ends runs the next
record in the same tick. Data baked from `0x58338C..0x5835C4` into `exe_tables.inc` (`kCamShotData`).

Triggers 0xC..0xF are not camera modes: 0xC (with 0x21/0x24/0x30) runs the immediate fade-cut handler
`0x41BC50` (see `docs/REPLAY_CUTSCENES.md`), 0xF resets the recorder, 0xD/0xE have no handler.

---

## 4. Port recipe (Q4)

Run once per **30-Hz sim step** with `n = framesThisStep` (= 2). Integer arithmetic reproduces the original exactly. Floats at 60 Hz with n=1 give a different trajectory, so keep the 30-Hz tick to stay faithful. Interpolating eye/yaw/pitch between ticks for display is an optional enhancement; the original does not interpolate.

```c++
struct ModeParams {           // tables §1.3/§1.4 (generate from the exe once; see appendix)
  uint32 flags;              // 0x589c50 bits
  int yawA,yawB,pitchA,pitchB,yawDiv,pitchDiv;
  Zones yawZ, pitchZ; Box yawBox, pitchBox;
  int hiY,hiTrig,hiPB,hiPA,hiDiv; Vec3 hiOff; int lyOn,lyOff,lyB,lyA,lyDiv;
  LeadTable lead;
  int offX,height,offZ,div,hdiv; Box2 eyeBox; HeightTable* tab[2]; uint posFlags;
  int fovHalf16;             // 0x57fad8
};
struct CamState { Vec3i eye, smBall; int yaw,pitch,vYaw,vPitch,vx,vz,side; bool reset; int fov, fovFrom, fovTo; float fovT; };

void camTick(CamState& c, const ModeParams& m, const World& w, int n /*frames*/, int dtSec16) {
  // mode change: c.reset=true; FOV snaps, or glides 1.5 s (Hermite) when the director queued with glide
  if (mode == BALL) return ballCam(c, w, n, dtSec16);
  // 1. smoothed ball
  c.smBall = c.reset ? w.ball : (c.smBall + w.ball) / 2;          // per component, trunc toward 0
  // 2. eye (§1.4)
  positionSolve(c, m, w, n);
  // 3. look-at (§1.5) ; 4. S = angles(eye, lookat) ; 5. clamps by ball position ; 6. loose-ball overrides
  // 7. if (c.reset) {c.yaw=S.yaw; c.pitch=S.pitch; c.vYaw=c.vPitch=0;}
  //    else {c.pitch=follow(c.pitch,S.pitch,pitchDiv',c.vPitch,n); c.yaw=follow(c.yaw,S.yaw,yawDiv',c.vYaw,n);}
  c.reset = false;
}
Output camera(...) -> { eye = c.eye (game units), yaw16=c.yaw, pitch16=c.pitch,
                        target = eye + forward(yaw,pitch),            // forward = (-sin y·cos p, sin p, cos y·cos p)
                        verticalFov = 2*atan(tan(fov16*2π/65536) * H/W) }
```
`forward` in world space is the third column of M = Ry·Rx (row-vector rule; f·M = (0,0,1)): `(-sin(yaw)·cos(pitch), sin(pitch), cos(yaw)·cos(pitch))`.
- Same thing in solver terms: heading(forward) = atan2(f.x, f.z) = -yaw, and elevation = pitch (signed 16-bit, negative = down).
- This is NOT the same as normalize(lookat - eye): the angles are clamped by zone and smoothed by velocity, so always rebuild forward from c.yaw/c.pitch.

Initial state at kickoff or after a cut-scene: `reset=true`. That snaps the eye to ball+offset (clamped), the angles to the look-at, and the smoothed ball to the ball.

---

## 5. Function list

```csv
address,name,confidence,description
0x00403c94,MatchCam_applyView,confirmed,per render frame: read camera (0x45a400) -> FOV refresh (0x41a830) -> eye<<2 -> view rotation 0x40aca4 + translation 0x40b39c/0x417f5c
0x0045a400,Cam_getView,confirmed,copies cam+0x9c..a4 eye, +0x94 yaw, +0x98 pitch, +0xa8 fov to caller regs
0x0040aca4,View_buildRotation,confirmed,M = Ry(EBX yaw)*Rx(EDX pitch) [*Rz(ECX)] 16.16 -> float 3x3
0x0046de60,Mat_rotX16,confirmed,[1 0 0;0 c s;0 -s c] angle EDX (65536/turn)
0x0046dec0,Mat_rotY16,confirmed,[c 0 -s;0 1 0;s 0 c]
0x0046df20,Mat_rotZ16,confirmed,[c s 0;-s c 0;0 0 1]
0x0046df80,Mat_mul3x3_16,confirmed,out=A*B 16.16
0x0040b39c,Vec_transformAffine,confirmed,v*M+T for count vectors (row-vector)
0x00417f5c,Mat_setTranslation,confirmed,M[9..11]=vec or 0
0x0040affc,Proj_transformProject,confirmed,v*M+T then sx=cx+fx*x/z sy=cy+fy*y/z z<=0 rejected
0x0040b270,Proj_projectPoints,confirmed,float projection of view-space points
0x00408f9c,Proj_projectPointInt,confirmed,integer projection + 16.16 screen
0x0041a7a0,Render_setPerspective,confirmed,fov (0=0xc80) -> 0x47f6a0/0x47f8b0 focal + THRASH 0x47fba0(1.0,60000,fov/65536)
0x0041a830,Render_setFov,confirmed,wrapper passing current viewport to 0x41a7a0
0x0041a854,Render_centerViewport,confirmed,viewport w,h centred in screen 0x5b36e0/e4
0x0047f8b0,Proj_setFocal,confirmed,cx=w/2 cy=h/2 fx=(w/2)cos/sin(fovHalf) fy=-fx*aspect(0x57f45c=1.0)
0x0047f980,Thrash_setPerspective,strong,clamps fov, stores tan/near/far/1/near/1/far/1/(f-n)/scales at 0x590918..
0x0044f300,Sin16,confirmed,sin angle 65536/turn (table 0x582eb4, 1.16)
0x0044f370,Cos16,confirmed,cos angle 65536/turn
0x00460bd0,SinCos16,confirmed,EDX*=sin EBX*=cos
0x00461a10,Atan2_16,confirmed,atan2(EAX=y,EDX=x) signed 65536/turn
0x00479570,Vec_hdist,confirmed,horizontal length of (dx,dz)
0x0045a128,Cam_init,confirmed,camera object defaults (orbit 0x6c..0x78, fov) + pitch dims + reset
0x0045a21c,Cam_create,confirmed,allocates camera object and registers in 0x65f954
0x0045a0a8,Cam_modeFov,confirmed,per-mode FOV from i16 table 0x57fad8 (+special -1/-4/-5)
0x0045a4c4,Cam_queueMode,confirmed,queue mode EAX with delay EBX (mode 0xb sticky)
0x0045a4e8,Cam_requestMode,strong,mode<0xc gated by 0x467960 then queue
0x0045a578,Cam_applyPendingMode,confirmed,after delay: set mode, reset flags 0x400002, call init 0x57fb20[mode]
0x0045a64c,Cam_tickAll,confirmed,per game tick: dt(seconds 16.16) -> every camera: pending mode + update 0x57fb88[mode]
0x0045a52c,Cam_modeInitFov,confirmed,set mode FOV: snap, or 1.5 s Hermite glide when queued with glide
0x0040a2ec,Cam_setUserMode,confirmed,set user camera 0..7 (stores DAT_0057b8e8)
0x0040a414,Match_setupPeriodCamera,strong,FE camera option 0x633018 -> mode, reset camera
0x004e9e8c,Cam_fovGlideStep,confirmed,advance FOV Hermite glide
0x004e9974,Hermite_coeffs,confirmed,a=2p0-2p1+m0+m1 b=-3p0+3p1-2m0-m1 c=m0 d=p0
0x004e99bc,Hermite_eval16,confirmed,((a s+b)s+c)s+d 16.16
0x004e9cec,Cam_startFovGlide,confirmed,FOV glide setup duration EBX
0x004e9a98,Cam_startPosGlide,strong,eye/aux Hermite glide setup
0x004e9b88,Cam_startAngleGlide,strong,yaw/pitch glide setup with wrap fix
0x004c37a0,FollowCam_update,confirmed,common solver modes 0-5,7: position + lookat + clamps + smoothing
0x004c2f04,Cam_anglesTo,confirmed,yaw=(0x8000-atan2(dx,dz)) pitch=(0x10000-atan2(dy,hd)) d=eye-target
0x004c2ea8,Cam_anglesToRaw,confirmed,same without negation (used by high-ball test)
0x004c2f80,Angle16_absDiff,confirmed,shortest absolute wrapped difference
0x004c2fc4,Angle16_follow,confirmed,vel=(diff/div+vel)/2 ; a+=vel*frames no overshoot
0x004c3548,Angle16_clampYaw,confirmed,wrap-aware window clamp
0x004c351c,Angle16_clampPitch,confirmed,window clamp; a<0x8000 -> A when A>=B
0x004c344c,FollowCam_selectTargetType,confirmed,1 loose ball 2 possessed; flag 0x1000 for team special player
0x004c30d8,FollowCam_computeLookat,confirmed,ball / player position + facing lead table
0x004c356c,FollowCam_gridClamp,strong,flag 0x800 per-cell yaw/pitch windows table 0x673778
0x004c3634,FollowCam_looseBallOverride,confirmed,high-ball pitch override and wide-yaw catch-up
0x004c2e64,Cam_getBallPos,confirmed,ball 0x669148 or interpolated replay ball
0x004c2e90,Cam_getFrames16,confirmed,DAT_0065f1e0<<16 or replay-derived
0x004c2e50,Cam_getPossessor,confirmed,DAT_00669254 (0 in replay)
0x004c3bac,CamRot_initTele,confirmed,mode 0 rotation params
0x004c413c,CamRot_initSideline,confirmed,mode 1 rotation params
0x004c43bc,CamRot_initAction,confirmed,mode 2 rotation params
0x004c4598,CamRot_initGoal,confirmed,mode 3 rotation params
0x004c4778,CamRot_initStadium,confirmed,mode 4 rotation params
0x004c4a68,CamRot_initShoulder,confirmed,mode 5 rotation params
0x004c3ee0,CamRot_initTower,confirmed,mode 7 rotation params
0x00544fac,CamPos_initTele,confirmed,mode 0 position params
0x005450d0,CamPos_initSideline,confirmed,mode 1 position params
0x0054517c,CamPos_initAction,confirmed,mode 2 position params
0x00545214,CamPos_initGoal,confirmed,mode 3 position params
0x005452b8,CamPos_initStadium,confirmed,mode 4 position params
0x00545338,CamPos_initShoulder,confirmed,mode 5 position params
0x00545058,CamPos_initTower,confirmed,mode 7 position params
0x00544858,CamPos_update,confirmed,position mode dispatch (static/follow/capture)
0x005448b8,CamPos_follow,confirmed,eye follow: offset, box clamp, height table, half-average velocity
0x00544574,CamPos_smoothBall,confirmed,ball half-average (snap on flag 0x400000)
0x00544610,CamPos_getSmoothBall,confirmed,returns smoothed ball
0x005446d0,CamPos_possessionLead,strong,optional lead offset (f614&8)
0x004e90b4,BallCam_update,confirmed,mode 6
0x004e8984,Cam_clampToPitch,confirmed,clamp xz to pitch half dims
0x004e9fcc,Cam_startOrbit,strong,orbit swing setup (rate=angle/duration)
0x004ea0b4,Cam_orbitStep,strong,orbit progress
0x0048d18c,OrbitCam_update,strong,mode 8 replay orbit camera
0x0048c028,Polar16,confirmed,dist*sin / dist*cos
0x004e89e8,TableCam_update,strong,modes 9/10 bilinear 5x9 grid
0x004e88e8,TableCam_initPitchScale,strong,grid cell sizes from pitch half dims
0x004e8fb0,TableCam_yawToBall,strong,limit yaw deviation from ball direction
0x004e821c,ScriptCam_update,confirmed,mode 25 cut-scene eye/target/fov lerp + look-at
0x004e7e94,ScriptCam_init,confirmed,save gameplay FOV (0x679478)
0x004e8018,ScriptCam_startEyeGlide,confirmed,eye glide start/delta
0x004e7eac,ScriptCam_startTargetGlide,strong,target-direction glide via angles
0x004e8880,Cam_publishWork,confirmed,copy cam+0xf4 block to cam+0x94..
0x0041af54,Match_handleKeys,strong,F-keys -> camera modes 0..7 (+ software detail toggles)
0x0042a1c0,Replay_setCamera,strong,replay camera selection: 0..7 or 8 (orbit)
0x00467128,CamDirector_registerEvents,strong,registers event handlers 0x467268/0x4678dc for automatic cameras
```

## Appendix: raw init writes (symbolic execution of each init body)
Values written by the rotation inits (0 = Tele, 1 = Sideline, 2 = Action, 3 = Goal, 4 = Stadium, 5 = Shoulder, 7 = Tower). `-` = not written.
```
addr      M0     M1     M2     M3     M4     M5     M7
589c84  62500  63000  62000  63000  62000  63000  57500
589c88  61900  58000  60000  58000  59500  62000  56500
589c8c  24576  19200   1000   1500  13500  10500  17600
589c90   8192  14000  64500  64000   6000   3000  15000
589c94     50     40     50     50     50     50     65
589c98     48     30     50     50     40     50     50
589ca4      6      6      6      6      6      -      4
589ca8.. x/z table (stride 12; x at +0, z at +8):
 M0/M1/M4 x: -1500/-2000,-1000,-500,500,1000,1500   M2 z: -3000,-1000,-500,500,1000,3000  M3 z: -3000,-1500,-500,500,1000,3000
 M7 x: -1500,-500,1300,1500
589d20..30 pitch min  M0 60500,60700,60900,61100,61300  M1 61400×5  M2 60000×5  M3 59700×5  M4 59000,59400,59800,61000,61000  M7 56000,56000,56800
589d44..54 pitch max  M0 60900,61050,61200,61350,61500  M1 61750×5  M2 61500×5  M3 63000,63000,63000,62000,62000  M4 61500×5  M7 57500,57500,57000
589d68 (yaw table count) M0 4 (z -3250,-2000,2000,3250)  M4 6 (z -3000,-2000,-750,750,2000,3000)
589de4.. yaw min M0 8192,14000,15500  M4 7000×5 ; 589e08.. yaw max M0 16768,18768,24576  M4 12250,12000,11750,11500,11250
589e2c,e34,e38,e40 (M4) -2000,-3250,1600,3500 ; 589e44,e4c,e50,e58: M0 -2000,3000,2000,3500  M4 -2000,-4000,1000,4000
589e60..e90 see §1.3 table ; 6737fc/673800../673818../673840.. see §1.3
```
Position inits: see §1.4. Extraction method: walk each init function's straight-line `mov reg,imm / mov [abs],reg|imm / xor / or` sequence. The throwaway script for this was /tmp/camre/emu.py. If a committed generator is needed, re-implement the same walk over the init ranges listed in §5. Per the project rule, it must not read the EXE at runtime.
