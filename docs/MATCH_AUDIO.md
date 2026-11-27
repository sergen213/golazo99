# Match audio (`audio/src/match`, library `f99_match_audio`)

Reconstruction of FIFA99.EXE v1.1's in-match audio: the EA "AUDIOCMN" AI-audio library
(`$FIFAVER$AUDIOCMNV19-1-32`, code 0x4A0F0C..0x4A3A00 and 0x503E30..0x5056D8), the game-side
detectors that feed it (0x46A7DC.., 0x4D4400..0x4DA000), and the game's speech/crowd/SFX glue
(0x431E68..0x435554). API: `audio/include/f99/audio/match_audio.hpp`. Tool:
`f99-commentary-sim`. Tests: `tests/test_match_audio.cpp`, `tests/test_match_audio_original.cpp`.

Status legend: traced = from disassembly; *[inferred]* = behaviour chosen where the exe was not
traced (each also marked in the source).

## Architecture

```
f99::sim events (+ ball/shot snapshot) ──> Director ──> timeline of cues (sim frames, 60 Hz)
                                             │              │
                         AIAUD rules, speech queue,         └─> Player ──> f99_audio Mixer
                         crowd level, ball sounds                (streams .STR, BNK patches,
                                                                  CROWD.BNK loops)
```

`Director` uses the exe's `rand` 0x49715C (`f99::audio::Rand49715c`, seed 0x4971C2) as one stream shared with
the front end: `MatchPlayOptions::audioRand` hands the front end's state in and the match's state back. The
draw order follows the exe for every ported consumer (match load 0x40A5D4: PLRS set 0x433D0C, chant init
0x431E68, commentary timers 0x46A534, permutation 0x4A115C, cursors 0x4A111C; per frame: crowd functions,
chant / crowd callbacks, shouts, detectors). It diverges where unported detectors draw in the exe, and SND voice
starts whose patches randomise pan / volume / pitch (tags 0x0D / 0x0F / 0x11 / 0x1F / 0x23 via 0x52A840) draw
from the same rand on the sound timer thread (timing-dependent in the original; no FIFA 99 crowd or chant
patch sets them). A standalone match seeds `seed << 25`. Time is the sim frame counter `DAT_0065F1D4`.

Callback wiring (traced, 0x4352C4): speech = `0x4A1030(EAX=0x434A04 name, EBX=0x434F18 variant
count, ECX=0x434980 play, push 0x43493C play+tail)`; `0x4A12F8(EAX=0x433C18 SFX, EDX=0x433C30
SFX ex, EBX=0x432F14 crowd event, p1=0x432FE0 crowd control, p2=0x4323B8 chant start, p3=0x432580
chant fade, p4=0x432F88, p6=0x43506C duck)`. Per-frame entry: `Sim_frame` -> 0x46A7DC ->
0x504FE4 / 0x4A16E0.

## Data

| Data | Use | Source |
|---|---|---|
| Rule table, 1110 x {cooldownClass, queueMode, percent} | per speech group | **baked in the exe at 0x58E984** (generated `aiaud_tables.inc`). `AiAud_tableName` 0x46A3AC is only called with AL=1, so `AUDSPC.W*` are never loaded. The table equals `AUDSPC.WB` except groups 424 (mode 2, file 0) and 426 (mode 2, file 1). |
| Cooldowns 0x503EF0 | frames per class: 0, 120, 300, 600, 900, 1200, 1800, 2700, 3600, 7200, 18000, 36000, 72000, 162000, once | generated |
| `AUDSFX.W` (484 bytes) | loaded over 0x58F688 by 0x46A38C: crowd/ambience/SFX parameters (offsets below = address - 0x58F688) | runtime |
| SPEECH.INF/.STR, PLAYERS/TEAMS/STITCHED.OFF/.STR | phrases and names (SPEECH.md) | runtime |
| SFXS/GAME0x.BNK, PLRS0x.BNK | ball/whistle patches, player shouts; set 00 or 01 drawn at random per match (0x433D0C) | runtime |
| CRWD/CROWD.BNK + CROWD.CRD | crowd loops and curves (CRD.md) | runtime |

