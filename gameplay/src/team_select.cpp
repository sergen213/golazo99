#include "f99/gameplay/team_select.hpp"

#include "f99/gameplay/game.hpp"

namespace f99::gameplay {

namespace {
#include "exe_tables.inc"
}

std::vector<std::uint16_t> teamSelectLeagues(std::uint8_t language) {
    std::vector<std::uint16_t> out;
    for (auto i : kTeamSelectLeagueOrder[language & 7]) out.push_back(kTeamSelectLeagues[i]);
    return out;
}

std::size_t leagueIndex(const Database& d, std::uint16_t id) {
    for (std::size_t i = 0; i < d.db.leagues.size(); ++i)
        if (d.db.leagues[i].id == id) return i;
    return std::size_t(-1);
}

std::vector<std::size_t> leagueTeams(const Database& d, std::uint16_t id) {
    std::vector<std::size_t> out;
    std::size_t l = leagueIndex(d, id);
    if (l == std::size_t(-1)) return out;
    for (auto t : d.db.leagues[l].teamIds)
        if (auto i = d.teamIndex(t); i != std::size_t(-1)) out.push_back(i);
    return out;
}

std::array<std::uint16_t, 3> defaultFriendlyTeams(int lang) {
    const auto& r = kDefaultFriendlyTeams[lang & 7];
    return {r[0], r[1], r[2]};
}

std::vector<StadiumRow> stadiumRows() {
    std::vector<StadiumRow> out;
    for (const auto& r : kStadiums) out.push_back({int(r[0]), int(r[2])});
    return out;
}

} // namespace f99::gameplay
