#include "f99/gameplay/save.hpp"

#include "f99/file.hpp"
#include "f99/formats/refpack.hpp"
#include "f99/gameplay/game.hpp"
#include "f99/gameplay/team_management.hpp"

#include <array>

#include <cstdlib>
#include <cstring>
#include <format>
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

std::map<std::string, std::vector<std::uint8_t>> readChunks(const fs::path& p, std::uint32_t* version) {
    auto data = readFile(p);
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
    chunk(w, "OPTS", {g.options.raw.begin(), g.options.raw.end()});
    chunk(w, "MODE", {std::uint8_t(g.mode)});
    {
        Writer s;
        for (const auto& side : g.selection.sides) s.u32(std::uint32_t(side.league)), s.u32(std::uint32_t(side.team)), s.u32(std::uint32_t(side.kit));
        s.u32(std::uint32_t(g.selection.stadium)), s.u32(std::uint32_t(g.selection.timeOfDay)), s.u32(std::uint32_t(g.selection.weather));
        s.u32(std::uint32_t(g.selection.goldenGoalTarget)), s.u32(std::uint32_t(g.selection.trainingDrill));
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

void readSave(const fs::path& p, Game& g) {
    std::uint32_t version = 0;
    auto c = readChunks(p, &version);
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
            out.push_back({slot, std::string(c["NAME"].begin(), c["NAME"].end()), c["MODE"].empty() ? std::uint8_t(0) : c["MODE"][0]});
        } catch (const std::exception&) {
            // unreadable slot: listed as empty, like a failed checksum in the exe's list
        }
    }
    return out;
}

void saveOptions(const OptionsBlock& b, const fs::path& p) { writeFile(p, b.raw); } // Options_save 0x43B43C writes the raw block

std::optional<OptionsBlock> loadOptions(const fs::path& p) {
    if (!fs::exists(p)) return std::nullopt;
    return OptionsBlock::parseOptionsSav(readFile(p));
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
std::string setupName(std::span<const std::uint8_t> state) { // setup copy at block +0xAC, name at setup +0xA4
    const char* p = reinterpret_cast<const char*>(state.data() + 0xAC + 0xA4);
    return {p, strnlen(p, 0x14)};
}
} // namespace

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
    // DB blob: "FCDB" container {magic, 0x10000, total, 0x20, sizes[4]} + sections (u32 count | table << 24, records)
    // for xfer (5), tmmng (6), custom (3), cusplyr (4); only xfer.db is modelled, the others are written empty.
    Writer db;
    std::array<std::uint32_t, 4> sizes = {std::uint32_t(4 + 4 * g.teamManagement.transfers.size()), 4, 4, 4};
    db.bytes(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>("FCDB"), 4));
    db.u32(0x10000), db.u32(0x20 + sizes[0] + sizes[1] + sizes[2] + sizes[3]), db.u32(0x20);
    for (auto s : sizes) db.u32(s);
    db.u32(std::uint32_t(g.teamManagement.transfers.size()) | 5u << 24);
    for (const auto& t : g.teamManagement.transfers) db.u32(t.pack());
    for (std::uint32_t table : {6u, 3u, 4u}) db.u32(table << 24);
    auto dbPacked = formats::refpack::compress(db.b);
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
    if (db.size() < 0x20 || std::memcmp(db.data(), "FCDB", 4) != 0 || get32(db, 0xC) != 0x20) throw std::runtime_error("save: bad database blob");
    Game n = g;
    n.data = n.original;
    n.competition = Competition{};
    n.competition.load(n, state);
    // FE mode the type belongs to (SEASMENU: Dream League 3, custom cup 8, custom league 9, European cups 10, leagues 11).
    std::uint8_t t = n.competition.type();
    n.mode = GameMode(t == 16 ? 3 : t == 0x14 ? 8 : t == 0x15 ? 9 : t >= 0x11 && t <= 0x13 ? 10 : 11);
    std::size_t at = 0x20;
    for (int s = 0; s < 4; ++s) { // sections in mask order; only xfer.db (table 5) is applied
        std::uint32_t size = get32(db, 0x10 + std::size_t(s) * 4);
        if (size == 0) continue;
        if (at + size > db.size() || size < 4) throw std::runtime_error("save: database section out of range");
        std::uint32_t head = get32(db, at), count = head & 0xFFFFFF;
        if (head >> 24 == 5) {
            if (4 + 4ull * count > size) throw std::runtime_error("save: xfer section truncated");
            n.teamManagement.transfers.clear();
            for (std::uint32_t i = 0; i < count; ++i) n.teamManagement.transfers.push_back(Transfer::unpack(get32(db, at + 4 + i * 4)));
        }
        at += size;
    }
    g = std::move(n);
}

} // namespace f99::gameplay