Generator: `reverse/audio/aiaud_tables.py FIFA99.EXE [AUDSPC.WB] > audio/src/match/aiaud_tables.inc`
(also emits the crowd phase table 0x4A1AAC, ball-sound class gaps 0x4A1230, kind lists 0x4A1298).

## Commentary rules (traced)

**Request `say(group, ctx)` = 0x5042F8.** Group remap 0x504648, rule check 0x5044CC, variant
0x4A11C0, crowd duck 0x4A38F8, play callback with the group's queue mode; afterwards the group's
last-played frame and play count (table 0x667350, 12 bytes per group) and the global last-speech
frame 0x667358 are updated *even when playback was refused by the queue*.

**Rule check 0x5044CC** (returns 0 ok, 1 no variants, 3 refused):
1. no recording -> 1;
2. `rand % 100 >= percent` -> 3;
3. queue mode 0 only: refused if fewer than 90 frames since the last name call (0x6673F4, f64
   0x575CE4) or 60 since the last speech (0x575CEC);
4. played before and (class 0xE or frames since last < cooldown[class]) -> 3.

**Candidates** (detectors offer alternatives): `0x503FEC(group, follow, ctx)` remaps, rule-checks
at insertion and inserts into a 20-slot list sorted by play count (after equals, 0x504080);
`0x504128` picks uniformly among the leading entries with the lowest play count (0x504194),
plays it without further checks (0x504234) and then requests `follow` with `say` unless it is
0x8000. `0x503FB8` clears the list (every detector starts with it).

**Variants 0x4A11C0:** one shuffled permutation of 0..max variants (0x4A115C, max over all groups
0x4A10EC) is shared; every group walks it from its own cursor (random start, 0x4A1114),
skipping values >= its variant count. Variants therefore cycle without repeats per group.

**Fallback request 0x50459C:** plays the group (mode from the table) and, if accepted, appends
group 0x433 variant 0 in mode 1 (callback 0x43493C).

**Group remap 0x504648** (English speech, `DAT_0065EF08` = 0): `DAT_0065EF40` maps 0x275 -> 0x276
and shifts 0x271..0x2D3 by -99, 0x20C/0x20D by -2, 0x206..0x209 by -4; `DAT_0065EF44` selects the
alternate set (< 0x44 +0x46; 0x11D..0x157 -0x3B; 0xCC..0xE1 and 0xA0..0xB5 -0x16; 0x20C -> 0x20D;
0x183..0x198 -0x16; 0x341..0x37A -0x46). Both flags are set by 0x52D530 from a competition field
(+0x114F0 >= 0x7FFF / >= 0x4CCC) when the current round is the last one; `Options` exposes them,
default off (friendlies).

## Speech player (traced, 0x433E34..0x435124)

Fragments come from a node pool (0x62C1F4) into a queue (0x62C210) feeding the playing list
(0x62C22C). The queue gate 0x434CDC uses the group's mode: **0** only when both lists are empty,
**1** append, **2** flush both lists (0x434D1C) then append; the Director emits `speech_stop` and
cancels already scheduled fragments. Handler = `SPEECH.INF flags & 0x7F` (table 0x433E0C):

| Handler | Fragments | Groups |
|---|---|---|
| 0 (0x434A50) | phrase | most |
| 1 (0x434A6C) | team name (clip 2) + phrase; needs the context player's team | 741..759 (18 groups) |
| 2 / 3 / 4 | player name + phrase / phrase + team / phrase + player | unused by the data |
| 5 (0x434C58) | phrase + home team clip 0 + away team clip 1 | 526..717 (148 groups) |

