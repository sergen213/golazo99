#include "f99/gameplay/team_management.hpp"

#include "f99/gameplay/game.hpp"

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace f99::gameplay {

namespace {

std::int64_t value(const Database& d, std::uint16_t playerId) {
    std::size_t i = d.playerIndex(playerId);
    return i == std::size_t(-1) ? 0 : d.db.players[i].value; // FCDB w1 bits 0..15
}

bool contains(const std::vector<std::uint16_t>& v, std::uint16_t x) { return std::ranges::find(v, x) != v.end(); }

Transfer* findTransfer(TeamManagementState& s, std::uint16_t player) {
    auto it = std::ranges::find(s.transfers, player, &Transfer::player);
    return it == s.transfers.end() ? nullptr : &*it;
}

} // namespace

std::vector<std::uint16_t> squad(const Game& g, std::size_t team) {
    // 0x4ABD90: FCDB roster minus players whose xfer record has original == team (0x52CDB0), then the records
    // with current == team in table order (0x52CE50); count capped at 25 (buf +0x8A).
    std::vector<std::uint16_t> s;
    const auto& xs = g.teamManagement.transfers;
    for (auto p : g.original.db.teams.at(team).roster)
        if (std::ranges::none_of(xs, [&](const Transfer& t) { return t.player == p && t.originalTeam == team; })) s.push_back(p);
    for (const auto& t : xs)
        if (t.currentTeam == team) s.push_back(t.player);
    if (s.size() > 25) s.resize(25);
    return s;
}

std::int64_t bankroll(const Game& g, std::size_t team) {
    std::int64_t b = g.data.db.teams.at(team).budget;
    for (auto p : g.original.db.teams.at(team).roster) b += value(g.original, p);
    for (auto p : squad(g, team)) b -= value(g.data, p);
    return b;
}

std::optional<formats::FcdbPlayer> playerRecord(const Game& g, std::uint16_t id) {
    auto pi = g.data.playerIndex(id);
    if (pi == std::size_t(-1)) return std::nullopt;
    formats::FcdbPlayer p = g.data.db.players[pi];
    const auto& cp = g.teamManagement.customPlayers;
    auto it = std::ranges::find_if(cp, [&](const auto& r) { return (r[0] & 0x3FFF) == id; }); // 0x4A8A48 table 4
    if (it == cp.end()) return p;
    const auto& c = *it;
    auto get = [](std::uint32_t w, int lo, int n) { return w >> lo & ((1u << n) - 1); };
    auto put = [](std::uint32_t& w, int lo, int n, std::uint32_t v) { const std::uint32_t m = ((1u << n) - 1) << lo; w = (w & ~m) | (v << lo & m); };
    auto& w = p.raw;
    // Runtime byte <- custom bits (0x5205xx custom branch) == FCDB bits (FCDB branch).
    put(w[4], 20, 8, get(c[7], 24, 8)); // +0x3A
    put(w[4], 15, 5, get(c[0], 23, 5)); // +0x11 club position
    put(w[4], 10, 5, get(c[3], 8, 5));  // +0x12 national position
    put(w[4], 4, 6, get(c[0], 16, 7));  // +0x26 shirt (raw FCDB slot keeps 6 bits; shirtNumber below the full 7)
    put(w[1], 16, 2, get(c[2], 28, 2)); // +0x0B
    put(w[1], 18, 2, get(c[0], 14, 2)); // +0x0C
    put(w[1], 27, 4, get(c[0], 28, 4)); // +0x0F
    put(w[1], 24, 3, get(c[1], 4, 4));  // +0x0E
    put(w[1], 20, 4, get(c[1], 0, 4));  // +0x0D
    static constexpr std::uint8_t map[15][4] = { // {fcdb word, bit, custom word, bit}: +0x15..+0x23
        {2, 0, 2, 0},   {2, 8, 1, 24},  {2, 12, 3, 4},  {2, 16, 2, 12}, {2, 20, 1, 12}, {2, 24, 2, 24},
        {2, 28, 2, 4},  {3, 0, 2, 20},  {3, 4, 2, 16},  {3, 12, 1, 28}, {3, 20, 1, 16}, {3, 24, 1, 20},
        {3, 28, 1, 8},  {4, 0, 2, 8},   {2, 4, 3, 0}};
    for (int i = 0; i < 15; ++i) put(w[map[i][0]], map[i][1], 4, get(c[map[i][2]], map[i][3], 4));
    p.position = std::uint8_t(get(w[4], 15, 5)), p.position2 = std::uint8_t(get(w[4], 10, 5)), p.shirtNumber = std::uint8_t(get(c[0], 16, 7));
    static constexpr std::uint8_t src[17][2] = {{2, 0}, {2, 8}, {2, 12}, {2, 16}, {2, 20}, {2, 24}, {2, 28}, {3, 0}, {3, 4},
                                                {3, 12}, {3, 20}, {3, 24}, {3, 28}, {4, 0}, {2, 4}, {3, 8}, {3, 16}}; // fcdb.cpp order
    for (std::size_t i = 0; i < 17; ++i) p.attributes[i] = std::uint8_t(get(w[src[i][0]], src[i][1], 4));
    return p;
}

std::array<int, 5> teamRatingBars(const Game& g, std::size_t team) {
    // 0x4ABD90 (0x4ABF5B loop): per squad player the 0x5202B0 struct nibbles b[0x15..0x24] (FCDB w2/w3/w4 slots),
    // summed into four sums; +0x4A..+0x4D = (sum + n/2) / n, +0x4E = (their sum + 2) / 4.
    auto nib = [](std::uint32_t w, int lo) { return int(w >> lo & 0xF); };
    std::array<int, 4> sum{};
    int n = 0;
    for (auto p : squad(g, team)) {
        auto rec = playerRecord(g, p);
        if (!rec) continue;
        const auto& w = rec->raw;
        int b15 = nib(w[2], 0), b17 = nib(w[2], 12), b18 = nib(w[2], 16), b1b = nib(w[2], 28), b1c = nib(w[3], 0),
            b1d = nib(w[3], 4), b1f = nib(w[3], 20), b20 = nib(w[3], 24), b21 = nib(w[3], 28), b22 = nib(w[4], 0),
            b23 = nib(w[2], 4), b24 = nib(w[3], 8);
        sum[0] += b1f + b20 + b1c + b17;   // +0x4A
        sum[1] += 2 * (b21 + b15);         // +0x4B
        sum[2] += 2 * (b1d + b24);         // +0x4C
        sum[3] += b22 + b1b + b23 + b18;   // +0x4D
        ++n;
    }
    std::array<int, 5> r{}; // team buffer +0x4A..+0x4E
    int total = 0;
    for (int i = 0; i < 4; ++i) r[std::size_t(i)] = n ? (sum[std::size_t(i)] + n / 2) / n : 0, total += r[std::size_t(i)];
    r[4] = (total + 2) / 4;
    // 0x48D6B4: ALL <- +0x4E, DEF <- +0x4D, SHT <- +0x4A, PAS <- +0x4C, SPD <- +0x4B.
    std::array<int, 5> raw = {r[4], r[3], r[0], r[2], r[1]}, out{};
    for (int i = 0; i < 5; ++i) out[std::size_t(i)] = std::clamp(std::max(raw[std::size_t(i)] - 0x1B, 1) / 2 * 10, 10, 99);
    return out;
}

TransferResult checkTransfer(const Game& g, std::uint16_t player, std::size_t from, std::size_t to) {
    const auto& teams = g.data.db.teams;
    if (from >= teams.size() || to >= teams.size()) return TransferResult::Refused;
    if (g.teamManagement.transfers.size() >= kTransferCapacity || from == to) return TransferResult::Refused;
    auto fromSquad = squad(g, from), toSquad = squad(g, to);
    if (fromSquad.size() <= 16) return TransferResult::SellerTooFew;
    if (!contains(fromSquad, player)) return TransferResult::Refused;
    if (!teams[from].isClub || !teams[to].isClub) return TransferResult::Refused; // club <-> national paths refuse here
    if (toSquad.size() >= 25) return TransferResult::BuyerFull;
    if (contains(toSquad, player)) return TransferResult::Refused;
    if (value(g.data, player) > bankroll(g, to)) return TransferResult::NoMoney;
    for (const auto& t : g.teamManagement.transfers) // 0x52CDB0 / 0x52CE00
        if (t.player == player && (t.originalTeam == from || t.currentTeam == to)) return TransferResult::Refused;
    return TransferResult::Ok;
}

TransferResult transferPlayer(Game& g, std::uint16_t player, std::size_t from, std::size_t to) {
    TransferResult r = checkTransfer(g, player, from, to);
    if (r != TransferResult::Ok) return r;
    auto& s = g.teamManagement;
    if (Transfer* t = findTransfer(s, player)) {
        t->currentTeam = std::uint16_t(to);
        if (t->currentTeam == t->originalTeam) std::erase_if(s.transfers, [&](const Transfer& x) { return x.player == player; });
    } else {
        s.transfers.push_back({player, std::uint16_t(from), std::uint16_t(to)});
        std::ranges::sort(s.transfers, {}, &Transfer::player);
    }
    g.data.db.teams[from].roster = squad(g, from);
    g.data.db.teams[to].roster = squad(g, to);
    return TransferResult::Ok;
}

std::vector<std::uint16_t> lineup(const Game& g, std::size_t team) { return squad(g, team); }

namespace {
void put32(std::vector<std::uint8_t>& o, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) o.push_back(std::uint8_t(v >> (8 * i)));
}
std::uint32_t get32(std::span<const std::uint8_t> d, std::size_t at) {
    if (at + 4 > d.size()) throw std::runtime_error("user database: truncated");
    return std::uint32_t(d[at]) | std::uint32_t(d[at + 1]) << 8 | std::uint32_t(d[at + 2]) << 16 | std::uint32_t(d[at + 3]) << 24;
}
template <std::size_t N>
void putTable(std::vector<std::uint8_t>& o, unsigned table, const std::vector<std::array<std::uint32_t, N>>& recs) {
    put32(o, std::uint32_t(recs.size()) | table << 24);
    for (const auto& r : recs)
        for (auto w : r) put32(o, w);
}
template <std::size_t N>
void getTable(std::span<const std::uint8_t> d, std::size_t at, std::uint32_t count, std::vector<std::array<std::uint32_t, N>>& out) {
    out.clear();
    for (std::uint32_t i = 0; i < count; ++i) {
        std::array<std::uint32_t, N> r{};
        for (std::size_t k = 0; k < N; ++k) r[k] = get32(d, at + (i * N + k) * 4);
        out.push_back(r);
    }
}
} // namespace

