# Network play protocol (`net/`, library `f99_net`)

UDP replacement for the original IPX / serial / modem play, keeping the game layer's semantics
(reverse engineering: [reverse/NETWORK.md](reverse/NETWORK.md)). No online services of ours: LAN
discovery by broadcast, or direct connection to a host address (IPv4 or IPv6) or join code; an Internet
host maps its port on the router by UPnP, PCP or NAT-PMP and learns its public address by STUN ("Internet play" below).

```
fifa99 --scene match --net-host [--ball-physics jolt|original] [--net-machines 2..8] [--net-sides h,a] [--net-name NAME] [--net-port 1106]
fifa99 --scene match --net-join 192.168.1.20 | [fe80::1%eth0]:1106 | FW0000-DHN2SM-ECFJ83-GB7JY5 | [2001:db8::1]:1106/KEY | lan   [--net-sides a]
       ... --match-ticks N [--match-input pads.txt]     headless lockstep run, logs the final state hash
```

The host starts the match as soon as `--net-machines` machines are in. `--net-sides` lists the
sides of this machine's playing devices in device order (`h` home, `a` away; default host `h`,
client `a`); windowed, they are assigned to the keyboard and connected gamepads in that order.
Default port **1106 = 0x452**, the original IPX socket number.

The host chooses ball physics in the launcher's **Gameplay physics** group, in `[game] ball_physics`
or with `--ball-physics jolt|original`. Jolt is the default preference. Kickoff requires agreement on
the loaded match and, for Jolt, on a post-contact trajectory calculated by every participant. A mismatch
ends the session; it never silently switches physics. To play the original simulation, explicitly select
`original` on the host. `--mode original|enhanced` controls local graphics only, including for the host.
Neither a client's saved preference nor changing presentation mid-match can change the negotiated mode.
Use the same release on every machine. The startup probe is a compatibility check for these peers, not
proof that every compiler, CPU or OS produces identical results for every trajectory.

## Semantics (same as the exe)

