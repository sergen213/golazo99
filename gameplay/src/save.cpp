#include "f99/gameplay/save.hpp"

#include "f99/file.hpp"
#include "f99/gameplay/game.hpp"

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

} // namespace f99::gameplay
