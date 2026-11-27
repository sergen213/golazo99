#include "f99/gameplay/save.hpp"

#include "f99/file.hpp"
#include "f99/formats/refpack.hpp"
#include "f99/gameplay/game.hpp"
#include "f99/gameplay/team_select.hpp"
#include "f99/gameplay/team_management.hpp"

#include <array>

#include <cstdlib>
#include <cstring>
#include <format>
#include <fstream>
#include <map>
#include <stdexcept>

namespace f99::gameplay {

namespace fs = std::filesystem;

namespace {

constexpr char kMagic[8] = {'F', '9', '9', 'N', 'S', 'A', 'V', 'E'};

struct Writer {
    std::vector<std::uint8_t> b;
    void u8(std::uint8_t v) { b.push_back(v); }
    void u16(std::uint16_t v) { u8(std::uint8_t(v)), u8(std::uint8_t(v >> 8)); }
    void u32(std::uint32_t v) { u16(std::uint16_t(v)), u16(std::uint16_t(v >> 16)); }
    void bytes(std::span<const std::uint8_t> s) { b.insert(b.end(), s.begin(), s.end()); }
};

struct Reader {
    std::span<const std::uint8_t> d;
    std::size_t p = 0;
    void need(std::size_t n) const {
        if (p + n > d.size()) throw std::runtime_error("save: truncated");
    }
    std::uint8_t u8() { need(1); return d[p++]; }
    std::uint16_t u16() { std::uint16_t v = u8(); return std::uint16_t(v | u8() << 8); }
    std::uint32_t u32() { std::uint32_t v = u16(); return v | std::uint32_t(u16()) << 16; }
    std::span<const std::uint8_t> bytes(std::size_t n) { need(n); auto s = d.subspan(p, n); p += n; return s; }
};

void chunk(Writer& w, const char tag[4], const std::vector<std::uint8_t>& payload) {
    for (int i = 0; i < 4; ++i) w.u8(std::uint8_t(tag[i]));
    w.u32(std::uint32_t(payload.size()));
    w.bytes(payload);
}

void writePlayer(Writer& w, const formats::FcdbPlayer& p) {
    w.u16(p.id), w.u16(p.nationality), w.u8(p.overall), w.u16(p.value), w.u8(p.position), w.u8(p.position2), w.u8(p.shirtNumber);
    for (auto a : p.attributes) w.u8(a);
    for (auto r : p.raw) w.u32(r);
}
void readPlayer(Reader& r, formats::FcdbPlayer& p) {
    p.id = r.u16(), p.nationality = r.u16(), p.overall = r.u8(), p.value = r.u16(), p.position = r.u8(), p.position2 = r.u8(), p.shirtNumber = r.u8();
    for (auto& a : p.attributes) a = r.u8();
    for (auto& x : p.raw) x = r.u32();
}

std::map<std::string, std::vector<std::uint8_t>> readChunks(std::span<const std::uint8_t> data, std::uint32_t* version) {
    Reader r{data};
    auto magic = r.bytes(8);
    if (std::memcmp(magic.data(), kMagic, 8) != 0) throw std::runtime_error("save: not a fifa99-native save");
    *version = r.u32();
    if (*version == 0 || *version > kSaveVersion) throw std::runtime_error(std::format("save: unsupported version {}", *version));
    std::map<std::string, std::vector<std::uint8_t>> chunks;
    while (r.p < data.size()) {
        auto tag = r.bytes(4);
        std::uint32_t n = r.u32();
        auto body = r.bytes(n);
        chunks[std::string(tag.begin(), tag.end())] = {body.begin(), body.end()};
    }
    return chunks;
}
std::map<std::string, std::vector<std::uint8_t>> readChunks(const fs::path& p, std::uint32_t* version) { return readChunks(readFile(p), version); }

} // namespace

fs::path dataDir() {
    if (const char* x = std::getenv("XDG_DATA_HOME"); x && *x) return fs::path(x) / "fifa99-native";
    const char* home = std::getenv("HOME");
    return fs::path(home ? home : ".") / ".local/share/fifa99-native";
}
fs::path savesDir() { return dataDir() / "saves"; }
fs::path slotPath(int slot) { return savesDir() / std::format("game{:04d}.f99s", slot); }

void writeSave(const fs::path& p, const Game& g, std::string_view name) {
    Writer w;
    w.bytes({reinterpret_cast<const std::uint8_t*>(kMagic), 8});
    w.u32(kSaveVersion);
    chunk(w, "NAME", {name.begin(), name.end()});
    { // header +0 / +0x21 of the original save (0x43A524): the current match "home", "away" (LOADGAME column, 0x4FCD9D)
        std::string next;
        if (const auto* m = g.competition.active() ? g.competition.currentMatch() : nullptr) {
            auto team = [&](std::uint16_t id) { auto i = g.data.teamIndex(id); return i == std::size_t(-1) ? std::string() : g.data.teamName(i); };
            next = team(m->home) + '\0' + team(m->away);
        }
        chunk(w, "NEXT", {next.begin(), next.end()});
    }
    chunk(w, "OPTS", {g.options.raw.begin(), g.options.raw.end()});
    chunk(w, "MODE", {std::uint8_t(g.mode)});
    {
        Writer s;
        for (const auto& side : g.selection.sides) s.u32(std::uint32_t(side.league)), s.u32(std::uint32_t(side.team)), s.u32(std::uint32_t(side.kit));
        s.u32(std::uint32_t(g.selection.stadium)), s.u32(std::uint32_t(g.selection.timeOfDay)), s.u32(std::uint32_t(g.selection.weather));
        s.u32(std::uint32_t(g.selection.goldenGoalTarget)), s.u32(std::uint32_t(g.selection.trainingDrill));
        for (const auto& side : g.selection.sides) s.u32(std::uint32_t(side.matchTeam)), s.u32(std::uint32_t(side.matchLeague)); // v3
        chunk(w, "SELC", s.b);
    }
    chunk(w, "COMP", g.competition.active() ? g.competition.save(g) : std::vector<std::uint8_t>{});
    chunk(w, "TMGT", serialize(g.teamManagement));
    // Per-save database: teams and players that differ from the original database.
    Writer t, pl;
    for (std::size_t i = 0; i < g.data.db.teams.size(); ++i) {
        const auto& a = g.data.db.teams[i];
        const auto* o = i < g.original.db.teams.size() ? &g.original.db.teams[i] : nullptr;
        if (o && a.roster == o->roster && a.budget == o->budget) continue;
        t.u16(std::uint16_t(i)), t.u32(a.budget), t.u8(std::uint8_t(a.roster.size()));
        for (auto id : a.roster) t.u16(id);
    }
    for (std::size_t i = 0; i < g.data.db.players.size(); ++i) {
        const auto& a = g.data.db.players[i];
        if (i < g.original.db.players.size()) {
            const auto& o = g.original.db.players[i];
            if (a.attributes == o.attributes && a.raw == o.raw && a.position == o.position && a.shirtNumber == o.shirtNumber && a.value == o.value) continue;
        }
        pl.u16(std::uint16_t(i)), writePlayer(pl, a);
    }
    chunk(w, "TEAM", t.b);
    chunk(w, "PLYR", pl.b);
    writeFile(p, w.b);
}

void readSave(const fs::path& p, Game& g) { readSave(readFile(p), g); }

void readSave(std::span<const std::uint8_t> file, Game& g) {
    std::uint32_t version = 0;
    auto c = readChunks(file, &version);
    for (const char* need : {"OPTS", "MODE", "SELC", "COMP", "TMGT", "TEAM", "PLYR"})
        if (!c.contains(need)) throw std::runtime_error(std::string("save: missing chunk ") + need);
    if (c["OPTS"].size() != kOptionsBlockSize || c["MODE"].size() != 1) throw std::runtime_error("save: bad OPTS/MODE");
    Game n = g; // build into a copy: g stays untouched when anything throws
    std::copy(c["OPTS"].begin(), c["OPTS"].end(), n.options.raw.begin());
    n.mode = GameMode(c["MODE"][0]);
    Reader s{c["SELC"]};
    for (auto& side : n.selection.sides) side.league = int(s.u32()), side.team = int(s.u32()), side.kit = int(s.u32());
    n.selection.stadium = int(s.u32()), n.selection.timeOfDay = int(s.u32()), n.selection.weather = int(s.u32());
    n.selection.goldenGoalTarget = int(s.u32()), n.selection.trainingDrill = int(s.u32());
    if (version >= 3)
        for (auto& side : n.selection.sides) {
            side.matchTeam = int(s.u32()), side.matchLeague = int(s.u32());
            if (side.matchTeam < -1 || side.matchTeam >= int(n.data.db.teams.size())) throw std::runtime_error("save: bad match team");
        }
    if (version == 1) { // v1 TMGT: the packed xfer records only (u32le each); the other user tables start empty
        if (c["TMGT"].size() % 4) throw std::runtime_error("save: bad v1 TMGT");
        n.teamManagement = {};
        Reader x{c["TMGT"]};
        while (x.p < x.d.size()) n.teamManagement.transfers.push_back(Transfer::unpack(x.u32()));
    } else
        n.teamManagement = deserializeTeamManagement(c["TMGT"]);
    n.data = n.original;
    Reader t{c["TEAM"]};
    while (t.p < t.d.size()) {
        std::size_t i = t.u16();
        if (i >= n.data.db.teams.size()) throw std::runtime_error("save: team index out of range");
        auto& team = n.data.db.teams[i];
        team.budget = t.u32();
        team.roster.resize(t.u8());
        for (auto& id : team.roster) id = t.u16();
    }
    Reader pl{c["PLYR"]};
    while (pl.p < pl.d.size()) {
        std::size_t i = pl.u16();
        if (i >= n.data.db.players.size()) throw std::runtime_error("save: player index out of range");
        readPlayer(pl, n.data.db.players[i]);
    }
    syncRosters(n);
    n.competition = Competition{};
    if (!c["COMP"].empty()) n.competition.load(n, c["COMP"]);
    g = std::move(n);
}

std::vector<SaveInfo> listSaves() {
    std::vector<SaveInfo> out;
    for (int slot = 0; slot < kSaveSlots; ++slot) {
        fs::path p = slotPath(slot);
        if (!fs::exists(p)) continue;
        try {
            std::uint32_t v = 0;
            auto c = readChunks(p, &v);
            SaveInfo info{slot, std::string(c["NAME"].begin(), c["NAME"].end()), c["MODE"].empty() ? std::uint8_t(0) : c["MODE"][0]};
            if (auto it = c.find("NEXT"); it != c.end()) { // absent in older files: both names empty
                std::string n(it->second.begin(), it->second.end());
                auto z = n.find('\0');
                info.home = n.substr(0, z), info.away = z == std::string::npos ? std::string() : n.substr(z + 1);
            }
            out.push_back(std::move(info));
        } catch (const std::exception&) {
            // unreadable slot: listed as empty, like a failed checksum in the exe's list
        }
    }
    return out;
}

std::vector<std::uint8_t> encodeSaveList(std::span<const SaveInfo> list) {
    Writer w;
    auto str = [&](const std::string& s) { w.u16(std::uint16_t(s.size())), w.bytes({reinterpret_cast<const std::uint8_t*>(s.data()), s.size()}); };
    w.u16(std::uint16_t(list.size()));
    for (const SaveInfo& s : list) w.u8(std::uint8_t(s.slot)), w.u8(s.mode), str(s.name), str(s.home), str(s.away);
    return w.b;
}

std::vector<SaveInfo> decodeSaveList(std::span<const std::uint8_t> data) {
    Reader r{data};
    auto str = [&] { const std::uint16_t n = r.u16(); auto b = r.bytes(n); return std::string(b.begin(), b.end()); };
    std::vector<SaveInfo> out(r.u16());
    for (SaveInfo& s : out) {
        s.slot = r.u8(), s.mode = r.u8(), s.name = str(), s.home = str(), s.away = str();
        if (s.slot >= kSaveSlots) throw std::runtime_error("save list: bad slot");
    }
    if (r.p != data.size()) throw std::runtime_error("save list: trailing bytes");
    return out;
}

void saveOptions(const OptionsBlock& b, const fs::path& p) { writeFile(p, b.raw); } // Options_save 0x43B43C writes the raw block

std::optional<OptionsBlock> loadOptions(const fs::path& p) {
    if (!fs::exists(p)) return std::nullopt;
    return OptionsBlock::parseOptionsSav(readFile(p));
}

// user\default.sav (Options_saveDefaults 0x43B4C8 / reader 0x43B2A0 after Options_load): u16 league id, u16 team id
// per side (0x66C646[s] / 0x66C642[s]), 'FIFA' at +8; the reader ignores files without the magic.
void saveDefaultTeams(const Game& g, const fs::path& p) {
    std::vector<std::uint8_t> b(12);
    auto put16 = [&](std::size_t o, std::uint32_t v) { b[o] = std::uint8_t(v), b[o + 1] = std::uint8_t(v >> 8); };
    for (std::size_t s = 0; s < 2; ++s) {
        const auto& side = g.selection.sides[s];
        put16(s * 4, side.league >= 0 && std::size_t(side.league) < g.data.db.leagues.size() ? g.data.db.leagues[std::size_t(side.league)].id : 0xFFFF);
        put16(s * 4 + 2, side.team >= 0 ? g.data.db.teams.at(std::size_t(side.team)).id : 0xFFFF);
    }
    b[8] = 'F', b[9] = 'I', b[10] = 'F', b[11] = 'A';
    fs::create_directories(p.parent_path());
    writeFile(p, b);
}

void loadDefaultTeams(Game& g, const fs::path& p) {
    if (!fs::exists(p)) return;
    auto b = readFile(p);
    if (b.size() < 12 || std::memcmp(b.data() + 8, "FIFA", 4) != 0) return;
    for (std::size_t s = 0; s < 2; ++s) {
        const std::uint16_t league = std::uint16_t(b[s * 4] | b[s * 4 + 1] << 8), team = std::uint16_t(b[s * 4 + 2] | b[s * 4 + 3] << 8);
        const std::size_t li = leagueIndex(g.data, league), ti = g.data.teamIndex(team);
        if (li >= g.data.db.leagues.size() || ti >= g.data.db.teams.size()) continue;
        g.selection.sides[s].league = int(li), g.selection.sides[s].team = int(ti);
    }
}

OptionsBlock importOriginalOptions(const fs::path& original) { return OptionsBlock::parseOptionsSav(readFile(original)); }

// ---- Original game%04d.sav (docs/formats/SAVEGAME.md) -------------------------------------------------------
namespace {
// 0x4994D0: CRC-16/ARC table (0x586888, poly 0xA001 reflected) with initial value 0xFBEA.
std::uint32_t saveCrc(std::span<const std::uint8_t> d) {
    static const auto table = [] {
        std::array<std::uint16_t, 256> t{};
        for (unsigned i = 0; i < 256; ++i) {
            unsigned c = i;
            for (int k = 0; k < 8; ++k) c = c & 1 ? c >> 1 ^ 0xA001 : c >> 1;
            t[i] = std::uint16_t(c);
        }
        return t;
    }();
    std::uint32_t crc = 0xFBEA;
    for (auto b : d) crc = crc >> 8 ^ table[(crc ^ b) & 0xFF];
    return crc;
}
void put32(std::vector<std::uint8_t>& b, std::size_t at, std::uint32_t v) { for (int i = 0; i < 4; ++i) b[at + std::size_t(i)] = std::uint8_t(v >> (8 * i)); }
std::uint32_t get32(std::span<const std::uint8_t> b, std::size_t at) { return b[at] | b[at + 1] << 8 | b[at + 2] << 16 | std::uint32_t(b[at + 3]) << 24; }
void putStr(std::vector<std::uint8_t>& b, std::size_t at, std::string_view s, std::size_t max) { // strncpy, keeps a NUL
    std::memcpy(b.data() + at, s.data(), std::min(s.size(), max - 1));
}
constexpr std::size_t kHeader = 0xA0, kPersist = 0x25EE0;
} // namespace

std::optional<std::array<std::uint32_t, 8>> highlightHeader(int slot, bool verify, const fs::path& dir) {
    std::ifstream in(dir / std::format("replay{:02d}.sav", slot), std::ios::binary);
    if (!in) return std::nullopt;
    std::vector<std::uint8_t> d(verify ? 0x10ADC : 0x20); // 0x24 + 0x10000 block + 0xAB8 match block
    if (!in.read(reinterpret_cast<char*>(d.data()), std::streamsize(d.size()))) return std::nullopt;
    if (get32(d, 0x1C) != 0x46494641) return std::nullopt;
    if (verify && get32(d, 0x20) != saveCrc(std::span(d).subspan(0x24))) return std::nullopt;
    std::array<std::uint32_t, 8> h;
    for (std::size_t i = 0; i < 8; ++i) h[i] = get32(d, i * 4);
    return h;
}

namespace {
std::string setupName(std::span<const std::uint8_t> state) { // setup copy at block +0xAC, name at setup +0xA4
    const char* p = reinterpret_cast<const char*>(state.data() + 0xAC + 0xA4);
    return {p, strnlen(p, 0x14)};
}
} // namespace

static constexpr const char* kUserFiles[4] = {"xfer.db", "tmmng.db", "custom.db", "cusplyr.db"};

void saveUserTables(const Game& g, unsigned mask, const fs::path& dir) {
    for (int i = 0; i < 4; ++i)
        if (mask & 1u << i) writeFile(dir / kUserFiles[i], formats::refpack::compress(userDbBlob(g.teamManagement, 1u << i)));
}

void loadUserTables(Game& g, const fs::path& dir) {
    for (int i = 0; i < 4; ++i) {
        TeamManagementState t;
        try {
            if (fs::exists(dir / kUserFiles[i])) applyUserDbBlob(formats::refpack::decompress(readFile(dir / kUserFiles[i])), t);
        } catch (const std::exception&) {
            t = {}; // 0x4A6868: table cleared
        }
        auto& s = g.teamManagement;
        if (i == 0) s.transfers = t.transfers;
        else if (i == 1) s.tmmng = t.tmmng;
        else if (i == 2) s.customTeams = t.customTeams;
        else s.customPlayers = t.customPlayers;
    }
    syncRosters(g);
}

std::string competitionTitle(const Game& g) {
    // 0x43A64C: FCLG name by type-4; custom types 20/21 use the setup name.
    static constexpr std::uint16_t kTypeName[] = {0x328, 0x19B, 0x421, 0x3DC, 0x4CE, 0x2F5, 0x702, 0x84A, 0x8CF, 0x914, 0x9A9, 0x189, 0x30B, 0x1B6, 0x1D7, 0x301};
    std::uint8_t type = g.competition.type();
    if (type >= 4 && type < 20) return g.data.string(kTypeName[type - 4]);
    return type == 20 || type == 21 ? setupName(g.competition.save(g)) : g.data.string(3);
}

std::vector<std::uint8_t> exportOriginalSave(const Game& g) {
    if (!g.competition.active()) throw std::runtime_error("save: no competition to export");
    auto state = g.competition.save(g);
    // Header 0x43A524.
    std::vector<std::uint8_t> out(kHeader, 0);
    put32(out, 0x88, 0x46696661); // "afiF"
    put32(out, 0x8C, 0x39397063); // "cp99"
    if (const auto* m = g.competition.currentMatch()) {
        auto name = [&](std::uint16_t id) { auto i = g.data.teamIndex(id); return i == std::size_t(-1) ? std::string() : g.data.teamName(i); };
        putStr(out, 0x00, name(m->home), 0x20);
        putStr(out, 0x21, name(m->away), 0x20);
    }
    std::uint8_t type = g.competition.type();
    put32(out, 0x64, type);
    put32(out, 0x68, g.competition.structureKind());
    put32(out, 0x6C, g.competition.structureKind());
    putStr(out, 0x42, competitionTitle(g), 0x22);
    putStr(out, 0x70, setupName(state), 0x18); // sprintf("%s", setup +0xA4)
    // Writer 0x43A3D8: header | RefPack(state 0x25EE0) | DB blob 0x439B88 (flags 0xF).
    auto packed = formats::refpack::compress(state);
    // DB blob 0x439B88 with mask 0xF: all four user tables.
    auto dbPacked = formats::refpack::compress(userDbBlob(g.teamManagement));
    out.insert(out.end(), packed.begin(), packed.end());
    out.insert(out.end(), dbPacked.begin(), dbPacked.end());
    put32(out, 0x98, std::uint32_t(packed.size()));   // loader 0x43A744: DB blob at +0xA0 + [+0x98]
    put32(out, 0x9C, std::uint32_t(dbPacked.size())); // CRC +0x90 covers [+0x98] + [+0x9C] bytes from +0xA0
    put32(out, 0x90, saveCrc(std::span(out).subspan(kHeader)));
    put32(out, 0x94, saveCrc(std::span(out).first(0x88)));
    return out;
}

void importOriginalSave(std::span<const std::uint8_t> d, Game& g) {
    // Loader 0x43A744: magics, both checksums, state blob into 0x4A9E10, DB blob sections into the user tables.
    if (d.size() < kHeader || get32(d, 0x88) != 0x46696661 || get32(d, 0x8C) != 0x39397063) throw std::runtime_error("save: not a FIFA 99 game save");
    std::uint32_t stateSize = get32(d, 0x98), dbSize = get32(d, 0x9C);
    if (kHeader + std::uint64_t(stateSize) + dbSize > d.size()) throw std::runtime_error("save: truncated");
    if (get32(d, 0x94) != saveCrc(d.first(0x88)) || get32(d, 0x90) != saveCrc(d.subspan(kHeader, stateSize + dbSize))) throw std::runtime_error("save: checksum mismatch");
    auto state = formats::refpack::decompress(d.subspan(kHeader, stateSize));
    if (state.size() != kPersist) throw std::runtime_error("save: bad state size");
    auto db = formats::refpack::decompress(d.subspan(kHeader + stateSize, dbSize));
    Game n = g;
    n.data = n.original;
    n.competition = Competition{};
    n.competition.load(n, state);
    // FE mode the type belongs to (SEASMENU: Dream League 3, custom cup 8, custom league 9, European cups 10, leagues 11).
    std::uint8_t t = n.competition.type();
    n.mode = GameMode(t == 16 ? 3 : t == 0x14 ? 8 : t == 0x15 ? 9 : t >= 0x11 && t <= 0x13 ? 10 : 11);
    applyUserDbBlob(db, n.teamManagement); // 0x439D18 on the embedded blob
    syncRosters(n);
    g = std::move(n);
}

} // namespace f99::gameplay