| Original (address) | Modern |
|---|---|
| machines 0..7, server = machine 0 assigns ids (type-4 sub-code 1, 0x457EC7) | host = machine 0, assigns ids in the Welcome |
| one 0x12-byte record per machine per 30 Hz tick (cmd 0x18, 0x4583C4; built per input mode by 0x48110C / 0x481264 / 0x48135C) | one `Record` of `kRecordWords` = 8 u32 per machine per tick: [0] FE button word, [1] pointer (x \| y<<10 \| button<<20 \| valid<<21), [2] character word, [3] hotkey index, [4+s] the word of device slot s (Controller Select slot words, match pad words) |
| the server merges records into a frame and sends it to all (type 3, 0x458AE0) | host builds `Frame` = records of all machines, sends it to every client |
| sampling stops when 5 frames are queued (cmd 0x10) | `lead` = 8: a machine submits at most 8 ticks ahead of the last executed tick (room for `Pacer`'s input delay on slow links) |
| missing frame → `FUN_0042E618` returns 0, pending ticks wait; every frame runs the moment it arrives | `Session::nextFrame()` returns nullopt; the caller runs nothing. The windowed match paces the session with `net::Pacer` (below) instead of running frames as they arrive |
| controller c = c-th table entry with a side, machine-major (0x466600); pad word from `record[machine] + 4 + 2·slot` (0x4664F8) | `MatchSetup::controllers` (`gameplay::ControllerTable::bindings`; `--scene match` uses the roster, `app::rosterControllers`); `app::netAdvance` sets controller c from `frame[machine][kPadWord + slot]` |
| the whole front end runs on the session after the lobby start (0x460E44(4)): buttons, pointer and key word come from the record of the input owner 0x6605EA (machine 0 = the host; the machine whose F11 / F12 box is up, 0x487283 / 0x4872C0, until it is answered, 0x477DC8 / 0x48730C); only the hotkey word is merged (first non-zero, its machine 0x6605EB, 0x460D58) and F1..F10 act only for the server's key (0x487105); Controller Select reads every machine's slot words (0x465EDA) | `FrontEnd` lockstep: one 1/30 s front-end frame per session frame, `applyFrame` exactly so (`inputOwner_`, `hotkeyMachine_`) |
| at the start (MLTIPLYR SM_PURGE → 0x477F88(7) = 0x477D00): input seed from the server (0x477988), build version strings compared (0x477AAC: FE / AI / FCDB / tournament; a mismatch shows FCLG 0x42 "You are playing different versions of the game, synchronization may fail."), selection block 0x66C640 (0x98 bytes, 0x477F88(0x13)), options (0x477C20: the client copies +0A..+14, +21..+26, +2C/+2D, +2F/+30), all user tables (0x439FB0(0xFFFF) → 0x439D18) | Start payload = `gameplay::netStartRecipe` (seed, options, selection block, the 0x439B88 user-table container), applied on clients by `gameplay::applyNetStart`; instead of version strings the Hello carries `gameplay::dataIdentity` (FCDB.DBI, speech .OFF / SPEECH.INF / AUDSFX.W / CRWD.BIG / COMO.BIG contents, the speech .STR sizes, chant bank names) and the host refuses a different one (Reject 3; the joiner shows FCLG 0x42): different data cannot stay in lockstep, where the exe only warned |
| no state check | **added**: compare state hashes after every match tick, report the first divergence to every machine |
| F9 chat blob `[machine] + text` (0x51E5A8) | Chat control message `[machine] + text` (≤ 200 bytes), relayed by the host |
| hang-up (cmd 6, TAPI lineDrop) | Bye control message; silence for 10 s = connection lost |
| lobby event word (cmd 0x1A: 0x20000 start, 0x30000\|m eject; MLTIPLYR 0x4FB8B0) | Event control message (u32), host delivers it to every machine, the sender included |
| a machine leaving the game in the lobby (net_killplayer; the game stays open) | Bye in the lobby: host drops the machine, renumbers the later ones (Assign) and resends the Roster |
| IPX session list (NET_sendbroadcast, MLTIPLYR game list 0x4FB3C4) | `Browser`: non-blocking Discover rounds (broadcast + unicast to `--net-join` addresses), Offers listed |
| serial (service 1) / modem (service 2, TAPI) | not supported: no serial null-modem or TAPI modem link exists to drive; MLTIPLYR shows the exe's failure box 0x333, the modem list is empty |

The sim never sees the network: it receives exactly the per-tick pad words a local game would
(`test_net_match` checks a lockstep run against a local run fed the same words).

## Packets

Little-endian. Every datagram starts with a 12-byte header:

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | magic `F99N` |
| 4 | 1 | version = `kVersion` (6); older packets cannot join |
| 5 | 1 | type: 1 Discover, 2 Offer, 3 Hello, 4 Welcome, 5 Reject, 6 Sync |
| 6 | 1 | sender machine id (0xFF = not yet assigned) |
| 7 | 1 | 0 |
| 8 | 4 | session id (random per hosted game; 0 in Discover/Hello) |

Strings are u8 length + bytes (≤ 255). `sides` = u8 count (≤ 4) + one byte per device (0 home, 1 away).

| Type | Body |
|---|---|
| Discover | u32 nonce — broadcast to 255.255.255.255:port and ff02::1:port (every interface), or unicast |
| Offer | u32 nonce, u8 machines, u8 max machines, u8 running, str game name, str host machine name, u64 game key (0 unless the asker is on this network) |
| Hello | u32 nonce, str machine name, sides, u64 data identity (`gameplay::dataIdentity`), u64 game key, u32 simulation version — repeated every 250 ms until answered |
| Welcome | u32 nonce, u8 assigned machine id |
| Reject | u32 nonce, u8 reason (1 full, 2 already running, 3 different game data, 4 wrong or expired game key, 5 different simulation version) |
| Sync | see below |

Sync (the only in-game packet, sent whenever there is new data and at least every 30 ms):

| Field | Size | Meaning |
|---|---|---|
| ctlAck | u32 | next control sequence number the sender expects |
| ctl count | u8 | then per message: u32 seq, u8 kind, u16 length, bytes |
| ack | u32 | client: next frame tick it expects; host: next record tick it expects from this client |
| first | u32 | tick of the first entry below |
| tick count | u8 | then per tick a frame: u8 machine count, per machine u8 pad count + u32 pad words |

Client → host: tick entries carry one record (its own), from the host's `ack` up to the newest
submitted tick. Host → client: complete frames from the client's `ack` up. Everything not yet
acknowledged is repeated in every Sync (capped at 1200 bytes), so loss, duplication and
reordering need no extra machinery: receivers keep entries with tick ≥ their `ack` and advance
`ack` over the contiguous prefix.

Control messages (kind): 1 Roster (u8 count, per machine: str name, sides), 2 Start (opaque match
setup, see below), 3 Chat (u8 machine, text), 4 Bye (empty = leave; byte 1 = incompatible setup),
5 Desync (u32 tick, u8 machine, u64 host hash, u64 machine hash, u8 first divergent group),
6 Event (u32 lobby event word), 7 Assign (u8 new machine id, before the Roster that
follows a lobby drop), 8 Part (a leading piece of the next message: messages longer than 1000 bytes are
sent as Parts plus the final piece of their own kind and joined on receipt, at most 4 MiB).
They are delivered in order per peer: seq starts at 1, a message is taken only
when its seq equals the receiver's expected seq, and it is dropped from the sender's queue once
`ctlAck` passes it. Start is preceded by the final Roster.

Malformed datagrams (bad magic/version, truncation, trailing bytes, counts above 8 machines / 8
record words, sides other than 0/1) are dropped; Sync packets are accepted only from the address that
joined as that machine id, with the right session id: once joined, datagrams from any other address are ignored. Records
that are not `kRecordWords` long are dropped.

## Game keys (port addition)

Every hosted `Session` draws a fresh 64-bit key from the OS CSPRNG (`net::randomKey`, std::random_device: getrandom /
RtlGenRandom), so no two games and no two sessions of one host share it. The host admits a Hello only with that key
(compared in constant time; else Reject 4, the joiner shows "Wrong or expired join code"). The key reaches a joiner
two ways:

- **Join code** (Internet): it carries the key with the public address (below).
- **Offer to this network**: the host puts its key in an Offer only when the Discover came from a local address
  (`net::isLocal`: 10/8, 172.16/12, 192.168/16, 127/8, 169.254/16, ::1, fe80::/10, fc00::/7). LAN play therefore needs
  no typing, as in the original: a machine on the host's network browses (GAML) or joins its address, its `Session`
  sends Discover first when it has no key (`SessionConfig::key` 0) and takes the key from the Offer. From the Internet
  (a router's port mapping keeps the real public source address) the Offer carries 0 and the joiner ends with the same
  wrong-key reason: only the code gets in. Anyone on the same LAN (a café, a campus network) can join an open game, as
  in the original; a carrier-grade NAT's 100.64/10 is not local.

A joiner with a code for a public address also broadcasts Discover (code port and 1106) while it sends Hello to the
public address: an Offer from this network carrying the same key adds that LAN address as a second Hello target, so a
friend in the same house joins although most home routers do not loop their public address back (no NAT hairpin).
The first Welcome decides the host's address; the host keeps the first address a nonce arrived from and ignores the
same Hello from another path.

## Match setup (Start payload, `gameplay::encodeNetRecipe`)

The 68-byte header starts with `i32 home, i32 away, i32 home kit, i32 away kit, i32 stadium, i32
time of day, i32 weather, u32 seed, i32 half-length index (-1 = options), u32 n`. Then:
`u32 simulation version (1), u32 ball mode (0 original, 1 Jolt), u32 physics version (1 original,
0x05060001 Jolt 5.6.0 response revision 1), u32 trajectory frequency (60 Hz), u32 Jolt contact
limit (0 original, 4 Jolt), i32 surface override, i32 tie-break override`. Both overrides use -1
for unchanged. This is the ball integrator's frame rate, not the 30 Hz input clock or presentation rate.
The remainder starts with n bytes of options
(`gameplay::OptionsBlock::raw`; the match options when the host's game uses them, else options.sav;
n = 0 → defaults), then the selection block (8 × i32: team 0x66C642[2], league 0x66C646[2], match team
0x66C64A[2], match league 0x66C64E[2]) and `u32 m` + m bytes user tables (the 0x439B88 container; m = 0 →
none), followed by u64 FNV-1a of all preceding bytes. This is an integrity check, not authentication.
The decoder rejects incompatible versions, modes or integrator parameters, bad checksums, invalid
rules/weather and inconsistent lengths before applying anything. The Hello also checks formation
and animation data (GEN4TBLS.T, AISEQS.TBI, MOAI.VIV) alongside FCDB and audio inputs.
Every machine rebuilds the `gameplay::MatchSetup` through the same path (`Game::load` + options +
`makeMatchSetup`, `gameplay::netRecipeSetup`). `--scene match --net-*` uses it as the
Start payload. A front-end game sends the exe's start sync in it (`gameplay::netStartRecipe`: seed,
options, selection block, user tables; see below) and builds the match setup on every machine from the
lockstepped front end.

## Front end (MLTIPLYR, `ui/src/screens/multiplayer.cpp`)

A fresh user dir (no mltset.dat) opens on the Network type (the exe opens on Modem, which cannot work here).
The lobby port is `--net-port`, else settings.ini `[network] port` (default 1106); the machine name (`name`),
game name (`game`), Internet address (`address`) and port are read from `[network]` at SM_INIT and written back
(fresh load, one key, atomic save: `config::networkSetting` / `setNetworkSetting`, shared with the launcher's
Network page) when edited. Network type: INIT opens a hosted `Session` on that port (when another local
instance holds it the screen falls back to an ephemeral port: it can browse and join but is not found
by broadcast), JOIN joins the selected GAML row. Host IC03 sends event 0x20000: every machine goes to
MATCHSEL and the host starts the session with its 0x477D00 sync data (`netStartRecipe`). From the Start
on the front end is lockstep (`FrontEnd::beginLockstep`): every machine takes the host's seed (input
RNG reseeded); clients take its selection block, the options fields 0x477C20 copies and its user tables
(`gameplay::applyNetStart`); every machine empties the Controller Select table (0x4666CC on connect),
sets the input owner to machine 0, resets the FE clock and enters MATCHSEL afresh (back = MLTIPLYR).
`FrontEnd::tick` then submits one record per 1/30 s (presses, clicks and taps latched until sampled;
none banked while the lead is full) and runs one frame per session frame: SM_CONTROLLER_SELECT while
FCONTROL is up (input mode 0x6605E9 = 1), the merged hotkey, then the input owner's button word through
the held-button repeat, pointer moves / presses and key word, then a 33/33/34 ms logic tick: only the
host navigates; any machine's F11 (hang up) / F12 (quit) box is driven by that machine until answered.
In FCONTROL each machine's keyboard (key 0, type 1) and gamepads (keys 2..3 behind the mouse's key 1,
type 6) send slot words; left / right are reported on release (latch 0x480AD4) and the
table (`gameplay::ControllerTable`, 0x6648CC) is updated identically everywhere; TMM1..4 show the side
counts. Every machine reaches FLOAD on the same frame and requests its own (identical) match; the app
continues the frame stream into it (`runNetMatchHeadless(session, setup, …)` counts ticks from the
handover; windowed `playMatch` puts this machine's devices into their table slots' words).
`fifa99 --scene frontend` plays it windowed or, scripted with `--match-ticks`, headless (`net: machine
M ran N ticks, state hash H`); afterwards the session is closed and the table emptied.

