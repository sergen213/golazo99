#include "f99/gameplay/match_setup.hpp"

#include "f99/gameplay/game.hpp"
#include "f99/gameplay/tactics.hpp"
#include "f99/gameplay/team_management.hpp"
#include "f99/gameplay/team_select.hpp"
#include "f99/sim/ball.hpp"

#include <algorithm>
#include <cctype>

#include "f99/file.hpp"

#include <stdexcept>

namespace f99::gameplay {

namespace {
// 0x524454(id, tactics block): a player goes into the match squad when he holds a used slot of formation
// record 0; otherwise not when listed in the 9 words at +0x166, nor when 0x4A7B10 reports him suspended (+0xA,
// the +9 flag is suspended == 7) or injured (+0xB); everyone else does.
bool inMatchSquad(const Game& g, const TacticsBlock& b, std::uint16_t id) {
    auto w = [&](std::size_t o) { return std::uint16_t(b[o] | b[o + 1] << 8); };
    for (std::size_t s = 0; s < kSlotCount; ++s) {
        std::size_t sl = kFormationRecord + kSlotsOffset + s * 6;
        if (b[sl] && w(sl + 4) == id) return true;
    }
    for (std::size_t i = 0; i < 9; ++i)
        if (w(kSubsOffset + 2 * i) == id) return false;
    auto st = g.competition.playerStats(id);
    return st.suspended == 0 && st.injuryGames == 0;
}
} // namespace

MatchSetup makeMatchSetup(Game& g) {
    MatchSetup s;
    s.mode = std::uint8_t(g.mode);
    for (int side = 0; side < 2; ++side) {
        const auto& sel = g.selection.sides[std::size_t(side)];
        // Training: the one-off competition (0x4AE79C: one human team) gives the teams through 0x52D530
        // (Competition::matchTeamIds); other modes keep Game::matchTeam.
        std::int32_t team = g.matchTeam(side);
        if (g.mode == GameMode::Training && g.competition.active()) {
            const std::size_t i = g.data.teamIndex(g.competition.matchTeamIds()[std::size_t(side)]);
            team = i == std::size_t(-1) ? -1 : std::int32_t(i);
        }
        if (team < 0 || std::size_t(team) >= g.data.db.teams.size()) throw std::invalid_argument("match setup: side without a team");
        s.teams[std::size_t(side)] = team;
        s.kits[std::size_t(side)] = sel.kit;
        if (sel.league >= 0 && std::size_t(sel.league) < g.data.db.leagues.size()) s.leagues[std::size_t(side)] = g.data.db.leagues[std::size_t(sel.league)].id;
        // 0x52D530: FE team buffer (0x4ABD90 squad, transfers applied) + tactics block (0x52168C). Only squad
        // players passing 0x524454 are copied (0x52DC60 loop, FE squad order) into the match records.
        auto& sh = s.sheets[std::size_t(side)] = sim::makeTeamSheet(g.data.db, std::size_t(team));
        // 0x52D530 copies the FE block to team+0x0C: DB player ids, +2 = 0 (the match converts them, 0x49E970).
        const TacticsBlock block = buildTacticsBlock(g, std::size_t(team));
        sh.tactics = block;
        sh.squad.clear();
        for (auto id : squad(g, std::size_t(team)))
            if (inMatchSquad(g, block, id))
                if (auto p = playerRecord(g, id)) sh.squad.push_back(*p); // 0x5202B0: cusplyr.db overrides
    }
    if (g.mode == GameMode::Friendly && g.highlightSlot < 0) {
        s.friendlyTitle = g.data.string(0x37a); // 0x4391E5
        for (std::size_t t = 0; t < 2; ++t) {
            const auto idx = std::size_t(s.teams[t]);
            s.popupNames[t] = g.data.teamNames.teams.at(idx);
            s.popupFlags[t] = teamSwatch(g.data, idx);
        }
    }
    s.stadium = g.selection.stadium;
    s.timeOfDay = g.selection.timeOfDay;
    s.weather = g.selection.weather;
    s.controllers = g.selection.controllers.bindings(); // 0x466600 at kick-off
    // FLOAD 0x4ED52E -> 0x4A9A24: options (0x44E908) first, then the attract-mode draws, and the match seed is
    // the next draw at Match start (0x40A3A2 -> 0x5AA8D8 -> Rng_seed).
    s.options = toSimOptions(g.useMatchOptions ? g.matchOptions : g.options, s.mode, &g.input());
    s.options.goldenGoalTarget = g.selection.goldenGoalTarget;
    if (g.competition.active()) {
        g.competition.matchIntroGlobals(g, s); // 0x52D760..0x52E02F, 0x52E154, 0x554324
        competitionSimMode(g, g.competition.type()); // 0x52D989
    }
    s.options.gameMode = g.simGameMode;                     // 0x65EEC8
    s.options.competitionKind = g.simCompetitionKind;       // 0x65EF28
    s.options.competitionStage = g.simCompetitionStage;     // 0x65EF34
    s.options.leagueResult = g.simLeagueResult;             // 0x65EF30
    s.introEf2c = g.simIntroEf2c, s.introEf38 = g.simIntroEf38, s.introEf3c = g.simIntroEf3c, s.introEf48 = g.simIntroEf48;
    s.introEf4c = g.simIntroEf4c, s.setupFlags = g.simSetupFlags, s.setupC0 = g.simSetupC0;
    s.sfxVolume = g.options.raw[0x1E], s.speechVolume = g.options.raw[0x1C]; // 0x43AFA4 / 0x43AF98 (global options)
    if (g.competition.active() && g.competition.type() == 0x17) { // trophy match (0x52DB27 .. 0x52DB57, 0x52E0D3)
        const std::uint16_t team = std::uint16_t(g.competition.object[0x114E6] | g.competition.object[0x114E7] << 8);
        const std::uint16_t side = std::uint16_t(g.competition.object[0x114E8] | g.competition.object[0x114E9] << 8);
        s.options.presentationMode = team != 0 ? 1 : 0;     // 0x65EF00
        if (side == 0) s.options.presentationResult = 2;    // 0x65EF04: champion
        else if (side == 1) s.options.presentationResult = 0; // runner-up
    }
    if (g.mode == GameMode::Demo) { // 0x4A9A5B (options block +8 == 1): 2-minute halves, random conditions
        s.options.halfLengthMinutes = 2;                      // 0x65EEE0
        s.weather = s.options.surfaceColumn = int(g.random() % 5); // 0x65EED4
        s.stadium = int(g.random() & 0xF);                    // 0x65EF14
        s.timeOfDay = int(g.random() % 3);                    // 0x65EF10 (and 0x632FD3)
    }
    s.seed = g.random();
    return s;
}

namespace {
// The original trajectory integrator runs in 60 Hz sim frames, not the 30 Hz input ticks.
constexpr std::uint32_t kBallFrameHz = 60;
constexpr std::uint32_t physicsVersion(sim::BallPhysics mode) {
    return mode == sim::BallPhysics::Jolt ? 0x05060001u : 1u; // Jolt 5.6.0, response revision 1
}
constexpr std::uint32_t contactLimit(sim::BallPhysics mode) {
    return mode == sim::BallPhysics::Jolt ? sim::kJoltContacts : 0u; // zero: original collision routine
}

std::uint64_t recipeHash(std::span<const std::uint8_t> bytes) {
    std::uint64_t hash = 0xcbf29ce484222325ull;
    for (const auto byte : bytes) hash = (hash ^ byte) * 0x100000001b3ull;
    return hash;
}
} // namespace

std::vector<std::uint8_t> encodeNetRecipe(const NetRecipe& r) {
    std::vector<std::uint8_t> b;
    auto u32 = [&](std::uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back(std::uint8_t(v >> (8 * i))); };
    b.reserve(112 + r.options.size() + r.userTables.size());
    for (int v : {r.home, r.away, r.kitHome, r.kitAway, r.stadium, r.timeOfDay, r.weather}) u32(std::uint32_t(v));
    u32(r.seed), u32(std::uint32_t(r.halfIndex)), u32(std::uint32_t(r.options.size()));
    u32(kNetSimulationVersion), u32(std::uint32_t(r.ballPhysics)), u32(physicsVersion(r.ballPhysics));
    u32(kBallFrameHz), u32(contactLimit(r.ballPhysics)), u32(std::uint32_t(r.surface)), u32(std::uint32_t(r.tieBreak));
    b.insert(b.end(), r.options.begin(), r.options.end());
    for (std::int32_t v : r.picks) u32(std::uint32_t(v));
    u32(std::uint32_t(r.userTables.size()));
    b.insert(b.end(), r.userTables.begin(), r.userTables.end());
    const auto hash = recipeHash(b);
    u32(std::uint32_t(hash)), u32(std::uint32_t(hash >> 32));
    return b;
}

std::optional<NetRecipe> decodeNetRecipe(std::span<const std::uint8_t> b, std::string* reason) {
    auto reject = [&](const char* text) {
        if (reason) *reason = text;
        return std::nullopt;
    };
    constexpr std::size_t kHead = 68, kSelections = 36, kChecksum = 8;
    if (b.size() < kHead + kSelections + kChecksum) return reject("Incomplete match setup. Check game versions.");
    auto u32 = [&](std::size_t o) { return std::uint32_t(b[o] | b[o + 1] << 8 | b[o + 2] << 16 | std::uint32_t(b[o + 3]) << 24); };
    NetRecipe r;
    r.home = int(u32(0)), r.away = int(u32(4)), r.kitHome = int(u32(8)), r.kitAway = int(u32(12));
    r.stadium = int(u32(16)), r.timeOfDay = int(u32(20)), r.weather = int(u32(24)), r.seed = u32(28), r.halfIndex = int(u32(32));
    if (u32(40) != kNetSimulationVersion) return reject("Different simulation version. Install the same game build.");
    r.ballPhysics = sim::BallPhysics(u32(44));
    if (r.ballPhysics != sim::BallPhysics::Original && r.ballPhysics != sim::BallPhysics::Jolt)
        return reject("Unsupported host ball physics.");
    if (u32(48) != physicsVersion(r.ballPhysics) || u32(52) != kBallFrameHz || u32(56) != contactLimit(r.ballPhysics))
        return reject("Incompatible physics version, frequency or contact limit. Install the same game build.");
    const auto hash = u32(b.size() - 8) | (std::uint64_t(u32(b.size() - 4)) << 32);
    b = b.first(b.size() - kChecksum);
    if (recipeHash(b) != hash) return reject("Match setup checksum failed. Reconnect to the host.");
    r.surface = int(u32(60)), r.tieBreak = int(u32(64));
    const auto n = u32(36);
    if ((n != 0 && n != kOptionsBlockSize) || n > b.size() - kHead - kSelections ||
        r.halfIndex < -1 || r.halfIndex > 6 || ((r.kitHome | r.kitAway) & ~1) || r.home < 0 || r.away < 0 ||
        r.surface < -1 || r.surface > 4 || r.tieBreak < -1 || r.tieBreak > 4 ||
        r.weather < 0 || r.weather > 5 || r.timeOfDay < 0 || r.timeOfDay > 3 || r.stadium < 0 || r.stadium >= 20)
        return reject("Invalid teams, weather or match rules.");
    if (n && (b[kHead + opt::Weather] > 5 || b[kHead + opt::HalfLength] > 6 || b[kHead + opt::Difficulty] > 2 ||
              b[kHead + opt::Language] > 7 || b[kHead + opt::GameSpeed] > 4 || b[kHead + opt::RefereeStrictness] > 100))
        return reject("Invalid game options in host setup.");
    const std::size_t opts = kHead + n;
    for (std::size_t i = 0; i < r.picks.size(); ++i) r.picks[i] = std::int32_t(u32(opts + 4 * i));
    if (b.size() - opts - kSelections != u32(opts + 32)) return reject("Invalid team table size.");
    r.options.assign(b.begin() + std::ptrdiff_t(kHead), b.begin() + std::ptrdiff_t(opts));
    r.userTables.assign(b.begin() + std::ptrdiff_t(opts + 36), b.end());
    return r;
}

NetRecipe netStartRecipe(const Game& g) {
    NetRecipe r;
    r.seed = g.seed;
    r.options.assign(g.options.raw.begin(), g.options.raw.end());
    for (int s = 0; s < 2; ++s) {
        const SideSelection& p = g.selection.sides[std::size_t(s)];
        r.picks[std::size_t(s)] = p.team, r.picks[std::size_t(2 + s)] = p.league;
        r.picks[std::size_t(4 + s)] = p.matchTeam, r.picks[std::size_t(6 + s)] = p.matchLeague;
    }
    r.userTables = userDbBlob(g.teamManagement, kUserAll); // 0x439B88 with mask 0xFFFF: every table
    return r;
}

void applyNetStart(Game& g, const NetRecipe& r) {
    const auto teams = std::int32_t(g.data.db.teams.size()), leagues = std::int32_t(g.data.db.leagues.size());
    for (int s = 0; s < 2; ++s) {
        const std::int32_t t = r.picks[std::size_t(s)], l = r.picks[std::size_t(2 + s)], mt = r.picks[std::size_t(4 + s)];
        if (t < -1 || t >= teams || l < 0 || l >= leagues || mt < -1 || mt >= teams) throw std::runtime_error("net: selection out of range");
    }
    // Validate the server's complete table set before mutating this machine's options or language.
    TeamManagementState tables;
    if (!r.userTables.empty()) applyUserDbBlob(r.userTables, tables);
    bool rosters = false;
    if (r.options.size() == kOptionsBlockSize) { // 0x477C81..0x477CF6
        if (const std::uint8_t lang = r.options[opt::Language]; lang != g.options[opt::Language]) { // 0x4A8180 (skips an unchanged language)
            g.data.loadLanguage(g.gameDir, lang), g.original.loadLanguage(g.gameDir, lang);
            rosters = true; // custom.db names over the new language's names
        }
        auto copy = [&](std::size_t from, std::size_t n) { std::copy_n(r.options.begin() + std::ptrdiff_t(from), n, g.options.raw.begin() + std::ptrdiff_t(from)); };
        copy(0x0A, 11), copy(opt::Stadium, 6), copy(opt::Cinemas, 2), copy(0x2F, 2);
    }
    if (!r.userTables.empty()) { // 0x439FB0 client: 0x439D18 on the received container, then the rosters
        g.teamManagement = std::move(tables);
        rosters = true;
    }
    if (rosters) syncRosters(g);
    for (int s = 0; s < 2; ++s) { // 0x477F88(0x13): the 0x98-byte block 0x66C640
        SideSelection& p = g.selection.sides[std::size_t(s)];
        p.team = r.picks[std::size_t(s)], p.league = r.picks[std::size_t(2 + s)];
        p.matchTeam = r.picks[std::size_t(4 + s)], p.matchLeague = r.picks[std::size_t(6 + s)];
    }
    g.useMatchOptions = false;
}

std::uint64_t dataIdentity(const std::filesystem::path& gameDir) {
    std::uint64_t h = 0xCBF29CE484222325ull;
    auto mix = [&](std::span<const std::uint8_t> d) { for (std::uint8_t c : d) h = (h ^ c) * 0x100000001B3ull; };
    auto mixStr = [&](std::string_view s) { mix({reinterpret_cast<const std::uint8_t*>(s.data()), s.size()}), mix(std::array<std::uint8_t, 1>{}); };
    auto mixU64 = [&](std::uint64_t v) { std::array<std::uint8_t, 8> b; for (int i = 0; i < 8; ++i) b[std::size_t(i)] = std::uint8_t(v >> (8 * i)); mix(b); };
    for (const char* rel : {"DATA/CMN/FE/FCDB.DBI", "DATA/CMN/AI/GEN4TBLS.T", "DATA/CMN/AI/AISEQS.TBI", "DATA/CMN/AI/MOAI.VIV",
                            "DATA/AUDIO/SPEECH/SPEECH.INF", "DATA/AUDIO/SPEECH/PLAYERS.OFF", "DATA/AUDIO/SPEECH/TEAMS.OFF",
                            "DATA/AUDIO/SPEECH/STITCHED.OFF", "DATA/CMN/AIAUD/AUDSFX.W", "DATA/AUDIO/CRWD/CRWD.BIG", "DATA/AUDIO/CRWD/COMO.BIG"}) {
        mixStr(rel);
        const auto p = findCaseInsensitive(gameDir, rel);
        if (p.empty()) mixU64(~0ull);
        else { const auto d = readFile(p); mixU64(d.size()), mix(d); }
    }
    for (const char* rel : {"DATA/AUDIO/SPEECH/SPEECH.STR", "DATA/AUDIO/SPEECH/PLAYERS.STR", "DATA/AUDIO/SPEECH/TEAMS.STR", "DATA/AUDIO/SPEECH/STITCHED.STR"}) {
        mixStr(rel);
        const auto p = findCaseInsensitive(gameDir, rel);
        std::error_code ec;
        mixU64(p.empty() ? ~0ull : std::uint64_t(std::filesystem::file_size(p, ec)));
    }
    std::vector<std::string> banks;
    if (const auto dir = findCaseInsensitive(gameDir, "DATA/AUDIO/CHANTS"); !dir.empty()) {
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
            std::string n = e.path().filename().string();
            std::ranges::transform(n, n.begin(), [](unsigned char c) { return char(std::toupper(c)); });
            if (n.ends_with(".BNK")) banks.push_back(std::move(n));
        }
    }
    std::ranges::sort(banks);
    for (const std::string& n : banks) mixStr(n);
    return h;
}