Player name clip = `(flags & 0x80) >> 7`. If any part is missing the whole phrase is dropped
(0x499C20). Team clips (0x4341C8 / 0x4342A4): per team three TEAMS.OFF clips
{base, base+1, 4}, base 2 with `DAT_0065EF40`. Names of both squads (17 each) are preloaded
(0x434390 / 0x434614 PLAYERS, 0x4346EC STITCHED). Context: EAX = context player's FCDB id
(`[[ctx+0x24]+2]`), EDX = its team side (`[[ctx+0x20]]`).

Name-only API 0x434A04 (`sayName`): kind 0/1 = PLAYERS clip 0/1 in mode 0, kind 2 = STITCHED name
in mode 2 (tables 0x433DF0 / 0x433DFC / 0x433E00).

**Crowd duck** before every phrase (0x4A38F8 -> 0x43506C): cut = `40 + (L - c0) * 20 / (c1 - c0)`
with the crowd level L clamped to [c0, c1] = AUDSFX[0xC2], [0xC3] (20, 100), i.e. 40..60 %; 40
with the ball in a penalty area (0x455D98 *[inferred: penalty-area test]*). Fade down 0x24 frames,
back 0x5A frames after the speech. The extra cases for flags 0x667308/0x667334/0x667368/0x66730C
(10, 15, 30 %) are not modelled.

## Detectors

| Sim event | Exe routine | Behaviour |
|---|---|---|
| goal | 0x4D7FE8, 0x4A2CD4, 0x4D8BC8, 0x4D9000 | crowd jump 0x4A2CD4: 100 + event 2; own goal 80 + events 2, 4; away scorer (team index 1) 90 + events 2, 0xC. Open-play branch 0x4D8AB7: speed < 8.0 and height < 0x30 -> candidate 0x1F8 (+0x25) and pick; speed >= 27.0 -> 0x1EE (+0x1B); speed >= 15.0, lateral >= 0x1C8+0x20, not a keeper -> 0x1F3 (+0x20); distance >= 0x4B0 or speed >= 25.0 -> 0x1ED (+0x1A); always 0x1EC (+0x1A). Shot distance >= 0x690 -> 0x1F7 (+0x24) *[inferred: branch not decoded]*. Then 48 % (`rand%100 < 0x30`): stitched scorer name (mode 2) followed by "Nth goal" 0x3E0..0x3E5 (table 0x4D549C) unless the scorer's side now leads/trails by more than one, then group 0xF (second goal) or 0x1A; otherwise pick. The cup/score special cases (`DAT_0065F284`, mode 6, 0x667015 branches) are not modelled. |
| save / catch | 0x4D7218 | keeper SFX by outcome (0x4D7B84: 0x1B/3/0x21/4), crowd set to 80 (0x4A2D68), jump table 0x4D71EC: 0/1/3 -> [0x34 long range], crowd event 6, 0x3EF (+0x37), 0x3F2 (+0x38); 2/4 -> 0x3EE (+0x33); 5 -> crowd event 6, [0x430], 0x3EE; 6 -> 0x3F8 (+0x3C); 7 -> 0x3F4; 8 -> 0x3EB; 9 -> 0x3F9; pick; crowd event 0xE/5. The outcome code comes from the keeper state (callers 0x5390D9 10, 0x53A59B 8, 0x53AE24 4, 0x53C0B4 6, 0x53C45C 7); without one, save = 0 and catch = 4 *[inferred]*. History-ring (0x50510C) conditions are not modelled. |
| foul | 0x4D9D20 | class 2 -> 0x19F (+0x3D); else [0x19C on a keeper] 0x19E; pick. Whistle 0x22 (seq 0x47334C). |
| yellow / red card | 0x4D9D20 card branch | second booking -> say 0x3E9; else 0x1A1 / 0x1A0 (both mode 2 in the table). |
| post / crossbar | 0x4D930C / 0x4D9564 (from ball-out check 0x47576C) | thud kind 0x1A; in open play crowd event 6, post 0x383 + 0x29, bar 0x37F; pick. |
| possession | 0x505268 | name the new carrier (`sayName` kind 0) when >= 300 frames since the last speech, outfield player, and the attacking-half flag changed or a new player, with 180-frame name gap, 85 % for a carrier in his own half; success sets 0x6673F4. *[inferred: kind 0, keeper exclusion for `[p+8]`, half side]* |
| pass, cross, shot, header, clearance, keeper kick/throw | 0x4A2F20 | ball sound: header 0x2B; strong kicks (power >= 0x1E0) kinds 25+level, others 20+level (0x13 -> 50 % 0x2C); level = 0x4A3140 over AUDSFX 0x134 rows. Power = player +0x198 (`MatchEvent::kickPower`). |
| kick-off / period end / offside | rules sequences | whistle 0x22 (0x4731CB), 0x23 (0x47226B), 0x22 (0x4736F8). |