## Internet play (port addition)

MLTIPLYR's 4th connection type "Internet" (BTL1 / BTR1 cycle: Modem, Network, Serial, Internet) has no game list:
the modem directory's edit boxes ENAM / ENUM (labels NAME / NUMB) become the address and UDP port entries, set up
like MNAM. JOIN (enabled with an address) joins `net::parseJoinTarget(address)` directly: a join code, an IPv4 /
IPv6 address or a host name, with an optional `:port` (else the lobby port) and an optional `/KEY` (13 symbols, the
game key; a local host gives it without). INIT hosts as on the Network type and starts `net::P2pHost` on the game's
socket; its progress, the join code and the diagnostics go into the chat box CHT1 and the log (`mltiplyr: ...`), the
code also into the CHAT label:

- **UPnP IGD** (worker thread): SSDP M-SEARCH to 239.255.255.250:1900, also unicast to the default gateway (a
  stateful host firewall such as ufw drops the unicast answers to a multicast search, but lets the gateway's answer
  to a unicast search in); the device description over HTTP/1.0; the first WANIPConnection (else WANPPPConnection)
  service; `AddPortMapping` UDP port → this machine (the address of the HTTP connection to the router) with a
  2-hour lease renewed every hour (lease 0 only when the router answers 725 OnlyPermanentLeasesSupported);
  `GetExternalIPAddress`. `DeletePortMapping` when the service closes (lobby left without a game, a new INIT,
  back to the lobby after a game, process exit). Every exchange has a timeout; nothing blocks a frame.
