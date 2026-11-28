# Known limitations (0.3.0)

Derived from [STATUS.md](STATUS.md) and the 0.2.0 release checks; details in the linked area docs.

## Game

* **Network play** — UDP only: the original serial null-modem and TAPI modem links are not supported
  (MLTIPLYR shows the original failure box). No NAT traversal: on the Internet the host needs a
  reachable address ([NETWORK_PROTOCOL.md](NETWORK_PROTOCOL.md)). The launcher's Network page starts a
  friendly directly; the in-game MLTIPLYR lobby (browse, host/join, chat) is the full path.
* **Grass and kit tint** — in 3D the grass and kit colours look bluer than the Wine capture of the
  original, although every traced step matches ([MATCH_RENDERING.md](MATCH_RENDERING.md) "Grass tint").
* **Match audio data** — commentary decides part of the sim state (the speech player's busy time comes
  from the real stream lengths, as in the executable), so an install with stub or missing speech files
  (e.g. the RIP version) plays a different match from the full CD for the same seed. `--no-audio` or no
  audio device does not change the match ([MATCH_AUDIO.md](MATCH_AUDIO.md#data)).
* **Performance** — profiled on one machine (RX 7900 XTX, RADV): per frame, whole 90-minute matches,
  extra time / shoot-outs, network lockstep, replays and the front end ([PERFORMANCE.md](PERFORMANCE.md)).
* **Long sessions in the Original presentation** — textures are kept for the session and the renderer holds
  4095 of them. A match between two teams not seen before adds about 900 kit pages there (the Enhanced
  presentation at most 167), so after a handful of such matches in one sitting the next one cannot load:
  restart the game ([MATCH_RENDERING.md](MATCH_RENDERING.md)).
* **Editions** — only the Europe CD 1.0 (+ patch 1.1) is known to Validate; other regional editions
  are untested.

## Packages and platforms

* Built and tested only on Arch-based systems with an AMD GPU (RADV); see
  [COMPATIBILITY.md](COMPATIBILITY.md). The packages need glibc ≥ 2.44.
* Local multiplayer with several physical gamepads and network play between two physical machines
  were exercised through automated tests (scripted pad words, two processes on one host), not in a
  hands-on session ([GAMEPLAY_VALIDATION.md](GAMEPLAY_VALIDATION.md)).
* The AppStream metadata has no homepage URL (no public repository yet).
* CI formats only the files listed in `.github/clang-format-files.txt` and runs clang-tidy on the
  non-port modules; the exact-port modules (simulation, gameplay, ui, presentation) are excluded
  ([TESTING.md](TESTING.md)).
