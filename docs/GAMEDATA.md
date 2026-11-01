# Game data: supplying, validating and reading the original FIFA 99 files

The port ships no game content. It reads the data of a legitimately owned FIFA 99 (Europe CD,
EA Sports 1998) and, optionally, the official patch 1.1. Module: `assets/` (`f99_assets`), tool:
`f99-gamedata`. Nothing from the game is ever executed; executables and scripts are never required,
extracted or resolved.

## Supported layouts

| Layout (`f99-gamedata detect`) | Recognised by | Typical source |
|---|---|---|
| `cd-tree` | `DATA/` (with `BE/` or `FE/`) + `Fifa99.exe` | mounted CD or a copy of it (upper-case names) |
| `installed-tree` | `FIFA99.EXE` + `data/` + `user/` | a Windows installation (lower-case names) |
| `data-tree` | `DATA/` only | output of `f99-gamedata extract-iso`, an overrides dir |
| `iso-image` | ISO9660 signature `CD001` at 0x8001, `DATA/BE/` inside | a disc image (`.iso`) |
| `zipped-iso` | ZIP containing a `*.iso` member with `DATA/BE/` | the ISO as distributed in a `.zip`; read as a stream, no unzip needed |
| `patch-1.1` | `patch.ini` + `fcdb.dbi` | official patch `fifa99patch.exe` unpacked with `7z x` |

Names are matched case-insensitively everywhere. Without an explicit path, the following are searched
(`f99-gamedata detect` with no argument): `~/Games` and two levels below it, every mount under
`/run/media/$USER` and `/media/$USER` (CD-ROMs), and `$XDG_DATA_HOME/fifa99-native/game`
(default `~/.local/share/fifa99-native/game`); `.iso`/`.zip` files directly inside these are checked too.

## How to supply the game

1. Easiest: insert/mount the CD, or point the game at the ISO/ZIP; to avoid needing the disc later,
   unpack the data once:
   `f99-gamedata extract-iso "FIFA 99 (Europe).iso" ~/.local/share/fifa99-native/game`
   (the `.zip` that contains the ISO works the same way).
2. Or copy an existing installation directory (with its `data/`) to one of the search locations.
3. Optional: unpack the official patch (`7z x fifa99patch.exe -opatch`) and pass that directory
   wherever a patch directory is accepted (`--patch`). An installation that already had the patch
   applied (like most installed copies) needs nothing extra.
4. Check: `f99-gamedata validate <path> [--patch <dir>]` — exit status 0 means playable.