- **PCP** (RFC 6887), else **NAT-PMP** (RFC 6886), when UPnP mapped nothing (no IGD answered, or it refused):
  UDP to the default gateway's port 5351 from a socket connected to it. A PCP MAP request (UDP, internal port =
  suggested external port, client address = that socket's IPv4 address, random 12-byte nonce, 2-hour lifetime);
  a NAT-PMP-only gateway refuses version 2 with NAT-PMP result 1, and a silent gateway gets the NAT-PMP map
  request too. Each request is sent at 0, 250 and 750 ms (an ICMP port unreachable ends it at once). The gateway
  may assign another external port, which the join code then uses; the external address comes in the PCP answer,
  for NAT-PMP from its external address request. Renewed at half the granted lifetime; deleted (lifetime 0, one
  datagram not waited for) when the service closes. The lobby names the protocol that mapped the port.
- **STUN** (RFC 5389): Binding requests from the game's own UDP socket (so the answer is the NAT mapping friends
  will use) to stun.l.google.com:19302 and stun.cloudflare.com:3478, both families, 5 tries 0.5 s apart.
  `UdpTransport::recv` sets STUN messages aside (`takeStun`): a STUN header has its top two bits 0 and the magic
  cookie, game packets start with "F99N".
- **Join code**: 15 bytes, IPv4, port, game key (big-endian) and a CRC-8 (polynomial 7) of the 14, in 24 Crockford
  base32 symbols "XXXXXX-XXXXXX-XXXXXX-XXXXXX" (I / L read as 1, O as 0, dashes and spaces ignored; the CRC catches
  every one-symbol typo). The address is the STUN IPv4 answer (with the router's mapped port when a mapping worked),
  else the router's external address. IPv6 hosts are shown as `[address]:port/KEY`. When the mapping failed the screen
  says so and that the code works only once UDP port N is forwarded to this machine. Old 10-symbol codes (address
  only) are refused.
- **Diagnostics**: the mapping result (protocol, external port) or each protocol's failure; the code and public
  address; `net::firewallWarning`: on Linux, ufw enabled with a non-ACCEPT input policy and no `ufw-user-input` ACCEPT
  rule for the UDP port in /etc/ufw/user.rules ("sudo ufw allow N/udp"), or a running firewalld; on Windows a reminder
  to allow the game through Windows Firewall for public networks; the LAN address for players on this network.
  `F99_NET_P2P=0` (tests) logs a code for 127.0.0.1 instead.

Limits: no relay, no rendezvous server and so no hole punching (the host cannot learn a joiner's address before its
first packet arrives). A host behind NAT whose router maps by none of UPnP, PCP and NAT-PMP (or has them switched off)
and without a public address cannot be reached from other networks unless the user forwards the UDP port; a
carrier-grade NAT (router external address private) cannot be mapped at all. `F99_NET_P2P=0` skips the mapping and
STUN (tests).

## Desync detection

Control 10 (Barrier) carries a u32 counter and u64 fingerprint. At kickoff every machine hashes
the **loaded** world (including named gameplay options, pitch geometry, ball state, controller
bindings and random streams) and Start bytes. Jolt peers also simulate a glancing post shot in
a separate world on the selected pitch. A missing post hit or unequal fingerprints aborts the
match before tick one. Batch runs use another barrier to check the final state before returning.

Control 11 (Hash) reports every executed match frame: u32 session tick, u64 `sim::stateHash`,
then eight u32 prefix checksums in order: options/pitch, random stream/time/territory, ball,
ball angular velocity (integrator, forecast ring, played), match/teams/formations, players/controllers,
animation/scripts/triggers, commentary/audio random stream. Group 8 means the trailing script arena
or a full-hash difference not localized by a prefix. The reliable control stream keeps checks in
order even with lost packets. The host compares the oldest common tick first and sends Desync on
the first difference. The log names the tick, first differing group, machine and both hashes.
The game stops rather than guessing which simulation to resume. Reconnect with matching builds
and game data; if it repeats, keep the logs from both machines.

## Code

- `net/include/f99/net/protocol.hpp`: packet structs, `encode`/`decode`.
- `net/include/f99/net/transport.hpp`: `UdpTransport` (non-blocking IPv4 + IPv6 sockets on one
  port, no SO_REUSEADDR), `LossyTransport` (seeded drop / duplicate / reorder, tests).
- `net/include/f99/net/session.hpp`: `Session` (lobby, lockstep, hashes, chat, events, lobby drop,
  hang-up), `Browser`, `discover`, `controllerMap`, `nowMs` (the one session clock of a process).
- `gameplay/include/f99/gameplay/match_setup.hpp`: `NetRecipe`, `encodeNetRecipe`/`decodeNetRecipe`,
  `netRecipeSetup`, `netRecipeFrom`.
- `net/include/f99/net/p2p.hpp`: join codes, STUN encode / parse, UPnP SSDP / description / SOAP text, PCP /
  NAT-PMP requests and answers, `P2pHost` (worker thread + STUN over the game's socket; `P2pConfig` injects the
  STUN servers, an IGD description URL and a PCP server).
- `ui/src/screens/multiplayer.cpp`: the MLTIPLYR lobby; `app/frontend.cpp` plays the started match.
- `app/match_play.*`: `netBindings`, `rosterControllers`, `netAdvance` (submit, poll, run complete
  frames), headless `runNetMatchHeadless`, windowed `playMatch` with `MatchPlayOptions::net`, `--net-*`.

Limits (shortcuts): humans are bound up to the exe's 20 controller slots (0x664C5C); there is no in-game
chat entry box yet (received lines go to the log).

In-match screens: Esc goes into this machine's record (word 3 = hotkey index 1); the first non-zero key word of a
frame (0x460D58) opens the pause menu on every machine on the same tick, driven by the machine that pressed it
(0x41B3E1: owner 0x6605EA = 0x6605EB); half / full time open on every machine driven by machine 0. While a screen is
up the sim holds and each session frame runs one screen frame from the owner's record (`FrontEnd::runFrame`,
`netAdvance` `before` / `after` hooks); closing resets the owner (0x460E44(9)). Start on an assigned controller
sends the same pause request as Esc. In the pause Controller Select screen (PMCNTRL), word 1 bit 31 marks
slot records (the pointer occupies bits 0..21). Gameplay and other screens leave this bit clear. A record
from the other mode cannot change the assignments, navigate a different screen or drive a player.
On leaving PMCNTRL each machine rebuilds the same controller map in machine/slot order; only physical
device sampling is local.

