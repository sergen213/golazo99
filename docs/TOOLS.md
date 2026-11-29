# Developer tools

All tools are built with the project (`cmake --build build`) into `build/tools/<dir>/f99-*`. They read
user-supplied original files and never modify them. Their outputs (PNG, GIF, JSON, WAV, …) are
derived from your copy of the game and must not be redistributed (docs/LEGAL.md).

| Tool | Purpose |
|---|---|
| `f99-inventory` | Recursive scan → JSON (path, size, SHA-256, magic, format, RefPack, BIG member tree) |
| `f99-extract` | Unpack BIG/VIV members, RefPack, FSH → PNG, FFN → PNG + JSON, DBI/FC*.BIN → JSON |
| `f99-gamedata` | Find, validate and unpack game data (docs/GAMEDATA.md) |
| `f99-asset-explorer` | List, preview (PNG / terminal) and version-compare assets (below) |
| `f99-dbexplorer` | Leagues, teams and players from FCDB.DBI plus the name tables, with validation |
| `f99-model-export` | PCMD models → glTF 2.0 (optionally with animation clips) and orthographic previews |
| `f99-anim-inspect` | Animation clips: list, decode, skeleton, rendered preview, compare (below) |
| `f99-audio-extract`, `f99-play` | Decode audio streams, banks and commentary to WAV; play one asset |
| `f99-commentary-sim` | Feed scripted match events through the match audio director |
| `f99-exeinfo` | PE inventory of FIFA99.EXE and the DLLs (static research only) |
| `f99-ui-render` | Composite front-end screens to PNG and emit the navigation graph |
| `f99-simrun`, `f99-sim-port` | Headless match runs; the port side of the exe-vs-port oracle |

## Asset explorer: `f99-asset-explorer`

```sh
f99-asset-explorer ls PATH
f99-asset-explorer view SPEC [--entry N|TAG] [--png OUT] [--term [--cols N]]
f99-asset-explorer diff A B [--overlay] [--by-name] [--json]
```

`SPEC` is a file or `ARCHIVE:MEMBER`, where the member is inside a BIG/VIV archive and matched
case-insensitively. RefPack-compressed files and members are unpacked first.

- **`ls`** lists either a directory or an archive's members. Each entry shows its size and the format
  identified from its magic bytes. It also flags the CD's `\0cRC` trailer and RefPack wrappers.
- **`view`** is the image preview. It handles FSH texture files (every entry, or one chosen with
  `--entry` by index or tag) and the glyph atlas of an FFN font.
  - `--png OUT` writes one image, or a contact sheet when several entries are selected.
  - `--term` (the default when no `--png` is given) prints a 24-bit ANSI preview. It uses half-block
    characters, so each character cell shows two pixels. Transparent texels are drawn over a grey
    checkerboard. `--cols` sets the width.
  - Palette and data records that hold no bitmap are listed but not drawn.
- **`diff`** is the version compare. A and B can be two install or CD trees, two files, or two
  archives.
  - Files are matched by case-insensitive relative path and compared by SHA-256. The output lists
    added, removed and changed files.
  - For a changed BIG/VIV archive it also lists the members that were added, removed or changed. Members
    are compared after RefPack decompression.
  - `--overlay` treats B as a patch laid over A, so files that exist only in A are not reported.
  - `--by-name` matches files by name instead of path. Use it to compare a flat patch folder against
    the CD tree.

Example: the official 1.1 patch folder against the CD.

```sh
f99-asset-explorer diff "$F99_GAME_DIR" generated/patch_official --overlay --by-name
# … changed FIFA99.EXE 1043456 -> 1801728, added PITCHM*.FSH (10), changed FCDB_*.DBI,
#   changed LEGALSCR.BIG with member LEGALSCR.FSH changed …
# 0 identical, 19 added, 0 removed, 19 changed
```

## Animation inspector: `f99-anim-inspect`

```sh
f99-anim-inspect list ARCHIVE                       # clips: size, keys, ticks, flags, channels, foot contacts
f99-anim-inspect describe ARCHIVE:CLIP              # header and per-channel ranges and roles
f99-anim-inspect json ARCHIVE:CLIP                  # decoded keys
f99-anim-inspect skeleton MODEL ARCHIVE:CLIP [KEY] [--json]
f99-anim-inspect render MODEL ARCHIVE:CLIP --out FILE.png|FILE.gif [--compare ARCHIVE:CLIP2]
                        [--size PX] [--fps N] [--frames N]
f99-anim-inspect compare MODEL ARCHIVE:CLIP_A ARCHIVE:CLIP_B [--json]
```

`MODEL` is a player PCMD, for example `DATA/PLAYER/MODELS/HMLSH.BIG:hig.xxx`. The rig supplies the static
bone offsets. Clips are in `DATA/CMN/AI/MOAI.VIV` and `DATA/BE/ANIM.BIG`. Only clips with the player
layout (80 channels: 5 triplets and 14 quaternions) can be posed. Docs: docs/formats/ANIM.md.

- **`render`** draws the posed 15-joint skeleton as a stick figure. It shows a front view (x/y) and a
  side view (z/y), with the ground line at the lowest joint. The bounds are shared by every frame, so
  root motion stays visible.
  - A `.gif` output gets every key as an animated, looping frame, at `--fps` (default 15).
  - A `.png` output gets a contact sheet of up to `--frames` keys (default 24), sampled evenly.
  - `--compare` overlays a second clip in red with blue joints. It is sampled at the same normalised
    time (nearest key), so clips of different lengths line up start to end.
- **`compare`** reports:
  - the header differences;
  - the world joint position error at each normalised-time sample, as a mean, the maximum, the worst
    joint and the worst sample, plus per-joint maximum and mean;
  - when both clips have the same channel layout, the maximum `|A − B|` of every decoded channel.
  A clip compared with itself reports `identical keys` with zero error.

```sh
M="$F99_GAME_DIR/DATA/PLAYER/MODELS/HMLSH.BIG:hig.xxx"; V="$F99_GAME_DIR/DATA/CMN/AI/MOAI.VIV"
f99-anim-inspect render "$M" "$V:AASNKA8" --out aasnka8.gif
f99-anim-inspect render "$M" "$V:AASNKA8" --out cmp.png --compare "$V:AASNJC1"
f99-anim-inspect compare "$M" "$V:AASNKA8" "$V:AASNJC1"
```

The renderer is a preview of the decoded pose data. It is not the game's renderer: the skinned,
textured in-game player is the match renderer's job (docs/MATCH_RENDERING.md), and
`f99-model-export --anim` produces textured glTF.

## Model packs

`fifa99-launcher --import-model FILE` turns a rigged `.glb`/`.gltf` into a model pack in the user's models folder;
`tools/models/fifa2001-referee.py <disc>` builds the FIFA 2001 referee pack that release packages ship. See
[MODELS.md](MODELS.md).

## Tests

The tests are in `tests/tools.cmake`.

- `test_tools` runs on synthetic data:
  - The GIF encoder's output is decoded back by an independent LZW decoder in the test.
  - It also covers the ANSI preview, the contact sheet, the line raster, and a tree and BIG member
    diff over temporary directories.
  - With `F99_GAME_DIR` and `F99_ORIGINALS_DIR` set, it also compares the CD against the official
    patch folder.
- The `tool_*` tests run the two command-line tools against original files. They are only registered
  when `F99_GAME_DIR` is set at configure time.
