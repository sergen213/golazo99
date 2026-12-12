# Kits.md — player textures, kits, skin, LOD, shadows, referee (FIFA99.EXE v1.1)

Investigator: MatchRender.ReKits. All addresses are VAs in `rip/FIFA_99/FIFA99.EXE` (base 0x400000).
Confidence: **confirmed** (read in disassembly + checked against data), **strong**, **hypothesis**.
"Render units" = the float space the exe draws in: every sim int position is `<< 2` before use
(e.g. 0x411fe0: `float(DAT_005b27e8 << 2)`), i.e. 1 render unit = 1/64 ft = game unit / 4.

---------------------------------------------------------------------------------------------------
## 0. TL;DR for the integrator

* Every player texture is **8-bit indexed** and every player has **one 256-entry palette (CLUT)**.
  Palette rows 0..14 (16 entries each) are 15 colour ramps copied from `COMMON.BIG:paljer.fsh`;
  row 15 stays the FSH's own grey ramp. Texture pixels address rows by meaning (row 0 face skin,
  row 1 hair, rows 2–4 jersey colours, 5–6 shorts, 7–8 socks, 9 body skin, 10 crest colours,
  11 shirt number, 15 neutral greys). So "composition" = (a) picking/aliasing the right source
  shapes, (b) two index-space composites (face, jersey back + number), (c) palette substitution.
* `hjbx/mjbx/ljer` = kit back + shirt number (mirrored for h/m). `hifa/mdfa` = face + hair +
  facial hair composite. `hulg/mulg/lulg` = shorts pattern from `shorts.fsh`, `hllg/mllg/lllg` = socks
  from `socks.fsh`, `hclt/mclt` = `cleat.fsh`. SKIN.FSH bluish palette is irrelevant (row 9 is
  replaced by the skin ramp).
* 4 skin tones (FCDB player w1 bits 16–17), 4 hair colours (w1 18–19), 14 hair styles (w1 20–23),
  9 faces (w1 27–30), 6 facial-hair overlays + "none"=6 (w1 24–26).
* Model LOD = 4 levels by **projected screen height** of a 448-render-unit object with hysteresis and
  per-level budgets (≤4 players at level 3 = `shi.xxx`). Level 0 slo, 1 low, 2 med, 3 hig/shi.
* `.lm` CMAP is **corner-major** (4 RGBA per corner = 4 light directions), not set-major as
  `docs/formats/CMAP.md` claims; the exe blends 2 of the 4 by the player's heading vs the light and
  writes the result as the D3DTLVERTEX diffuse; texture blend is D3D default MODULATE (1×).
* Shadows: per light (day 1 sun, night 4 floodlights) planar projection onto y=0, 5 levels:
  textured quad, foot triangles, `shmed.xxx`, `shhig.xxx` body, `shhig.xxx` body+arms.
* Player model scale factor = **1.0** in render units (model unit = 1/64 ft); head node ×1.03.

---------------------------------------------------------------------------------------------------
## 1. Runtime player textures

### 1.1 Asset entries (table 0x57B3E8, 20-byte {name[16], archiveSlot}) — confirmed

| entry | name | archive | used for |
|---|---|---|---|
| 0x11/0x12/0x13 | hjnum/mjnum/ljnum.fsh | COMMON.BIG | shirt-number digits (shapes `0000`..`0009` = digit 0..9) |
| 0x14 | skins.fsh | COMMON.BIG | 144×54 swatch (front end, not match) |
| 0x25 | shorts.fsh | COMMON.BIG | `hsh0..4` 128×64, `msh0..4` 64×32, `lsh0..4` 16×24 |
| 0x26 | socks.fsh | COMMON.BIG | `hsk0..3` 32×40, `msk0..3` 32×24, `lsk0..3` 16×24 |
| 0x27 | cleat.fsh | COMMON.BIG | `hclt` 64×52, `mclt` 48×28, `lclt` 2×2 |
| 0x28/0x29/0x2a | hfaces/mfaces/lfaces.fsh | COMMON.BIG | `fa00..08`, `hr00..12`, `fh00..05` (64×64 / 32×32), lfaces `hair` 16×24 |
| 0x2b | paljer.fsh | COMMON.BIG | colour ramps (6 shapes `0800 0801 0802 1600 1601 1602`, only their palettes matter) |
| 0x2c | slot 0xF | `skin.fsh` (3D card) / `skinsw.fsh` (software) chosen in 0x416184 | arms/legs/hands/gloves |
| 0x2d/0x2e | slot 0x10/0x11 | `pk%.3d.fsh` = team-0 / team-1 outfield kit (`FUN_00413544`, index+1) |
| 0x2f/0x30 | slot 0x12/0x13 | `gk%.2d.fsh` = team-0 / team-1 goalkeeper kit |
| 0x31 | slot 0x14 | `rk%.2d.fsh` = referee kit |

Loose `PLAYER/TEXTURES/PALJER.FSH`, `HJNUM.FFN`, `MJNUM.FFN` are not referenced (the exe uses the
COMMON.BIG copies; loose PALJER lacks `0802`). `SKIN.SHD` is not loaded, but its 28 ints are
**identical** to the exe table 0x57C150 (lm skin-tone curves, §2.3) — it is the source of that table.

