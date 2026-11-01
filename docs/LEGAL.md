# Legal and preservation boundaries

* FIFA 99 is © 1998 Electronic Arts. Its executable, data, music, commentary, logos, team and
  player data are copyrighted. "Abandonware" status does not make them public domain.
* This repository contains only independently written code, documentation of file formats
  derived from analysis, and synthetic test fixtures built in test code.
* Never commit original files (the `.gitignore` blocks common original extensions).
* The CD executable is protected (Petite-packed + CD check). This project does **not** unpack or
  circumvent that protection. Static analysis uses an already-unpacked installed executable
  supplied by the user; the native engine never needs any executable at runtime.
* Releases ship the engine and tools only; users point them at their own game files.
