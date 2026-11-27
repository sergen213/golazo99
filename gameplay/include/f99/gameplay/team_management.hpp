#pragma once
// Team management: transfers (xfer.db semantics), bankroll, squads as seen by the front end and match.
// Edits apply to the per-save database copy Game::data. docs/GAME_MODES.md "Team management".
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "f99/formats/fcdb.hpp"

namespace f99::gameplay {

struct Game;
struct Database;

// xfer.db / table 5 record (u32): bits 0..13 player id, 14..22 original team index, 23..31 current team index
// (db team-table order, 0x1FF = none). A record is removed once current == original again (0x52D258).
struct Transfer {
    std::uint16_t player = 0;
    std::uint16_t originalTeam = 0x1FF, currentTeam = 0x1FF;
    [[nodiscard]] std::uint32_t pack() const { return player | std::uint32_t(originalTeam) << 14 | std::uint32_t(currentTeam) << 23; }
    static Transfer unpack(std::uint32_t v) { return {std::uint16_t(v & 0x3FFF), std::uint16_t(v >> 14 & 0x1FF), std::uint16_t(v >> 23 & 0x1FF)}; }
};
inline constexpr std::size_t kTransferCapacity = 3000; // table 5 capacity

// The four user tables (0x439B88 / 0x439D18; files xfer.db, tmmng.db, custom.db, cusplyr.db), each sorted by
// its key like the exe tables (binary search 0x4A8A48).
struct TeamManagementState {
    std::vector<Transfer> transfers;                       // table 5 (xfer.db), key player id
    std::vector<std::array<std::uint32_t, 28>> tmmng;      // table 6 (tmmng.db, 0x70), key d0 & 0x7FF (team id)
    std::vector<std::array<std::uint32_t, 11>> customTeams; // table 3 (custom.db, 0x2C), key (u16 at +0x10) & 0x7FF
    std::vector<std::array<std::uint32_t, 8>> customPlayers; // table 4 (cusplyr.db, 0x20), key d0 & 0x3FFF
};

// 0x4ABD90: the team's current squad (FCDB roster minus transferred-out plus transferred-in, max 25).
std::vector<std::uint16_t> squad(const Game& g, std::size_t teamIndex);
// 0x4ABD90 bankroll: base (FCDB budget) + value(original roster) - value(current squad). Player value = FCDB w1 0..15.
std::int64_t bankroll(const Game& g, std::size_t teamIndex);
// DB player `playerId` with its cusplyr.db record (table 4, 0x5202B0 custom branch) folded into the FCDB words
// the match and the team buffer read: positions, shirt, appearance (+0xB..+0xF) and skills +0x15..+0x23.
// nullopt when the id is not in the database.
std::optional<formats::FcdbPlayer> playerRecord(const Game& g, std::uint16_t playerId);
// Team select rating bars 0x48D6B4 from the 0x4ABD90 team ratings +0x4A..+0x4E (squad attribute averages):
// {overall, defence, shooting, passing, speed}, each clamp(max(r - 27, 1) / 2 * 10, 10, 99). FCDB attributes
// with the cusplyr.db overrides (playerRecord).
std::array<int, 5> teamRatingBars(const Game& g, std::size_t teamIndex);

enum class TransferResult { Ok = 0, Refused = 1, SellerTooFew = 2, BuyerFull = 3, NoMoney = 4 };
// 0x52D084 checks for a club-to-club transfer of `player` (TMTRANFR only allows clubs, 0x4EEB00).
// FCLG messages: SellerTooFew 0xA21 (min 16), BuyerFull 0xA03 (max 25), NoMoney 0xA0A.
TransferResult checkTransfer(const Game& g, std::uint16_t player, std::size_t fromTeam, std::size_t toTeam);
// Checks then performs (0x52CFE4 -> 0x52D258); also updates Game::data rosters.
TransferResult transferPlayer(Game& g, std::uint16_t player, std::size_t fromTeam, std::size_t toTeam);

// Match line-up order (first 11 start): the current squad order.
std::vector<std::uint16_t> lineup(const Game& g, std::size_t teamIndex);

// 0x439B88 container (user\*.db files and the save database blob): {"FCDB", 0x10000, total, 0x20, u32 size per
// mask 1/2/4/8 (0 = absent)} + sections in mask order (u32 count | table << 24, raw records): mask 1 xfer (table 5),
// 2 tmmng (6), 4 custom (3), 8 cusplyr (4).
inline constexpr unsigned kUserXfer = 1, kUserTmmng = 2, kUserCustom = 4, kUserCusplyr = 8, kUserAll = 0xF;
std::vector<std::uint8_t> userDbBlob(const TeamManagementState& s, unsigned mask = kUserAll);
// 0x439D18 / 0x4A6C1C: replaces the tables present in `blob` (throws std::runtime_error on a malformed blob).
void applyUserDbBlob(std::span<const std::uint8_t> blob, TeamManagementState& s);
// Game::data teams follow the 0x4ABD90 team buffer: squads (transfers) and the custom.db records (bankroll,
// stadium, kits, names). Call after the transfer or custom tables change.
void syncRosters(Game& g);

std::vector<std::uint8_t> serialize(const TeamManagementState& s);
TeamManagementState deserializeTeamManagement(std::span<const std::uint8_t> data); // throws std::runtime_error

} // namespace f99::gameplay
