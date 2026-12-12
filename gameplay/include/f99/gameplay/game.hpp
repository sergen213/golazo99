#pragma once
// The whole front-end game state: the per-save database copy, the options block, the current
// mode and team selections, competition and team-management state. One instance lives for the
// program's lifetime; loading a save replaces its parts. See docs/GAME_MODES.md.
#include "f99/formats/fcdb.hpp"
#include "f99/gameplay/competition.hpp"
#include "f99/gameplay/options.hpp"
#include "f99/gameplay/team_management.hpp"
#include "f99/sim/rng.hpp"
#include "f99/gameplay/match_setup.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace f99::gameplay {

// Game mode byte 0x63302B (options block +8), written by Game_setMode 0x44E8C4 (which also loads
// competition data for 3 and 8..11 through 0x43B0AC). Values passed by the Match Select handler
// 0x4EBD74 when leaving through each icon; see docs/GAME_MODES.md for the full table and evidence.
enum class GameMode : std::uint8_t {
    MatchSelect = 0, // set when Match Select is entered (0x4EBDC7)
    Demo = 1,        // attract mode: title / match-select idle timeout (0x4FA285, 0x4EC0DD)
    Friendly = 2,    // FRBN -> fteam, also Quick start QKBN -> fcontrol (0x4EBE88, 0x4EC318)
    DreamLeague = 3, // ESBN -> eteam (0x4EBF34)
    GoldenGoal = 4,  // GGBN -> gteam (0x4EC3BB)
    Training = 5,    // TRBN -> tteam (0x4EC2E5)
    Highlights = 6,  // HLBN -> loadhigh (0x4EC417)
    Multiplayer = 7, // MLBN -> mltiplyr (0x4EC3F5)
    // 8..11: season competitions (set from the season screens; see competition.hpp / GAME_MODES.md)
};

// Original database as loaded from the game files plus the names needed by lists.
struct Database {
    formats::FcdbDatabase db;
    formats::FcdbNames teamNames;   // FCDB_<lang>.DBI (league + team names, same order as db)
    formats::FcdbNames playerNames; // FCDBP<lang>.DBI
    formats::FclgStrings strings;   // FC<lang>.BIN (UI strings, 0x45C374 indexes these)

    // Loads DATA/CMN/FE/FCDB.DBI, FCDB_<lang>.DBI, FCDBP<lang>.DBI and FC<lang>.BIN (case-insensitive).
    static Database load(const std::filesystem::path& gameDir, std::string_view langFileCode = "ENG");
    // 0x4A8180: switch to the options language byte (0 Dutch, 1 English, 2 French, 3 German, 4 Italian, 5 Brazilian,
    // 6 Spanish, 7 Swedish; file table 0x45C260): FC<lang>.BIN strings (0x45C2C0) and FCDB_<lang>.DBI names (0x4A6594).
    void loadLanguage(const std::filesystem::path& gameDir, std::uint8_t optionLanguage); // throws when absent
    [[nodiscard]] std::size_t teamIndex(std::uint16_t teamId) const; // npos when absent
    [[nodiscard]] std::size_t playerIndex(std::uint16_t playerId) const;
    [[nodiscard]] const std::string& teamName(std::size_t teamIndex) const; // fullName
    [[nodiscard]] std::string playerName(std::size_t playerIndex) const;
    [[nodiscard]] const std::string& string(std::size_t index) const; // FCLG string, "" when out of range
};

