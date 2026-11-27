# Multiplayer in FIFA99.EXE: local controllers and the IPX / serial / modem netcode

Static analysis of `FIFA99.EXE` (objdump disassembly, Ghidra decompilation; Watcom register calling
convention: arguments in EAX, EDX, EBX, ECX). Confidence tags: **confirmed** = read from the
instructions with all operands resolved; **strong** = control/data flow read, a detail (name,
meaning of a constant) inferred; **hypothesis** = plausible reading, not verified.
The modern replacement is documented in [../NETWORK_PROTOCOL.md](../NETWORK_PROTOCOL.md).

## 1. Layers

| Layer | Code | Source file (EA error context strings) | Role |
|---|---|---|---|
| Game layer ("net game", command multiplexer) | 0x457B20–0x45A040, entry `FUN_00459B84` | — | machines 0..7, message queues, pad-record merge, barriers, blobs |
| Pad-frame manager | `FUN_00460E44` (commands 0..0xF), 0x460CC0, 0x460D58 | — | samples local devices into a record, fetches merged frames |
| Connection manager | 0x4E5400–0x4E6440 (`CONN_restore` 0x4E5450) | `cmn\connect.c` | connection list, send 0x4E54E0, open 0x4E52D0 |
| Reliable packet layer | 0x54BBD0.. (`packet_openconnection`, `packet_sendconnection`) | `cmn\packet.c` | sliding window (`INVALID wndsize`), timeouts, sequence counter ("TOO MANY PACKETS") |
| Unreliable packet layer | 0x54ABE0.. (`unreliable_openconnection` / `_sendconnection`) | `cmn\unrely.c` | datagrams without retransmission |
| Game gathering | 0x559220.. (`net_newgame`, `net_killplayer`) | `cmn\netgathr.c` | sessions with 2..32 players (`MAXPLAYERS` checks 0x55A50C / 0x55A53F), server-only kick |
| Service dispatch | `NET_*` 0x547880–0x547C93 | — | vtable per service (table 0x6A4ADC, count 0x59FDEC) |
| IPX socket | `ipxopensocket` 0x547D50, `Net_ipxBind` 0x548330, `wsockopensocket` 0x558510 | `win\wsock.c` | WSOCK32 IPX datagrams |
| Serial | `serialopen` 0x5490C0, `serialset` 0x549350, `waitserialin` 0x549810 | `win\comm.c` | COM port |
| Modem (Hayes AT) | 0x54A1B0 (response matcher), 0x54A4F0 (command), 0x54A670 (attention), 0x54A9D0 (disconnect) | `cmn\capture.c`? (string 0x578190) | `CONNECT 1200..28800`, `NO DIALTONE` table 0x5782A0.. |
| Modem (TAPI) | `TapiSetup` 0x4E6A40 … `TapiGetModemHandle` 0x4E72D0, hang-up 0x4E73B0 | `win\tapipkt.c` | `lineMakeCall`, `lineDrop` ("Hangup - lineDrop processed") |

All **confirmed** by the error-context strings (`DAT_005832BC` = function, `DAT_005832B8` = file)
except the `cmn\capture.c` attribution of the AT-command code (strong: only `0x578190` lies in that
string block). There is no TCP/IP: the only WSOCK32 socket is `socket(AF_IPX=6, SOCK_DGRAM=2,
NSPROTO_IPX=1000)` (confirmed, EXECUTABLE.md).

### NET_* service functions (confirmed by string xrefs)

Each `NET_x` function calls `FUN_00547860` (sanity check) and then a slot of the service vtable
`[conn+8]`:

