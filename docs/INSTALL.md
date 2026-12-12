# Installing and running FIFA 99 Native

FIFA 99 Native runs EA Sports' FIFA 99 (1998) natively on Linux and Windows. **You need your own
FIFA 99 CD (Europe edition), disc image or installation.** The packages include restored menu
and match artwork, not original disc files. The original executable is never run.

## 1. Install

[Golazo99 0.12.3 on GitHub](https://github.com/sergen213/golazo99/releases/tag/v0.12.3)
includes the Linux AppImage and portable `.tar.gz`, the Windows installer (`setup.exe`)
and portable `.zip`, and `SHA256SUMS`.

For a release download, check the exact filename against `SHA256SUMS` from the same trusted release
before running it. On Linux, use `sha256sum golazo99-<ver>-x86_64.AppImage`; on Windows use
`Get-FileHash .\golazo99-<ver>-windows-x64-setup.exe -Algorithm SHA256` with the real version.
The checksum detects a damaged download, not a compromised release source.

| Package | How |
|---|---|
| AppImage (recommended) | download `golazo99-<ver>-x86_64.AppImage`, `chmod +x` it, run it: **Golazo99 Setup** opens. Choose your game files (CD or a copy, Windows installation, ISO or ZIP) and a folder (default `~/.local/share/golazo99`); Setup installs the game and launcher there, copies an image's DATA files into `game/` (folders are used in place), sets the game files in the settings and adds **Golazo99** to the application menu (optionally to the desktop). The installed launcher updates itself from the **Updates** page (previous version kept: **Roll back**). Once installed, running the AppImage again just opens the installed launcher; `./…AppImage --setup` opens Setup anyway (repair, **Run without installing**), and **Uninstall…** is on the launcher's **Updates** page. `./…AppImage --launcher` opens the launcher, `./…AppImage fifa99 [flags]` the game. Without FUSE: add `--appimage-extract-and-run`. Headless: `./…AppImage --install SOURCE [--dest DIR] [--no-desktop-shortcut]`, `--uninstall [DIR]`. |
| Portable archive | `tar xzf golazo99-<ver>-x86_64.tar.gz`, then `./golazo99-<ver>-x86_64/fifa99-launcher` (or `./fifa99` for the game). The folder can be moved anywhere. |
| Arch Linux | `cd packaging/arch && makepkg -si` (builds from git; set `F99_SOURCE` to another clone/URL). |
| Windows installer (recommended on Windows) | download and run `golazo99-<ver>-windows-x64-setup.exe`: the same **Golazo99 Setup** opens and installs for your user account, no administrator rights (default `%LOCALAPPDATA%\Programs\Golazo99`; an image's DATA files go to its `game\`). It adds **Golazo99** to the Start menu (optionally the desktop) and to **Settings → Apps** (uninstall there or with **Uninstall…** on the launcher's **Updates** page); running the setup file again once installed just opens the launcher (`--setup` opens Setup anyway); the launcher updates itself as on Linux (`current` is a directory junction to the active version). Headless: `golazo99-setup.exe --install SOURCE [--dest DIR] [--no-desktop-shortcut]`, `--uninstall [DIR]`. |
| Windows zip | unzip `golazo99-<ver>-windows-x64.zip` anywhere and run `usr\bin\fifa99-launcher.exe` (or `usr\bin\fifa99.exe`); `usr\bin\golazo99-setup.exe` installs from there. |
| From source | `cmake -S . -B build -G Ninja && cmake --build build && sudo cmake --install build` |

Requirements: x86-64 Linux with a Vulkan 1.3 driver (Mesa RADV/ANV, NVIDIA) and the system Vulkan
loader (`vulkan-icd-loader` / `libvulkan1`). The AppImage and the archive bundle SDL3, OpenAL Soft,
libarchive, FFmpeg (front-end video) and Qt 6, but always use the host's Vulkan loader and GPU driver.
They are built on a current distribution; very old glibc versions cannot run them (build from source
instead). Windows: 64-bit Windows 10 (1903) or 11 with a Vulkan 1.3 GPU driver (current AMD, NVIDIA and
Intel drivers); the packages bundle the same libraries and use the driver's `vulkan-1.dll`. Settings live in
`%APPDATA%\fifa99-native`, saves, logs and extracted game files in `%LOCALAPPDATA%\fifa99-native`; allow
`fifa99.exe` through Windows Firewall to host network games. Hardware and distribution notes:
[COMPATIBILITY.md](COMPATIBILITY.md).

### Updating an installed copy

Use **Updates → Update and restart**. Quit the game first. The launcher checks the download's
SHA-256 before installing and keeps the previous program version for **Roll back**. This changes
the program, not the contents of your save files. Use **Saves → Back up now** before upgrading.
A portable archive is not a managed installation: keep the old directory and unpack the new
version separately. An AppImage used without installing replaces itself and has no managed rollback.

**Models are local imports.** Releases from 0.11.0 do not include the optional FIFA 2001 pack.
An existing user import stays in `~/.local/share/fifa99-native/models/` or
`%LOCALAPPDATA%\fifa99-native\models\`. To use a pack from your own files, import `model.ini`
on **Models** ([MODELS.md](MODELS.md)); otherwise the game uses FIFA 99's officials. Do not
store personal files in `versions/`: updates replace old program versions. Keep custom lighting
under `~/.config/fifa99-native/lighting/` or the equivalent Windows settings directory.
Uninstall removes Setup's extracted `game/` copy and program files, not referenced source
folders, imported models, settings or saves.

## 2. Supply the game files

Start **FIFA 99 Native Launcher** (`fifa99-launcher`) and open **Game files**:

* **Auto-detect** searches `~/Games` (two levels), mounted media under `/run/media/$USER` and
  `/media/$USER`, and `~/.local/share/fifa99-native/game`.
* **Add folder…** — a CD (or a copy of it: `DATA/` + `Fifa99.exe`), or a Windows installation
  (`FIFA99.EXE` + `data/` + `user/`).
* **Add ISO/ZIP…** — a disc image (`.iso`) or a `.zip` that contains one. The game needs a folder,
  so select the image and press **Extract ISO…**: only the regular, non-executable files under
  `DATA/` (about 450 MB) are copied to `~/.local/share/fifa99-native/game` with a progress bar; unsafe
  names are rejected, an interrupted extraction resumes, and the extracted folder replaces the image
  in the list. The original image is not modified.
* **Patch 1.1 (optional)** — unpack the official `fifa99patch.exe` with `7z x fifa99patch.exe -opatch`
  and select that folder. Installations that already had the patch need nothing.
* **Language** — English, Français, Deutsch, Español, Italiano, Nederlands, Português, Svenska: selects
  `DATA/CMN/FE/FC<lang>.BIN` and `FCDB_<lang>.DBI` from the CD.
* **Validate** hashes every data file against the Europe CD 1.0 / patch 1.1 manifest and shows, per
  feature (front end, match, database, commentary, music, crowd, sound effects, video, patch pitches),
  how many files are intact and what is lost without them. *Playable* means every required feature
  is intact. Ripped copies usually lack commentary, music and video.

The first folder in the list that exists is the one the game uses (**Move up** to change the order).

### Enhanced menu artwork

Select **Enhanced** on the Graphics page. Restored artwork is built in across the menus,
including team selection, Options, pause and replay, and for stadium advertising boards
and the match HUD. Menu photos extend to fit the screen while controls stay centred.
Leave **High-resolution menus and text** on for sharper controls and text. Turning it off
does not disable the artwork. **Original** mode uses the game's own graphics.

To replace individual PNGs, keep the [names and dimensions](RENDERER.md#enhanced-menu-artwork)
in `LEGALSCR`, `TITLE`, `MATCHSEL` (English screens), `STADIUM` or `HUD` under:

- Linux: `~/.local/share/fifa99-native/ui/` (or `$XDG_DATA_HOME/fifa99-native/ui/` if set)
- Windows: `%LOCALAPPDATA%\fifa99-native\ui\`

Restart the game after changing overrides. Each missing or invalid PNG falls back to its
bundled layer. Existing local packs still take priority; move them out of `ui/` to use only
the built-in artwork. The shared `SCENES` and `SPRITES` folders are bundle-only.

## 3. Launcher pages

| Page | What it does |
|---|---|
| Graphics | presentation (*original*: 640×480 3D, pixel-exact 4:3; *enhanced*: native resolution, widescreen), resolution, aspect (auto, 4:3, 16:9, 16:10, 21:9), windowed/borderless/fullscreen, vsync, frame limit (off, 30–240 fps); original only: scaling filter (nearest, integer, sharp bilinear, CRT); enhanced only: MSAA (off/2×/4×/8×), render scale 50–200 % (> 100 % = supersampling), FXAA, texture filtering (nearest/bilinear/trilinear/anisotropic 2–16×), soft player and ball shadows with shadow-map resolution, HUD scale 50–200 %, HUD in the widescreen corners, high-resolution menus and text; Vulkan device (by name; listed with driver), validation layers |
| Models | the referee model: FIFA 99's or a model pack, with a 3D viewer (drag to turn, wheel to zoom) and kit variants; **Import model…** turns a rigged glTF model (`.glb`/`.gltf`) into a pack, **Remove** deletes an imported one. See [MODELS.md](MODELS.md) |
| Audio | master, music, sound effects, commentary and crowd volumes; OpenAL output device |
| Controls | per device: keyboard, "Gamepad (any)" and each connected pad (by SDL GUID; hot-plug is detected live). Select an action, **Bind…** (replace) or **Add input…**, then press the key / button / stick direction. **Clear** unbinds, **Reset** restores the defaults below. Several devices may play on the same side (local multiplayer: choose the sides on the game's controller screen) |
| Network | **Start network match**: host (UDP port, number of machines 2–8, home and away team) or join (`lan` = find a host by broadcast, or an address/name with optional `:port`); sides of this machine's controllers (`h`/`a`, comma-separated, keyboard first) and machine name. See [NETWORK_PROTOCOL.md](NETWORK_PROTOCOL.md) |
| Saves | lists the game's files in `~/.local/share/fifa99-native`: `saves/game####.f99s` (saved games), `options.sav`, `user/` (highlights `replay##.sav`, `default.sav`, edited teams/transfers `*.db`, multiplayer `mltset.dat`/`mltdir.dat`). **Import original saves…** reads an original installation's `USER` folder: `OPTIONS.SAV` goes through the original options loader, `GAME####.SAV` is converted into the native slot of the same number (needs the game files), highlights, default teams, the team-management tables and the multiplayer settings are copied (their format is unchanged); the originals are only read. **Back up now** / **Restore** keep timestamped copies in `~/.local/share/fifa99-native/save-backups` (the current files are backed up before every import or restore) |
| Logs | the game's logs in `~/.local/state/fifa99-native/logs` (one per **Play**), with Copy / Open folder |
| Troubleshooting | launcher, SDL, Qt and Vulkan versions, every GPU with driver name/version, OpenAL devices, settings problems, configured game paths and the features missing at the last validation; **Copy diagnostics** for bug reports |

**Play** saves the settings and starts `fifa99` (next to the launcher, else from `PATH`) at the front end
(`--scene frontend`). For a direct match use **Start network match** on the Network page. Its
output goes to a new log file and the exit status appears in the status bar. All game modes
(friendly, Golden Goal, Training, seasons, Dream League) and the network lobby (Multiplayer) are
chosen in the game's menus.

Headless: `fifa99-launcher --validate [GAME-DIR|ISO]` (exit 0 = playable), `--self-test`,
`--import-model FILE` (prints the pack id), `--screenshot-pages DIR`, `--page NAME`.

Default controls (original manual):

| Action | Keyboard | Gamepad (Gravis Gamepad Pro layout) |
|---|---|---|
| Move | arrow keys | D-pad, left stick |
| Pass / switch player | S | A (south) |
| Shoot / tackle | D | B (east) |
| Speed burst | W | Y (north) |
| Lob / slide tackle | A | X (west) |
| Evade tackle / foul | Q | L1 |
| Through pass | E | R1 |
| Skill mode 1 / 2 | Ctrl / Alt | L2 / R2 |
| In-game management | Space | Back (Select) |
| Tactics: offside trap, attacking press, through-ball run, wing-back run | C, V, X, Z | unbound |
| Pause | Esc | Start |

## 4. Settings file

`~/.config/fifa99-native/settings.ini` (`$XDG_CONFIG_HOME`; `$F99_CONFIG` overrides the path). The
launcher writes it atomically; it can also be edited by hand:

```ini
[meta]
version = 1
[game]
data = /home/me/.local/share/fifa99-native/game   ; may repeat, first usable folder wins
patch = /home/me/fifa99patch
language = de                                     ; en fr de es it nl pt sv
[graphics]
presentation = enhanced     ; original | enhanced
resolution = 1920x1080      ; WxH | desktop
aspect = auto               ; auto | 4:3 | 16:9 | 16:10 | 21:9
window = borderless         ; windowed | borderless | fullscreen
vsync = true
msaa = 4                    ; 1 | 2 | 4 | 8
filter = anisotropic        ; nearest | bilinear | linear (trilinear) | anisotropic
anisotropy = 16             ; 2..16
fps_limit = 0               ; 0 = off
render_scale = 1            ; 0.5..2.0 (enhanced; > 1 = supersampling)
post_aa = off               ; off | fxaa
shadows = true              ; enhanced soft shadows
shadow_resolution = 2048    ; 1024 | 2048 | 4096
hud_scale = 100             ; 50..200 %
hud_anchor = true           ; widescreen HUD in the corners
ui_upscale = true           ; scale menu controls and text; does not switch off restored artwork
referee_model = fifa99      ; fifa99 | a model pack id, e.g. fifa2001-referee (launcher Models page, MODELS.md)
output_filter = nearest     ; original presentation: nearest | integer | sharp | crt
device =                    ; Vulkan device name or pipelineCacheUUID, empty = automatic
validation = false
[audio]
master = 100                ; 0..100, also music sfx commentary crowd
device =                    ; OpenAL device, empty = default
[controls.keyboard]
pass = S                    ; SDL key names, comma-separated
[controls.gamepad]
pass = a                    ; SDL buttons, lefttrigger/righttrigger, axis directions (leftx-, lefty+)
[gameplay]
; passed through to the game options untouched
[network]
; launcher only (Network page): mode = off|host|join, address, port, machines, home, away, sides, name
```

Unknown sections and keys are kept when the launcher saves (comments are not). Invalid values are
reported (launcher status bar, Troubleshooting, the game's log) and replaced by their defaults.
Files without `[meta] version` are migrated (`[game] game_dir` becomes `data`).

The game reads the same file at startup; its command-line flags win over it
(`fifa99 --help`: `--game-dir`, `--mode`, `--aspect`, `--fullscreen`/`--windowed`, `--msaa`, `--render-scale`,
`--aa`, `--filter`, `--shadows`, `--hud-scale`, `--output-filter`, `--fps-limit`, `--width/--height`,
`--vk-validation`, network `--net-*`; `F99_GAME_DIR` overrides `[game] data`). Without `--scene` the game
starts the front end.

## 5. Troubleshooting

* **"No Vulkan device" / the game exits at start** — install the Vulkan driver for your GPU
  (Mesa `vulkan-radeon`/`vulkan-intel`, or the NVIDIA driver) and the loader; the Troubleshooting page
  must list your GPU.
* **"original game directory not set"** — add a game folder on Game files (an ISO/ZIP must be
  extracted first).
* **Not playable** — Validate shows which required feature is damaged; copy the files again from
  the CD.
* **AppImage does not start** — use `--appimage-extract-and-run`, or the portable archive.
* **Launcher window on Wayland** — the bundled Qt includes the Wayland and X11 platforms;
  `QT_QPA_PLATFORM=xcb` forces X11.
* **Headless check** — `fifa99-launcher --self-test` validates the settings round trip and game
  detection without a window (exit status 0 = pass) and prints the diagnostics.

When reporting a bug, attach **Copy diagnostics** and the latest log.