MatchSetup netRecipeSetup(Game g, const NetRecipe& r) {
    if (r.options.size() == g.options.raw.size()) std::copy(r.options.begin(), r.options.end(), g.options.raw.begin());
    if (r.halfIndex >= 0) g.options.raw[opt::HalfLength] = std::uint8_t(r.halfIndex);
    g.useMatchOptions = false;
    const int teams = int(g.data.db.teams.size());
    if (r.home < 0 || r.home >= teams || r.away < 0 || r.away >= teams) throw std::runtime_error("net: team index out of range");
    g.mode = GameMode::Friendly;
    g.selection.sides[0].team = r.home, g.selection.sides[0].kit = r.kitHome;
    g.selection.sides[1].team = r.away, g.selection.sides[1].kit = r.kitAway;
    g.selection.stadium = r.stadium, g.selection.timeOfDay = r.timeOfDay, g.selection.weather = r.weather;
    g.seed = r.seed;
    auto setup = makeMatchSetup(g);
    setup.options.ballPhysics = r.ballPhysics;
    if (r.surface >= 0) setup.options.surfaceColumn = r.surface;
    if (r.tieBreak >= 0) setup.options.tieBreak = r.tieBreak;
    return setup;
}

NetRecipe netRecipeFrom(const Game& g, const MatchSetup& s) {
    NetRecipe r;
    r.home = s.teams[0], r.away = s.teams[1], r.kitHome = s.kits[0], r.kitAway = s.kits[1];
    r.stadium = s.stadium, r.timeOfDay = s.timeOfDay, r.weather = s.weather;
    r.seed = s.seed;
    r.ballPhysics = s.options.ballPhysics;
    r.surface = s.options.surfaceColumn, r.tieBreak = s.options.tieBreak;
    const OptionsBlock& o = g.useMatchOptions ? g.matchOptions : g.options; // 0x44E908
    r.options.assign(o.raw.begin(), o.raw.end());
    return r;
}

