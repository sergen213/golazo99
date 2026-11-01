# Official FIFA 99 patch ("v1.1", February 1999) and the state of the installed copy

Source: `original/patch_official/FIFA_99_Patch/fifa99patch.exe` (2 004 263 bytes), a self-extracting
archive unpacked with `7z x` into `/mnt/2nd4TB/FIFA99/generated/patch_official/`. Contents: `patchit.exe`
(installer engine), `patch.ini` (script, "Y. King / 5 Feb 99"), seven readmes (`?preadme.txt`,
dated February 4 1999), `3ddata.exe`/`3ddata.dat` (new 3D card detection) and the payload below.
Comparisons are by MD5 against the CD (`iso/extracted`) and the installed rip (`rip/FIFA_99`).

## What `patch.ini` does (confirmed, read verbatim)

1. Shows the language-specific readme (`[commands:%Language%=="french"]` … selects `fpreadme.txt` etc.; the
   `%Language%` is a patchit variable — hypothesis: the game's registry value `Language` under `[appinfo] regkey`), asks to continue.
2. Runs `3ddata.exe` ("new 3D card detection for the benefit of Voodoo3").
3. Copies files (target directories relative to `Install Dir`):

| File(s) | Destination | CD original | Change |
|---|---|---|---|
| `fifa99.exe` | `.` | `Fifa99.exe` (Petite-packed, CD-protected, 1998-11-02) | replaced by an **unpacked, unprotected** build, 1 801 728 bytes, linked 1999-02-12, version marker `$FIFAVER$FEVpatch1` ("copy protection goop removed for multi-language patch") |
| `fcdb.dbi` | `data\cmn\fe` | 139 372 bytes | 142 196 bytes (+2 824): updated main database |
| `fcdbpeng.dbi`, `fcdbpjap.dbi` | `data\cmn\fe` | 62 061 / 23 005 | 62 942 / 23 465 |
| `fcdb_{brp,dut,eng,fre,ger,ita,jap,spa,swe}.dbi` | `data\cmn\fe` | 9 580–9 705 (jap 8 048) | each +148…+176 bytes: localised name tables grow with the new records |
| `audsfx.w` | `data\cmn\aiaud` | 484 | 476 |
| `pitchm{c,h,r,s,w}{d,n}.fsh` (10 files, 174 808 bytes each) | `data\stadium` | **new** (CD has `PITCH_??.FSH`) | new pitch textures (day/night × 5 pitch types) |
| `adboard2.fsh` | `data\stadium` | 12 408 | 12 400 |
| `legalscr.big` | `data\feart\legalscr` | 614 892 | 614 884 |
| `3ddata.dat` | `setup` | – | 3D card table for 3DSetup |
| `voodoo2a.dll` | `thrash` (only if `%3D Card%=="3Dfx Voodoo2"`) | CD `VOODOO2A.DLL` is a byte copy of `VOODOOA.DLL` | real Glide-3 Voodoo2 driver, 37 exports, FileVersion 1998.12.17.1745 |

The commented-out section shows EA originally planned to ship a protected `uk\fifa99.exe` + `uk\cms*.dll`
when `cms16.dll` (the CD protection) was present; the shipped multi-language patch always installs the
unprotected exe.

Feature list from the readme (confirmed text): Voodoo2 SLI/Banshee support with higher resolutions,
detail textures, triple buffering, trilinear filtering; Sound Blaster Live EAX via DirectSound3D; new
command-line switch `-ds3d` to disable 3D sound. The exe's option table at 0x57E7B4 (7 entries, stride
0x74, parsed by 0x42C840) contains `:`, `MVER`, `NO3DX` "Disable 3D Acceleration", `GAMMA` "Set Gamma
(3DFX only)", `D3D` "Enable D3D Acceleration", `DS3D` "Disable Direct3D Sound", `SPH` (confirmed).

## Executable changes

The CD exe is packed and protected, so a code-level diff against the 1.0 build is **not possible
without unpacking it, which this project deliberately does not do**. Observable header differences
(`f99-exeinfo compare iso/extracted/Fifa99.exe rip/FIFA_99/FIFA99.EXE`):

| | CD 1.0 | Patch 1.1 |
|---|---|---|
| Timestamp | 1998-11-02 17:57:58 | 1999-02-12 01:01:28 |
| Sections | AUTO (packed), .bss, .cms_t, .petite | AUTO, .idata, DGROUP, .bss, .reloc |
| Entry | 0x6F80CE (Petite stub) | 0x4A5F4A (Watcom startup) |
| .bss | 0x5A3000, 0x111000 | 0x5A3000, 0x110200 |
| Imports | 185 (incl. packer stub imports) | 164 |

The virtual layout start (AUTO at 0x401000, .bss at 0x5A3000) is unchanged, i.e. the patch is a rebuild of
the same code base, not a binary patch. Which game-logic functions changed is unknown (open question; it
would need an unpacked 1.0 image from a legitimate source, e.g. a memory dump, which is out of scope).

## The installed copy (`rip/FIFA_99`) = CD + patch 1.1 + GALAH 3D patch + one byte

| Component | Evidence |
|---|---|
| All patch 1.1 data files | MD5 of every patched data file in the rip equals the patch payload (table above) |
| `FIFA99.EXE` | identical to the patch exe except **1 byte at file offset 0x2DB34 (VA 0x42E734): 0x75 (`jne`) → 0xEB (`jmp`)** inside `Cd_checkPresent` 0x42E71C, i.e. the CD-in-drive test always passes. This modification was already present in the supplied rip; the project does not depend on it (static analysis reads code, the native port has no CD check). |
| `thrash\dxa.dll`, `thrash\VOODOO2A.DLL`, `setup\3DSetup.*`, `setup\3dsetup.ini` | identical to `original/patch_d3d` ("GALAH's FIFA99 3D Patch" v1.03, 4 Sep 2003): MSVC DirectDraw7 driver ("DX9 3rash Module", author string "Mike Ockenden … 2001") and an updated Glide3 Voodoo2 driver (author string "Daniel Kennett"); requires the official patch |
| Other THRASH DLLs, `eacsnd.dll` | identical to the CD |

## Consequences for the native port

- Treat the patch 1.1 data set as canonical (updated FCDB, new pitch textures); the CD-only `PITCH_??.FSH`
  remain loadable.
- Reverse engineering targets the unpacked 1.1 exe; all addresses in `reverse/ghidra/names.csv` refer to it.
- Hardware-specific THRASH paths (Voodoo2 SLI, EAX) need no reproduction beyond the generic renderer and
  3D audio.
