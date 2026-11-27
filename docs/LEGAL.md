# Legal and preservation boundaries

* FIFA 99 is © 1998 Electronic Arts. Its executable, data, music, commentary, video, logos, team and
  player data are copyrighted. "Abandonware" status does not make them public domain.
* This repository contains independently written code, documentation of file formats and of the
  executable's behaviour derived from analysis (with addresses as evidence), and synthetic test
  fixtures built in test code.
* Where exact behaviour depends on them, numeric constant tables are transcribed from the executable
  (`*_tables.inc`, `exe_tables.inc`, `competition_exe.inc`, `aiaud_tables.inc`: numbers only, each file
  names its generator script and the executable's hash). No text, image, audio, video, model, animation
  or database content of the game is included. `assets/src/europe_manifest.inc` holds only paths, sizes
  and SHA-256 hashes used to validate the user's copy.
* Never commit original files or renders of them (screenshots, match shots, audio captures). The
  `.gitignore` blocks common original extensions and root-level images/audio, and CI
  (`.github/scripts/no-original-assets.sh`) scans the checkout **and the whole history** for original
  file types, images/audio outside `packaging/icons` and any blob above 1 MiB. The project icon is
  original artwork (CC0) and contains no EA material.
* The CD executable is protected (Petite-packed + CD check). This project does **not** unpack or
  circumvent that protection. Static analysis uses an already-unpacked installed executable supplied
  by the user; the native engine never needs or reads any executable at run time.
* Releases ship the engine, the launcher and their libraries only (`packaging/linux/deploy.sh` refuses
  to package original files); users point them at their own game files.

## Licences of the release packages

* The project's own code has no licence file yet (`LicenseRef-fifa99-native` in the PKGBUILD): all
  rights reserved by its contributors until one is chosen.
* The AppImage and the portable archive bundle third-party libraries, listed with their licence texts
  in `usr/share/licenses/fifa99-native/third-party/` (SDL3 zlib, OpenAL Soft LGPL-2.1+, libarchive
  BSD-2, OpenSSL Apache-2.0, Qt 6 LGPL-3.0, FFmpeg). The FFmpeg libraries bundled from the build
  distribution (Arch Linux) are a GPL-3.0-only build (`--enable-gpl`); distributing them linked to
  `fifa99` puts the binary packages under the GPL's terms. Before a public release either choose a
  GPL-3.0-compatible licence for the project, or build the packages against an LGPL-only FFmpeg
  (or with `-DF99_WITH_FFMPEG=OFF`, which disables front-end video only).
