#include "f99/gameplay/team_management.hpp"

#include "f99/gameplay/game.hpp"

#include <algorithm>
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
    std::erase(g.data.db.teams[from].roster, player);
    g.data.db.teams[to].roster.push_back(player);
    return TransferResult::Ok;
}

std::vector<std::uint16_t> lineup(const Game& g, std::size_t team) { return squad(g, team); }

std::vector<std::uint8_t> serialize(const TeamManagementState& s) {
    std::vector<std::uint8_t> o;
    for (const auto& t : s.transfers) {
        std::uint32_t v = t.pack();
        for (int i = 0; i < 4; ++i) o.push_back(std::uint8_t(v >> (8 * i)));
    }
    return o;
}

TeamManagementState deserializeTeamManagement(std::span<const std::uint8_t> d) {
    if (d.size() % 4) throw std::runtime_error("team management payload: size not a multiple of 4");
    TeamManagementState s;
    for (std::size_t i = 0; i < d.size(); i += 4)
        s.transfers.push_back(Transfer::unpack(std::uint32_t(d[i]) | std::uint32_t(d[i + 1]) << 8 | std::uint32_t(d[i + 2]) << 16 | std::uint32_t(d[i + 3]) << 24));
    return s;
}

} // namespace f99::gameplay
