#pragma once
// Team setup the match reads (FLOAD 0x4A9A24 -> 0x52D530 -> 0x524F14 -> 0x52168C): the 0x178-byte tactics block
// (line-up, three formations with slot positions, set-piece takers, substitutes) built from the team's
// tmmng.db record (table 6, 0x70 bytes) when present, else from the FCDB defaults. Layout == sim TeamState::blk.
// docs/GAME_MODES.md "Team management".
#include <array>
#include <cstdint>

namespace f99::gameplay {

struct Game;

inline constexpr std::size_t kTacticsBlockSize = 0x178;
using TacticsBlock = std::array<std::uint8_t, kTacticsBlockSize>;
// Block offsets: +0 team id, +3 players on the pitch, +4..+9 strategy bytes, +0xA + f*0x6E formation record f
// (+0 mentality, +1..+7 descriptor: GK / sweeper / defence / midfield / attack counts + 2 flags, +8 17 slots of
// 6 bytes {used, x - 0x20, y - 0x20, 0, u16 player id}), +0x154 9 set-piece takers, +0x166 9 substitutes.
inline constexpr std::size_t kFormationRecord = 0xA, kFormationRecordSize = 0x6E, kSlotsOffset = 8, kSlotCount = 17;
inline constexpr std::size_t kTakersOffset = 0x154, kSubsOffset = 0x166;

// tmmng.db record (table 6, 28 dwords, keyed by d0 bits 0..10 = team id). Field layout: see tactics.cpp.
using TmmngRecord = std::array<std::uint32_t, 28>;

// The subset of the 0x5202B0 runtime player record the team setup uses.
struct PlayerSetupInfo {
    std::uint8_t overall = 0;       // +0x27
    std::uint8_t clubPosition = 0;  // +0x11 (used for club teams, 0x5208B4)
    std::uint8_t natPosition = 0;   // +0x12 (national teams)
    std::uint8_t attrA = 0;         // +0x1F (free-kick/penalty weighting in 0x524A20)
    std::uint8_t attrB = 0;         // +0x20
    std::uint8_t flagClub = 0;      // +0x3C
    std::uint8_t flagNat = 0;       // +0x3B
};
PlayerSetupInfo playerSetupInfo(const Game& g, std::uint16_t playerId); // 0x5202B0

// 0x592C4C: 7-byte formation descriptor `index` (0..32, raw exe data past the 17 real formations).
const std::uint8_t* formationDescriptor(int index);

// 0x52168C (EBX = fiveASide; the match loader passes 0).
TacticsBlock buildTacticsBlock(const Game& g, std::size_t teamIndex, bool fiveASide = false);

// 0x523460: validates the block in place (0x5230D0: clamps, re-derives the slots of the current formation +4,
// re-picks the takers) and packs it into the team's tmmng record (inserted when missing). New records start
// zeroed (the exe inserts an uninitialised stack template; bits the packer does not write are never read).
// 0x5230D0: clamps the block, re-derives the slots of the current formation +4 when its descriptor changed and
// re-picks the takers.
void validateTactics(const Game& g, std::size_t teamIndex, TacticsBlock& b);
// Returns false (nothing stored, block untouched) when the table is full.
bool saveTactics(Game& g, std::size_t teamIndex, TacticsBlock& b);
inline constexpr std::size_t kTmmngCapacity = 200; // table 6 descriptor +0xC
// Record lookup / insert-or-replace / delete in Game::teamManagement.tmmng (sorted by team id, 0x4A8A48 / 0x4A8950).
const TmmngRecord* findTmmng(const Game& g, std::uint16_t teamId);
void storeTmmng(Game& g, const TmmngRecord& r);
void eraseTmmng(Game& g, std::uint16_t teamId);

} // namespace f99::gameplay
