# Network play protocol (`net/`, library `f99_net`)

UDP replacement for the original IPX / serial / modem play, keeping the game layer's semantics
(reverse engineering: [reverse/NETWORK.md](reverse/NETWORK.md)). No online services, no NAT
traversal: LAN discovery by broadcast, or direct connection to a host address (IPv4 or IPv6).

```
fifa99 --scene match --net-host [--net-machines 2..8] [--net-sides h,a] [--net-name NAME] [--net-port 1106]
fifa99 --scene match --net-join 192.168.1.20 | [fe80::1%eth0]:1106 | lan   [--net-sides a]
       ... --match-ticks N [--match-input pads.txt]     headless lockstep run, logs the final state hash
```

The host starts the match as soon as `--net-machines` machines are in. `--net-sides` lists the
sides of this machine's playing devices in device order (`h` home, `a` away; default host `h`,
client `a`); windowed, they are assigned to the keyboard and connected gamepads in that order.
Default port **1106 = 0x452**, the original IPX socket number.

## Semantics (same as the exe)

| Original (address) | Modern |
|---|---|
| machines 0..7, server = machine 0 assigns ids (type-4 sub-code 1, 0x457EC7) | host = machine 0, assigns ids in the Welcome |
| one 0x12-byte record per machine per 30 Hz tick (cmd 0x18, 0x4583C4) | one `Record` per machine per tick: a u32 pad word per playing device |
| the server merges records into a frame and sends it to all (type 3, 0x458AE0) | host builds `Frame` = records of all machines, sends it to every client |
| sampling stops when 5 frames are queued (cmd 0x10) | `lead` = 5: a machine submits at most 5 ticks ahead of the last executed tick |
| missing frame → `FUN_0042E618` returns 0, pending ticks wait | `Session::nextFrame()` returns nullopt; the caller runs nothing |
| controller c = c-th device with a side, machine-major (0x466600); pad word from `record[machine] + 4 + 2·slot` (0x4664F8) | `controllerMap(roster)`; `app::netAdvance` sets controller c from `frame[machine][slot]` |
| no state check | **added**: state-hash comparison every 30 ticks, desync reported to every machine |
| F9 chat blob `[machine] + text` (0x51E5A8) | Chat control message `[machine] + text` (≤ 200 bytes), relayed by the host |
| hang-up (cmd 6, TAPI lineDrop) | Bye control message; silence for 10 s = connection lost |

The sim never sees the network: it receives exactly the per-tick pad words a local game would
(`test_net_match` checks a lockstep run against a local run fed the same words).

## Packets

Little-endian. Every datagram starts with a 12-byte header:

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | magic `F99N` |
| 4 | 1 | version = 1 |
| 5 | 1 | type: 1 Discover, 2 Offer, 3 Hello, 4 Welcome, 5 Reject, 6 Sync |
| 6 | 1 | sender machine id (0xFF = not yet assigned) |
| 7 | 1 | 0 |
| 8 | 4 | session id (random per hosted game; 0 in Discover/Hello) |

Strings are u8 length + bytes (≤ 255). `sides` = u8 count (≤ 4) + one byte per device (0 home, 1 away).

| Type | Body |
|---|---|
| Discover | u32 nonce — broadcast to 255.255.255.255:port and ff02::1:port (every interface) |
| Offer | u32 nonce, u8 machines, u8 max machines, u8 running, str game name, str host machine name |
| Hello | u32 nonce, str machine name, sides — repeated every 250 ms until answered |
| Welcome | u32 nonce, u8 assigned machine id |
| Reject | u32 nonce, u8 reason (1 full, 2 already running) |
| Sync | see below |

Sync (the only in-game packet, sent whenever there is new data and at least every 30 ms):

| Field | Size | Meaning |
|---|---|---|
| ctlAck | u32 | next control sequence number the sender expects |
| ctl count | u8 | then per message: u32 seq, u8 kind, u16 length, bytes |
| ack | u32 | client: next frame tick it expects; host: next record tick it expects from this client |
| first | u32 | tick of the first entry below |
| tick count | u8 | then per tick a frame: u8 machine count, per machine u8 pad count + u32 pad words |
| hash count | u8 | then per entry: u32 tick, u64 state hash (client → host) |

