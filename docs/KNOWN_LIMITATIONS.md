# Known limitations — 0.11.0 development

## Original behavior and deliberate differences

* The European CD and 1.1 executable are the reference. Other regional editions, translations and patch combinations need independent comparisons. Passing a finite set of recorded inputs does not establish universal parity.
* [Commentary decisions](MATCH_AUDIO.md) depend on the durations of the original speech streams. A partial installation with stub or missing speech can change a seeded match. Disabling output with `--no-audio` is not equivalent to removing the files. Use matching complete installations for multiplayer.
* [Original](MATCH_RENDERING.md) targets the 640×480 renderer. Grass and kit colours still need comparison against original hardware, not only Wine's RGB565 output. Correcting player prelight arithmetic does not establish a grass-colour match. The original draw list has one referee and no separate linesmen.
* [Jolt](PHYSICS.md) contacts intentionally differ from Original. Game logic stays at 30 Hz and authoritative flight at 60 Hz. Higher-rate sampling is not a selectable alternative simulation. Legacy highlights lack angular velocity; displayed spin cannot reconstruct the exact trajectory history. Saved scoreboard time uses the playback setup's period and half length.

## Network, controls and graphics

* [UDP multiplayer](NETWORK_PROTOCOL.md) supports LAN, direct connections and Internet codes, including automatic mapping and STUN. Neither traversal nor a public endpoint is guaranteed behind every router or carrier NAT. No original IPX, modem or serial transport. Peers must use compatible protocol, simulation, physics and data versions. A rejected setup or divergent state is not automatically repaired.
* Local processes and virtual pads are not a substitute for physical gamepads, mixed CPU vendors, mixed operating systems or independent Internet links. No input-to-photon claim follows from submission timings.
* The old 0.3.0 workaround to restart after several Original matches is obsolete: match resources have scene lifetimes. This does not remove per-scene device limits. See [renderer lifecycle checks](TESTING.md#game-executable-diagnostics).
* [Performance](PERFORMANCE.md) depends on hardware, resolution and renderer settings. Offscreen rendering cannot verify monitor refresh, HDR signalling, presentation latency or VRR. Frame generation is separate from native frame rate. Temporal effects and ray queries require separate verification on each driver.

## Packages and platforms

* The input ThreadSanitizer run on the host session reported a possible lock-order inversion
  in `libdbus-1.so.3`. The virtual-pad test passed with both bus addresses isolated. This
  does not establish that the host D-Bus path is race-free. ASan/UBSan and TSan results
  cover selected targets, not every third-party component.

* See [Compatibility](COMPATIBILITY.md) for Linux and Windows requirements. A cross-build or Wine run is not a native Windows test. Local launcher install and rollback tests do not exercise a public update service. See [Legal](LEGAL.md) for distribution constraints. Optional game-derived model packs are local inputs, not release contents.
* CI formats only the files listed in `.github/clang-format-files.txt` and runs clang-tidy on the non-port modules; the exact-port modules (simulation, gameplay, ui, presentation) are excluded ([Testing](TESTING.md)).
