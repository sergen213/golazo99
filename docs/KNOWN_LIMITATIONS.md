# Known limitations (0.2.0)

Derived from [STATUS.md](STATUS.md) and the 0.2.0 release checks; details in the linked area docs.

## Game

* **Network play from the menus** — the front end's MLTIPLYR lobby is being ported; network matches are
  started from the launcher's Network page or with `fifa99 --scene match --net-host | --net-join`
  (a friendly between FCDB teams; options come from the host). No NAT traversal
  ([NETWORK_PROTOCOL.md](NETWORK_PROTOCOL.md)).
* **Front end** — results/charts layouts, some team-management row formatters and knockout bracket
  scrolling are incomplete ([FRONTEND.md](FRONTEND.md)).
* **Simulation** — byte-identical to the executable in every oracle run, except one known long-match
  divergence (teams 0/1, seed 9, 45-minute halves, tick 84107) ([SIMULATION_STATUS.md](SIMULATION_STATUS.md)).
* **Cut-scenes** — the fade cut 0x41BC50 of triggers 0xC/0x21/0x24/0x30 is not ported; those
  transitions cut without the original fade, and an offscreen capture taken during such a transition
  may be black ([REPLAY_CUTSCENES.md](REPLAY_CUTSCENES.md)).
* **Presentation** — weather particles, floodlight flares, shadow detail levels 0/1, crowd chants and
  the grass tint are not implemented.
* **Performance** — profiled per frame on one machine; full-match, network and replay performance are
  not profiled ([PERFORMANCE.md](PERFORMANCE.md)).
* **Editions** — only the Europe CD 1.0 (+ patch 1.1) is known to Validate; other regional editions
  are untested.

## Packages and platforms

* Built and tested only on Arch-based systems with an AMD GPU (RADV); see
  [COMPATIBILITY.md](COMPATIBILITY.md). The binaries need glibc ≥ 2.43.
* Local multiplayer with several physical gamepads and network play between two physical machines
  were exercised through automated tests (scripted pad words, two processes on one host), not in a
  hands-on session ([GAMEPLAY_VALIDATION.md](GAMEPLAY_VALIDATION.md)).
* No project licence has been chosen yet, and the packages bundle the distribution's GPL-3.0-only
  FFmpeg build ([LEGAL.md](LEGAL.md)). The AppStream metadata has no homepage URL (no public repository).
* CI formats only the files listed in `.github/clang-format-files.txt` and runs clang-tidy on the
  non-port modules; the exact-port modules (simulation, gameplay, ui, presentation) are excluded
  ([TESTING.md](TESTING.md)).
