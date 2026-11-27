#include "f99/gameplay/match_setup.hpp"

#include "f99/gameplay/game.hpp"
#include "f99/gameplay/tactics.hpp"
#include "f99/gameplay/team_management.hpp"
#include "f99/gameplay/team_select.hpp"

#include <algorithm>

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
        if (sel.team < 0 || std::size_t(sel.team) >= g.data.db.teams.size()) throw std::invalid_argument("match setup: side without a team");
        s.teams[std::size_t(side)] = sel.team;
        s.kits[std::size_t(side)] = sel.kit;
        if (sel.league >= 0 && std::size_t(sel.league) < g.data.db.leagues.size()) s.leagues[std::size_t(side)] = g.data.db.leagues[std::size_t(sel.league)].id;
        // 0x52D530: FE team buffer (0x4ABD90 squad, transfers applied) + tactics block (0x52168C). Only squad
        // players passing 0x524454 are copied (0x52DC60 loop, FE squad order) into the match records.
        auto& sh = s.sheets[std::size_t(side)] = sim::makeTeamSheet(g.data.db, std::size_t(sel.team));
        // 0x52D530 copies the FE block to team+0x0C: DB player ids, +2 = 0 (the match converts them, 0x49E970).
        const TacticsBlock block = buildTacticsBlock(g, std::size_t(sel.team));
        sh.tactics = block;
        sh.squad.clear();
        for (auto id : squad(g, std::size_t(sel.team)))
            if (inMatchSquad(g, block, id))
                if (auto p = playerRecord(g, id)) sh.squad.push_back(*p); // 0x5202B0: cusplyr.db overrides
    }
    s.stadium = g.selection.stadium;
    s.timeOfDay = g.selection.timeOfDay;
    s.weather = g.selection.weather;
    s.controllerSides = g.selection.controllerSides;
    // FLOAD 0x4ED52E -> 0x4A9A24: options (0x44E908) first, then the attract-mode draws, and the match seed is
    // the next draw at Match start (0x40A3A2 -> 0x5AA8D8 -> Rng_seed).
    s.options = toSimOptions(g.useMatchOptions ? g.matchOptions : g.options, s.mode, &g.input());
    s.options.goldenGoalTarget = g.selection.goldenGoalTarget;
    if (g.competition.active()) competitionSimMode(g, g.competition.type()); // 0x52D989
    s.options.gameMode = g.simGameMode;                     // 0x65EEC8
    s.options.competitionKind = g.simCompetitionKind;       // 0x65EF28
    s.options.competitionStage = g.simCompetitionStage;     // 0x65EF34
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

std::vector<std::uint8_t> encodeNetRecipe(const NetRecipe& r) {
    std::vector<std::uint8_t> b;
    auto u32 = [&](std::uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back(std::uint8_t(v >> (8 * i))); };
    for (int v : {r.home, r.away, r.kitHome, r.kitAway, r.stadium, r.timeOfDay, r.weather}) u32(std::uint32_t(v));
    u32(r.seed), u32(std::uint32_t(r.halfIndex)), u32(std::uint32_t(r.options.size()));
    b.insert(b.end(), r.options.begin(), r.options.end());
    return b;
}

std::optional<NetRecipe> decodeNetRecipe(std::span<const std::uint8_t> b) {
    constexpr std::size_t kHead = 40;
    if (b.size() < kHead) return std::nullopt;
    auto u32 = [&](std::size_t o) { return std::uint32_t(b[o] | b[o + 1] << 8 | b[o + 2] << 16 | std::uint32_t(b[o + 3]) << 24); };
    NetRecipe r;
    r.home = int(u32(0)), r.away = int(u32(4)), r.kitHome = int(u32(8)), r.kitAway = int(u32(12));
    r.stadium = int(u32(16)), r.timeOfDay = int(u32(20)), r.weather = int(u32(24)), r.seed = u32(28), r.halfIndex = int(u32(32));
    if (b.size() != kHead + std::size_t(u32(36)) || r.halfIndex < -1 || r.halfIndex > 6 || (r.kitHome | r.kitAway) & ~1) return std::nullopt;
    r.options.assign(b.begin() + kHead, b.end());
    return r;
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
    g.selection.controllerSides = {-1}; // bindings come from the roster (app::netBindings), not from this
    g.seed = r.seed;
    return makeMatchSetup(g);
}

NetRecipe netRecipeFrom(const Game& g, const MatchSetup& s) {
    NetRecipe r;
    r.home = s.teams[0], r.away = s.teams[1], r.kitHome = s.kits[0], r.kitAway = s.kits[1];
    r.stadium = s.stadium, r.timeOfDay = s.timeOfDay, r.weather = s.weather;
    r.seed = s.seed;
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
    auto lg = std::ranges::find_if(g.data.db.leagues, [](const auto& l) { return l.id == 0xC5; });
    for (auto& side : g.selection.sides) side.league = int(lg - g.data.db.leagues.begin()); // 0x48D690(side, 0xC5)
    auto n = std::uint32_t(list.size());
    auto a = g.random() % n;
    auto b = g.random() % n;
    while (b == a) b = g.random() % n; // 0x4AE5B4: redraw until different
    g.selection.sides[0].team = int(list[a]), g.selection.sides[1].team = int(list[b]); // 0x48D630
}

void startOneOffMatch(Game& g) {
    auto id = [&](int side) -> std::uint16_t {
        auto t = g.selection.sides[std::size_t(side)].team;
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
    g.competition.afterUserMatch(g, std::uint8_t(r.goals[0]), std::uint8_t(r.goals[1]), stats);
}

} // namespace f99::gameplay