| Function | Address | vtable slot |
|---|---|---|
| NET_getservices | 0x547880 | +4 (enumerates the services, called twice by 0x4E624C: count, then fill) |
| NET_initservice | 0x547920 | +8 (opens a service; returns the connection pushed onto the list) |
| NET_killservice | 0x547A80 | +0xC |
| NET_getgames | 0x547AD0 | +0x10 |
| NET_setgame / NET_readgame | 0x547AF0 (one block) | +0x14 / +0x18 |
| NET_newgame / NET_updategame | 0x547B30 | +0x1C / +0x20 |
| NET_shutgame / NET_opengame | 0x547B70 | +0x24 / +0x28 |
| NET_endgame | 0x547BB0 | +0x2C |
| NET_getplayers / NET_killplayer / NET_setfilter / NET_initbroadcast / NET_sendbroadcast | 0x547BF0 (one block) | +0x30.. |

Session discovery is the gathering service: games are announced and listed through
`NET_initbroadcast` / `NET_sendbroadcast` / `NET_getgames` (strong; the slot bodies of the IPX
service were not traced byte by byte).

### IPX socket (confirmed, 0x548330)

`socket(6, 2, 1000)`; `setsockopt(SOL_SOCKET 0xFFFF, SO_BROADCAST 0x20, 1)`;
`setsockopt(0xFFFF, 0x400F, …)` and `setsockopt(NSPROTO_IPX 0x3E8, 0x400F, …)` (0x400F =
`IPX_RECEIVE_BROADCAST`, strong); a 14-byte `SOCKADDR_IPX` zeroed, `sa_socket = htons(0x452)`,
`bind`, `getsockname`. The same port 0x452 is used for the outgoing broadcast (0x548436).

### Serial and modem connections (confirmed constants, 0x4E6540 / 0x4E7770)

Both open a packet connection through `FUN_004E52D0` with a parameter block:
`+0x2C` window size (serial **3**, modem **6**), `+0x2E` = timer rate/16, `+0x30`/`+0x32` timeouts
(serial rate/10, modem rate/4; rate = `DAT_0057F3E4`), transport vtables 0x58CFFC (serial) and
0x58D028 (modem).

## 2. Game layer: commands of `FUN_00459B84` (EAX = command)

| Cmd | Function | Meaning | Conf. |
|---|---|---|---|
| 0x00 | 0x459814 | init: critical section 0x65F670, `CONN` init 0x4E5400, WinSock 0x4E624C, buffers 0x4596E8, 9 queues, 8 machine slots (+0x74 = machine id, +0x18 = buffer), 0x400 free messages, record callback 0x457B08 | confirmed |
| 0x01 | 0x459988 | shutdown | confirmed |
| 0x02 / 0x03 | — | set / get connection type `DAT_0065F634`: **1 serial, 2 modem, 3 IPX** (open paths 0x45936C) | confirmed (type numbers), strong (names: COM port vs phone number / TAPI) |
| 0x04 | — | `DAT_0065F638` "service open" | strong |
| 0x05 | 0x45936C | open the connection of the selected type (1: COM port from cmd 0x24 → 0x4E6540; 2: phone number from cmd 0x23 → 0x4E7770, no number = answer; 3: IPX 0x4E6178) | confirmed |
| 0x06 | 0x459598 | close / hang up (also IPX service shut 0x4E6210) | confirmed |
| 0x07 | 0x459468 | start network game (serial/modem: who answered first becomes host, `DAT_0065F640 = 0x65F650 < 0x65F64C`) | strong |
| 0x08 / 0x09 / 0x0A | — | server machine id `DAT_0065F644` / own id `[0x65F7F8+0x74]` / am I server | confirmed |
| 0x0B | — | error flags `DAT_0065F664` (bit 0x10 = out of message buffers, 0x457B6C; bit 1 = barrier from self) | confirmed |
| 0x0C | — | network game running `DAT_0065F654` | confirmed |
| 0x0D / 0x0F | 0x459A40 / 0x459A64 | active machine mask (IPX: `DAT_0065F6FA` from the server; else 3) / machine count (IPX: bits in the mask; else 2) | confirmed |
| 0x10 | — | tick-callback gate: 1 when the network game is up and ≥ 5 frames/records are queued | confirmed |
| 0x11 / 0x12 | — | queue-depth gates (≥ 4) | confirmed |
| 0x14 | 0x458D34 | barrier: counter `[slot+0x7C]` 1..31, broadcast (control sub-code 3), wait until every machine reports the same counter | strong |
| 0x16 | 0x4590DC | flush: drain queues, reset counters (used around match start/end) | strong |
| 0x17 | — | tick stamp: every 10th call copies the 2-byte counter `0x65F804` to `0x65F806` (message bytes 1..2) | confirmed (code), hypothesis (purpose) |
| 0x18 | 0x4583C4 | **submit the local pad record** (EDX = data, EBX = length 0x12), type 1 | confirmed |
| 0x19 | 0x458484 | **fetch the next merged frame** (copies 0xFA bytes); type-2 messages are skipped | confirmed |
| 0x1A / 0x1B / 0x1C | 0x458518 / 0x4585C8 / 0x4585A0 | send / receive / peek a 4-byte event word (type 2) | confirmed |
| 0x1D / 0x1F | 0x45880C + 0x458688 | send a blob (client to server / server to all) | confirmed |
| 0x1E / 0x20 / 0x21 | 0x45888C | receive a blob (0x21 = wait until one arrives) | confirmed |
| 0x22 | 0x4E7810 | modem reset / enumerate ("resetmodem Failed") | strong |
| 0x23 | — | phone number (EDX = string, BL = flag) → `DAT_0065F908` | strong |
| 0x24 | — | COM port → `DAT_0065F903` byte 3 | strong |
| 0x25 | — | record phase callback `DAT_0065F808` | confirmed |

