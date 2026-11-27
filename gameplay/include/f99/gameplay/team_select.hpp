#pragma once
// Team-select model (0x51EFB0 module): which leagues and teams the x TEAM screens offer.
#include <array>
#include <cstdint>
#include <vector>

namespace f99::gameplay {

struct Database;

// 0x48DC58: the 14 league ids in display order for the options language (+0x24).
std::vector<std::uint16_t> teamSelectLeagues(std::uint8_t language);
// 0x4AD05C list for a league: db.teams indices in the league's FCDB team order.
std::vector<std::size_t> leagueTeams(const Database& d, std::uint16_t leagueId);
// 0x51F564 team list: the 0x4AD05C list sorted by 0x4A9588 (full team name, first byte folded by 0x5876A4,
// then strcmp; custom.db team names not applied).
std::vector<std::size_t> teamSelectTeams(const Database& d, std::uint16_t leagueId);
void sortTeamIdsByName(const Database& d, std::vector<std::uint16_t>& teamIds); // 0x4A9588 on team ids
// db.leagues index of a league id (npos when absent).
std::size_t leagueIndex(const Database& d, std::uint16_t leagueId);
// 0x4AE39C: {league id, home team id, away team id} used before any team was chosen (registry language).
std::array<std::uint16_t, 3> defaultFriendlyTeams(int registryLanguage);
// 0x48DD34: big flag shape number (LEG1/LEG2 OMPICT_SETSHAPENO, 0x4AE660) of display row `row` of the league list.
int teamSelectLeagueFlag(std::uint8_t language, int row);
// Team swatch next to the team name (0x51F8B5): national teams show FSH entry "%04d" of the team id; clubs show
// entry "0000" with palette entries 0..2 replaced by kit colours (0x48D9D0 picks them from team w1 bits
// 0..4 / 5..9 / 21..25, palette 0x5863BC).
struct TeamSwatch {
    bool club = false;
    std::uint16_t teamId = 0;
    std::array<std::uint32_t, 3> palette{}; // ARGB for palette entries 0, 1, 2
};
TeamSwatch teamSwatch(const Database& d, std::size_t teamIndex);
// 0x4ABD90 team buffer +0x71 (FCDB t6 bits 6..10): home stadium code; 0x48D630(0, home) makes it the x STADIUM
// default (0x66C654 -> options +0x21, matched against the 0x58E04C rows at 0x4EC637).
int homeStadiumCode(const Database& d, std::size_t teamIndex);

// 0x58E04C: the 19 stadium-select rows (STA1 on x STADIUM, 0x4EC580): FCLG string index of the name and the
// stadium code stored in options +0x21.
struct StadiumRow {
    int stringIndex = 0, code = 0;
};
std::vector<StadiumRow> stadiumRows();

} // namespace f99::gameplay