### 1.2 The palette (CLUT) — confirmed

`Kit_buildColourRamp` 0x413724 (EAX=colour index c, EDX=dest format, EBX=8|16): shape =
`paljer[c / 16]` (`08xx` for the software renderer, `16xx` for the 3D-card path — 0x413c7e sets 16
when DAT_005a30a8≠0), row = `c % 16`; returns the 16 palette entries `[row*16 .. row*16+15]` of that
shape's 256-colour palette (palette type 0x2A = 32-bit B,G,R,A; 6-bit 0x22 palettes are shifted ×4).
So **there are 48 colour ramps** (16 per shape), each dark→light. Port: use the `16xx` shapes.

Index map (ramps observed in `1600..1602`):
* 0–15: kit colours (reds/pinks, oranges, yellows/golds, greens, blues, navy …); 16–22: purples,
  grey-blue, white `0x13`(19, near-white), greys, near-black `0x16`(22);
* 23–26 = 0x17+skin: face skin tones 0..3; 27–30 = 0x1B+haircol: hair colours 0..3 (0 blond,
  1 brown, 2 red, 3 black — Beckham 0, Owen 1, Desailly 3);
* 32–35 = 0x20+skin (= skin+9 rows): body skin ramps; 36 (0x24): fixed 16-colour crest palette;
  37 (0x25): black→white; 38 (0x26): white→black; 31 (0x1F): grey ramp.

`Kit_applyPlayerPalette` 0x413A9C(shape EAX, slot EDX 0..21|0x16 ref, EBX skinOverride, ECX
hairOverride): picks the colour array `col[15]` (= kit struct +4, §1.6) and writes, for r = 0..14,
`shapePalette[r*16 .. r*16+15] = ramp(col[r])`, after forcing:

```
col[0]  = 0x17 + player.skin            (player render struct +0x08)   ; EBX>=0 overrides
col[1]  = 0x1B + player.hairColour      (+0x0C)                         ; ECX>=0 overrides
if player.hairStyle in {12,13}: col[1] = col[0]        (+0x10; bald → hair ramp = skin ramp)
col[9]  = col[0] + 9                    (body skin, PALJER 32..35)
col[10] = 0x24                          (crest colours)
col[11] = (col[13] == 0x16) ? 0x25 : 0x26   (number ramp: white digit on black outline when the
                                             jersey colour's contrast colour is black, else inverted)
```
Row 15 (entries 240..255) is **not** written: it keeps the shape's own palette (grey ramp
`000000,101010,…,f7f7f7`, alpha FF in every kit/skin FSH).

`Kit_buildPlayerClut` 0x413D30: per player, takes shape 0 of that player's kit FSH (pk/gk/rk),
applies 0x413A9C and copies the 256 entries into the player's CLUT `0x5AC434 + slot*0x478`
(allocated by `Kit_allocPlayerCluts` 0x413628, "PCLUT", 0x400 bytes/player on 3D). All of the
player's textures are drawn with that CLUT. (Software path converts via 0x40CEB0 instead.)
It also sets the colour of untextured (type-0) model materials to **0xFF202020** (e.g. shi `Z4`).

Palette-row usage measured on the CD textures (confirms the map):

| texture | rows used |
|---|---|
| PK hrsv/hslv/hjbk/mjbk/ljer…, GK, RK | 2,3,4 (+9 skin on RK `llar`, +15 on `lgar/lclt`) |
| PK/GK hjfr, mjfr | 2,3,4 + 10,11 (crest) |
| SKIN/SKINSW arms, legs, hands | 9 ; gloves `hgv*`/`mgv*` 15 |
| shorts `hsh*` | 5,6 ; socks `hsk*` 7,8 (+11) ; cleats 2,5,7,15 |
| faces `fa*` | 0 (+15) ; hair `hr*` 0,1,15 ; lfaces `hair` 0,1 |
| numbers `?jnum` | 11 (+ index 0xFF = transparent key) |

Index **0xFF is the transparent key** for every composite blit (`Shape_blitTransparent` 0x4618A0
zeroes LUT entry 0xFF for 8-bit sources). Final textures have no transparency.

### 1.3 Kit page aliases (`Kit_buildKitPages` 0x415BDC) — confirmed

For each of 5 kits (jump table 0x415BC8: PKIT0 team0 outfield/asset 0x2d, PKIT1 team1/0x2e,
GKIT0 0x2f, GKIT1 0x30, REFKIT 0x31) the kit FSH shapes are added to the page as-is
(`hrsv hslv hjfr hjbk mjbk mjfr mslv mrsv ljer lgar luga luar llar lclt`), the skin FSH shapes too,
and three aliases are registered with `TexPage_addShape` 0x41EC98:

| model tag | source | index used |
|---|---|---|
| `hllg` / `mllg` / `lllg` | socks.fsh `hsk<n>` / `msk<n>` / `lsk<n>` | n = kit +0x4C (sock pattern 0..3) |
| `hulg` / `mulg` / `lulg` | shorts.fsh `hsh<n>` / `msh<n>` / `lsh<n>` | n = kit +0x48 (shorts pattern 0..4) |
| `hclt` / `mclt` / `lclt` | cleat.fsh same names (`"Xclt"`, X = h/m/l) | – |

