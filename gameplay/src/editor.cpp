// Team / player editor data: 0x4ABD90 / 0x5202B0 fields and the 0x4AC974 / 0x520914 packers. See editor.hpp.
#include "f99/gameplay/editor.hpp"

#include "f99/gameplay/game.hpp"

#include <algorithm>

namespace f99::gameplay {

namespace {

std::uint32_t get(std::uint32_t w, int lo, int n) { return w >> lo & ((1u << n) - 1); }
void put(std::uint32_t& w, int lo, int n, std::uint32_t v) {
    const std::uint32_t m = ((1u << n) - 1) << lo;
    w = (w & ~m) | (v << lo & m);
}

// Team buffer byte -> {FCDB raw word, bit, width} (0x4ABD90 FCDB branch) and {custom.db dword, bit} (0x4AC974) and
// the packer's clamp.
struct TeamField { int off, raw, rawBit, n, rec, recBit, max; };
constexpr TeamField kTeamFields[] = {
    {0x71, 6, 6, 5, 0, 20, 0x12},  {0x72, 2, 10, 6, 2, 10, 0x31}, {0x73, 1, 26, 4, 1, 26, 0xC},  {0x74, 2, 26, 4, 2, 26, 0xC},
    {0x75, 3, 26, 4, 3, 26, 0xC},  {0x76, 1, 10, 6, 1, 10, 0x31}, {0x77, 1, 0, 5, 1, 0, 0x16},   {0x78, 1, 5, 5, 1, 5, 0x16},
    {0x79, 1, 16, 5, 1, 16, 0x16}, {0x7A, 6, 0, 3, 5, 3, 4},      {0x7B, 1, 21, 5, 1, 21, 0x16}, {0x7C, 2, 0, 5, 2, 0, 0x16},
    {0x7D, 2, 30, 2, 1, 30, 3},    {0x7E, 2, 5, 5, 2, 5, 0x16},   {0x7F, 2, 16, 5, 2, 16, 0x16}, {0x80, 3, 10, 6, 3, 10, 0x31},
    {0x81, 3, 0, 5, 3, 0, 0x16},   {0x82, 3, 5, 5, 3, 5, 0x16},   {0x83, 3, 16, 5, 3, 16, 0x16}, {0x84, 6, 3, 3, 5, 0, 4},
    {0x85, 3, 21, 5, 3, 21, 0x16}, {0x86, 4, 0, 5, 2, 21, 0x16},  {0x87, 4, 28, 2, 0, 30, 3},    {0x88, 4, 5, 5, 0, 25, 0x16},
    {0x89, 4, 16, 5, 4, 11, 0x16},
};

// Player struct skills +0x15..+0x23 -> {FCDB word, bit} (0x5202B0 FCDB branch), {cusplyr dword, bit} (0x520914).
constexpr std::uint8_t kSkill[15][4] = {
    {2, 0, 2, 0},   {2, 8, 1, 24},  {2, 12, 3, 4},  {2, 16, 2, 12}, {2, 20, 1, 12}, {2, 24, 2, 24}, {2, 28, 2, 4}, {3, 0, 2, 20},
    {3, 4, 2, 16},  {3, 12, 1, 28}, {3, 20, 1, 16}, {3, 24, 1, 20}, {3, 28, 1, 8},  {4, 0, 2, 8},   {2, 4, 3, 0}};

template <class Table, class Key> auto findRecord(Table& t, Key key) { return std::ranges::find_if(t, key); }

} // namespace

int kitColourOffset(int kit, int part, int k) {
    // Working copy 0x66C56E + kit*9 + part*3 + k <-> buffer (0x48A86E): unused slots 0x573/0x576 (third shorts/sock).
    static constexpr int kOff[2][3][3] = {{{0x77, 0x78, 0x79}, {0x7B, 0x7C, -1}, {0x7E, 0x7F, -1}},
                                          {{0x81, 0x82, 0x83}, {0x85, 0x86, -1}, {0x88, 0x89, -1}}};
    return kOff[kit][part][k];
}
int kitStyleOffset(int kit, int part) {
    static constexpr int kOff[2][3] = {{0x76, 0x7A, 0x7D}, {0x80, 0x84, 0x87}}; // 0x66C580 + kit*3 + part
    return kOff[kit][part];
}

TeamEdit teamEdit(const Game& g, std::size_t ti) {
    const auto& team = g.data.db.teams.at(ti);
    TeamEdit t;
    t.id = team.id, t.isClub = team.isClub;
    t.name = g.data.teamName(ti);
    t.budget = get(team.raw[0], 11, 17);
    for (const auto& f : kTeamFields) t.at(f.off) = std::uint8_t(get(team.raw[std::size_t(f.raw)], f.rawBit, f.n));
    return t;
}

void putTeamFields(std::array<std::uint32_t, 20>& raw, const TeamEdit& t) {
    for (const auto& f : kTeamFields) put(raw[std::size_t(f.raw)], f.rawBit, f.n, t.at(f.off));
}

bool packCustomTeam(Game& g, const TeamEdit& in) {
    auto& ct = g.teamManagement.customTeams;
    auto it = findRecord(ct, [&](const auto& r) { return (r[4] & 0x7FF) == in.id; });
    if (it == ct.end() && ct.size() >= kCustomTeamCapacity) return false; // 0x4A8950 insert fails
    std::array<std::uint32_t, 11> r{};
    put(r[0], 0, 20, std::min<std::uint32_t>(in.budget, 0x1FFB8));
    for (const auto& f : kTeamFields) put(r[std::size_t(f.rec)], f.recBit, f.n, std::min<int>(in.at(f.off), f.max));
    put(r[4], 0, 11, in.id);
    for (std::size_t i = 0; i < 0x11 && i < in.name.size(); ++i) // +0x18, 0x4A72A0 n = 0x12
        r[(0x18 + i) / 4] |= std::uint32_t(std::uint8_t(in.name[i])) << ((0x18 + i) % 4 * 8);
    if (it != ct.end()) *it = r;
    else ct.insert(std::ranges::lower_bound(ct, in.id, {}, [](const auto& x) { return std::uint16_t(x[4] & 0x7FF); }), r);
    syncRosters(g);
    return true;
}

PlayerEdit playerEdit(const Game& g, std::uint16_t id) {
    PlayerEdit p;
    p.id = id;
    auto rec = playerRecord(g, id);
    if (!rec) return p;
    const auto& w = rec->raw;
    auto& s = p.s;
    s[0xB] = std::uint8_t(get(w[1], 16, 2)), s[0xC] = std::uint8_t(get(w[1], 18, 2)), s[0xD] = std::uint8_t(get(w[1], 20, 4));
    s[0xE] = std::uint8_t(get(w[1], 24, 3)), s[0xF] = std::uint8_t(get(w[1], 27, 4));
    s[0x11] = std::uint8_t(get(w[4], 15, 5)), s[0x12] = std::uint8_t(get(w[4], 10, 5));
    s[0x26] = rec->shirtNumber, s[0x3A] = std::uint8_t(get(w[4], 20, 8));
    for (std::size_t i = 0; i < 17; ++i) s[0x15 + i] = rec->attributes[i];
    // +4 from the FCDB words before the custom override (0x5203CE).
    const auto& a = g.data.db.players[g.data.playerIndex(id)].attributes;
    for (std::size_t i = 0; i < 17; ++i)
        if (i != 14) p.baseSum = std::uint16_t(p.baseSum + a[i]);
    const auto& cp = g.teamManagement.customPlayers;
    if (auto it = std::ranges::find_if(cp, [&](const auto& r) { return (r[0] & 0x3FFF) == id; }); it != cp.end()) {
        for (int i = 0x10; i < 0x1F; ++i) { // 0x5202B0 custom branch: rec +0x10 name -> +0x28
            char ch = char((*it)[std::size_t(i / 4)] >> (i % 4 * 8));
            if (!ch) break;
            p.name += ch;
        }
    } else {
        p.name = g.data.playerName(g.data.playerIndex(id));
    }
    return p;
}

bool packCustomPlayer(Game& g, const PlayerEdit& in) {
    auto pi = g.data.playerIndex(in.id);
    if (pi == std::size_t(-1)) return false;
    auto& cp = g.teamManagement.customPlayers;
    auto it = std::ranges::find_if(cp, [&](const auto& r) { return (r[0] & 0x3FFF) == in.id; });
    if (it == cp.end() && cp.size() >= kCustomPlayerCapacity) return false;
    auto c = [&](int off, int max) { return std::uint32_t(std::min<int>(in.s[std::size_t(off)], max)); };
    std::array<std::uint32_t, 8> r{};
    put(r[0], 0, 14, in.id), put(r[0], 14, 2, c(0xC, 3)), put(r[0], 16, 7, c(0x26, 0x63)), put(r[0], 23, 5, c(0x11, 0x10));
    put(r[0], 28, 4, c(0xF, 8));
    put(r[1], 0, 4, c(0xD, 0xD)), put(r[1], 4, 4, c(0xE, 6));
    put(r[2], 28, 2, c(0xB, 3));
    put(r[3], 8, 5, c(0x12, 0x10));
    for (int i = 0; i < 15; ++i) put(r[kSkill[i][2]], kSkill[i][3], 4, c(0x15 + i, 0xF));
    for (std::size_t i = 0; i < 0xE && i < in.name.size(); ++i) // +0x10, 0x4A72A0 n = 0xF
        r[(0x10 + i) / 4] |= std::uint32_t(std::uint8_t(in.name[i])) << ((0x10 + i) % 4 * 8);
    // +0x1F: the initial, or ' ' once the name differs from the database name (0x5209xx, 0x460B20).
    std::uint8_t initial = in.name == g.original.playerName(pi) ? in.s[0x3A] : std::uint8_t(' ');
    put(r[7], 24, 8, initial);
    if (it != cp.end()) *it = r;
    else cp.insert(std::ranges::lower_bound(cp, in.id, {}, [](const auto& x) { return std::uint16_t(x[0] & 0x3FFF); }), r);
    syncRosters(g);
    return true;
}

int pointsLeft(const PlayerEdit& p) {
    int sum = 0;
    for (int i = 0; i < 17; ++i)
        if (i != 14) sum += p.s[std::size_t(0x15 + i)];
    return int(std::uint16_t(p.baseSum)) - int(std::uint16_t(sum));
}

bool hasCustomTeam(const Game& g, std::uint16_t id) {
    return std::ranges::any_of(g.teamManagement.customTeams, [&](const auto& r) { return (r[4] & 0x7FF) == id; });
}
bool hasCustomPlayer(const Game& g, std::uint16_t id) {
    return std::ranges::any_of(g.teamManagement.customPlayers, [&](const auto& r) { return (r[0] & 0x3FFF) == id; });
}
void eraseCustomTeam(Game& g, std::uint16_t id) {
    std::erase_if(g.teamManagement.customTeams, [&](const auto& r) { return (r[4] & 0x7FF) == id; });
    syncRosters(g);
}
void eraseCustomPlayer(Game& g, std::uint16_t id) {
    std::erase_if(g.teamManagement.customPlayers, [&](const auto& r) { return (r[0] & 0x3FFF) == id; });
    syncRosters(g);
}

} // namespace f99::gameplay