Bulk files (net commands 0x1F / 0x21, control `File` = 9, protocol version 3): a file the lockstepped front end
loads comes from the server: the save list ("gamelist", 0x43B67A) and the game save (0x43A279) on LOADGAME. The
host reads and sends it, each client blocks until it arrives (`FrontEnd::sharedFile`). In a network game MATCHSEL
disables MLBN / HLBN / IC07 (0x4EC03E), so highlights and replays are never loaded there.

Leaving: a client whose host ends the game with a state-hash desync shows FCLG 0x418 "Game out of sync."; a machine
that hangs up or times out in a running game ends it with FCLG 0x54 "%s has left the game" (event 4; the exe keeps
playing with the rest, 0x4664B8 — the port ends the session). Language: a client takes the host's options
language (+0x24) and reloads FC<lang>.BIN / FCDB_<lang>.DBI (0x4A8180).

Match start: each machine services its session on a helper thread while it loads the match (`app::SessionService`:
acknowledgements, keep-alive repeats, time-outs), then passes the net barrier 0x459B84(0x14) (control `Barrier` = 10,
protocol version 4; Match_run 0x40A75F) and only then starts its 30 Hz tick clock (0x41AED0), so a slow load
neither drops a peer nor leaves the faster machine a backlog of due ticks.