Phrase semantics (what is said) are not transcribed; group numbers are the exe's.

## Crowd (traced structure)

Level `L` (16.16 percent, 0x667388) ramps toward a target (0x667384) by `(target - L) / frames`
per frame (0x4A1F00, target clamped 1..100; a new target sets the crowd state 0x667398 = 0; equal integer
parts snap, 0x4A1F9E) and is sent as `SNDcrowdcontrol(L * 511 / 100)` (0x432FE0). Excitement 0x4A1AF8 /
0x4A1E50: bilinear in |ball x| / halfWidth and |ball z| / halfLength between AUDSFX[0xC2] centre 20, [0xC3]
goal line 100, [0xC4] touchline 30, [0xC5] corner 80; x 85 % when an outfield carrier's half
(posI.z >= 0) equals his team's side. Pre-roar 0x4A1CE4 (state 0x667399): a keeper holding with flag 0x20
waits now + 12 frames, then ramps to 60 % of excitement over 0x78; a save (0x4A2D68) re-arms it. Per match
phase (`DAT_0065F22C`, jump table 0x4A1AAC): 0 -> 20 over 960 frames; 1-3, 5, 10, 11 -> 60 % of excitement
over 180; 4 (free kick) -> 5 over 240; 9 (open play, 0x4A1BAB) -> excitement <= 20 or !(flags & 4): keeper
holding holds, else excitement over 0x1E; otherwise one jump (ring kind 7: 100 over 15, else 30 % over 15);
13 (goal) -> 100 over 15; 14..18 -> 100 over 6; others hold.

**Per frame** (0x4A16E0): mode transition 0x4A18F8, crowd function 0x6673A4, chant function 0x6673B4,
crowd callback 0x6673C4, player shouts 0x4A171C (the chant service runs from 0x435554 after). Crowd
functions: A 0x4A1954 (phase 0 → 20 %, phase 0xC → 60 %, over 180 frames); B 0x4A19A4 (state 0 waits until
the level equals the target, state 1 runs the excitement 0x4A1AF8 — so a new target is ramped out before the
next one); C 0x4A1DB4 (shoot-out, unreachable: no period selects mode 2); D only 0x4A19D8. Modes 0 / 1 / 3
end in the possession jump 0x4A19D8 (ported): level > 20, not yet jumped (0x66739C), holder 0x669254 (else
the previous holder 0x669258), phase 9, and ball flags & 4 or goal marker 0x669070 in the ball forecast
(0x4760B4) or ring kind 5 for the holder → level 100 (ring kind 7) else 30 %, crowd state 1.
**Action-history ring** 0x505084 (5 × {u16 kind, pid}, index 0x666FE8 area; lookup 0x50510C with n = 1):
the sim emits `EventType::ActionKind` at its writer sites (0x475333 kind 0 possessor, 0x4752AC append,
0x53F29B 3 (+ crowd event 0), 0x53992F 0xE, 0x4D4400 7, 0x5371EF 9, 0x537A45 / 0x537F8C 5 / 6, 0x538691
0xD, 0x4D45A0 offside 8); a new pid with player slot != 0 clears 0x66739C (0x505188), kind 0xF is sticky.
Not ported (commentary detectors, not modelled): writers in the 0x4D54F8 tree (kinds 4, 2, 1, 0xC, 0xB via
0x4D55A0 / 0x4D5754), 0x4D6054 / 0x4D61BC / 0x4D6364 (0xF, 0; from sim 0x53F75C) and 0x4D9968 (0xA, from
0x46A9C4). The goal jump 0x4A2CD4 sets 100, own goal (0x65F284) 80 + events 2, 4; its argument is the
scorer's team index ([[0x65F288 + 0x20]]): 1 (away) gives 90 + events 2, 0xC; crowd state 1.