void competitionSimMode(Game& g, std::uint8_t type) {
    // table 0x52E220: 0 friendly, 1 shoot-out, 2 training, 3 golden goal, 4..15 cups, 16 Dream League, 17..19
    // leagues, 20 / 21 other league kinds, 22 demo; 23 (trophy) keeps the previous values.
    static constexpr std::int8_t kMode[23] = {0, 3, 1, 6, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 4, 5, 5, 5, 5, 5, 2};
    static constexpr std::int8_t kKind[23] = {-1, -1, -1, -1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 3, 3, 3, 3, 1, 0, -1};
    if (type >= 23) return;
    g.simGameMode = kMode[type];
    if (kKind[type] >= 0) g.simCompetitionKind = kKind[type];
}

void pickDemoTeams(Game& g) {
    auto list = leagueTeams(g.data, 0xC5); // 0x4AD05C(0xC5) into a stack copy of 0x587624
    if (list.size() < 2) throw std::runtime_error("demo teams: league 0xC5 has fewer than two teams");
    for (auto& side : g.selection.sides) side.matchLeague = 0xC5; // 0x48D690(side, 0xC5); the team-select league stays
    auto n = std::uint32_t(list.size());
    auto a = g.random() % n;
    auto b = g.random() % n;
    while (b == a) b = g.random() % n; // 0x4AE5B4: redraw until different
    g.selection.sides[0].matchTeam = int(list[a]), g.selection.sides[1].matchTeam = int(list[b]); // 0x48D630
}

