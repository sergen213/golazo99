#pragma once
// Competitions: season leagues and cups, custom leagues/cups, European Dream League (docs/GAME_MODES.md).
//
// Exact port of the exe's competition engine. The exe keeps one heap object (0x4A9A04, 0x163D0 bytes) whose
// structure comes from bytecode scripts (interpreter 0x4C85A0); its persistent part is the 0x25EE0-byte block
// 0x633060 that game%04d.sav stores; everything else is rebuilt from that block by replaying the season
// (0x4A9E10 / 0x4AA248). The port keeps that memory model byte for byte (object at a fixed virtual base,
// persistent block and engine globals at their exe addresses) so results, fixtures, tables and saves are
// identical to the original; tests compare whole memory images with the original engine run in an emulator.
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace f99::gameplay {

struct Game;
struct MatchSetup;

// Competition RNG 0x44F3E8: 16-bit lagged additive generator over 6 lanes (object +0x11474..+0x11488).
// Separate from the match RNG 0x466FD0.
struct CompetitionRng {
    std::array<std::uint16_t, 6> s{};
    std::uint16_t next();
};

// Setup block handed to 0x4AA5C0 (0xB8 bytes, copied to object +0x11814 and persistent block +0xAC).
struct CompetitionSetup {
    std::array<std::uint8_t, 0xB8> raw{};
    // +1 type: 0..3 friendly kinds, 4..15 national cups, 16 European Dream League, 17..19 national league
    // seasons, 20 custom league, 21 custom cup, 22 demo (docs/GAME_MODES.md).
    // +2 human team count, +4 human team ids, +0x44 six u32 RNG lanes. Custom (20/21): +0x5C all team ids,
    // +0x9C format, +0x9D team count, +0x9E..+0xA1 creator choices, +0xA2 start date, +0xA3, +0xA4 name.
    static CompetitionSetup make(std::uint8_t type, std::span<const std::uint16_t> humanTeams, const std::array<std::uint32_t, 6>& seed);
    [[nodiscard]] std::uint8_t type() const { return raw[1]; }
};

// One match record (stage +0x68D4 + i*0x14).
struct CompetitionMatch {
    std::uint16_t index = 0;            // record index
    std::uint16_t home = 0, away = 0;   // team ids (+0 / +2)
    std::uint8_t homeGoals = 0, awayGoals = 0; // +6 / +7
    bool user = false;                  // +8 bit 0: involves a human team (set by 0x4C8274)
    bool played = false;                // +8 bit 1 (set by 0x44FD5C)
    std::uint8_t phase = 0;             // +0xB low 6 bits
    std::uint8_t light = 0;             // +0xB bits 6..7: 2 = night match (FSTADIUM init 0x4EC6B9 tests == 0x80)
    std::uint8_t day = 0, month = 0, year = 0, weekday = 0; // +9 bits 2..6, word +4 high 4 bits, +9 bits 0..1, +0xA bits 5..7
    std::uint8_t kickoff = 0;           // +0xA low 5 bits: kick-off hour (fixtures column "%2d.%02d", 0x4AEB28)
    std::uint8_t minutes = 0;           // +8 >> 2: kick-off minutes as unpacked by 0x4AF34C (+0xB)
};

// League table row (phase +0x62 + i*0x12).
struct CompetitionRow {
    std::uint16_t team = 0;
    std::uint8_t mark = 0, played = 0, won = 0, wonAway = 0, lost = 0, drawn = 0;
    std::int16_t points = 0;
    std::uint16_t goalsFor = 0, goalsAgainst = 0, homeGoals = 0, awayGoals = 0;
};

struct CompetitionPhase {
    std::uint8_t index = 0;
    std::uint8_t teamCount = 0, legs = 0;
    std::uint8_t pointsWin = 0, pointsLoss = 0, pointsDraw = 0; // +2 / +4 / +3 (script opcodes 9 / 10 / 11)
    std::uint8_t code = 0;            // +0x5C round code (0x33..0x39 knockout rounds, see 0x4AAFA4)
    bool knockout = false;            // match list built by 0x4C9768 (phase +8 pairing data)
    std::uint16_t matchCount = 0, playedCount = 0;
    std::vector<std::uint16_t> teams;
    std::vector<CompetitionRow> table; // sorted by 0x4C9F84
    std::vector<CompetitionMatch> matches;
};

// Knock-out bracket tie: one 0x20-byte entry of the AREA bracket's round table (builder 0x51B85C).
struct BracketTie {
    int home = -1, away = -1;                             // +0 / +0x10 (-1: tie not drawn yet)
    int homeScore[2] = {-1, -1}, awayScore[2] = {-1, -1}; // +4/+8 and +0x14/+0x18: goals per leg (-1 not played)
    bool homeHuman = false, awayHuman = false;            // +0xC / +0x1C (0x4AAF6C)
};
struct Bracket {
    std::vector<std::vector<BracketTie>> rounds; // 0x67C7A0 (count 0x67C79C)
    int winner = -1;                             // 0x67C7A4: champion when the competition is over (else -1)
    bool winnerHuman = false;                    // 0x4AAF6C of the champion (painter 0x51CCA8)
};

// Player season statistics (table 8 at 0x587658, 6-byte records, unpacked by 0x4A7B10).
struct PlayerSeasonStats {
    std::uint16_t player = 0, team = 0, goals = 0;
    std::uint8_t yellow = 0, games = 0, suspended = 0;
    bool injured = false;
    std::uint8_t injuryGames = 0, redCards = 0;
};

class Competition {
public:
    static constexpr std::uint32_t kObjectBase = 0x10000000, kObjectSize = 0x163D0;
    static constexpr std::uint32_t kGlobalsBase = 0x63305C, kGlobalsEnd = 0x65A2D0; // memset by 0x4AA5C0
    static constexpr std::uint32_t kPersistBase = 0x633060, kPersistSize = 0x25EE0;
    static constexpr std::uint32_t kScriptBase = 0x673888, kScriptSize = 0x800;      // 0x4C72D0 custom script

    Competition();

    // 0x4AA5C0: builds the competition from a setup (clears the persistent block when setup +0 is 0).
    void create(const Game& g, const CompetitionSetup& s);
    // 0x4AAA00: advance (CPU matches until the next human match or the end of the round).
    void advance(const Game& g);
    // 0x4AB5CC: the fixtures screen's simulate path (CPU result for the human match, then advance).
    void simulateUserMatch(const Game& g);
    // Standings screens (0x4F15C5): continue after a round's table was shown.
    void continueAfterTable(const Game& g);
    [[nodiscard]] bool waitingForTable() const; // object +0x114EC (set at the end of a round, 0x44FB91)
    // 0x4A9DA4 + 0x52D530 part: before a human match is played (sync persistent block, flag as played (2)).
    void beforeUserMatch(const Game& g);
    // 0x4A9E10: undo the pending played lane without appending a score or updating player stats.
    void abandonUserMatch(const Game& g);
    // 0x52E600 + 0x4A9E10: after it: store the score, rebuild from the persistent block and replay;
    // `stats` = per-player {id, team, goals, yellow cards, red card, injured} folded in by 0x52E3DC.
    struct PlayerMatchStats { std::uint16_t player = 0, team = 0, goals = 0; std::uint8_t yellow = 0, red = 0; bool injured = false; };
    void afterUserMatch(Game& g, std::uint8_t homeGoals, std::uint8_t awayGoals, std::span<const PlayerMatchStats> stats);
    // 0x4A9DA4 (save) / 0x4A9E10 (load from a 0x25EE0 persistent block).
    [[nodiscard]] std::vector<std::uint8_t> save(const Game& g) const;
    // Also restores Game::teamManagement (table 5) and the options block (+0x12F4) from the block.
    void load(Game& g, std::span<const std::uint8_t> persist); // throws std::runtime_error

    [[nodiscard]] bool active() const { return active_; }
    [[nodiscard]] bool finished() const;             // object +0x163CC (0x4AA7C8)
    [[nodiscard]] std::uint8_t type() const;         // object +0x11444
    [[nodiscard]] std::vector<std::uint16_t> humanTeams() const; // stage +0x10
    [[nodiscard]] std::vector<CompetitionPhase> phases() const;
    [[nodiscard]] std::uint8_t currentPhase() const; // stage +0x11E
    [[nodiscard]] const CompetitionMatch* currentMatch() const; // stage +0x11C (0x4AAD78)
    // 0x52D530: the match's team ids. Stage kinds (+0x34E) 5..10: stage 0's human teams +0x10 / +0x12 (kind 8: the
    // home team twice); other kinds: the current record (+0x11C). Object +0x114E6 set: that team on both sides.
    [[nodiscard]] std::array<std::uint16_t, 2> matchTeamIds() const;
    // 0x52D530 intro / setup part (0x52D760..0x52E02F, 0x52E034..0x52E0B0, 0x52E154, 0x52E388, 0x554324): updates the
    // Game::sim* intro globals, team setup words, fixture time of day and decider rules.
    void matchIntroGlobals(Game& g, MatchSetup& setup) const;
    // Front-end queries: 0x4AACAC structure kind of stage 0 (1 / 2 = league / group phases, else 0),
    // 0x4AAFA4 round class (0..5), 0x4509F4 (via 0x4AAE30) true when no human team holds a qualification mark.
    [[nodiscard]] std::uint8_t structureKind() const;
    [[nodiscard]] std::uint8_t roundClass() const;
    [[nodiscard]] bool humansOut() const;
    // Trophy presentation after the last round (0x4AF920 -> 0x4AF7C0 -> 0x4AAAA8): updates g.trophy* and returns
    // true when a trophy match was set up (type 0x17; the caller goes to EFLOAD in the Dream League, else SFLOAD).
    bool trophyCheck(Game& g);
    // Data half of the AREA bracket builder 0x51B85C (stage 0). Runs 0x4AB638 when the competition is over.
    Bracket bracket(Game& g);
    // Dream League RANDOMISE (EGROUP 0x4EF380 -> 0x4ABB24); object +0x1152C counts them (EGROUP refuses at 100).
    void randomiseGroups(const Game& g);
    [[nodiscard]] std::uint16_t randomiseCount() const;
    // 0x4CA620: human-match bit of record `index` and of its linked leg (+0xD); the fixtures "Play" checkboxes.
    void setUserMatch(const Game& g, std::uint16_t index, bool user);
    [[nodiscard]] CompetitionMatch match(std::uint16_t index) const;
    [[nodiscard]] std::vector<CompetitionMatch> matchesInDateOrder() const; // stage +0x103E8 (0x4C9C48)
    [[nodiscard]] std::uint16_t matchDay() const;    // object +0x1145A
    [[nodiscard]] std::vector<PlayerSeasonStats> playerStats() const;
    [[nodiscard]] PlayerSeasonStats playerStats(std::uint16_t player) const;
    // Results cross table (SRESULTS 0x4FDD38 / ERESULTS 0x4FD74C): `teams` = the table's teams sorted by name
    // (0x4A8FD4) — the stage list 0x65A176 (0x4CA8A4), or for the Dream League (type 0x10) group `group`'s 10 teams
    // at object +0x114F8 (0x4AB7E0); `count` = 0x4AB31C (rows and columns shown), `legs` = 0x4AB2DC. Cell (leg, col,
    // row) = object +0x118CC + k * 0x12C0 + col * 0x78 + row * 3 with k = leg (+ 2 * group in the Dream League):
    // bytes {first goals, second goals, played} (0x4AB454 / 0x4AB36C).
    struct ResultsTable {
        std::vector<std::uint16_t> teams;
        std::vector<bool> human; // 0x4AAF6C per team
        int count = 0, legs = 1;
        struct Cell { bool played = false; std::uint8_t first = 0, second = 0; };
        std::vector<Cell> cells; // [(leg * count + row) * count + col]
        [[nodiscard]] const Cell& cell(int leg, int row, int col) const { return cells[std::size_t((leg * count + row) * count + col)]; }
    };
    [[nodiscard]] ResultsTable resultsTable(const Game& g, int group) const;
    // Player charts (EPCHART 0x4EFE4C / SPCHARTS 0x4F0DC4): list 0x587628 of player ids, then 0x520F68 sorts it with
    // the field quicksort 0x4A943C on table 8 keys (0x4A9098 type 8: field 3 = -goals, field 4 = -(yellow + 2 * red),
    // 0 without a record). Source: `team` >= 0 = that team's squad (0x520E40); else the Dream League's league 0xC5
    // squads (0x520E24 -> 0x520D58) when `dreamLeague`, or the stage teams' squads (0x4CA7D8).
    [[nodiscard]] std::vector<std::uint16_t> chartPlayers(const Game& g, int team, bool dreamLeague, bool cards) const;
    // Chart TEAM list (0x4EFCEC / 0x4F0C68): league 0xC5's teams (0x4AD05C) when `dreamLeague`, else the stage list
    // 0x65A176 (0x4CA8A4); sorted by name (0x4A8FD4).
    [[nodiscard]] std::vector<std::uint16_t> chartTeams(const Game& g, bool dreamLeague) const;
    [[nodiscard]] bool isHuman(const Game& g, std::uint16_t team) const; // 0x4AAF6C (stage 0 human list)

    // Raw exe memory regions (exact layout; tests compare them with the original engine).
    std::vector<std::uint8_t> object, globals, script;
    // Table 8 (0x587658) records: 6 bytes each, sorted by player id (0x4A7A84).
    std::vector<std::array<std::uint8_t, 6>> stats;

private:
    bool active_ = false;
    friend struct CompetitionEngine;
};

} // namespace f99::gameplay
