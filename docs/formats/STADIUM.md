# DATA/STADIUM — contents and naming

Models are PCMD (see PCMD.md); textures are SHPI/FSH (textures area, `docs/formats/FSH.md`).
Confidence: **C** confirmed, **S** strong hypothesis, **U** unverified.

## Naming (from `FIFA99.EXE` format strings, C)

| Format string | Files |
|---|---|
| `data\stadium\%s` | per-stadium subdirectory |
| `%.4s___%c.pc` | `<STAD>___D.PC` / `<STAD>___N.PC` — stadium bowl, day / night |
| `%.4s__%c%c.fsh` | `<STAD>___F.FSH` (low detail) / `<STAD>__HF.FSH` (high detail, more and larger textures) |
| `pitch__%c.pc` | `PITCH__D.PC` / `PITCH__N.PC` |
| `adbd__%c%c.pc` | `ADBD___D/_N.PC`, `ADBD__SD/SN.PC` (ad boards; `S` variant replaces one board strip with an `entrance` mesh, U) |
| `turfs__%c.fsh` | `TURFS__C/H/R/S/W.FSH` (one texture `TTT1` each) |
| `adboard.fsh`, `adboardh.fsh`, `adboard2.fsh` | ad-board textures `adda`…`addm` (13 tags, matching the ADBD materials) |
| `palstad.fsh` | two palette entries `0800`, `0801` |

`PITCH_<w><t>.FSH`: one `gras` texture each; `<w>` ∈ C, H, R, S, W (same letters as TURFS; weather or
pitch condition, U), `<t>` ∈ D/N (day/night); `PITCH_DM.FSH`/`PITCH_NM.FSH` are the mipmapped versions —
`MM.BAT` on the CD: `gx pitch__d.fsh -16 -mipmap -mipmapcollapse =pitch_dm.fsh` (C).
`COPYSTAD.BAT` copies `%1___d.pc`, `%1___n.pc`, `%1___f.fsh`, `%1__hf.fsh` between stadium dirs (C);
`CLEAN.BAT` still lists a removed `madr` (Madrid) directory. `SDATA.VER` is a C string
`$FIFAVER$SDATAV1-9-15`. Trophies: `CLASSIC.BIG`, `TROPHY.BIG`, `WORLD.BIG` = `trophy.pc` + `trophy.fsh`.

## Stadium directories

| Dir | Contents | Day / night nodes | Materials D / N |
|---|---|---|---|
| GEN1–GEN6 | generic stadiums | e.g. GEN1 64 / 73 | 25 / 26 |
| MANC, MILA, MUNI, PARI | named grounds (intro videos `manchest/milan/munich/paris.mad`) | MANC 69 / 88 | 28 / 29 |
| PRAC | practice ground | 60 / 69 | 22 / 23 |

Each holds exactly `<STAD>___D.PC`, `<STAD>___N.PC`, `<STAD>___F.FSH`, `<STAD>__HF.FSH` (C).
Night models add floodlight geometry (`swdrawl*`, `drawl*`, `e_1` …) using one extra material,
`glow`; a few day-only nodes are replaced (C, node-name diff).

Many material tags are not in the stadium's own FSH: MANC references `crdc`/`rfln`/`pol*` (found in
GEN1 FSH), `madd` (GEN2), `crdd`/`crde` (GEN3) — the generic stadium textures act as a shared pool
(S). With all `__HF.FSH` files supplied, MANC resolves 28/28 tags.

## Geometry

Static meshes, all node transforms identity, vertices in world space, Y up (C). Prelit corner colours
on almost every polygon (`vertexColors = 1`). Bowl bounds: MANC x −65.9…49.7, y 0…30.7, z ±62.8;
GEN1 ±64.6 × −0.4…29.3 × ±79.5. Pitch mesh (`sunny_small` / `night_small`) 47.5 × 61.8 in x/z at
y = 0; ad boards ±24 × ±31.2. The scale relative to player models (≈426 units tall) and to metres
is not established (U).

## Exported references

`f99-model-export DATA/STADIUM/MANC/MANC___D.PC --fsh DATA/STADIUM/MANC/MANC__HF.FSH --fsh …GEN*/GEN*__HF.FSH --preview`
→ glTF + textures + preview; MANC (day) and GEN1 (night) previews inspected visually: tiered stands
with crowd textures, roofs, main stand on −X, open pitch area.
