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
// db.leagues index of a league id (npos when absent).
std::size_t leagueIndex(const Database& d, std::uint16_t leagueId);
// 0x4AE39C: {league id, home team id, away team id} used before any team was chosen (registry language).
std::array<std::uint16_t, 3> defaultFriendlyTeams(int registryLanguage);

// 0x58E04C: the 19 stadium-select rows (STA1 on x STADIUM, 0x4EC580): FCLG string index of the name and the
// stadium code stored in options +0x21.
struct StadiumRow {
    int stringIndex = 0, code = 0;
};
std::vector<StadiumRow> stadiumRows();

} // namespace f99::gameplay