std::vector<std::uint8_t> userDbBlob(const TeamManagementState& s, unsigned mask) {
    std::vector<std::uint8_t> sec[4];
    if (mask & kUserXfer) {
        put32(sec[0], std::uint32_t(s.transfers.size()) | 5u << 24);
        for (const auto& t : s.transfers) put32(sec[0], t.pack());
    }
    if (mask & kUserTmmng) putTable(sec[1], 6, s.tmmng);
    if (mask & kUserCustom) putTable(sec[2], 3, s.customTeams);
    if (mask & kUserCusplyr) putTable(sec[3], 4, s.customPlayers);
    std::vector<std::uint8_t> o = {'F', 'C', 'D', 'B'};
    std::size_t total = 0x20;
    for (const auto& x : sec) total += x.size();
    put32(o, 0x10000), put32(o, std::uint32_t(total)), put32(o, 0x20);
    for (const auto& x : sec) put32(o, std::uint32_t(x.size()));
    for (const auto& x : sec) o.insert(o.end(), x.begin(), x.end());
    return o;
}

void applyUserDbBlob(std::span<const std::uint8_t> d, TeamManagementState& s) {
    if (d.size() < 0x20 || std::memcmp(d.data(), "FCDB", 4) != 0 || get32(d, 4) != 0x10000 || get32(d, 0xC) != 0x20)
        throw std::runtime_error("user database: bad FCDB container"); // 0x439D4E
    TeamManagementState n = s;
    std::size_t at = 0x20;
    for (int i = 0; i < 4; ++i) {
        std::uint32_t size = get32(d, 0x10 + std::size_t(i) * 4);
        if (size == 0) continue;
        if (size < 4 || at + size > d.size()) throw std::runtime_error("user database: section out of range");
        std::uint32_t head = get32(d, at), count = head & 0xFFFFFF, table = head >> 24 & 0x3F;
        if (head & 0x40000000) throw std::runtime_error("user database: bit-transposed sections are not written by the game");
        static constexpr std::uint32_t kRec[4] = {4, 0x70, 0x2C, 0x20}, kTable[4] = {5, 6, 3, 4};
        if (table != kTable[i] || 4 + std::uint64_t(count) * kRec[i] > size) throw std::runtime_error("user database: bad section");
        if (i == 0) {
            n.transfers.clear();
            for (std::uint32_t k = 0; k < count; ++k) n.transfers.push_back(Transfer::unpack(get32(d, at + 4 + k * 4)));
        } else if (i == 1) getTable(d, at + 4, count, n.tmmng);
        else if (i == 2) getTable(d, at + 4, count, n.customTeams);
        else getTable(d, at + 4, count, n.customPlayers);
        at += size;
    }
    s = std::move(n);
}