`extract-iso` copies only the regular, non-executable files under `DATA/` (1422 files, 454 MB for the
Europe CD), writes them read/write for the owner and never executable, and rejects any entry whose
name is absolute, contains `..`, `.`, empty components, `\`, `:` or NUL, any symlink/device entry, and
anything whose resolved parent directory lies outside the destination. A new extraction is staged in
`<dest>.partial` and renamed to `<dest>` only when complete; an interrupted run resumes from the
staging directory; re-running on a finished destination rewrites only files whose size or mtime
differ (each through a temp file + rename). Progress is reported against the bytes read from the
image file.

## Validation manifest

`assets/src/europe_manifest.inc` lists every runtime data file of the Europe CD (`Base`, 1422 files:
all of `DATA/` except three developer `.BAT` scripts in `DATA/STADIUM/`) and the 25 data files of patch
1.1 (`Patch`) by canonical path, size and SHA-256 — hashes only, no content. It is regenerated with

    f99-gamedata manifest-gen <cd-root> <patch-dir> > assets/src/europe_manifest.inc

Each manifest path is classified as `ok` (equals the Base or Patch version), `missing`, `mismatch`
(known size, different bytes: damaged or modified) or `unknown-variant` (size matches no known version:
another edition, or a stub left by a "rip"). Paths are grouped into features:

| Feature | Paths | Required | Lost when damaged |
|---|---|---|---|
| frontend | `DATA/FE`, `FEART`, `POPUPS`, `PAUSE` | yes | menus |
| match | `DATA/BE`, `BEART`, `PLAYER`, `STADIUM` | yes | matches |
| database | `DATA/CMN` | yes | teams, players, text |
| commentary | `DATA/AUDIO/SPEECH` | no | match commentary |
| music | `DATA/AUDIO/MUSC` | no | music |
| crowd | `DATA/AUDIO/CHANTS`, `CRWD` | no | chants, ambience |
| sound-effects | `DATA/AUDIO/SFXS` | no | in-game effects |
| video | `DATA/VIDEO` | no | intro, credits, city videos |
| patch-1.1-pitches | `DATA/STADIUM/PITCHM*` | no | new pitch textures (CD textures used) |

An installation is *playable* when every required feature is intact. Results on the user-supplied
originals (`test_gamedata_original`):

| Source | Result |
|---|---|
| CD tree | Europe CD 1.0 — 1422 ok, the 10 patch pitches missing (expected) |
| CD tree + `--patch` | Europe CD 1.0 + patch 1.1 — 1432 ok |
| ZIP-wrapped ISO (+ `--patch`) | as above; extraction reproduces all 1422 CD `DATA/` hashes |
| installed rip | Europe CD 1.0 + patch 1.1, playable; speech `.STR`, music `.ASF` and video `.MAD` are 688–1664-byte stubs (`unknown-variant`) and `0.TXT` is missing, so commentary, music and video are unavailable |

## Layered file system (`f99::assets::Vfs`)

Game paths look like `DATA/BE/ANIM.BIG` (any case, `/` or `\`). Resolution order:

1. user overrides directory (`Layer::User`, a tree containing `DATA/`),
2. patch 1.1 (`Layer::Patch`: an unpacked patch directory mapped through its `patch.ini`, or a tree),
3. the game (`Layer::Base`: CD, installed or extracted tree).

Within one layer the most recently mounted root wins. Only `DATA/` is indexed, so executables outside
it are never visible. `ARCHIVE.BIG:member` reads a BIG member (`A.BIG:inner.big:member` for nested
archives; member names case-insensitive, `\` = `/`); `read(path, true)` additionally unpacks RefPack.
Whole BIG files that are themselves RefPack-packed are unpacked before parsing. Reads go through a
thread-safe LRU cache of whole files (default 64 MiB; one mutex, files larger than the cap are not
cached). Trees are indexed when mounted; mount everything before sharing the `Vfs` across threads.

`f99-gamedata resolve DATA/BE/ANIM.BIG:fronte --game <dir> [--patch <dir>] [--user <dir>] [--decompress] [--out f]`
shows which layer and file a path comes from.

## Patch 1.1 file mapping (from `patch.ini`)

The patch is a flat directory; `patch.ini` (patchit script, see `docs/reverse/PATCH_1_1.md`) copies
files with `file=<glob>,<dir relative to the install dir>` lines. The VFS and the manifest use the
lines whose destination is under `data\`; the exe, `voodoo2a.dll` (→ `thrash\`, Voodoo2 only),
`3ddata.dat` (→ `setup\`) and readmes are ignored.

| `patch.ini` line | Patch files | Game path |
|---|---|---|
| `file=fcdb*.dbi,data\cmn\fe` | `fcdb.dbi`, `fcdbpeng.dbi`, `fcdbpjap.dbi`, `fcdb_{brp,dut,eng,fre,ger,ita,jap,spa,swe}.dbi` | `DATA/CMN/FE/FCDB*.DBI` (replace) |
| `file=audsfx.w,data\cmn\aiaud` | `audsfx.w` | `DATA/CMN/AIAUD/AUDSFX.W` (replace) |
| `file=pitchm*.fsh,data\stadium` | `pitchm{c,h,r,s,w}{d,n}.fsh` | `DATA/STADIUM/PITCHM??.FSH` (new) |
| `file=adboard2.fsh,data\stadium` | `adboard2.fsh` | `DATA/STADIUM/ADBOARD2.FSH` (replace) |
| `file=legalscr.big,data\feart\legalscr` | `legalscr.big` | `DATA/FEART/LEGALSCR/LEGALSCR.BIG` (replace) |

## Tool summary

    f99-gamedata detect [<path>]
    f99-gamedata validate <path> [--patch <dir>] [--verbose]
    f99-gamedata extract-iso <iso-or-zip> <dest>
    f99-gamedata resolve <game-path> [--game <dir>] [--patch <dir>] [--user <dir>] [--decompress] [--out <file>]
    f99-gamedata manifest-gen <cd-root> <patch-dir>

Tests: `test_gamedata` (synthetic layouts, search, patch.ini, VFS layering/case/BIG/RefPack/cache/threads,
classification), `test_gamedata_iso` (hand-built ISO9660 + Rock Ridge image with traversal names and a
symlink, plain and inside a stored ZIP), `test_gamedata_original` (needs `-DF99_ORIGINALS_DIR=<workspace>`
laid out as in `docs/ENVIRONMENT.md`; writes `generated/gamedata/iso_extract`).