void startOneOffMatch(Game& g) {
    auto id = [&](int side) -> std::uint16_t {
        auto t = g.matchTeam(side); // 0x48D604 in modes 2 / 4, else 0x48D69C (0x4AE6C4)
        return t >= 0 && std::size_t(t) < g.data.db.teams.size() ? g.data.db.teams[std::size_t(t)].id : 0;
    };
    std::uint8_t type = 0;
    std::vector<std::uint16_t> human;
    bool create = true;
    switch (g.mode) {
    case GameMode::Demo: type = 0x16, human = {id(0), id(1)}; break;
    case GameMode::Friendly: case GameMode::Highlights: type = 0, human = {id(0), id(1)}; break;
    case GameMode::GoldenGoal: type = 3, human = {id(0), id(1)}; break;
    case GameMode::Training: type = 2, human = {id(0)}; break;
    default: create = false; // 0x4AE782: other modes still draw the lanes
    }
    std::array<std::uint32_t, 6> lanes;
    for (auto& l : lanes) l = g.random(); // 0x4AE71B
    if (create) g.competition.create(g, CompetitionSetup::make(type, human, lanes)); // 0x4A99D8
}

sim::MatchData makeMatchData(const MatchSetup& s, const std::filesystem::path& gameDir) {
    sim::MatchData d;
    d.sheets[0] = s.sheets[0];
    d.sheets[1] = s.sheets[1];
    if (!sim::loadFormationTables(d, gameDir)) throw std::runtime_error("GEN4TBLS.T not found under " + gameDir.string());
    return d;
}

