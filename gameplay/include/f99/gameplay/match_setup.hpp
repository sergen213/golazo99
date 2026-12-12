#pragma once
// What the front end hands to the match (MatchSetup) and what it takes back (MatchResult).
#include "f99/gameplay/team_select.hpp"
#include "f99/sim/data.hpp"
#include "f99/sim/pitch.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <optional>
#include <span>
#include <vector>

namespace f99::gameplay {

struct Game;

struct ControllerRef { // one human controller (0x466600: entries with side != 2)
    std::int32_t machine = 0, slot = 0, key = 0;
    std::int8_t side = 0; // 0 home, 1 away
    std::uint8_t devType = 0; // 1 keyboard, 6 gamepad
};

struct MatchSetup {
    std::uint8_t mode = 0;               // GameMode value (options block +8 / DAT_0065EEC8 source)
    std::array<std::int32_t, 2> teams{-1, -1}; // db.teams indices: 0 home, 1 away
    // FCDB league id per side (db.leagues[SideSelection::league].id; exe 0x48D610 / 0x66C646, team select 0x4AE2E4)
    std::array<std::int32_t, 2> leagues{-1, -1};
    std::array<std::int32_t, 2> kits{0, 0};    // 0 home kit, 1 away kit
    // PUTEAMS uses the active front-end language and the teams' original strip colours.
    std::string friendlyTitle;
    std::array<formats::FcdbTeamName, 2> popupNames;
    std::array<TeamSwatch, 2> popupFlags;
    std::int32_t stadium = 0, timeOfDay = 0, weather = 0;
    // Human controllers from the Controller Select table (0x466600): machine-major, entry (slot) order; `key` is the
    // device on that machine (app: index into input::Input::devices()), its pad word is record word 4 + slot.
    std::vector<ControllerRef> controllers;
    sim::Options options;                // match options derived from the options block + mode
    std::array<sim::TeamSheet, 2> sheets; // squads in line-up order (team management applied)
    std::uint32_t seed = 0;
    std::uint32_t previousIntro = 0;
    void restart(const sim::World& previous) {
        seed += 12; // Match_run result 7 -> 0x40A85C -> 0x40A46E, not a new front-end draw
        previousIntro = sim::Script_introSlot(previous);
    }
    std::int32_t competitionFixture = -1; // fixture index the result belongs to (-1 = friendly)
    // >= 0: play back highlight reel <dataDir>/user/replay%02d.sav instead of a match (LOADHIGH 0x4FE648 ->
    // 0x436788, type-3 replay); the match player loads it with MatchPlay::loadHighlight / playHighlight.
    std::int32_t highlightSlot = -1;
    // Match audio inputs (audio::match::Options): options +0x1E / +0x1C volumes (0x43AFA4 / 0x43AF98), the intro
    // globals 0x65EF2C / 0x65EF38 / 0x65EF3C / 0x65EF48 / 0x65EF4C and the team setup words +0x118 / +0xC0
    // (Game::simIntro* / simSetup*, 0x52D530; 0x65EF10 is `timeOfDay`).
    std::int32_t sfxVolume = 80, speechVolume = 70;
    std::int32_t introEf2c = 0, introEf38 = 0, introEf3c = 0, introEf48 = 0, introEf4c = 0;
    std::array<std::uint16_t, 2> setupFlags{};
    std::array<std::uint32_t, 2> setupC0{};
};

struct GoalEvent {
    std::int32_t side = 0, playerId = -1, gameSeconds = 0;
    bool ownGoal = false, penalty = false;
};
struct CardEvent {
    std::int32_t side = 0, playerId = -1, gameSeconds = 0;
    bool red = false;
};
struct InjuryEvent {
    std::int32_t side = 0, playerId = -1, gameSeconds = 0;
};

struct MatchResult {
    std::array<std::int32_t, 2> goals{0, 0};
    std::array<std::int32_t, 2> penalties{0, 0}; // shoot-out (both 0 when none)
    bool extraTime = false, goldenGoal = false;
    std::vector<GoalEvent> scorers;
    std::vector<CardEvent> cards;
    std::vector<InjuryEvent> injuries;
};

// Builds the setup for the current selections / mode / options of `g`.
MatchSetup makeMatchSetup(Game& g); // draws from g.input() (0x466FD0) like the exe
// 0x52E280: sim game mode 0x65EEC8 / competition kind 0x65EF28 from a competition type (into g.sim*).
void competitionSimMode(Game& g, std::uint8_t type);
// TITLE attract mode 0x4AE548: two different random teams of league 0xC5 (input RNG).
void pickDemoTeams(Game& g);
// 0x4AE6C4: single-match modes (demo 0x16, friendly/highlights 0, golden goal 3, training 2) create a one-off
// competition from the selected sides; six input-RNG lanes are drawn for every mode.
void startOneOffMatch(Game& g);
// sim inputs for a setup (sheets + formation tables loaded from the game directory).
sim::MatchData makeMatchData(const MatchSetup& s, const std::filesystem::path& gameDir);
// Folds a finished match into the game (competition results, injuries/suspensions, stats).
void ingestResult(Game& g, const MatchSetup& s, const MatchResult& r);

// Network match setup (the Start payload, docs/NETWORK_PROTOCOL.md): the host's choices, rebuilt on every machine
// through netRecipeSetup on a freshly loaded Game so the line-ups and the seed are identical everywhere.
inline constexpr std::uint32_t kNetSimulationVersion = 1; // bump for incompatible gameplay changes
struct NetRecipe {
    int home = 110, away = 69;
    int kitHome = 0, kitAway = 1;
    int stadium = 0, timeOfDay = 0, weather = 0;
    std::uint32_t seed = 0;
    int halfIndex = -1;                // options +0x23 half length index 0..6 (-1 = the options block's)
    int surface = -1, tieBreak = -1;   // --weather and --tie-break overrides, -1 keeps the options
    sim::BallPhysics ballPhysics = sim::BallPhysics::Jolt;
    std::vector<std::uint8_t> options; // options block image (OptionsBlock::raw); empty = defaults
    // Network game sync 0x477D00 (MLTIPLYR start, 0x4FBEA8): the host's selection block 0x66C640 (team 0x66C642[s],
    // league 0x66C646[s], matchTeam 0x66C64A[s], matchLeague 0x66C64E[s]; sent by 0x477F88(0x13), 0x98 bytes) and
    // its user tables (0x439FB0(0xFFFF): the 0x439B88 container, applied by 0x439D18; empty = not sent).
    std::array<std::int32_t, 8> picks{-1, -1, 0, 0, -1, -1, 0, 0};
    std::vector<std::uint8_t> userTables;
};
std::vector<std::uint8_t> encodeNetRecipe(const NetRecipe& r);
std::optional<NetRecipe> decodeNetRecipe(std::span<const std::uint8_t> b, std::string* reason = nullptr);
// A Friendly from the recipe on `g` (a Game::load result; throws when a team index is out of range).
MatchSetup netRecipeSetup(Game g, const NetRecipe& r);
// The recipe of a front-end match request: teams, kits, stadium / time / weather and the options block the match
// applies (0x44E908: the x STADIUM block when set).
NetRecipe netRecipeFrom(const Game& g, const MatchSetup& s);
// The host's network start recipe: seed, options block, selection block, all user tables.
NetRecipe netStartRecipe(const Game& g);
// A client applying the host's start recipe (0x477D00; the input seed 0x477988 -> 0x466FA0 is the caller's): the selection block,
// the options fields 0x477C20 copies (+0A..+14, +21..+26, +2C, +2D, +2F..+30; the rest stays this machine's) and the
// user tables (0x439D18 + the 0x4ABD90 rosters). Throws std::runtime_error on a malformed table blob.
void applyNetStart(Game& g, const NetRecipe& r);
// Identity of the game data the lockstep match depends on beyond what the start recipe carries (the exe compares
// only its build version strings, 0x477AAC): FCDB.DBI, formation and animation data, the speech .OFF / SPEECH.INF / AUDSFX.W / CRWD.BIG /
// COMO.BIG contents, the four speech .STR sizes and the chant bank names. FNV-1a 64; a missing file hashes as absent.
std::uint64_t dataIdentity(const std::filesystem::path& gameDir);

} // namespace f99::gameplay