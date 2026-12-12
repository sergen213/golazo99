# Game modes, competitions, team management

Code: `gameplay/` (`f99_gameplay`). Exe addresses are VAs in the retail FIFA99.EXE.

## Game mode byte (options block +8 = 0x63302B, Game_setMode 0x44E8C4)

| Value | Mode | Set by |
|---|---|---|
| 0 | Match Select | entering MATCHSEL (0x4EBDC7) |
| 1 | Demo / attract | title 30 s (0x4FA285), match select 300 s idle (0x4EC0DD) |
| 2 | Friendly, Quick start | FRBN (0x4EBE88), QKBN (0x4EC318) |
| 3 | European Dream League | ESBN (0x4EBF34) |
| 4 | Golden Goal | GGBN (0x4EC3BB); forces half length index 6 "ACTION" on options/stadium |
| 5 | Training | TRBN (0x4EC2E5) |
| 6 | Highlights | HLBN (0x4EC417) |
| 7 | Multiplayer | MLBN (0x4EC3F5) |
| 8..11 | season competitions | season screens (0x44E8C4 loads competition data for 3 and 8..11 via 0x43B0AC) |

## Friendly, Training, Golden Goal

Friendly flow MATCHSEL → FTEAM → FSTADIUM → FCONTROL → FLOAD → `MatchSetup` (tested). Golden Goal uses GTEAM/
GSTADIUM/GCONTROL/GLOAD; Training TTEAM → TCONTROL → TLOAD. Goals-to-win and the training drill are not front-end
settings: they are picked in-match on BEART pause-style screens (traced by FrontEnd7, static RE). **PMGOLD**
(handler 0x4280C4, registered 0x4280A0): the goals list selection is kept in static 0x57D74C (set to 1 at SM_INIT
0x4280DD; read back through OMLIST_GETSELECTED + msg 0x87 → 0x489AA8 in 0x4283E4) and copied into the match's
golden-goal target 0x65EEF0 before the match starts (0x428132 / 0x4281D6 → 0x4379AC, 0x43CF8C, 0x46B0BC,
0x46B7F4). **PMOBJEC1 / PMOBJEC2** (handler 0x428464, registered 0x428430): the ATK1..4 / DEF1..4 objective
buttons set 0x62D4D8 from the BUTn index and apply the drill state 0x62BA78 (drill kind 0..3, jump table
0x42A95C) / 0x62BA7C..0x62BA88 via 0x46D420 / 0x46D570 / 0x4114E0. Native: both screens run in-match (`ui/src/screens/pause.cpp`, docs/MATCH_PLAY.md "Pause screens"): PMGOLD
writes `world().opt.goldenGoalTarget`, the drill screens call `SimRunner::startTrainingDrill`.
`MatchSetup` options come from `toSimOptions` (0x44E330 / 0x44E4A4) of the per-match block when the stadium screen
filled it (0x632FBA / 0x44E908), else the options block. The sim's match mode DAT_0065EEC8 (and 0x65EF28) is set
by 0x52E280 (called from 0x4AAAD4 / 0x52D989) from the competition type +0x11444 through table 0x52E220: 0 friendly
→ 0, 1 → 3, 2 training → 1, 3 golden goal → 6, 4..15 → 5 (kind 2), 16 Dream League → 4 (kind 3), 17..19 → 5
(kind 3), 20 → 5 (kind 1), 21 → 5 (kind 0), 22 demo → 2, 23 unchanged (`makeMatchSetup`).

## Competitions

Code: `gameplay/src/competition.cpp` (`Competition`), exe data `gameplay/src/competition_exe.inc`
(generator `reverse/gameplay/competition_tables.py`). The engine is a function-by-function port of the exe's
competition object that keeps its memory model byte for byte: object at virtual base 0x10000000 (0x163D0
bytes), persistent block + engine globals at 0x63305C..0x65A2D0, custom builder script at 0x673888, player
season stats = table 8 (0x587658, 6-byte records).

Verified exact against the original engine run in an emulator (`reverse/gameplay/oracle/`, unicorn: maps
the retail exe, loads FCDB through the exe's own DB init, calls 0x4AA5C0 / 0x4AAA00 / 0x4AB5CC / 0x4A9DA4 /
0x4A9E10): whole object, globals, persistent block and table 8 identical after every step for
- creation of every type 0..19, 22 and custom 20/21 (formats 0/1/2);
- full seasons driven by the fixtures screen's simulate path for cups 4..15, Dream League 16, European
  types 17..19 and custom 20/21;
- the human-match path (pre-match sync 0x4A9DA4 + 0x52D530 part, score 0x52E600, rebuild + replay
  0x4A9E10 / 0x4AA248, zero-event 0x52E3DC) for the same types.