## 3. Messages

Messages live in 0x100-byte queue elements; the transmitted message starts at element +4 and is
copied as **0xFA bytes** (0x3E dwords + 1 word, 0x458484 / 0x457CA0). A received datagram is a
sequence of 0xFA-byte messages (receive loop 0x457D10, `add ebp,0xFA`).

| Offset | Size | Field | Conf. |
|---|---|---|---|
| +0 | 1 | bits 0-2 sender machine id (0..7); bits 3-5 type (1..6); bits 6-7 phase / fragment code | confirmed (builder 0x457C50: `(DL&7) | (BL&7)<<3 | (CL&3)<<6`) |
| +1 | 2 | tick stamp word `DAT_0065F806` | confirmed |
| +3 | 2 | payload length | confirmed |
| +5 | 1 | server's active-machine mask `DAT_0065F6F9` (clients copy it to `DAT_0065F6FA`, 0x458484) | confirmed |
| +6 | ≤ 0xF4 | payload (0xF4 = largest single fragment, 0x458688) | confirmed |
| element +0xFE | 1 | pending-recipient bitmask; the sender 0x4580F4 sends to each machine whose bit is set and clears the bit when `FUN_004E54E0` accepted it | confirmed |

Types (receive dispatch table 0x457CD4, senders by `BL` of 0x457C50):