void ingestResult(Game& g, const MatchSetup& s, const MatchResult& r) {
    // Competition human match: 0x52E600 score + 0x4A9E10 rebuild/replay + 0x52E3DC player stats.
    if (!g.competition.active() || s.competitionFixture < 0) return;
    std::vector<Competition::PlayerMatchStats> stats;
    auto entry = [&](std::int32_t side, std::int32_t player) -> Competition::PlayerMatchStats& {
        for (auto& m : stats)
            if (m.player == std::uint16_t(player)) return m;
        auto t = s.teams[std::size_t(side & 1)];
        stats.push_back({std::uint16_t(player), t >= 0 ? g.data.db.teams[std::size_t(t)].id : std::uint16_t(0)});
        return stats.back();
    };
    for (const auto& e : r.scorers)
        if (e.playerId >= 0 && !e.ownGoal) ++entry(e.side, e.playerId).goals;
    for (const auto& e : r.cards)
        if (e.playerId >= 0) {
            auto& m = entry(e.side, e.playerId);
            if (e.red) m.red = 1;
            else if (m.yellow < 2) ++m.yellow;
        }
    for (const auto& e : r.injuries)
        if (e.playerId >= 0) entry(e.side, e.playerId).injured = true;
    // 0x4705A2 already added one to the shoot-out winner's score. 0x52E600 stores it without the kick tally.
    g.competition.afterUserMatch(g, std::uint8_t(r.goals[0]), std::uint8_t(r.goals[1]), stats);
}

} // namespace f99::gameplay