Ported (addresses in the source): RNG 0x44F3E8; structure-script interpreter 0x4C85A0 with all 56 handlers
of 0x58AC34; per-type scripts 0x4AA834 and setups 0x4AB690/0x4AB828/0x4AB8E4/0x4AB998/0x4C7174;
structures 0x4C8D40 (league 0x4C8F14, cup tree 0x4C921C/0x4C9298, groups 0x4C910C, draw 0x4C8D7C); round
robin 0x4C7920; knockout pairing 0x4C9768 with kick-off codes 0x4C9A50 and record sort 0x4C9DF0; calendar
0x4C8008/0x4C7EDC/0x4C7F74/0x4C7FA8; match order 0x4C9C48; match day 0x44F790/0x44F6AC/0x44FC48/0x44FD5C;
CPU result 0x4C60F0 (strength table 0x589EA4); scorers/cards/injuries 0x4C646C with the default line-up
0x52168C block 0 (formation table 0x592C4C, slot table 0x592CC4, 0x5246EC/0x524630/0x5244CC); stats
0x4CA6A8/0x4A7B10/0x4A7C10; tables 0x4505D0 (points per result from script opcodes 9/10/11 - there is
no fixed 3/1/0), sort 0x4C9F84/0x4CA030 (tie-break list per phase: goals for, home/away goals, goal
difference, wins, away wins, head-to-head 0x4CA354, human-team order), qualification rules 0x450A78/
0x450C58, pools 0x4C6B70/0x4C6C88/0x4C6D24/0x4C6E7C/0x4C6F14/0x4C7060, cup trees 0x44FEBC, Dream League
head-to-head matrix 0x450720 and RANDOMISE 0x4ABB24/0x4ABCA4, forfeits 0x4C6A0C/0x4C6AD0, persistent block
0x4AA010/0x4AA248/0x4AA3E0/0x4AA454/0x4AA4C4, stats blob 0x4A746C/0x4A77C8, user-DB table sections 0x4A6B04.

Line-ups: a team with a tmmng.db record (team management, gameplay/tm_editor) plays the saved line-up — block 0
of 0x52168C's record path (gameplay/tactics.cpp, oracle-verified) — else the default line-up above. All four user
tables (xfer 5, tmmng 6, custom 3, cusplyr 4) are kept, saved and loaded (docs/formats/SAVEGAME.md); custom team /
player records are carried but not yet applied to the team and player data (PLYREDIT / TEAMEDIT are not ported). Non-cup types (friendlies 0..3, 22) are created exactly but never saved (0x4AA010
leaves EDI unset for them). Custom type 20 with format 0 divides by zero in the exe too (0x4C8D7C).

### Played fixtures and deciders

`Match_prepareFixture` (0x52D530) sets the match decider (0x65EEEC) at 0x52D7F9..0x52D8B1 and 0x52DDC9.
Fixed stage kind 5 uses 3. Otherwise, outside fixed stages, the last fixture of each phase (played count
+0x10 = fixture count +0x0E minus one) reads the script's decider code at phase +0x2C4. Codes 0x21 and 0x23
select 1 and 2; 0x22 selects 4 and reads the previous leg's away and home scores, in that order, into
first-leg goals for today's home and away teams (0x65F04C and 0x65F180). Other fixtures allow draws.
`Match_decidePeriodOutcome` (0x46FDE4) compares aggregate scores and then away goals for a return leg.

`Shootout_recordKick` (0x470224, winning increment at 0x4705A2) awards one goal to the winner in the match
score. `Competition_storeScore` (0x52E600) copies that score to the season, not the individual kicks.
Quitting early or stopping at a tick limit uses the abandoned-match branch of `Competition_rebuild`
(0x4A9E10): the pending fixture stays unplayed and no score or player events are added.

## Team management, player and team edit

Implemented from 0x52D084 / 0x52CFE4 / 0x52D258 / 0x4ABD90:
- Transfers are club-to-club (TMTRANFR 0x4EEB00). Refusals: seller squad <= 16 (FCLG 0xA21), buyer squad >= 25 (0xA03),
  player value (FCDB w1 0..15) > buyer bankroll (0xA0A), same team / table full (3000) / record conflicts.
- Bankroll = base (FCDB budget; custom.db base not yet supported) + value(original roster) − value(current squad).
- Records follow xfer.db (player id, original team index, current team index; removed when back home).
- Edits apply to the per-save database copy `Game::data`; `Game::original` is never changed.

- Squads (0x4ABD90): FCDB roster minus players transferred away, then players transferred in (xfer.db table
  order), at most 25; `syncRosters` re-derives `Game::data` rosters from the table.
- Team management (TMMENU / TMSTART / TMFORMA / TMSTRATG / TMPOSITN / TMKICKRS, docs/FRONTEND.md): edits the
  0x178-byte tactics block through the module [0x592FB0] and saves it as a 0x70-byte tmmng.db record (packer
  0x523460, capacity 200). The block reaches the match through MatchSetup once the sim's TeamSheet accepts it.

Not ported: custom team records (custom.db 0x2C, packer 0x4AC974), the player edit packer 0x520914 (cusplyr.db),
line-up validity messages (0xA05/0xA07 min 11, 0xA08 max 22, 0xA22 starting keeper, 0xA23 ≥ 7 starters, 0xA09
suspended sub — known strings, rules not ported).