| Type | Sender | Receiver | Meaning |
|---|---|---|---|
| 1 | 0x4583C4 (cmd 0x18) | 0x457D8D: accepted only if bits 6-7 equal the current phase callback value, queued per connection (+0xD8) | one machine's pad record for one tick |
| 2 | 0x458518 (cmd 0x1A) | 0x457E02 → frame queue 0x65F6FC | 4-byte event word (e.g. 0x0004xxxx closes the connection, 0x478299) |
| 3 | 0x458AE0 (server) | 0x457E7A → frame queue 0x65F6FC | **merged frame**: length = record length × machine count (×8 on IPX, ×2 serial/modem, 0x458A18), record of machine m at +6 + m × len |
| 4 | 0x458334 | 0x457EAE, sub-code byte +6, dword +7 | control: 1 = machine-id request/assignment (server answers with the connection's slot index +0x70), 2 = peer done (+0x78), 3 = barrier counter, 4 = call start time (serial/modem host choice), 5 = error flags |
| 5 / 6 | 0x458688 | 0x457FA0 by phase (table 0x457D00) | blob fragments: phase 0 = header (+7 u16, +9 dword total size), 1 = middle, 2 = last; bulk data CRC-16 `FUN_004994D0` (table 0x586888 = reflected poly 0xA001, init 0xFBEA) checked into the blob record +0x14 |

## 4. Lockstep tick exchange

```
MatchLoop_tickTimerCallback 0x41B704 (100 Hz timer, every 30/100):
    if (!net(0x10)) pad(2)                    // FUN_00460CC0: sample + submit, unless >= 5 queued
    pendingTicks++ (DAT_0057C608)
FUN_00460CC0: record 0x6605F4 (0x12 bytes) cleared; device mode pad(8) 0/1/2 -> 0x48110C / 0x481264 /
    0x48135C fill it; net(0x18, record, 0x12)  // FUN_004583C4: type-1 message to the server
server FUN_00458AE0: when every active machine's record queue has an entry (qsafeiterate,
    DAT_0065F660): build a type-3 frame (FUN_00458A18 copies record m at +6 + m*len), send to all
MatchLoop_runPendingTicks 0x41B764: for each pending tick:
    FUN_0042E618: if (!pad(3)) break          // FUN_00460D58: net(0x19) -> frame 0x660684 (8 x 0x12)
                  pad(4, 0x62BAB0); DAT_0062BAAC += 3
    MatchLoop_stepTick 0x41B8AC
  unconsumed ticks stay in DAT_0057C608 (0x41B859: sub esi,ecx) -> the loop stalls until the frame arrives
```

All **confirmed** except the server-merge trigger condition (strong). Consequences:

- Star topology on IPX: every client's record goes to the server, the server sends the merged frame
  to everybody (including the record of the recipient). Serial/modem: two machines, frame of 2 records.
- Input delay: local sampling runs ahead of execution by up to 5 frames (command 0x10).
- A missing frame never skips a tick: the game waits (`FUN_0042E618` returns 0).
- No rollback, no prediction.

### Pad record (0x12 bytes per machine, frame = 8 records at 0x660684)

| Offset | Content | Conf. |
|---|---|---|
| +0 | u16 "key" word; the first non-zero one of the 8 records is published (0x6605EC, machine 0x6605EB; pad commands 0xD/0xE) | confirmed (code), strong (use: menu keys / pause) |
| +2 | low 2 bits = d-pad orientation from callback 0x6605F0 (→ pad word bits 14-15) | confirmed |
| +3 | keyboard extra keys (Z X C V F R → pad bits 16-23, only for keyboard devices `desc+0xB == 1`) | confirmed |
| +4 + 2·s | u16 per local device slot s: bits 0-3 d-pad, bits 6-15 → buttons 0x10..0x2000 | confirmed (`Input_readPadBits` 0x4664F8) |

## 5. Synchronisation checks and desync

None. No code path sends or compares simulation state: the only integrity checks are the packet
layer's sequence/window logic and the CRC-16 on blob transfers (`FUN_004994D0`). A desync (e.g. a
machine reading local input outside the frame, as the readme's input-timing note describes) is not
detected by the game (strong: searched every caller of `FUN_00459B84` / `FUN_00460E44`, table in
section 2; none transmits state).

Event-queue messages (0x4783DC, shown by the FE loop through 0x477F88(0x11/0x12)): event id (word >> 16 & 0x7FFF)
4 → FCLG 0x54 "%s has left the game", 5 → hang-up + table reset (0x4666CC) + FCLG 0x418 "Game out of sync.",
6 → FCLG 0x42 (version mismatch, below). Events 4 and 5 come from the net-layer callback 0x477ED0 (registered with
0x459B84(0x25), stored at 0x65F808): code 2 → 0x477E0C posts 0x80040000 | machine (a machine left); code 3 →
0x477E78 resets the owner (0x460E44(9)) and the table (0x4666CC) and posts 0x80050000. Code 3 is raised by 0x458C04
(from 0x458C5C / 0x458C8C: server, network running, 0x65F664 == 0): for every machine it compares the head queued
record's bytes +5 / +6 with the server's own and on a mismatch sets 0x65F664 = 2 → callback 3. Those bytes are the
packet header after the first (tick / sequence [INFERENCE]), so "out of sync" is a transport-sequence check, not a
game-state comparison. The port maps it onto its state-hash desync (`net::State::Desynced` → FCLG 0x418) and a
machine's Bye / time-out in a running game (`Session::lostMachine`) onto FCLG 0x54.

### Start synchronisation 0x477D00 (confirmed, code)

MLTIPLYR SM_PURGE with a running game calls 0x477F88(7) = 0x477D00, each step followed by a barrier
(0x459B84(0x14)): 0x477988 the server draws the input seed (0x466FD0) and every machine seeds 0x466FA0;
0x4779B4 the machine-name table 0x6692AA; 0x477AAC clients send "$FIFAFEVER$VERSIONV7-2-33" +
"$FIFAVER$AI-verV21-8-3" + "$FIFAVER$FCDBV12-9-8" + "$FIFAVER$TOURNAMENTV14-5-6" (0x5903F8 / 0x5903FC /
0x588928 / 0x588930), the server compares and queues event 0x80060000 on a mismatch (FCLG 0x42 "You are
playing different versions of the game, synchronization may fail." — a warning only); 0x477F88(0x13,
0x66C640, 0x98) the selection block (team 0x66C642[2], league 0x66C646[2], match team 0x66C64A[2], match
league 0x66C64E[2], default stadium 0x66C654, two 0x40-byte team names 0x66C658); 0x477C20 the options block
0x633023 (0x39 bytes; clients copy +0A..+14, +21..+26 — +24 = language through 0x4A8180 — +2C, +2D, +2F/+30,
then every machine clears 0x65EF54 bits 8..16 and runs 0x44E2E8); 0x439FB0(0xFFFF) the server's user tables
(0x439B88 container, clients 0x439D18); 0x47498C. Files loaded during a network game (options.sav,
default.sav, game saves, replays: 0x43B1DD, 0x43B3CF, 0x43A279, 0x436996, 0x43BAB8) are read by the server
and sent with the bulk commands 0x1F / 0x21. FCDB.DBI and the other CD data are never compared.

### Front-end input in a network game (confirmed, code)

0x460E44(4) (FE loop 0x45B877) copies the record of machine 0x6605EA (set by 0x460E44(0xA), reset to 0 by
0x460E44(9)) and replaces its word +0 by the merged key word 0x6605EC. 0x6605EA is 0 except while an F11
(hang-up box, 0x487283) or F12 (quit box, 0x4872C0) box raised by machine 0x6605EB is up (callbacks
0x477DC8 / 0x48730C reset it) and in the in-game pause (0x41B3E1; 0x43D6CF sets it to the server). The
F1..F10 targets act only when 0x6605EB is the server (0x487105). So only the host navigates the front end.

Devices (0x42E192 → 0x4813D0(class, type, …, reader)): keyboard class 1 type 1 (0x42E2D0, key 0), mouse class 2
type 2 (0x42E3E4, key 1, only when 0x4577B0 succeeds), joysticks class 3 with type 6 or the table 0x57DFAC
type (keys 2..). 0x480D24 skips class 2 and masks class 1's word to 0xC00F (0x480D7D): the keyboard never
reports start (0x2000) in Controller Select.

## 6. Chat (F9) and hang-up

- Chat (strong): `FUN_0051E5A8` builds `[own machine id (cmd 9)] + text (≤ 0x1C2 chars, NUL)` and
  sends it as a blob (cmd 0x1D, length strlen + 2); `FUN_0051E630` receives (cmd 0x1E) and prints
  it with the sender's name (pad command 6 → name lookup). UI: `..\global\CHAT.FSH` (object OCHAT,
  0x51D594), in-match pause entry `pmchat` (0x42AF4C), front-end object CHT1 on MLTIPLYR.
