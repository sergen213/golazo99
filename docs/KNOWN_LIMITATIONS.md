# Known limitations (0.2.0)

Derived from [STATUS.md](STATUS.md) and the 0.2.0 release checks; details in the linked area docs.

## Game

* **Network play** — UDP only: the original serial null-modem and TAPI modem links are not supported
  (MLTIPLYR shows the original failure box). No NAT traversal: on the Internet the host needs a
  reachable address ([NETWORK_PROTOCOL.md](NETWORK_PROTOCOL.md)). The launcher's Network page starts a
  friendly directly; the in-game MLTIPLYR lobby (browse, host/join, chat) is the full path.
* **Front end** — results/charts layouts, some team-management row formatters and knockout bracket
  scrolling are incomplete ([FRONTEND.md](FRONTEND.md)).
* **Simulation** — byte-identical to the executable in every oracle run, except one known long-match
  divergence (teams 0/1, seed 9, 45-minute halves, tick 84107) ([SIMULATION_STATUS.md](SIMULATION_STATUS.md)).
* **Cut-scenes** — the fade cut 0x41BC50 of triggers 0xC/0x21/0x24/0x30 is not ported; those
  transitions cut without the original fade, and an offscreen capture taken during such a transition
  may be black ([REPLAY_CUTSCENES.md](REPLAY_CUTSCENES.md)).
* **Presentation** — weather particles, floodlight flares, shadow detail levels 0/1, crowd chants and
  the grass tint are not implemented.
* **Match audio data** — commentary decides part of the sim state (the speech player's busy time comes
  from the real stream lengths, as in the executable), so an install with stub or missing speech files
  (e.g. the RIP version) plays a different match from the full CD for the same seed. `--no-audio` or no
  audio device does not change the match ([MATCH_AUDIO.md](MATCH_AUDIO.md#data)).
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
* The AppStream metadata has no homepage URL (no public repository yet).
* CI formats only the files listed in `.github/clang-format-files.txt` and runs clang-tidy on the
  non-port modules; the exact-port modules (simulation, gameplay, ui, presentation) are excluded
  ([TESTING.md](TESTING.md)).