(The FSH `pos` fields are the shapes' places in a virtual atlas of 128×128 tiles; the port can
ignore them and treat each shape as its own texture — the model UVs are 0..1 per shape.)

### 1.4 Face `hifa` (64×64) / `mdfa` (32×32) — confirmed

`Face_composite` 0x413F0C(dest, lod 0=h/1=m, ECX hairStyle, EBX face, stack facialHair);
`Face_loadPart` 0x413E98 = `sprintf("%s%.2d")`, look up in hfaces/mfaces, RefPack-unpack:
```
dst = blank 8-bit WxH (64x64 or 32x32)
blitT(dst, "fa%02d"(face), 0,0)                      // all blits at (0,0), key 0xFF
if hairStyle != 13:  blitT(dst, "hr%02d"(hairStyle))
if facialHair != 6:  blitT(dst, "fh%02d"(facialHair))
if hairStyle == 0 || hairStyle == 11: blitT(dst, "hr%02d"(hairStyle))   // again, over the beard
```
Slow LOD uses `lfaces.fsh:hair` (16×24) unchanged for material `hair`. Recomposed whenever the
player id in a slot changes (`Face_updateMatchFaces` 0x4143EC; dest shapes 0x57BCE0[(team*11+i)*3+lod]).

### 1.5 Jersey back `hjbx` (64×64), `mjbx` (32×32), `ljer` (44×28) — confirmed

