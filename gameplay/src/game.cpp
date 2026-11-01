#include "f99/gameplay/game.hpp"

#include "f99/file.hpp"

#include <stdexcept>

namespace f99::gameplay {

namespace {

std::vector<std::uint8_t> readGameFile(const std::filesystem::path& gameDir, const std::string& rel) {
    auto p = findCaseInsensitive(gameDir, rel);
    if (p.empty()) throw std::runtime_error(rel + " not found under " + gameDir.string());
    return readFile(p);
}

} // namespace

Database Database::load(const std::filesystem::path& gameDir, std::string_view lang) {
    Database d;
    std::string l(lang);
    d.db = formats::FcdbDatabase::parse(readGameFile(gameDir, "DATA/CMN/FE/FCDB.DBI"));
    d.teamNames = formats::FcdbNames::parse(readGameFile(gameDir, "DATA/CMN/FE/FCDB_" + l + ".DBI"));
    // Player names exist only as FCDBPENG.DBI / FCDBPJAP.DBI on the Europe CD.
    d.playerNames = formats::FcdbNames::parse(readGameFile(gameDir, std::string("DATA/CMN/FE/FCDBP") + (l == "JAP" ? "JAP" : "ENG") + ".DBI"));
    d.strings = formats::FclgStrings::parse(readGameFile(gameDir, "DATA/CMN/FE/FC" + l + ".BIN"));
    return d;
}

std::size_t Database::teamIndex(std::uint16_t id) const {
    for (std::size_t i = 0; i < db.teams.size(); ++i)
        if (db.teams[i].id == id) return i;
    return std::size_t(-1);
}

std::size_t Database::playerIndex(std::uint16_t id) const {
    for (std::size_t i = 0; i < db.players.size(); ++i)
        if (db.players[i].id == id) return i;
    return std::size_t(-1);
}

const std::string& Database::teamName(std::size_t i) const {
    static const std::string empty;
    return i < teamNames.teams.size() ? teamNames.teams[i].fullName : empty;
}

std::string Database::playerName(std::size_t i) const { return i < playerNames.players.size() ? playerNames.players[i] : std::string(); }

const std::string& Database::string(std::size_t i) const {
    static const std::string empty;
    return i < strings.strings.size() ? strings.strings[i] : empty;
}

Game Game::load(const std::filesystem::path& gameDir, std::string_view lang) {
    Game g;
    g.gameDir = gameDir;
    g.original = Database::load(gameDir, lang);
    g.data = g.original;
    g.options = OptionsBlock::defaults();
    return g;
}

} // namespace f99::gameplay