// One side of the next match as chosen on the team-select / controller screens.
struct SideSelection {
    std::int32_t league = 0;     // index into db.leagues shown on the team-select screen (0x66C646, setter 0x48D5F8)
    std::int32_t team = -1;      // index into db.teams (-1 = none chosen): 0x66C642 (0x48D598), the FTEAM/GTEAM pick
    // 0x66C64A[side] (setter 0x48D630, getter 0x48D69C): TTEAM side 0 (0x4AE330), the demo draw (0x4AE580), the
    // Dream League / season fixture at stadium init (0x4EC623), a loaded highlight (0x4FE6B5). See Game::matchTeam.
    std::int32_t matchTeam = -1;
    std::int32_t kit = 0;        // 0 home, 1 away (team-select kit button)
    // 0x66C64E[side] (0x48D690), a raw FCDB league id, distinct from the team-select league 0x66C646 (`league`):
    // 0xC5 for the demo (0x4AE580), 0x2D (home team a national side, team record +0x6E = 0) else 0 at Dream League
    // / season stadium init (0x4EC603 / 0x4EC912), the TTEAM pick (0x4AE330), a loaded highlight's +0x14/+0x16
    // (0x4FE68F). Read for the highlight header in modes other than 2 / 4 (0x43BB1A) and the flag painter (0x48DAEE).
    std::int32_t matchLeague = 0;
};

// Controller Select device table 0x6648CC (initialised once by 0x466798): 8 machine blocks of 0x68 bytes, each with
// 4 entries of 0xC bytes at +0x38 (+4 machine, +8 slot = entry index, +9 side 0 home / 1 away / 2 none, +0xA device
// key 0..31 / 0xFF, +0xB device type: 1 keyboard, 6 gamepad, else Gravis), a used list +0 and a free list +0x1C both
// kept sorted by slot (insert 0x499CD0, comparator 0x465938), so "used" == side != 2 and the free-list head is the
// lowest free slot. Side counts 0x6648C2[0..2], total 0x6648C8.
struct ControllerEntry {
    std::uint8_t machine = 0, slot = 0, side = 2, key = 0xFF, devType = 0;
};
struct ControllerTable {
    std::array<std::array<ControllerEntry, 4>, 8> entries{};
    std::array<std::uint8_t, 3> sideCount{};
    std::int32_t total = 0;
    bool repaint = true; // 0x6648C1: set by reset, Controller Select repaints at its next SM 0x20 (0x4662C5)
    ControllerTable() { reset(); }
    // 0x4666CC (start-up via 0x466798, network connect / leave 0x477E87 / 0x4782B6 / 0x4784B7): every entry back to
    // the free list with side 2, counts 0. Keys stay.
    void reset();
    // Used entry of machine `m` with device key `key` (0x49A020 / 0x49A1D0 with 0x465940): its slot, or -1.
    [[nodiscard]] int find(int m, int key) const;
    // One slot word of machine `m` (record +0xA + 2*device slot, built by 0x480D24: bits 0..4 device type, 5..9 key,
    // 10..13 the released direction nibble, 14 start released), the FCONTROL SM 0x20 loop body 0x465F9B..0x4662C5:
    // left (8) picks home, else right (4) away; a device already on that side stays; on the other side it is
    // removed (side 2, key 0xFF); a new one takes the lowest free slot unless 20 are in (0x14) or the side has 11.
    struct Change {
        enum Kind : std::uint8_t { None, Assigned, Removed } kind = None;
        int slot = 0, side = 0, devType = 0;
    };
    Change apply(int m, std::uint16_t word);
    // Tests / --scene match: put device `key` of machine `m` on `side` as left/right presses would.
    void place(int m, int key, int devType, int side);
    [[nodiscard]] std::vector<ControllerRef> bindings() const; // 0x466600
    // PMCNTRL starts from the match's assigned slots, including holes left by devices that withdrew.
    void restore(std::span<const ControllerRef> controllers);
};

struct Selection {
    std::array<SideSelection, 2> sides{}; // 0 home, 1 away
    std::int32_t stadium = 0;             // xSTADIUM choice (index as the exe stores it)
    std::int32_t timeOfDay = 0;           // xSTADIUM: 0 day ... (see FRONTEND.md)
    std::int32_t weather = 0;
    // Controller Select device table (FCONTROL 0x465E48; persists between visits like the exe's globals).
    ControllerTable controllers;
    std::int32_t goldenGoalTarget = 1; // Golden Goal mode: goals to win (1..10)
    std::int32_t trainingDrill = 0;    // Training mode drill
};