`R3DJBACK_updateJerseyBacksAI` 0x407C50 (string 0x56C3D8), per LOD l = 0 (`ljer`, font ljnum),
1 (`mjbx`, mjnum, source `mjbk`), 2 (`hjbx`, hjnum, source `hjbk`); per player of both teams
(referee has no number; it uses its kit's `ljer/mjbk/hjbk` directly):
```
src = (player is GK ? GK kit : outfield kit).{ljer|mjbk|hjbk}
apply 0x413A9C(src, slot)                              // palette only
dst = copy(src)            (scaled blit 0x461220 if sizes differ; they never do)
n = shirt number (render struct +0x04, FCDB w4 bits 4..9); if n >= 100: error, n = 99
W = dst.width; if l == 0: W = W/2          // ljer: number centred in the LEFT half (x<22)
y = glyph('0').posY (FSH header ypos: hjnum 17, mjnum 7, ljnum 9); if 0: y = 4 << l
if n >= 10: a = glyph(n/10), b = glyph(n%10); x = (W - a.w - b.w) >> 1   (arith. shift)
            blitT(dst, a, x, y); blitT(dst, b, x + a.w, y)
else:       a = glyph(n); blitT(dst, a, (W - a.w) >> 1, y)
if l != 0: mirror dst horizontally (Shape_mirrorX 0x407F7C: row[x] = row[W-1-x])
```
Glyph sizes: hjnum 15–21×31, mjnum 7–10×17, ljnum 6–9×13 (digit shapes `0000`…`0009`). No number
on the front (`hjfr` is the kit front with crest rows 10/11).

### 1.6 Kit colours, home/away, goalkeeper, referee — confirmed unless noted

Kit struct (0x54 bytes; team-0 outfield 0x5ABED8, GK 0x5ABF2C, team-1 +0xC0 each, referee
0x5B2DA8): `+0` home(0)/away(1), `+4..+0x3C` = `col[0..14]` (palette rows 0..14), `+0x40` kit file
index (pk: template 0..49 → `pk%03d` = idx+1; gk: 0..9 → `gk%02d`; rk: 0..1 → `rk%02d`), `+0x44`
copy of template, `+0x48` shorts pattern, `+0x4C` sock pattern, `+0x50` flag.

FCDB team record → runtime team struct (`FUN_004abd90`, words w1..w6 of the 80-byte record):

| meaning | home | away |
|---|---|---|
| jersey template (pk index) | w1 bits 10–15 (+0x76) | w3 bits 10–15 (+0x80) |
| jersey colour 1 → row 2 | w1 0–4 (+0x77) | w3 0–4 (+0x81) |
| jersey colour 2 → row 3 | w1 5–9 (+0x78) | w3 5–9 (+0x82) |
| jersey colour 3 → row 4 | w1 16–20 (+0x79) | w3 16–20 (+0x83) |
| shorts colour 1 → row 5 | w1 21–25 (+0x7B) | w3 21–25 (+0x85) |
| shorts colour 2 → row 6 | w2 0–4 (+0x7C) | w4 0–4 (+0x86) |
| socks colour 1 → row 7 | w2 5–9 (+0x7E) | w4 5–9 (+0x88) |
| socks colour 2 → row 8 | w2 16–20 (+0x7F) | w4 16–20 (+0x89) |
| shorts pattern (0..4) | w6 0–2 (+0x7A) | w6 3–5 (+0x84) |
| sock pattern (0..3) | w2 30–31 (+0x7D) | w4 28–29 (+0x87) |

`Kit_fromTeam` 0x4742D4(team, K, away): `col[0..14] = jerseyCol1`, then rows 2..8 as above,
`col[12] = 0x1F`, `col[13],col[14] = contrast[jerseyCol1]` (table 0x581568, pairs (22,20)/(20,22)),
template/patterns stored; if `ncol[template] < 2` (table 0x581420, 50 entries of 2|3): row3=row2;
if `ncol < 3`: row4=row2. (Rows 9/10 are filled from template table 0x581668 but always
overwritten later.)

Home/away (`Kit_selectHomeAway` 0x4744B8, called from `Kit_selectMatchKits` 0x474944 via 0x410D08):
```
for c in 0..3:                       // (home,home) (home,away) (away,home) (away,away)
    if flag==0 && c==2: accept (team0 home, team1 away); break
    K0 = fromTeam(t0, c/2); K1 = fromTeam(t1, c%2)
    if clash(K0.c1,K1.c1): continue
    if cls[K0.tpl]==2 && clash(K0.c2,K1.c1): continue          // cls = table 0x581358 (1|2)
    if cls[K1.tpl]==2 && clash(K0.c1,K1.c2): continue
    if cls[K0.tpl]==2 && cls[K1.tpl]==2 && clash(K0.c2,K1.c2): continue
    accept; break
if none accepted: K1.jerseyCol1 = alt[K0.jerseyCol1]; K1.shortsCol1 = alt[K0.shortsCol1]
                  // alt = table 0x5814E8: [11,11,11,14,14,14,10,10,10,17,17,17,1,1,1,1,7,7,7,14,7,7,1]
special team ids (+0x32): (98,176) → t0 home/t1 away; (944,10) → t0 away/t1 home;
                          (518,998) either order → t0 home/t1 away + the alt[] recolour above
```
`clash(a,b)` (0x474230) = a==b or b in list[a] or a in list[b], lists at 0x581058 (6 ints, -1
terminated): 0:[1,5] 1:[0,2,5,4,22] 2:[1,5,22] 3:[4,7] 4:[3,5,7] 5:[4,0,1,2] 6:[7] 7:[6,8,3,4]
8:[7] 9:[10] 10:[9,11] 11:[10] 12:[13] 13:[12,14,15] 14:[13,15,18] 15:[13,14,22,18] 16:[17]
17:[16,17] 18:[17,15,22] 19:[20] 20:[19,21] 21:[20,22] 22:[15,18,21,2,1].
`flag` (EAX of 0x4744B8) comes from the caller's registers (not decoded; hypothesis: "team0 may
change kit").

Goalkeepers (`Kit_selectGoalkeepers` 0x474788): counter `g` (0x581054, starts 0, `(g+1)%5` whenever
the two team ids differ from the previous match); team0 GK file index 2g, team1 2g+1 (`gk%02d` =
idx+1, so GK01..GK10 in pairs). `Kit_setGoalkeeper` 0x474724: `col[0..14] = gkTable[idx]` (0x5818C0,
15 ints each: e.g. idx0 `[0,0,6,22,19,22,6,19,22,6,6,19,31,0,0]`, rows 2..4 =
(6,22,19),(22,1,19),(8,22,5),(15,22,19),(3,22,6),(18,22,13),(11,15,6),(1,22,19),(21,22,16),(22,10,15)),
rows 13/14 = contrast[row2], patterns 0. Then `Kit_selectAll` 0x410D08 copies the team's
**outfield shorts/socks** (rows 5..8 and patterns +0x48/+0x4C) into the GK kit.

Referee (`Kit_selectReferee` 0x474880): `r = rand()&1`, flipped (max 2 tries) while
`clash(refCol1, team kit col1)` for either team; file `rk%02d` = r+1; `col = refTable[r]` (0x581B18:
`[0,0,22,1,19,22,19,22,19,22,19,19,31,0,0]`, `[0,0,22,12,19,22,19,22,19,15,15,19,31,0,0]`); rows 5..8
forced 0x16 (black shorts/socks, 0x410D08); patterns 0. Skin/hair: the kit gets one of 4 random
pairs (0x581B90), but 0x413A9C overrides them with render slot 0x16, which copies skin, hair colour,
hair style and hair group from render slot `0x5B3468` = 0 if team-0 render flag (0x5A3328) ≠ 0 else
11 (0x4179F0/0x411214) — i.e. the referee looks like team 0's or team 1's first squad player
(hypothesis on intent; mechanism confirmed).

### 1.7 FCDB player appearance (`FUN_005202b0`, 20-byte record) — confirmed bit positions

| runtime +off | FCDB bits | meaning | values on CD |
|---|---|---|---|
| +0x0B | w1 16–17 | skin tone 0..3 (0 white … 3 black) | 3715/1379/319/328 |
| +0x0C | w1 18–19 | hair colour 0..3 | 565/2263/13/2900 |
| +0x0D | w1 20–23 | hair style 0..13 → hr00..hr12, 13 = none | – |
| +0x0E | w1 24–26 | facial hair 0..5 → fh00..fh05, 6 = none | 6 on 5415 players (Seaman 2) |
| +0x0F | w1 27–30 | face 0..8 → fa00..fa08 | – |
| +0x26 | w4 4–9 | shirt number | – |

Render struct per player (stride 0x478 at 0x5AC120, slot = team*11+i, 0x16 = referee):
+0 id, +4 number, +8 skin, +0xC hair colour, +0x10 hair style, +0x14 hair group
`= [3,0,2,0,0,1,0,2,0,2,0,3,0,0][style]` (0x4159D8; 0 shaved,1 long,2 hair,3 dread), +0x18/+0x1C open/closed
hand pair (1/0 outfield, 3/2 GK), +0x2C model LOD (short), +0x2E shadow level (short),
+0x304 animation flags, +0x308 smoothed heading (turns).

### 1.8 Port recipe — building the textures (RGBA)

```
ramp(c)     = paljer16xx[c/16].palette[(c%16)*16 .. +15]            (RGBA, A=255)
cluts:      for each player p (and ref):
    kitFsh  = p.isGK ? gk[team] : p.isRef ? rk : pk[team];   K = matching kit struct
    col     = K.col[0..14]; col[0]=0x17+p.skin; col[1]=0x1B+p.hairCol (bald 12/13 → col[0])
    col[9]=col[0]+9; col[10]=0x24; col[11] = col[13]==0x16 ? 0x25 : 0x26
    clut[0..239] = concat(ramp(col[r]) for r in 0..14); clut[240..255] = kitFsh.shape0.palette[240..255]
indexed sources per player:
    kit parts      = kitFsh shapes (hrsv hslv hjfr mjfr mslv mrsv luar llar lgar luga lclt)
    skin parts     = skin.fsh (harm hleg hhdc hhdo hgvc hgvo marm mleg mhdc mhdo mgvc mgvo lleg)
    hulg/mulg/lulg = shorts.fsh {h,m,l}sh<K.shortsPattern>;  hllg/mllg/lllg = socks.fsh {h,m,l}sk<K.sockPattern>
    hclt/mclt      = cleat.fsh
    hifa/mdfa      = face composite §1.4 ;  hair (slo) = lfaces.fsh:hair
    hjbx/mjbx/ljer = jersey-back composite §1.5
RGBA texel = clut[index]  (no alpha)
```
Cache per (kit, player) — skin/hair rows differ per player, kit rows per team.

---------------------------------------------------------------------------------------------------
## 2. CMAP `.lm` colours and how they reach the screen

### 2.1 Layout correction — confirmed
Data is **corner-major**: for corner c (file order nodes → polygons → corners) the 4 RGBA at
`20 + (c*4 + s)*4`, s = light direction 0..3. Evidence: `Model_attachCornerColourSet` 0x40DEFC
advances the buffer by `corners * sets * 4` per node and `Model_blendCornerColours` 0x40E0C8 strides
`sets*4` bytes per corner; geometrically, corners sharing a vertex differ by 0.5–3.2 (sum |ΔRGB|)
under corner-major vs 202–243 under set-major (random 235–256). `docs/formats/CMAP.md` must be fixed.

### 2.2 Which lm per LOD
Loaded in `Player_loadModels` 0x41621C for levels 0..3 = entries 0x24 slo.lm, 0x23 low.lm,
0x22 med.lm, 0x21 hig.lm→**shi.lm** (0x416184 renames 0x1B/0x21 to shi.xxx/shi.lm when 0x57C13C=1:
3D card whose driver type is not 1/2 — D3D(4), PowerVR(5), Voodoo(6/7)). `hig.lm` (mostly black)
belongs to hig.xxx, used only by software / driver types 1–2; don't apply it to shi.xxx.
Only when lighting is on (DAT_005A3DC4≠0; set 3 on the 3D path, 0 in software).

### 2.3 Skin-tone variants of the lm (load time) — confirmed (curve exponent order strong)
For k = 0..3 (skin tone) the 4×N colours are converted to a separate buffer (k=0 in place):
```
rec = table 0x57C150[k] (= SKIN.SHD): {hueShift, vGamma, vLo, vHi, sGamma, sLo, sHi}
  k0 {10,465,80,260,175,-105,210}  k1 {16,275,-25,265,225,-25,285}
  k2 {17,370,30,205,255,75,75}     k3 {7,369,-20,225,240,22,255}
curve(g,lo,hi)[i] = clamp(round(pow(i/255, g/255) * (hi-lo) + lo), 0, 255)
for each colour: (h,s,v) = rgbToHsv (0x40D9E0: v=max, s=255*(max-min)/max, h 0..255 sextants 0x55)
   if ((h-220)&255) < ((h-50)&255) and 40 <= s <= 255:        // skin-hue window
        h = (h + hueShift)&255; s = curve(sGamma,sLo,sHi)[s]; v = curve(vGamma,vLo,vHi)[v]
   v = curve(G,0,255)[v]   with G = 205 (0xCD) if night (0x57CA4C==2) or 0x57CA50 in {2,3}, else 235 (0xEB)
   rgb = hsvToRgb (0x40DB28)
```
Per player the buffer is chosen by skin tone (`Model_selectColourSet` 0x40E030(model, player+8)).

### 2.4 Per-frame blend (0x411918..0x411A8F) — confirmed
```
h      = smoothed heading in turns (Player_headingTurns 0x417050: yaw of root node, wrapped 0..1;
         smoothing at 0x4127F3: h = 0.5*h_prev + 0.5*h_new with ±0.5 wrap handling)
a16    = round((h - 0.25) * 65536 + 0.5)
a      = ((a16 >> 6) + 0x22A) & 0x3FF          // 1024/turn, light offset 0x22A
q      = a >> 8 ; f = a & 0xFF
wSin   = T[f] >> 8 ; wCos = T[256-f] >> 8       // T = 65536*sin(i*90°/256) (0x582EB4)
A      = 3 - q ; B = 3 - ((q+1) & 3)
if model.cornerTintArgb != 0: wCos = (wCos*tintByte) >> 8; wSin = (wSin*tintByte) >> 8  // per channel
rgb    = min(255, (lm[c][A]*wCos + lm[c][B]*wSin) >> 8)    per channel
diffuse(corner c) = 0xFF000000 | rgb                         // D3DTLVERTEX +0x10
```
Tint (`Model_setTint` 0x40E04C) on 3D with detail flag [12] (0x62B974) and 0x5A3DCC: tint =
`RenderParams_lerpColor(rparms record 0x5A3DDC, max channel of FUN_00406488(playerPos))` — a
position-dependent light colour (stadium-shadow/floodlight sampling; owned by the stadium topic).

### 2.5 Combination with texture and model corner colours
The exe never sets THRASH state 0x196 (→ D3DRENDERSTATE_TEXTUREMAPBLEND, 0x15) and D3DA doesn't set it
at init, so the D3D default **MODULATE**: `out = texel × diffuse` (1×, no add). Strong hypothesis.
The PCMD per-corner RGB of player models is not used on the lit path (lm replaces it).
Port: `colour = texture(clut) * lmBlend(corner, tintedWeights)`; the model tint at +0x04 scales the two weights before the corner sum (`Model_blendCornerColours` 0x40E0C8).

---------------------------------------------------------------------------------------------------
## 3. LOD, part variants, shadows

### 3.1 Models per level (0x41621C, tables 0x415868/0x415888) — confirmed
level 0 `slo.xxx` (single mesh `obj5`), 1 `low.xxx`, 2 `med.xxx`, 3 `hig.xxx`→`shi.xxx` (§2.2).

### 3.2 Level choice (`Lod_setMetric` 0x4258F0, `Lod_assignLevels` 0x42596C, init `Lod_init` 0x4256D0)
```
metric = Proj_screenHeight(viewMatrix, playerPos, 448.0)     // 0x40B0EC: pixel height of a 448
         * Π multipliers for flag bits set                   // render-unit (=7 ft) tall object
sort players by metric (descending) ; for each: L = previous level
   while L>0 and metric < lo[L]: L--
   while L<n-1 and metric > hi[L]: L++
   while L>0 and used[L] >= budget[L]: L--  ; used[L]++
model levels  (n=4): lo/hi = (0,50) (40,80) (70,150) (140,1000)
shadow levels (n=5): lo/hi = (0,40) (30,60) (50,80) (70,130) (120,1000)
```
Budgets from table 0x57D5D0[detail] (13 ints: model[4], shadow[5], flags[4]):
d0 `[23,3,2,2 | 23,4,3,2,2 | 0,0,1,0]`, d1 `[23,8,3,2 | …same]`, d2 `[23,23,6,3 | 23,5,4,3,2 | 1,1,1,0]`,
**d3 `[23,23,8,4 | 23,8,6,4,3 | 1,1,1,1]`** (23 = unlimited). detail = 0x57BB24[cpuIndex][driverType]
with cpuIndex = MHz/33 capped 9 → on any modern PC: 3 for D3D/PowerVR/Voodoo, 2 software. Use d3.
Metric multipliers (records 0x62B728, 4 × 6 floats; lerp map of a runtime value): rec0 maps [10,30]→
[0.8,1.05], rec1 [0,480]→[0.9,1.1], rec2/3 constant 1.1; applied per bit of a flag word (bit 2 =
player has the ball/selected (0x5AC140), bit 3 from DAT_006633D8&8). Provisional: ignore multipliers.
GK within 1280 render units (local < 0x44A00000) and anim states 5 force shadow level 4.

### 3.3 Part variants (`Player_bindPartVariants` 0x4167B8, `Player_selectParts` 0x416D54) — confirmed
Node names are matched after lowercasing and stripping trailing digits/`_` (0x40FBDC):
`hair_4_3_1`→`hair`, `closed_left_hand1_1`→`closed_left_hand`, `hair2_1`→`hair`.
Hair table (0x4158B8, 16 rows × [hig/shi, med, low]):
```
row = group*4 + variant ; group = hairGroup (+0x14: 0 shaved,1 long,2 hair,3 dread)
variant = (animFlags >> 9) & 3  → "", "b", "n", "w" suffix (forced 0 at level 2/med)
shaved:{shaved,hair,hair} shavedb/n/w:{shavedX,hair,hair}
long:{long,long,hair}     longb/n/w:{longX,long,hair}
hair:{hair,hair,hair}     hairb/n/w:{hairX,hair,hair}
dread:{dread,dread,hair}  dreadb/n/w:{dreadX,dread,hair}
```
Hands (0x415978, 4 pairs (right,left) × LOD): 0 closed, 1 open (low: closed), 2 gk_closed, 3 gk_open
(low: gk_closed). Outfield: pair = player+0x18 (open: 1) when anim flag bit0 set or a hand state
((flags>>3)&7 or (flags>>6)&7) == 3 (holding the ball), else +0x1C (closed: 0). Goalkeeper in goal
slot: pair 3 (gk_open). `pointing_*` hands are never selected. Level 0 (slo) has no variants.
Chain: torso → hair[row] → hands[pair] (node +0xAC links).

### 3.4 Shadows (`Player_drawShadow` 0x415024) — confirmed
Lights (`Shadow_init` 0x4145B4): night (0x57CA4C==2): 4 point lights at (±8640, 9600, ±6400)
render units; day: 1 light at (43200, y, 32000) with y = 64×{1440,1840,750,1440,750}[0x57CA50].
Projection matrix (`Shadow_buildProjMatrix` 0x4147F0) for each light L:
```
d = round(player.xz - L.xz); r = min(|d| / L.y, 2.0); (sx,sz) = r * d/|d|
world = (x + y*sx, groundY, z + y*sz) + (player.x, 0, player.z)   // groundY = 0
                                       (PowerVR only: -3,-4,… per player via 0x4147DC)
```
Level → shape: 0 textured quad (`lshd` shape, `Shadow_drawQuad` 0x414EF8) with local corners (±80, 600)
(±80, −10) in (x, height), white; 1 (`Shadow_drawFeet` 0x414958): quad (±60, 560..300) with `mshd`, then
flat triangles from its sheared bottom corners to `LFoot`/`RFoot` (0x57C0FC/0x57C100) through their centre
(details docs/MATCH_RENDERING.md "Shadow levels");
2 `shmed.xxx`; 3 `shhig.xxx` body (`obj5`, arms unlinked); 4 `shhig.xxx` body + `arms`.
Meshes are posed with the player's animation then flattened by the matrix; drawn once per light.
Shadow material colour = rparms record +0x1C (ARGB incl. alpha, `FUN_004157E0`); alpha < 50 →
`FUN_00414798` returns 1 (hypothesis: shadows suppressed). Blend states set around: setstate(6,1),
(0xCE,1) (3dfx), (2,0). Port: alpha-blended flat polygons, colour/alpha from rparms, depth-biased.

---------------------------------------------------------------------------------------------------
## 4. Scale — confirmed
* Players: `FUN_0040FB98(DAT_005B3348 = 1.0f)` after loading every LOD → model units are used 1:1 as
  render units (1/64 ft). 426 model units = 106.5 game units = 6.66 ft (incl. hair).
* Head node (Head, index 3 of the node table 0x57C1C0) is scaled ×**1.03** (`Player_setHeadScale`
  0x416CA8; big-head option adds 3.5, or a setting value capped 7.0).
* World positions: render = game int `<< 2`. The 3D player arrow (`3darrow.pc`, `arroshad.pc`) is
  scaled ×100 (0x402070). Ball/stadium: not seen in this topic.

Port: `M_player = T(pos_game*4) · R(yaw) · S(1.0)` in render units, or equivalently scale the model by
**0.25** to place it in game units.

---------------------------------------------------------------------------------------------------
## 5. Function names

```csv
address,name,confidence,description
0x407724,Team_playerCount,confirmed,players in render team (min 1)
0x407838,JBack_create,confirmed,creates per-player hjbx/mjbx/ljer shapes and template pointers 0x5aa87c..
0x407c50,R3DJBACK_updateJerseyBacksAI,confirmed,kit back + shirt number composite per player/LOD
0x407f7c,Shape_mirrorX,confirmed,horizontal mirror of an 8-bit shape in place
0x40b0ec,Proj_screenHeight,confirmed,projected pixel height of an object of given height at a point
0x40d890,Lm_setHueShift,confirmed,hue remap table (identity+shift) for HSV colour correction
0x40d8d4,Lm_buildCurve,strong,256-entry pow curve clamp(pow(i/255,g/255)*(hi-lo)+lo)
0x40d990,Lm_setSatCurve,confirmed,saturation curve slot
0x40d9b8,Lm_setValCurve,confirmed,value curve slot
0x40d9e0,Rgb_toHsv,confirmed,RGB to HSV (0..255)
0x40db28,Hsv_toRgb,confirmed,HSV to RGB
0x40dc0c,Lm_adjustColourHsv,confirmed,windowed+global HSV correction of one colour
0x40defc,Model_attachCornerColourSet,confirmed,attach corner-major lm buffer for one skin tone
0x40df3c,Lm_convertColours,confirmed,convert N colours with Lm_adjustColourHsv
0x40e030,Model_selectColourSet,confirmed,select lm buffer (skin tone) per model
0x40e04c,Model_setTint,confirmed,set model tint colour applied in blend
0x40e0c8,Model_blendCornerColours,confirmed,blend two light-direction colours per corner into TL diffuse
0x40fbdc,Model_normalizeNodeName,confirmed,lowercase and strip trailing digits/underscores
0x410d08,Kit_selectAll,confirmed,select match kits and copy outfield shorts/socks to GK kits
0x410e24,Kit_get,confirmed,kit struct for (team, outfield) or referee
0x410fb4,Render_refreshPlayerTextures,strong,rebuild CLUTs, jersey backs and faces after roster change
0x411214,Render_syncRoster,confirmed,copy sim roster appearance into render player structs
0x411760,Player_setMaterialPalettes,strong,bind per-player CLUT/pages to model materials
0x411824,Player_prepareDraw,confirmed,select hair/hand variants, lm blend and tint per player
0x411f64,Players_draw,confirmed,per-frame player/shadow/marker rendering loop
0x413508,Kit_formatFshName,confirmed,pk%.3d/gk%.2d/rk%.2d name builder
0x413544,Kit_setKitArchiveNames,confirmed,assign kit FSH names to archive slots 0x10..0x14
0x413628,Kit_allocPlayerCluts,confirmed,allocate per-player 256-entry palettes (PCLUT)
0x4136e4,Kit_loadPaljer,confirmed,load COMMON.BIG paljer.fsh
0x413724,Kit_buildColourRamp,confirmed,16-entry ramp for PALJER colour index
0x413a9c,Kit_applyPlayerPalette,confirmed,write 15 colour ramps into a shape palette for a player slot
0x413ca0,Kit_applyPaletteToFsh,confirmed,apply player palette to every shape of an FSH
0x413d30,Kit_buildPlayerClut,confirmed,build a player's CLUT from his kit FSH
0x413e98,Face_loadPart,confirmed,load fa/hr/fh%02d face part (RefPack)
0x413f0c,Face_composite,confirmed,face+hair+facial hair composite
0x413fdc,Face_initSingle,strong,front-end hifa/mdfa composite shapes
0x4143ec,Face_updateMatchFaces,confirmed,recompose faces of changed players
0x4145b4,Shadow_init,confirmed,shadow lights and shadow models
0x41476c,Shadow_setLights,confirmed,store shadow light count/positions
0x4147f0,Shadow_buildProjMatrix,confirmed,planar shadow shear matrix for a light
0x4148f0,Shadow_drawMesh,confirmed,draw posed shadow mesh projected for one light
0x414958,Shadow_drawFeet,strong,foot-based shadow triangles
0x414ef8,Shadow_drawQuad,confirmed,textured shadow quad
0x415024,Player_drawShadow,confirmed,dispatch shadow level 0..4 over lights
0x415a10,Model_findPartNodes,strong,find mesh node range for a part name
0x415bdc,Kit_buildKitPages,confirmed,PKIT0/1 GKIT0/1 REFKIT pages with shorts/socks/cleat aliases
0x416184,Player_setModelArchiveNames,confirmed,hig/shi model+lm and skin/skinsw selection
0x41621c,Player_loadModels,confirmed,load 4 LOD models + lm colour sets
0x4167b8,Player_bindPartVariants,confirmed,bind hair/hand variant nodes per LOD
0x416ca8,Player_setHeadScale,confirmed,head node scale 1.03 (+big head)
0x416d34,Player_hairGroupFromStyle,confirmed,hair style to mesh group table
0x416d54,Player_selectParts,confirmed,link torso/hair/hands nodes for drawing
0x417050,Player_headingTurns,confirmed,root yaw in turns wrapped to 0..1
0x4179f0,Referee_selectLookSource,confirmed,render slot copied for referee appearance
0x41eaac,TexPage_create,confirmed,create virtual texture page (128x128 tiles)
0x41ec98,TexPage_addShape,confirmed,register shape under a tag in a page
0x41f004,TexPage_upload,confirmed,blit shapes into tiles and compute UV rects
0x41f924,TexPage_allocTiles,confirmed,allocate hardware textures for used tiles
0x4256d0,Lod_init,confirmed,LOD thresholds and budgets for detail level
0x4258a0,Lod_updateMultiplier,confirmed,lerp metric multiplier
0x4258f0,Lod_setMetric,confirmed,store per-player LOD metric
0x42596c,Lod_assignLevels,confirmed,hysteresis+budget LOD assignment (model and shadow tables)
0x461150,Shape_blitCopy,strong,opaque shape blit
0x461220,Shape_blitScaled,strong,scaled shape blit
0x4618a0,Shape_blitTransparent,confirmed,shape blit with index 0xFF transparent
0x46ddb0,Trig_sinCosQuarter,confirmed,sin/cos from 0x582EB4 quarter table
0x474230,Kit_coloursClash,confirmed,kit colour clash test
0x47428c,Kit_numberContrast,confirmed,contrast colours for a jersey colour
0x4742d4,Kit_fromTeam,confirmed,build home/away kit from team data
0x4744b8,Kit_selectHomeAway,confirmed,home/away kit choice avoiding clashes
0x474724,Kit_setGoalkeeper,confirmed,goalkeeper kit colours
0x474788,Kit_selectGoalkeepers,confirmed,rotating GK kit pair per fixture
0x474880,Kit_selectReferee,confirmed,referee kit choice
0x474944,Kit_selectMatchKits,confirmed,all match kits
```

## 6. Not resolved / provisional
* `flag` argument of `Kit_selectHomeAway` (whether team 0 may switch to away).
* Exact THRASH texture blend: inferred default MODULATE (exe never sets 0x196).
* Metric flag multipliers (rec0/rec1 inputs) — ignorable for a port.
* Shadow level 1 foot geometry constants beyond (±60, 300) and the `lshd`/`mshd` source FSH
  (page 0x5AA630; likely misc.fsh) — owned by the stadium/ball shadows topic.