**Crowd events** 0x4A2BC4(e): skipped inside the per-event class gap (class AUDSFX u8 0xEA + e, gaps
0x4A1230, last times 0x6673D4); 0x6673BC = now + {180, 240, 300}[rand % 3]; volume u16 0xC8 + 2e · u16 0xE8
/ 100 (e = 4: · 75 / 100) → callback 0x432F14: when the channel-2 volume 0x4354D0(2, v) = v · sfx option ·
100 · 127 / 10⁶ is positive, a random sequence of CRWD.BIG group e (rand % count), SNDcrowdevent 0x49D000
(the CRD record swell: `min(level + rise, peak)`, decay per 100 Hz tick) and the sequence start 0x432D9C.
**Crowd callbacks** 0x6673C4 (p4 0x432F88 = random COMO.BIG sequence at u16 0x6C): A 0x4A2598 (after
trigger 0x23: wait 300 − rand[0x64, 0x68] frames, then once unless trigger 0x24); B 0x4A2624 (every
rand[0x4C, 0x50] frames since 0x6673BC; the B setter draws the first); D 0x4A2680 (every rand[0x5C, 0x60],
the D setter draws rand[0x54, 0x58] first). Player shouts 0x4A171C: open play, not with ball flag 1
(0x669250), not in a shoot-out period (0x65F220 = 3) or game modes 1 / 3; PLRS patch `rand % 17` every
`[lo, hi]` frames (AUDSFX 0x70 + 6*8), pan +-AUDSFX[0xBC], volume interpolated by ball z between AUDSFX
0xB0..0xB6, scaled by [0xB8] %.

**Crowd sequences** 0x432D9C: SND bank CMIDI.BNK (loader 0x4331A8; programs 20..33, stereo EA-XA except 32 /
33, patch volume tag 0x0E 80..120, no pan / root / random tags), SNDseqplayPVB at volume 0 then
SNDseqautovol(0x10 ticks, 0x4354D0(2, v)); CRWD.BIG = 16 nested archives (event 0..15, 2–3 sequences each),
COMO.BIG = 6 sequences; MIDx events: program change, CC 7 (channel volume), CC 10 (channel pan), notes 53–67.
Cue `CrowdSeq` (group, entry, SND tick, target volume) runs on the same sequencer as the chants.

**SND crowd mixer** (Player; cue `CrowdStart` from the match intro 0x46B0BC → 0x433030(AUDSFX u16 0xC0)
→ SNDcrowdstart 0x49CEBC with volume 0x4354D0(2, v), 65 at default options): master 0x586A98 = volume;
the CRD bank-slot loops start (CROWD.BNK patches: volume tag 0x0E 80, pan 20 / 107 / 0 / 127, fine +100
cents on 0 and 3, bend range 4 semitones), then SNDcrowdevent(CRD byte 6). Service 0x49D45C per 100 Hz SND
tick: controller 0x586AAA slews ±4 toward SNDcrowdcontrol's 0x586AB8; ambience 0x49D540 (event swell, then
wander between the CRD groups, docs/formats/CRD.md); c = (ambience · 154 + controller · 358) >> 9; loop i
level = level curve[c] · master >> 23 (SNDvoicevol 0x52A030 → voice level · patch volume / 127), bend =
bend curve[c] (0x52A160 → 0x54FE30: cents = fine + (bend − 64) · range >> 6). The ambience's random draws
(0x52A840, rand 0x49715C on the sound thread) use a separate stream: the original interleaving with the game
thread is timing-dependent. The speech duck (0x43577C ramps the channel-volume factor 0x62C514) is still a
gain ramp on the layers *[approximation]*. Output: the exe's mixer saturates to ±32767 (0x5511D5..0x551289),
as `renderOffline` does; with the master volume the seed-1 match has 24 clipped samples (was 300 when the
loops ran at curve / 127), where crowd sequences, bed and speech peak together. Chants: below.

