// Loading MatchData formation tables from the user's GEN4TBLS.T.
#include <exception>

#include "f99/file.hpp"
#include "f99/sim/data.hpp"

namespace f99::sim {

bool loadFormationTables(MatchData& d, const std::filesystem::path& gameDir) {
    const auto p = findCaseInsensitive(gameDir, "DATA/CMN/AI/GEN4TBLS.T");
    if (p.empty()) return false;
    try {
        d.formations = formats::Gen4Tables::parse(readFile(p));
    } catch (const std::exception&) {
        return false;
    }
    return true;
}

} // namespace f99::sim