- Hang-up (confirmed): command 6 (`FUN_00459598`) drains the queues, closes the IPX service
  (0x4E6210) or the connection; TAPI `lineDrop` path at 0x4E73B0 logs "Hangup - lineDrop processed".
  A remote close arrives as event word 0x0004xxxx (type 2), on which 0x4782A8 calls command 6 and
  resets the device table (0x4666CC).

## 7. Local multiplayer: controllers, machines, sides

- Machine table 0x6648CC: 8 machine blocks × 0x68 bytes; each has a used list (+0) and a free list (+0x1C),
  both sorted by slot (insert 0x499CD0, comparator 0x465938; pop head 0x499B90, find 0x49A020, find + unlink
  0x49A1D0), and **4 device entries of 0xC bytes at +0x38** (0x466798 initialises entry +8 = slot 0..3,
  once, flag 0x6648C0). Device entry: +4 machine index (dword), +8 slot (byte), **+9 side (0 home, 1 away,
  2 none)**, +0xA device key (registry index, 0xFF none), +0xB device type (1 keyboard, 6 gamepad, else
  Gravis). Side counters 0x6648C2[0..2], total 0x6648C8, repaint flag 0x6648C1. Reset 0x4666CC (start-up,
  network connect / remote close 0x477E87 / 0x4782B6 / 0x4784B7): all entries to the free list with side 2,
  counts 0, 0x481050 (local device bindings), flag set. Confirmed.