Pacing (port addition, `net::Pacer`, windowed match): the exe ran each frame the moment it arrived, so ticks ran out of
step with the render interpolation (alpha from the local clock) and the picture stepped back and forth every tick even
on a LAN. Now each machine runs only the ticks its own 30 Hz clock made due, and submits its record for tick
`executed + delay` as it runs a tick (input delay `delay`, starting at 2 ticks). When a due tick's frame has not
arrived the picture holds on the last tick and the clock slips by the wait (the machines settle on a common phase); the
delay grows by one per late frame (up to `lead`) and shrinks by one after 30 s in which a further frame was always
ready. Every machine runs the same frames in the same order: only timing changes, not the packets (protocol version
unchanged). Loss costs no resend wait: every Sync repeats all unacknowledged records and frames.

Tests pick their ports: the in-process tests bind port 0, the two-process scripts start the host with
`--net-port 0` and give the client the port the host logs, so parallel runs and build directories never collide.

## Tests (`tests/net.cmake`)

- `test_net` (no game data): encode/decode of every packet and malformed-input rejection; two peers
  over UDP loopback for 600 ticks with a deterministic toy state (identical hashes, every machine
  sees every machine's pads), chat both ways and hang-up; the same with 30 % loss, 10 % duplication,
  20 % reordering; the stall (host stops after `lead` records without the client); desync detection at
  tick 61, incompatible simulation versions and kickoff fingerprints, connection interruption;
  three machines (one with two devices) with LAN discovery and a late joiner rejected; the
  lobby: `Browser` finds a game by unicast, an event word reaches all three machines, a machine that
  hangs up in the lobby is dropped and the last one renumbered, the game still starts. Game keys: two hosts draw
  different keys, a joiner with another game's key gets Reject 4, the right key and a keyless loopback joiner (taught
  by the local Offer) get in. Internet play: join code round trip, lenient reading, every one-symbol typo and old
  codes refused, `/KEY` targets, `isLocal`, STUN request / IPv4 / IPv6 response parsing and the transport setting STUN
  aside, SSDP / description / SOAP parsing from canned text, and `P2pHost` end to end against a loopback fake
  IGD (AddPortMapping with the lease, GetExternalIPAddress, DeletePortMapping on destruction) and fake STUN.
  Pacing: two machines rendering at 60 Hz on a virtual clock play 900 ticks through a delaying / dropping link
  (1 ms ± 2 ms; 60 ms ± 20 ms with 2 % loss), once with the 0.8.1 loop and once with `Pacer`; it prints frames whose
  shown sim time stepped back or off the wall clock by over a quarter tick and requires none backwards with `Pacer`
  (and hitches under 1 % / 5 %, equal state).
- `test_net_match` (F99_GAME_DIR): local multiplayer with two virtual SDL gamepads (2v0 and 1v1);
  independent in-process lockstep peers running 300 ticks of a real match with each ball mode,
  comparing hashes with each other and with a local run.
- `net_two_process` and `net_two_process_original`: two `fifa99` processes on 127.0.0.1 play 600
  headless ticks with scripted pads, opposing preferences and host-selected weather and tie-break.
  The logs must show the host's settings on both machines and equal final hashes.
- `net_frontend_two_process_{direct,lan,internet,code}`: two scripted `fifa99 --scene frontend --fe-start MLTIPLYR`
  processes: host INIT on Network (opened by default), client (`--net-join 127.0.0.1:PORT` or broadcast) clicks
  the game row and JOIN; or both on Internet, the client typing 127.0.0.1:PORT or the join code the host logs into the address
  box (saved to its settings.ini) and JOIN;
  host IC03; lockstep from MATCHSEL: host Friendly → FTEAM → FSTADIUM → FCONTROL; there the host's
  keyboard picks home and the client's away (`waitpicks:2`), host IC03 → FLOAD; both log the same
  controllers (`m0s0hk0t1 m1s0ak0t1`) and seed, 300 match ticks and equal hashes.