struct Game {
    std::filesystem::path gameDir;
    Database original;      // read-only reference copy (never saved)
    Database data;          // working copy; each save carries its own (manual: "each save has its own database")
    OptionsBlock options;   // options.sav block 0x633023
    OptionsBlock matchOptions; // per-match block 0x632FB1 written by the x STADIUM screen
    bool useMatchOptions = false; // 0x632FBA: 0x44E908 applies matchOptions instead of options
    GameMode mode = GameMode::MatchSelect;
    Selection selection;
    Competition competition;
    TeamManagementState teamManagement;
    std::int32_t highlightSlot = -1; // LOADHIGH reel picked (0x679920); the next match setup plays it back
    // Trophy presentation (0x4AF7C0): 0x66F916 state (0 none, 1 a fixture screen was left — EFIXTURE/SFIXTURE
    // SM_PURGE 0x4AEA37, cleared at SM_INIT 0x4AE8BD —, 2 trophy match set up), side 0x66F917 (0 champion,
    // 1 runner-up), team 0x66F918.
    std::uint8_t trophyState = 0, trophySide = 0;
    std::uint16_t trophyTeam = 0;
    // Sim globals the front end writes before a match and that persist between matches: 0x65EEC8 game mode,
    // 0x65EF28 competition kind (0x52E280), 0x65EF34 competition stage (0x52E3C0). Competition type 0x17 (trophy)
    // keeps them.
    std::int32_t simGameMode = 0, simCompetitionKind = 0, simCompetitionStage = 0;
    // Match intro globals 0x52D530 writes (Competition::matchIntroGlobals; persist like the above): 0x65EF2C group
    // row (0x52E154), 0x65EF30 league result, 0x65EF38, 0x65EF3C (first / middle / last fixture), 0x65EF48,
    // 0x65EF4C (bit 1: derby), and per side of the team setup block 0x65EF58 + t * 0x134 the u16 flags +0x118
    // (0x554324 bits 0..8, 0x52D8EC bit 9) and the u32 +0xC0 (phase team count).
    std::int32_t simIntroEf2c = 0, simLeagueResult = 0, simIntroEf38 = 0, simIntroEf3c = 0, simIntroEf48 = 0, simIntroEf4c = 0;
    std::array<std::uint16_t, 2> simSetupFlags{};
    std::array<std::uint32_t, 2> simSetupC0{};
    std::uint32_t seed = 0; // seed of the input RNG (exe: rdtsc at startup 0x43AA08 -> 0x466FA0); app: clock, tests: fixed

    // Input-module RNG 0x466FD0 (state dwords 0x580DD0..0x580DE4, the same generator and "ArCaDe" key as
    // Rng_next 0x4BB000, seeded by 0x466FA0). All front-end draws (pickers, competition lanes, random weather /
    // referee, demo teams, the match seed 0x40A3A2) come from it, in exe order. Re-seeded when `seed` changes.
    sim::Rng& input() {
        if (inputSeed_ != seed) inputRng_.seed(inputSeed_ = seed);
        return inputRng_;
    }
    std::uint32_t random() { return input().next(); }
    // The side's team for the match: the FTEAM/GTEAM pick 0x66C642 (0x48D604) in modes 2 / 4, else 0x66C64A
    // (0x48D69C) — one-off competition 0x4AE6C4, FCONTROL 0x465B70, 0x4FF574; a highlight reel reads 0x48D69C
    // (FLOAD 0x4ED784, the 0x679920 branch).
    std::int32_t& matchTeam(int side) {
        auto& s = selection.sides[std::size_t(side)];
        return (mode == GameMode::Friendly || mode == GameMode::GoldenGoal) && highlightSlot < 0 ? s.team : s.matchTeam;
    }
    std::int32_t matchTeam(int side) const { return const_cast<Game*>(this)->matchTeam(side); }
    sim::Rng inputRng_;
    std::uint32_t inputSeed_ = ~0u;

    static Game load(const std::filesystem::path& gameDir, std::string_view langFileCode = "ENG");
};

} // namespace f99::gameplay