- Controller Select (FCONTROL, 0x465E48). SM_INIT 0x4660E5 sets input mode 1 (pad command 7, byte 0x6605E9;
  SM_PURGE 0x465E75 sets 0 and clears 0x6648C1); in mode 1 the FE loop 0x45B88E sends SM 0x20 every input
  frame and the record builder 0x481264 writes per local device (0x480D24) the slot word at record +0xA +
  2·key: bits 0..4 device type, 5..9 key, 10..13 the direction nibble, 14 start (pad 0x2000). The device
  read 0x480B40 latches: in mode 1 left (8) / right (4) through 0x480AD4, always 0x2000 / 0x1000 through
  0x480A40 — a held bit reads 0 and is reported once, on the first read after its release. SM 0x20
  (0x465EDA..0x4662EC) reads the frame (pad command 5) and for machine m = 0..7, slot word d = 0..3: start
  on a host-machine (cmd 8) device that is in the table, out of game (0x45C224 = 0) → 0x465C08 (the loading
  screen); direction 8 → side 0, else 4 → side 1, else nothing. A used entry with that key on the same side
  goes back; on the other side it is removed (sound 2, count−−, 0x465C94, own machine: 0x480FB8 unbind and
  icon hidden, total−−, side 2, key 0xFF, to the free list). A new key takes the free-list head unless
  total ≥ 0x14 or the side's count ≥ 0xB (then back to the free list): machine, slot, side, key, type =
  word & 0x1F, sound 2, count++, 0x465C94, own machine (cmd 9): 0x480F20 bind device → slot and icon shown,
  total++. Finally 0x6648C1 → repaint 0x465D7C (own machine's entries: HL + CN<side><row>). Icon 0x4659BC:
  shape KEYB / GPAD / GRAV (in game KEYL / GPDL / GRVL, R for away), out of game the HL gets image msgs 0x50
  (palette restored) and 0x53 (0x44A058: palette × row colour 0x465780 = yellow / green / blue / red).
  TMM 0x465C94: network (cmd 0xC) TMM1/TMM3 shown, TMM2/TMM4 = "%d" side count. Confirmed. Because every
  machine applies the same frames, the table needs no separate sync.
- Binding at kick-off `FUN_00466600(Input_assignController 0x4554C0)` (Match_run 0x40A6ED):
  unbinds the 20 controller slots (team 2), then for machine m = 0..7, entry d = 0..3 with side ≠ 2:
  `Input_assignController(controller = running index, team = {0,1,2}[side] (table 0x4657C4),
  devType = entry+0xB)` and `0x664C0C[controller] = &entry`. Confirmed.
- Reading: `Input_readPadBits(c)` 0x4664F8 fetches the current frame (pad command 5, all 8 records)
  and reads the word of `record[entry.machine] + 4 + 2 * entry.slot`. Confirmed.
- So any number of humans per side (≤ 4 devices per machine, ≤ 20 controller slots); a controller
  takes the team-mate nearest the ball (`Input_assignController`), and player switching per human
  runs in the sim (`swapControl` 0x466DE4, `nthController` 0x466E34, `Player_transferControl`
  0x452884). A local game is the same path with one machine (machine 0).

## 8. MLTIPLYR screen and settings files

- Screen `DATA/FEART/MLTIPLYR` (handler 0x4FBA58): objects MODT (connection type), COMP (COM port),
  MODM (modem), SERL (serial), INIT / JOIN (host / join), DIAL / WAIT (dial / wait for call), MNAM
  (machine name), GNAM (game name), SLST/SLS2/SLS3 + NAML/GAML (session / player / game lists), EJCT
  (eject a player), CHT1 + EDTB/EDTT (chat), SAVE / DELE (phone directory). Confirmed (layout/INC).
- `user\mltset.dat`, 0x68 bytes (loaded 0x4FBAE4 into the screen state +0x6CC, saved 0x4FBE28):

  | Offset | Field | Default (no file) |
  |---|---|---|
  | +0x00 | u8 connection-type index (MODT) | 0 |
  | +0x01 | char[0x33] machine name (MNAM) | text 0x562 "Machine Name" |
  | +0x47 | char[0x20] game name (GNAM) | text 0x40E "Game Name" |
  | +0x67 | u8 COM port index (COMP; the dword at +0x64 `sar 24`, passed to command 0x24; AR01/AR02 cycle it mod 8) | 0 |

  Confirmed offsets (0x4FB1B8, 0x4FB1D2, 0x4FB233, 0x4FB308, 0x4FBB05..0x4FBB49); the default texts
  match the shipped `user/mltset.dat` ("Machine Name" at +1, "Game Name" at +0x47, type 1).
  Byte +0x67 is the COM port: 0x4FA8D8 cycles it (length 8) and the serial set-up reads `[+0x64] sar 24`.
- `user\mltdir.dat`, 0x18C0 bytes (0x4FBB4E): phone directory, 0x63 × 32-byte names at +0 and
  0x63 × 32-byte numbers at +0xC60 (default text 0x321, loop 0x4FBB79..0x4FBBDC). Confirmed.
- Connection types, table 0x58E31C (3 × {text id, service number, object list}): Modem (text 0x5A6,
  service 2), Network (0x629, service 3 = IPX), Serial (0x88E, service 1); MODT/BTR1 cycles the index,
  the refresh 0x4FABF8 shows only the type's objects. Network widgets 0x4FAEC8: GAMS shows 0x530 "List
  of Games" before joining, 0x531 "List of Machines" after; game rows 0x4FB3C4 `"%s (%d)"` (name,
  machines), player rows 0x4FB598. INIT hosts, JOIN joins the selected game; the list refresh 0x4FB670
  runs every 0xC8 centiseconds.
- Lobby event words (sent with command 0x1A, polled 0x4FB8B0 on SM_TICK): 0x20000 = host started (every
  machine goes to MATCHSEL); 0x30000|m = eject machine m (box 0x11B on the host first, the ejected
  machine leaves and shows 0xA12, 0x4FB760). IC03 (start) is enabled on the host once 2+ machines are in
  the game and 0x32 cs passed; IC01 asks 0x11C, IC02 0x121.
- Serial / modem: SERL/DIAL/WAIT open a set-6 box (0x33E "Establish Serial Connection", 0x33F
  "Establishing Connection", 0x9DD "Waiting for Call"); a failed service open shows 0x333 "Error
  Establishing Connection". The modem device list comes from TAPI (`lineInitialize`/`lineGetDevCaps`).

## Not traced

The IPX service's slot implementations (gathering wire format of `NET_sendbroadcast`, the reliable
layer's packet header and window/ack algorithm in `cmn\packet.c`) and the in-match network pause
handling. The modern protocol does not depend on them:
it reproduces the game-layer semantics above, not the IPX wire format (no IPX on current systems).
