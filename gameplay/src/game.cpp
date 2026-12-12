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

void Database::loadLanguage(const std::filesystem::path& gameDir, std::uint8_t lang) {
    static constexpr const char* kCode[8] = {"DUT", "ENG", "FRE", "GER", "ITA", "BRP", "SPA", "SWE"}; // 0x587684 / 0x45C260
    if (lang >= 8) throw std::runtime_error("language " + std::to_string(lang) + " out of range");
    auto names = formats::FcdbNames::parse(readGameFile(gameDir, std::string("DATA/CMN/FE/FCDB_") + kCode[lang] + ".DBI"));
    auto strs = formats::FclgStrings::parse(readGameFile(gameDir, std::string("DATA/CMN/FE/FC") + kCode[lang] + ".BIN"));
    teamNames = std::move(names), strings = std::move(strs);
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

void ControllerTable::reset() {
    for (auto& block : entries) // 0x4666FD: side 2; slots 0..3 as 0x466798 set them
        for (std::size_t d = 0; d < block.size(); ++d) block[d].side = 2;
    for (auto& block : entries)
        for (std::size_t d = 0; d < block.size(); ++d) block[d].slot = std::uint8_t(d);
    sideCount = {}, total = 0, repaint = true; // 0x466730
}

int ControllerTable::find(int m, int key) const {
    for (int d = 0; d < 4; ++d)
        if (entries[std::size_t(m)][std::size_t(d)].side != 2 && entries[std::size_t(m)][std::size_t(d)].key == key) return d;
    return -1;
}

ControllerTable::Change ControllerTable::apply(int m, std::uint16_t w) {
    const int dir = w >> 10 & 0xF;
    const int t = dir & 8 ? 0 : dir & 4 ? 1 : -1; // 0x465FA9 / 0x465FB0
    if (t < 0 || m < 0 || m >= int(entries.size())) return {};
    const int key = w >> 5 & 0x1F;
    auto& es = entries[std::size_t(m)];
    if (const int d = find(m, key); d >= 0) {
        ControllerEntry& e = es[std::size_t(d)];
        if (e.side == t) return {}; // 0x4661B6: back into the used list
        const Change c{Change::Removed, d, e.side, e.devType};
        --sideCount[e.side], --total; // 0x4661E9 .. 0x46624C
        e.side = 2, e.key = 0xFF;
        return c;
    }
    int d = 0;
    while (d < 4 && es[std::size_t(d)].side != 2) ++d; // 0x499B90: free-list head
    if (d == 4 || total >= 0x14 || sideCount[std::size_t(t)] >= 0xB) return {}; // 0x466035 / 0x466044
    ControllerEntry& e = es[std::size_t(d)];
    e.machine = std::uint8_t(m), e.side = std::uint8_t(t), e.key = std::uint8_t(key), e.devType = std::uint8_t(w & 0x1F);
    ++sideCount[std::size_t(t)], ++total;
    return {Change::Assigned, d, t, e.devType};
}

void ControllerTable::place(int m, int key, int devType, int side) {
    const auto w = std::uint16_t((devType & 0x1F) | (key & 0x1F) << 5 | (side ? 4 : 8) << 10);
    if (apply(m, w).kind == Change::Removed) apply(m, w);
}

void ControllerTable::restore(std::span<const ControllerRef> controllers) {
    reset();
    for (const auto& c : controllers) {
        if (total >= 20) break;
        auto& entry = entries.at(std::size_t(c.machine)).at(std::size_t(c.slot));
        entry.machine = std::uint8_t(c.machine);
        entry.key = std::uint8_t(c.key);
        entry.side = std::uint8_t(c.side);
        entry.devType = c.devType;
        ++sideCount.at(entry.side);
        ++total;
    }
}

std::vector<ControllerRef> ControllerTable::bindings() const {
    std::vector<ControllerRef> out;
    for (std::size_t m = 0; m < entries.size(); ++m)
        for (const ControllerEntry& e : entries[m])
            if (e.side != 2) out.push_back({int(m), e.slot, e.key, std::int8_t(e.side), e.devType});
    return out;
}

} // namespace f99::gameplay
