#include "f99/gameplay/match_setup.hpp"

#include "f99/gameplay/game.hpp"

#include <stdexcept>

namespace f99::gameplay {

MatchSetup makeMatchSetup(const Game& g) {
    MatchSetup s;
    s.mode = std::uint8_t(g.mode);
    for (int side = 0; side < 2; ++side) {
        const auto& sel = g.selection.sides[std::size_t(side)];
        if (sel.team < 0 || std::size_t(sel.team) >= g.data.db.teams.size()) throw std::invalid_argument("match setup: side without a team");
        s.teams[std::size_t(side)] = sel.team;
        s.kits[std::size_t(side)] = sel.kit;
        // Team_buildMatchPlayerAttrs 0x478B08 reads the squad in roster order (first 11 start).
        s.sheets[std::size_t(side)] = sim::makeTeamSheet(g.data.db, std::size_t(sel.team));
    }
    s.stadium = g.selection.stadium;
    s.timeOfDay = g.selection.timeOfDay;
    s.weather = g.selection.weather;
    s.controllerSides = g.selection.controllerSides;
    s.seed = g.seed;
    s.options = toSimOptions(g.useMatchOptions ? g.matchOptions : g.options, s.mode, s.seed); // 0x44E908
    s.options.goldenGoalTarget = g.selection.goldenGoalTarget;
    return s;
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