## Chants (ported)

Code: `Director::initChants / setCrowdMode / chantUpdate / chantTrigger / chantRequest / chantFade /
chantService` (audio/src/match/director.cpp), playback in `Player` (player.cpp); test `test_match_chants`.

**Bank lists** (0x4320B8, at match load): `findfirst("<chant dir>\*.bnk")`, up to 300 files (298 on the CD);
each lower-cased 8-char name (0x43228C) is typed by the first pattern of table 0x57E6E4 it contains (strstr
0x497567). Patterns (0x431F78): 0 `cgener` → type 2; 1/2 `cl%04.4d` of the home/away league (0x48D610 →
0x62BD9C/0x62BDA0) → 0/1; 3/4 `c0%4.4d` of the home/away FCDB team id (team +0x32) → 0/1. When both sides
share the league (team), one random entry of the pair (rand & 1) gets it and the other `cl000000`
(`c0000000`). 0x4321E5 then empties the load list in random order (rand % remaining) into lists 0x62BF04 +
0x1C·n: n = 1 generic, 2 home, 3 away. Default friendly: Manchester Utd 215 (England 37) → `c00215xx`,
`cl0037xx`; AC Milan 143 (Italy 38, no league banks) → `c00143xx`. The league is the one the team was picked
from on the team select screen (0x4AE2E4): `gameplay::MatchSetup::leagues` carries it; without one (standalone
matches) `app/match_play.cpp` uses the first FCDB league listing the team.

**Request** 0x4323B8 (callback p2 0x5872D0): needs a free node of the 3-node pool 0x62BEAC; bank by type
through table 0x431E50: home / away = 0x432510(list 2 / 3) = first entry passing 0x432548 (rejected when
`now < next && count >= 2`, else `rand % count == 0`), generic = 0x4324B8 (a descending walk restarting at
count − 1); none → generic. Fade-in, fade-out, hold × 0x57F3E4 (100) / 60 → timer ticks; volume; load
deadline now + 350. 0x43279C loads `<dir>\<name>.bnk` asynchronously (port: loaded at once).

