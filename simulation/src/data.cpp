// Loading MatchData team sheets from the user's FCDB.DBI.
#include <stdexcept>

#include "f99/file.hpp"
#include "f99/sim/data.hpp"

namespace f99::sim {

TeamSheet makeTeamSheet(const formats::FcdbDatabase& db, std::size_t teamIndex) {
    if (teamIndex >= db.teams.size()) throw std::runtime_error("team index out of range");
    TeamSheet s;
    s.team = db.teams[teamIndex];
    for (std::uint16_t id : s.team.roster)
        for (const auto& p : db.players)
            if (p.id == id) {
                s.squad.push_back(p);
                break;
            }
    return s;
}

formats::FcdbDatabase loadFcdb(const std::filesystem::path& gameDir) {
    const auto p = findCaseInsensitive(gameDir, "DATA/CMN/FE/FCDB.DBI");
    if (p.empty()) throw std::runtime_error("FCDB.DBI not found under " + gameDir.string());
    return formats::FcdbDatabase::parse(readFile(p));
}

} // namespace f99::sim