void syncRosters(Game& g) {
    auto get = [](std::uint32_t w, int lo, int n) { return w >> lo & ((1u << n) - 1); };
    auto put = [](std::uint32_t& w, int lo, int n, std::uint32_t v) { const std::uint32_t m = ((1u << n) - 1) << lo; w = (w & ~m) | (v << lo & m); };
    for (std::size_t t = 0; t < g.data.db.teams.size(); ++t) {
        auto& team = g.data.db.teams[t];
        team.roster = squad(g, t);
        const auto& orig = g.original.db.teams[t];
        team.raw = orig.raw, team.budget = orig.budget;
        if (t < g.original.teamNames.teams.size() && t < g.data.teamNames.teams.size()) g.data.teamNames.teams[t] = g.original.teamNames.teams[t];
        // 0x4ABD90 custom branch: table 3 record keyed by team id (u16 at +0x10 & 0x7FF) replaces the team-buffer
        // fields it builds from FCDB t0..t6; written back into the FCDB bits those fields come from.
        const auto& ct = g.teamManagement.customTeams;
        auto it = std::ranges::find_if(ct, [&](const auto& r) { return (r[4] & 0x7FF) == orig.id; });
        if (it == ct.end()) continue;
        const auto& c = *it;
        auto& w = team.raw;
        put(w[0], 11, 17, get(c[0], 0, 20)); // +0x40 bankroll (packer clamps to 0x1FFB8)
        team.budget = get(w[0], 11, 17);
        put(w[6], 6, 5, get(c[0], 20, 5));   // +0x71 home stadium
        put(w[4], 5, 5, get(c[0], 25, 5));   // +0x88
        put(w[4], 28, 2, get(c[0], 30, 2));  // +0x87
        put(w[1], 0, 30, get(c[1], 0, 30));  // +0x77 +0x78 +0x76 +0x79 +0x7B +0x73 (home kit)
        put(w[2], 30, 2, get(c[1], 30, 2));  // +0x7D
        put(w[2], 0, 21, get(c[2], 0, 21));  // +0x7C +0x7E +0x72 +0x7F
        put(w[4], 0, 5, get(c[2], 21, 5));   // +0x86
        put(w[2], 26, 4, get(c[2], 26, 4));  // +0x74
        put(w[3], 0, 30, get(c[3], 0, 30));  // +0x81 +0x82 +0x80 +0x83 +0x85 +0x75
        put(w[6], 0, 3, get(c[5], 3, 3));    // +0x7A
        put(w[6], 3, 3, get(c[5], 0, 3));    // +0x84
        put(w[4], 16, 5, get(c[4], 11, 5));  // +0x89
        // Name at +0x18 (18 bytes): when it differs from the DB full name (0x460B20) it becomes the full (32),
        // abbreviation (6) and short (11) name (0x4A72A0 copies of n - 1 characters).
        std::string name;
        for (int i = 0x18; i < 0x2C; ++i) {
            char ch = char(c[std::size_t(i / 4)] >> (i % 4 * 8));
            if (!ch) break;
            name += ch;
        }
        if (t < g.data.teamNames.teams.size() && name != g.data.teamNames.teams[t].fullName) {
            auto& n = g.data.teamNames.teams[t];
            n.fullName = name.substr(0, 31), n.abbreviation = name.substr(0, 5), n.shortName = name.substr(0, 10);
        }
    }
    // 0x5202B0 custom branch: the cusplyr.db name (+0x10, 15 bytes) becomes the player's name (struct +0x28).
    g.data.playerNames.players = g.original.playerNames.players;
    for (const auto& c : g.teamManagement.customPlayers) {
        auto pi = g.data.playerIndex(std::uint16_t(c[0] & 0x3FFF));
        if (pi >= g.data.playerNames.players.size()) continue;
        std::string name;
        for (int i = 0x10; i < 0x1F; ++i) {
            char ch = char(c[std::size_t(i / 4)] >> (i % 4 * 8));
            if (!ch) break;
            name += ch;
        }
        g.data.playerNames.players[pi] = name;
    }
}

std::vector<std::uint8_t> serialize(const TeamManagementState& s) { return userDbBlob(s); }

TeamManagementState deserializeTeamManagement(std::span<const std::uint8_t> d) {
    TeamManagementState s;
    applyUserDbBlob(d, s);
    return s;
}

} // namespace f99::gameplay