**Service** 0x4326B0 (from the match loop's audio service 0x435554, first two active entries):
state 1 → SNDseqplayPVB 0x49C5D8 (CHANT.EAM, volume 0), SNDseqautovol 0x49AC60(fade-in, 0x4354D0(1, vol) =
vol · channel 1 · 0x62C518 · 127 / 10⁶; channel 1 = game SFX volume option +0x1E, default 80, 0x62C518 = 100
→ 45 % gives 45), state 2 until now + fade-in + hold; bank record: `now >= next` → count 0, next = now + 6000,
else count + 1. State 2 → autovol(fade-out, −1), state 3 until now + fade-out + 200; state 3 frees the
node at that time or when the sequence stopped (status 0/2). Fade 0x432580(frames) (callback p3): every
started chant ramps to 0 over frames × 100 / 60 unless already fading out sooner, stop 200 ticks later.

**SND sequencer** (exact): the timer 0x65FAA4 runs at 100 Hz (0x45D510(100) from 0x435A95); eacsnd.dll calls
the SND server 0x5274A0 once per rate / 100 samples (0x40293F), which runs the MIDx service 0x49BCF8, so
**one MIDx tick = 10 ms**. Per tick and sequence: the volume step 0x49BBD4 (cur += step, clamp at the target,
below 0 stops the sequence 0x49C890; the new volume goes to every voice as chanvol · (cur >> 16) / 127), then
the events due: the delta byte read before an event is the wait **after** it (0x49BD7D..0x49BDD5), and a
next status F0 2F ends the sequence. Autovol 0x49AC60: `step = ((vol << 16) − cur) / time` (time ≤ 0 → 1),
only while playing. CHANT.EAM: tick 0 programs ch0 = 0, ch1 = 1; tick 5 volume 127 both; tick 7 note 60
vel 120 on ch0; tick 9 on ch1; note-offs at ≈ 6400, end ≈ 6600. Chant banks hold one looping recording
(e.g. `c0021500`: 91861 samples at 16 kHz EA-XA, loop 0..91859) in programs 0 and 1 with patch pan
(PT tag 0x0C) 0 / 127: a hard-left / hard-right pair 20 ms apart.

**SND voice level** (traced): patch tags parsed by 0x529A0C into 0x5293E8 defaults; voice start 0x529588:
level byte = min(127, tag 0x0E + random(tag 0x0F)) · velocity / 127, pan = tag 0x0C + random(tag 0x0D) +
channel pan (CC 10) − 64 clamped 0..127, pitch cents = tag 0x10 − (root tag 0x07 − key) · 100; tag 0x06 is the
voice-allocation priority (0x528F0C steals the lowest, byte +0xE; inaudible with ≤ 32 voices); tag 0x13 is the
FX-bus send (· SNDfxmasterlevel 0x6828D0 / 127², 0x52994B), and the game sets the FX master level to 0
(0x4A3AE8 from init), so inaudible. Level 0x54FFD0 = vol · byte · envelope (tag 0x19 table, default 0x593500
= constant 127) · master 0x681AE5 (127) / 127³ with vol = channel volume · seq volume / 127. Balance
0x55C170: L = R = level; pan < 64 → R = pan · level >> 6; pan > 64 → L = (127 − pan) · level >> 6 (centre =
full level on both sides). The software mixer (0x552DDE, flag 0x57F3C0 clear) multiplies samples by L / 127
and R / 127 (float 0x5A0310 = 1/127; mix loop 0x552E6E). The Player plays each voice as two hard-panned
sources (left / right sample channel) with exactly these gains; pitch via `Mixer::setPitch` *[equal-tempered
cents → rate inferred]*. The level slide of ±1 per mixer block (0x52BEB3) is not modelled.

**Crowd mode machine**: init 0x4A1498 at the period-0 start only (0x454CC2, `0x65F224 == 0`) → mode table
0x4A12D0[0] = 0 (the table is {0, 1, 1, 1, 2}, but later periods never re-init, so mode C is unreachable);
crowd state 0x667398 = 1. Per frame 0x4A18F8: mode 0 → 1 when phase 0x65F22C = 9, modes 1/2 → 3 at phase
0x10/0x11. Setters: 0x4A1508 (A) callback state 0x6673B8 = 0, chant state 0, next type 2, one-shot handlers
for presentation triggers 0x23 / 0x24 (0x474B04; they set 0x6673D9 bit 0 / 1); 0x4A1598 (B) 0x6673BC = now,
0x6673C0 = rand[0x4C, 0x50], chant state kept; 0x4A15F0 (C, shoot-out) chant state 1, no callbacks; 0x4A1628
(D) chant state 0, 0x6673C0 = now + rand[0x54, 0x58], crowd ramp to 100 over 6 frames.

**Chant callbacks** (0x6673B4, timers in frames 0x6673AC, AUDSFX offsets = address − 0x58F688):
A 0x4A2048: st0 → st2 after rand[0x00, 0x04] (0x4A22B4); st1 → st2 after rand[0x08, 0x0C] (0x4A22F0);
st2 → chant hold rand[0x38, 0x3C] when the timer expired and !(0x6673D9 & 2). B 0x4A20BC: ball in play
(0x455D98: |z| ≤ halfLength and |x| < halfWidth) outside phase 3 accumulates frames 0x65F1E0; above 0xF0
once → fade(0x1A4) (flag 0x5872E8, reset when the ball is out or phase 3); st1 → 0x4A22F0; st2 → chant
hold rand[0x18, 0x1C] once the timer expired while the ball is out or phase 3; st3 → st4 after rand[0x28,
0x2C]; st4 → chant. D 0x4A21EC: st0 → st2 after rand[0x30, 0x34], type = leader (0x46D2C8, draw → home);
st2 → chant hold rand[0x40, 0x44]. Trigger 0x4A2374(hold): fade-in rand[0x10, 0x14], fade-out
rand[0x20, 0x24], volume u16 0x48 (= 45; a +20/+10 boost for state 4 is computed and discarded at
0x4A23E7), state 1; next type `rand % 100 < 60` → generic, else `rand % 100 < 63` → home, else away.
Values: 8–20 s pre-match wait, 27–40 s between chants, fade-in 4–7 s, hold 8–15 s (A/B), fade-out 9–14 s.

Cues: `ChantStart` (bank, request id, timer tick), `ChantVolume` (autovol target −1..127, ticks),
`ChantStop`. `test_match_chants` scripts a 25-minute match (pre-match, play, a throw-in every 50 s, final
whistle) and checks the pre-match generic chant at 480–1200 frames, chants only in stoppages, the fade after
240 frames of play, home / away / generic banks of the right teams, the end chant 276–420 frames after the
whistle, ≤ 3 at once, volume 45, the COMO crowd callback timing / volume, and renders one chant and one COMO
sequence offline (crowd bed subtracted): chant RMS 0 before, 747 early in the fade-in, 3102 in the hold, 0
after; COMO RMS 1897. Differences: bank loads take no time.

## Ball sounds (traced)

0x4A2818(position, kind): per-kind minimum gap from the class AUDSFX[0xFC + kind] (gaps 0x4A1230:
0, 15, 20, 30, ... frames); volume = `vmax - (vmax - vmin) * distance / 0x9C0` clamped
(AUDSFX 0x160/0x162; listener at the centre spot instead of the camera *[inferred]*), x 70..100 %
by ball height for kinds 0-2/0x11/0x12 (0x4A2B70 *[interpolation inferred]*), x per-kind gain
AUDSFX[0x16A + 2*kind] %, x master AUDSFX[0x1D8] %; pan from ball x *[inferred]*. The Mixer has no
panning, so pan is reported but not rendered.

## Tool

```
f99-commentary-sim GAME_DIR script.json [--wav out.wav] [--rate 22050]
```

Script format in `tools/commentary-sim/main.cpp`; example `tools/commentary-sim/sample_match.json`
(Barcelona v Flamengo, 90 s). Output: one line per cue with time, frame, cue, details (group,
variant, stream; FCDB names for name clips) and the producing exe routine. Example artefacts:
`/mnt/2nd4TB/FIFA99/generated/inputaudio/sample_match.{timeline.txt,wav}` — the goal at frame
2815 produces `stitched 1136 "Figo"` then group 26 (follow-up 0x1A); the WAV's RMS during those
fragments is ~9000 against ~5000 for crowd-only stretches.

## Not modelled

Speech deferral while `DAT_00667368` is set (0x5043BC / 0x504348), the score-line fallback
0x46CAA0, pre-match/half-time summaries (0x46B7F4, 0x46C4E4..0x46CC44), set-piece/dribble/chance
detectors (0x4803E0, 0x48082C, 0x4D444C..0x4D7116, 0x4D9968), the action-history ring 0x505084
conditions.
