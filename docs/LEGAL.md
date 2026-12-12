# Legal and preservation boundaries

* FIFA 99 is © 1998 Electronic Arts. Its executable, data, music, commentary, video, logos, team and
  player data are copyrighted. "Abandonware" status does not make them public domain.
* This repository contains independently written code, documentation of file formats and of the
  executable's behaviour derived from analysis (with addresses as evidence), and synthetic test
  fixtures built in test code.
* Where exact behaviour depends on them, numeric constant tables are transcribed from the executable
  (`*_tables.inc`, `exe_tables.inc`, `competition_exe.inc`, `aiaud_tables.inc`: numbers only, each file
  names its generator script and the executable's hash). No text, image, audio, video, model, animation
  or database content of the game is committed to this repository. `assets/src/europe_manifest.inc` holds only paths, sizes
  and SHA-256 hashes used to validate the user's copy.
* Never commit original files or renders of them (screenshots, match shots, audio captures). The
  `.gitignore` blocks common original extensions and root-level images/audio, and CI
  (`.github/scripts/no-original-assets.sh`) scans the checkout **and the whole history** for original
  file types, images/audio outside `packaging/icons` and any blob above 1 MiB. The project icon is
  original artwork (CC0) and contains no EA material.
* The CD executable is protected (Petite-packed + CD check). This project does **not** unpack or
  circumvent that protection. Static analysis uses an already-unpacked installed executable supplied
  by the user; the native engine never needs or reads any executable at run time.
* **The project grants no rights to redistribute game files.** In particular, the eleven meshes and textures
  extracted from FIFA 2001 (© 2000 Electronic Arts) are not project artwork. Older local 0.10.0
  archives included them; do not redistribute those archives. Generating the pack locally does not
  establish redistribution rights. Where permitted, users can import their own `model.ini` or glTF
  through the launcher ([MODELS.md](MODELS.md)). A third-party pack needs its own permission.
* The only project artwork and rigs installed from the source asset directories are the project
  icon (including its Windows rendering) and the ten project lighting presets. Their reviewed
  SHA-256 hashes are in `packaging/assets.sha256`. Do not add imports to that manifest.

## Licences of the release packages

* The project's own code — engine, launcher, tools, scripts and documentation — is licensed under the
  **GNU General Public License, version 3 or later** (`SPDX-License-Identifier: GPL-3.0-or-later`; full
  text in `LICENSE`, installed to `usr/share/licenses/fifa99-native/LICENSE`). The original FIFA 99
  game assets and executable are © Electronic Arts and are not covered by this licence.
* **Restored menu and match artwork is proprietary, not GPL.** The 0.12.3 archive and packages
  include layers for the licensing, title and Match Select screens, menu photos and sprites,
  stadium advertising boards and match HUD graphics derived from FIFA 99 imagery. GPT Image 2
  restoration and extensions, publication and matching `packaging/menus.sha256` hashes do not
  establish redistribution rights. Obtain permission from the rights holders before redistributing
  this artwork or packages containing it.
* Statically linked AMD FidelityFX SDK and Jolt Physics, and the GLM headers, use MIT terms. Their
  notices are installed under `FidelityFX-SDK/`, `JoltPhysics/` and `GLM/` alongside `LICENSE`.
* Bundled libraries (including Qt plugins) are replaceable files under `usr/lib`, `usr/plugins`
  or Windows `usr/bin`. The adjacent `third-party/libraries.json` maps paths and SHA-256 hashes
  to package versions, package licence declarations, upstream references and notice directories.
  Use the build distribution's matching source packages and build recipes, not just upstream HEAD:
  [Arch](https://gitlab.archlinux.org/archlinux/packaging/packages),
  [CachyOS](https://github.com/CachyOS/CachyOS-PKGBUILDS) or
  [MSYS2](https://github.com/msys2/MINGW-packages). The Windows setup wrapper uses NSIS (including
  its LZMA module); see `third-party/nsis/`. For the AppImage runtime see `third-party/AppImage.txt`.
* Package declarations can cover more than the shipped library. The [LZ4 library](https://github.com/lz4/lz4/blob/v1.11.1/lib/LICENSE)
  uses BSD-2-Clause, distinct from the CLI. [OpenAL Soft](https://github.com/kcat/openal-soft/blob/1.25.2/COPYING)
  supplies the GNU Library GPL v2 text; the local MSYS2 package instead declares GPL-2.0-or-later.
  Resolve that discrepancy before distribution. Windows FFmpeg is built from source with a limited
  decoder selection (LGPL-2.1-or-later), not the host Arch FFmpeg build.
* **Bundled dependency review remains open.** The 0.11.0 GitHub release includes Linux and
  Windows bundles as well as a native Arch package that depends on system libraries.
  This inventory is not legal clearance or a source offer. Before distributing
  bundles, secure and archive reproducible, authenticated build inputs, provide corresponding
  source and build instructions for the shipped versions, and review licence compatibility including
  the AppImage runtime's static dependencies and the Linux distribution's FFmpeg codec closure.
  The audited Arch-family metadata listed FFmpeg as GPL-3.0-only but x264 and Xvid as GPL-2.0-only.
  Do not infer compatibility from a successful build or a matching checksum.
