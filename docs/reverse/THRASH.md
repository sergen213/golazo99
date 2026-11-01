# THRASH ("3rash") renderer interface

THRASH is EA's 1998 hardware-abstraction layer for 3D cards. The game loads one driver DLL from
`thrash\` at run time and calls it only through a table of function pointers. Sources: PE exports
(`f99-exeinfo exports`), version resources, Ghidra decompilation of every DLL and of the exe call
sites (`/mnt/2nd4TB/FIFA99/generated/decomp/*.all.c`).

## Driver DLLs

| File (rip) | Origin | Export name | Exports | FileDescription / FileVersion | Imports |
|---|---|---|---|---|---|
| D3DA.DLL | CD (= rip) | dx5z.dll | 34 | D3D 3rash Module 1998.10.22.1443 (OriginalFilename dx5a.dll) | DDRAW, GDI32, USER32, KERNEL32 |
| POWERVRA.DLL | CD | powervrz.dll | 34 | PowerVR 3rash Module 1998.10.26.1519 | DDRAW |
| RAGEA.DLL | CD | ragea.dll | 34 | Rage 3rash Module 1998.09.15.1730 | DDRAW |
| VERITEA.DLL | CD | veritea.dll | 34 | (no version strings) | redline.dll, verite.dll (Rendition) |
| VOODOOA.DLL | CD | voodooa.dll | 34 | Voodoo 3rash Module 1998.09.10.2330 | DDRAW only (Glide loaded dynamically) |
| VOODOO2A.DLL (CD) | CD | – | 34 | byte-identical to VOODOOA.DLL on the CD | |
| voodoo2a.dll (patch 1.1) | official patch | voodoo2z.dll | 37 | Voodoo2 3rash Module 1998.12.17.1745 (Glide 3) | DDRAW |
| VOODOO2A.DLL (rip) | GALAH 3D patch 1.03 (2003) | voodoo2z.dll | 41 | Voodoo2 3rash Module 2003.09.04.0103 | DDRAW |
| dxa.dll (rip) | GALAH 3D patch 1.03 (2003) | dx7z.dll | 47 | "DX9 3rash Module" 2003.09.04.0103, MSVC-built (MSVCRT), DirectDraw7 | DDRAW, MSVCRT |

All 1998 drivers are Watcom builds (linker 2.18, image base 0x60000000, exports `__stdcall`
`_THRASH_name@argbytes`; internally the Watcom register convention, e.g. `_THRASH_drawtri@12` loads the
three stack arguments into EAX/EDX/EBX and calls an internal routine). VS_FIXEDFILEINFO stores the
decimal date digits as hex (1998.10.22.1443 → 0x1998, 0x0010, 0x0022, 0x1443).

## Exported API (34-entry core, every 1998 driver; confirmed from export tables)

`@n` = bytes of stack arguments = 4 × argument count. "exe slot" is where `THRASH_opendll` (0x43E8E0)
stores the `GetProcAddress` result.

| Export | Args | exe slot | Semantics (confidence) |
|---|---|---|---|
| `_THRASH_about@0` | 0 | 0x6300EC | returns pointer to driver info block (confirmed, see below) |
| `_THRASH_is@0` | 0 | 0x6300F0 | non-zero if the hardware is present; used by `Thrash_probeDriver` 0x40135C (confirmed) |
| `_THRASH_init@0` | 0 | 0x6300E8 | initialise device; called from `Gfx_initThrash` 0x44B840 after setstate(0x12 hwnd) (confirmed) |
| `_THRASH_restore@0` | 0 | 0x6300A4 | restore lost surfaces / shutdown path (`restorehal` 0x43F280 area) (strong) |
| `_THRASH_selectdisplay@4` | 1 | 0x6300B4 | select display adapter (D3DA enumerates with DirectDrawEnumerateA) (strong) |
| `_THRASH_setvideomode@12` | 3 | 0x6300C8 | (width, height, 1) at exe call sites, e.g. from 0x5A308C/0x5A3088 (confirmed) |
| `_THRASH_setstate@8` | 2 | 0x6300DC | (state id, value) — render/driver state, see below (confirmed) |
| `_THRASH_settexture@4` | 1 | 0x6300A8 | bind texture handle from `talloc` (0 = none) (confirmed) |
| `_THRASH_talloc@20` | 5 | 0x6300D8 | allocate texture (format/size parameters) → handle (strong) |
| `_THRASH_tupdate@12` | 3 | 0x6300D4 | upload texels into a handle (strong) |
| `_THRASH_treset@0` | 0 | 0x630088 | free all textures (strong) |
| `_THRASH_window@4` | 1 | 0x6300AC | select draw target buffer: exe uses 0 and 2 (back buffer); D3DA keeps a table of 4 surfaces (strong) |
| `_THRASH_clearwindow@0` | 0 | 0x6300E0 | clear current target (confirmed by D3DA) |
| `_THRASH_clip@16` | 4 | 0x63009C | clip rectangle; exe passes (0, 0, width 0x57F390, height 0x57F394) (confirmed) |
| `_THRASH_lockwindow@0` | 0 | 0x6300C4 | lock target, returns {ptr, pitch, format…} (D3DA: format 5 → 4 bytes/pixel else 2) (confirmed) |
| `_THRASH_unlockwindow@4` | 1 | 0x6300CC | unlock (confirmed) |
| `_THRASH_readrect@20` / `_THRASH_writerect@20` | 5 | 0x630090 / 0x630084 | copy a rectangle from/to the locked target (x, y, w, h, buffer) (confirmed for readrect) |
| `_THRASH_sync@4` | 1 | 0x6300B8 | wait for the renderer (D3DA: lock+unlock) (confirmed) |
| `_THRASH_flushwindow@0` | 0 | 0x6300C0 | flush queued primitives (strong) |
| `_THRASH_pageflip@0` | 0 | 0x6300B0 | present (confirmed) |
| `_THRASH_idle@0` | 0 | – | no-op in D3DA; not resolved by the exe |
| `_THRASH_drawtri@12` / `drawquad@16` | 3 / 4 | 0x6300E4 / 0x6300BC | one triangle / quad: pointers to vertices (confirmed) |
| `_THRASH_drawtrimesh@12` / `drawquadmesh@12` | 3 | 0x630094 / 0x6300A0 | indexed meshes (strong) |
| `_THRASH_drawtristrip@8` / `drawtrifan@8` | 2 | 0x63008C / 0x6300D0 | (count, vertex array) (strong) |
| `_THRASH_drawline@8`, `drawlinemesh@12`, `drawlinestrip@8` | | 0x630098 / 0x63007C / 0x630078 | lines (strong) |
| `_THRASH_drawpoint@4`, `drawpointmesh@12`, `drawpointstrip@8` | | 0x630080 / 0x630070 / 0x630074 | points (strong) |

Additions in later drivers (confirmed from export tables): patch 1.1 voodoo2a adds
`drawlinestrip@12`, `drawtristrip@12`, `drawtrifan@12` (3-argument variants); the GALAH voodoo2a adds
`drawsprite@8`, `drawspritemesh@12`, `getstate@4`, `tfree@4`; dxa adds those plus `createwindow@16`,
`destroywindow@4`, `getwindowtexture@4`, `readrect@24`, `writerect@24`, `tupdaterect@36`. The v1.1 exe
only resolves the 33 names listed in `THRASH_opendll`, so the extras are unused by FIFA 99.

### Vertex format (confirmed)

Triangles/quads take pointers to 32-byte vertices (exe call sites index arrays with `* 0x20`; D3DA's
internal copy routine 0x600045AC reads these offsets):

| Offset | Type | Field |
|---|---|---|
| 0x00 | float | screen x |
| 0x04 | float | screen y |
| 0x08 | float | z (D3DA adds a z bias set by setstate 0x18/0x66) |
| 0x0C | float | 1/w (rhw) |
| 0x10 | u32 | diffuse ARGB (copied only when shading state enabled) |
| 0x14 | u32 | specular/fog ARGB |
| 0x18 | float | u |
| 0x1C | float | v |

This is exactly Direct3D's `D3DTLVERTEX`, i.e. the game does all transform/lighting/projection itself
and submits pre-transformed screen-space vertices.

### `THRASH_about()` info block (partial)

| Offset | D3DA value | Meaning |
|---|---|---|
| +0x00 | 0x44334435 ('5D3D' in memory) | driver id; exe treats 0x33444658 / 0x33444632 (3Dfx Voodoo / Voodoo2 ids) specially (sets 0x57F41C=1) (confirmed) |
| +0x04 | 0x80 (dxa: 0xD0) | size of the block (strong) |
| +0x08 | 0x68 = 104 | interface version; exe requires 104, otherwise "THRASH_opendll - DRIVER VERSION MISMATCH. LIBRARY WANTS 104" (confirmed) |
| +0x0C | flags | capability bits (hypothesis) |
| +0x10..+0x24 | 8, 0x100, 1, 8, 0x100, 1 | min/max/step texture width and height (hypothesis) |
| +0x3C | count | number of display modes (confirmed, `Thrash_findMode` 0x4013B0) |
| +0x40 | pointer | mode table, stride 0x28: +0 width, +4 height, +8 bpp, +0x10 flag, +0x14, +0x18 (confirmed for w/h/bpp) |

### `THRASH_setstate(id, value)` ids

Exe call-site ids (from all `(*DAT_006300DC)(id, …)` calls): 2, 3, 4, 6, 7, 10, 0xB, 0xC, 0xD, 0xF, 0x11,
0x12, 0x13, 0x15, 0x19, 0x1F, 0x25, 0x65, 0x66, 0x68, 0x69, 0xC9, 0xCE, 0x2C2. Known meanings:

| id | Meaning | Confidence |
|---|---|---|
| 0x01 | same as settexture | confirmed (D3DA) |
| 0x03 | RGB colour (bytes → floats /255) — fog/background colour | strong |
| 0x0E | stores 1/value as float (depth/fog scale) | strong |
| 0x12 | window handle (exe passes HWND) | confirmed |
| 0x13 | pointer to 8 callback dwords (exe passes 0x57F4A8) copied by the driver | confirmed |
| 0x19 | stores a pointer (exe passes result of 0x4B5D70) | confirmed |
| 0x1F | interface version 0x68 announced by the exe right after loading | confirmed (exe); D3DA ignores it |
| 0x25 | queried after init; non-zero → exe registers a system task | strong |
| 0x68 | blend mode 0..3 mapped to src/dst blend pairs | strong |
| 0x190..0x197 | texture-stage/filter/address modes, 0x193 fills a caps struct | strong |
| 0xC9, 0xCE, 0x2C2 | not handled by D3DA (returns 0); 0xCE is handled by VOODOOA → 3Dfx-specific states | strong |

## How the exe uses THRASH (confirmed)

1. `Game_initSystems` → `Thrash_selectDriver` 0x4014A0: reads registry `Thrash Driver`, probes
   `thrash\<name>a.dll` (`"%sa"`), else tries the built-in list voodoo2a(7), voodooa(6), powervra(5),
   d3da(4) via `Thrash_probeDriver` 0x40135C (`"!thrash\%s.dll"` → `THRASH_setdriver` 0x43ED20 →
   `THRASH_opendll` → `THRASH_is`).
2. `THRASH_opendll` 0x43E8E0: `LoadLibraryA` (retry with `"%sa"`), 33×`GetProcAddress`, `setstate(0x1F, 104)`,
   version check through `about()`.
3. `Gfx_initThrash` 0x44B840: 640×480 default, `openmainwindow`, `setstate(0x12, hwnd)`,
   `setstate(0x19, …)`, `setstate(0x13, callbacks)`, `THRASH_init`, `setstate(0x25)`.
4. `inithal` 0x43F1F0 installs the HAL hooks (0x588B64…) used by the EA graphics library and fails with
   "inithal - MUST SET THRASH DRIVER BEFORE CALLING INITHAL" when no driver is loaded.
5. `THRASH_saveDriverSlot` 0x4B1F90 can stash up to 8 loaded drivers (table 0x57EDA4, stride 0x8C).
6. Per frame: `window(2)`, `clearwindow`, many `setstate`/`settexture`/`drawtri`/`drawquad`/`drawtrimesh`
   calls (heaviest users 0x447380–0x447C30 and 0x4039B0), `flushwindow`, `pageflip`.

## Native port mapping

The interface is small and stateless enough to be re-implemented once (Vulkan) behind the same calls:
pre-transformed `D3DTLVERTEX` triangles, a texture handle allocator, a handful of blend/filter/fog states,
and lock/readrect for screenshots/fades. Open questions: exact `talloc` texture format codes, the meaning
of states 0xC9/0xCE/0x2C2/0x65/0x69, and the callback structure passed with id 0x13.
