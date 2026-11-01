# Contributing

* Never commit original FIFA 99 files (executables, BIG/FSH/audio/video/database). CI rejects them.
* Every format claim in `docs/formats/` carries a confidence level (confirmed / strong
  hypothesis / unverified) and the evidence (samples, executable addresses).
* Function names in `reverse/ghidra/names.csv` need evidence in the `evidence` column.
* Gameplay constants must cite their source (executable address or measured observation);
  no invented tuning values.
* Tests: synthetic fixtures built in code; checks against original files use `gameDirOrSkip()`.
* Format with `clang-format` (config in repo). Build with `-Wall -Wextra -Wpedantic` clean.