Client → host: tick entries carry one record (its own), from the host's `ack` up to the newest
submitted tick. Host → client: complete frames from the client's `ack` up. Everything not yet
acknowledged is repeated in every Sync (capped at 1200 bytes), so loss, duplication and
reordering need no extra machinery: receivers keep entries with tick ≥ their `ack` and advance
`ack` over the contiguous prefix.

Control messages (kind): 1 Roster (u8 count, per machine: str name, sides), 2 Start (opaque match
setup, see below), 3 Chat (u8 machine, text), 4 Bye, 5 Desync (u32 tick, u8 machine, u64 host hash,
u64 machine hash). They are delivered in order per peer: seq starts at 1, a message is taken only
when its seq equals the receiver's expected seq, and it is dropped from the sender's queue once
`ctlAck` passes it. Start is preceded by the final Roster.

Malformed datagrams (bad magic/version, truncation, trailing bytes, counts above 8 machines / 4
pads, sides other than 0/1) are dropped; Sync packets are accepted only from the address that
joined as that machine id, with the right session id. Frames whose records do not match the
roster's device counts are dropped.

## Match setup (Start payload, `app::encodeNetRecipe`)

`i32 home, i32 away, u32 seed, i32 half-length index (-1 = options), u32 n, n bytes options block`
(`gameplay::OptionsBlock::raw` of the host's options.sav; n = 0 → defaults). Every machine rebuilds
the `gameplay::MatchSetup` through the same path (`Game::load` + options + `makeMatchSetup`,
`app::recipeSetup`), so the line-ups and the seed are identical; any difference shows up in the
first hash comparison (tick 0).

## Desync detection

After running tick t with t % 30 == 0 every machine reports `sim::stateHash`. Clients repeat their
last 4 (tick, hash) pairs in each Sync; the host compares each with its own hash of that tick. On a
mismatch the host enters `Desynced` and sends Desync to all machines; the windowed match ends with
an error naming the tick and the machine, the headless run returns no hash.

## Code

- `net/include/f99/net/protocol.hpp`: packet structs, `encode`/`decode`.
- `net/include/f99/net/transport.hpp`: `UdpTransport` (non-blocking IPv4 + IPv6 sockets on one
  port, no SO_REUSEADDR), `LossyTransport` (seeded drop / duplicate / reorder, tests).
- `net/include/f99/net/session.hpp`: `Session` (lobby, lockstep, hashes, chat, hang-up), `discover`,
  `controllerMap`.
- `app/match_play.*`: `netBindings`, `netAdvance` (submit, poll, run complete frames), headless
  `runNetMatchHeadless`, windowed `playMatch` with `MatchPlayOptions::net`, `--net-*` in `fifa99`.

Limits (shortcuts): the sim has 4 controller slots (exe: 20), so humans beyond the 4th across all
machines are not bound; there is no in-game chat entry box yet (received lines go to the log); the
pause menu does not pause a network match (the other machines keep playing, local pads go idle).

## Tests (`tests/net.cmake`)

- `test_net` (no game data): encode/decode of every packet and malformed-input rejection; two peers
  over UDP loopback for 600 ticks with a deterministic toy state (identical hashes, every machine
  sees every machine's pads), chat both ways and hang-up; the same with 30 % loss, 10 % duplication,
  20 % reordering; the stall (host stops after 5 records without the client); desync detection at
  tick 60; three machines (one with two devices) with LAN discovery and a late joiner rejected.
- `test_net_match` (F99_GAME_DIR): local multiplayer with two virtual SDL gamepads (2v0 and 1v1);
  two in-process lockstep peers running 300 ticks of a real match with hashes equal to each other
  and to a local run.
- `net_two_process`: two `fifa99` processes on 127.0.0.1 play 600 headless ticks with scripted
  pads; their final state hashes must match.
