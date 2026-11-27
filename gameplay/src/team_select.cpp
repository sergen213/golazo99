#include "f99/gameplay/team_select.hpp"

#include "f99/gameplay/game.hpp"

#include <algorithm>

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

namespace {
bool nameLess(const std::string& a, const std::string& b) { // 0x4A9588 key compare: fold byte 0, strcmp
    auto key = [](const std::string& s) {
        std::string k = s;
        if (!k.empty()) k[0] = char(kSortFold[std::uint8_t(k[0])]);
        return k;
    };
    std::string ka = key(a), kb = key(b);
    return std::ranges::lexicographical_compare(ka, kb, [](char x, char y) { return std::uint8_t(x) < std::uint8_t(y); });
}
} // namespace

std::vector<std::size_t> teamSelectTeams(const Database& d, std::uint16_t leagueId) {
    auto v = leagueTeams(d, leagueId);
    std::ranges::stable_sort(v, [&](std::size_t a, std::size_t b) { return nameLess(d.teamNames.teams.at(a).fullName, d.teamNames.teams.at(b).fullName); });
    return v;
}

void sortTeamIdsByName(const Database& d, std::vector<std::uint16_t>& ids) {
    auto name = [&](std::uint16_t id) -> const std::string& {
        static const std::string none;
        auto i = d.teamIndex(id);
        return i < d.teamNames.teams.size() ? d.teamNames.teams[i].fullName : none;
    };
    std::ranges::stable_sort(ids, [&](std::uint16_t a, std::uint16_t b) { return nameLess(name(a), name(b)); });
}

int homeStadiumCode(const Database& d, std::size_t teamIndex) { return int(d.db.teams.at(teamIndex).raw[6] >> 6 & 0x1F); }

int teamSelectLeagueFlag(std::uint8_t language, int row) {
    return kTeamSelectLeagueFlags[kTeamSelectLeagueOrder[language & 7][std::clamp(row, 0, 13)]];
}

TeamSwatch teamSwatch(const Database& d, std::size_t teamIndex) {
    const auto& t = d.db.teams.at(teamIndex);
    TeamSwatch s{t.isClub, t.id, {}};
    std::uint32_t w1 = t.raw[1];
    unsigned a = w1 & 0x1F, c = w1 >> 5 & 0x1F, b = w1 >> 21 & 0x1F; // team buffer +0x77, +0x78, +0x7B
    unsigned e2 = a, e1 = b, e0 = c;                                  // 0x48D9D0 cases
    if (a == b) e2 = a, e1 = c, e0 = b;
    else if (b == c) e2 = b, e1 = a, e0 = c;
    auto col = [](unsigned k) { return k < 24 ? kKitColours[k] : 0xFF000000u; };
    s.palette = {col(e0), col(e1), col(e2)};
    return s;
}

std::vector<StadiumRow> stadiumRows() {
    std::vector<StadiumRow> out;
    for (const auto& r : kStadiums) out.push_back({int(r[0]), int(r[2])});
    return out;
}

} // namespace f99::gameplay
