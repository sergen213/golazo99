#pragma once
// Team / player editors (TEAMEDIT 0x4F437C, PLYREDIT 0x4F4E7C): the 0x4ABD90 team buffer and 0x5202B0 player struct
// fields they edit, and the packers that store them as custom.db (table 3) / cusplyr.db (table 4) records.
// docs/FRONTEND.md "Team / player editors".
#include <array>
#include <cstdint>
#include <string>

namespace f99::gameplay {

struct Game;

// Table capacities (0x4A6672 defaults: custom 200, cusplyr 3000); 0x4A8FB4 free slots = capacity - count.
inline constexpr std::size_t kCustomTeamCapacity = 200, kCustomPlayerCapacity = 3000;

// 0x4ABD90 team buffer fields the team editor reads and 0x4AC974 packs: name +0 (32), base bankroll +0x40,
// stadium +0x71 and the kit bytes +0x72..+0x89 (b[off - 0x71]).
struct TeamEdit {
    std::uint16_t id = 0;
    std::string name;          // +0 full name (the editor cuts it to 10 characters, 0x48A850)
    std::uint32_t budget = 0;  // +0x40
    std::array<std::uint8_t, 0x19> b{}; // +0x71..+0x89
    bool isClub = false;       // +0x6E (player editor: club -> position +0x11, else +0x12)
    std::uint8_t& at(int off) { return b[std::size_t(off - 0x71)]; }
    [[nodiscard]] std::uint8_t at(int off) const { return b[std::size_t(off - 0x71)]; }
};
// Kit working copy offsets (0x48A86E / 0x48AD34): colour k of part p (0 shirt, 1 shorts, 2 socks; shorts and socks
// have two) of kit 0 home / 1 away, and the style of each part.
int kitColourOffset(int kit, int part, int k); // -1 for the unused third shorts/socks slot
int kitStyleOffset(int kit, int part);

TeamEdit teamEdit(const Game& g, std::size_t teamIndex);
// 0x4AC974: clamps, then inserts or replaces the team's custom.db record (0x4A8950) and re-syncs Game::data.
// false when the table is full and the team has no record yet.
bool packCustomTeam(Game& g, const TeamEdit& t);
// The buffer's fields written back into FCDB team words (the inverse of the 0x4ABD90 FCDB branch), e.g. for the
// editor preview's kit (presentation::kitFromTeam reads the same words as 0x4742D4).
void putTeamFields(std::array<std::uint32_t, 20>& raw, const TeamEdit& t);

// 0x5202B0 player struct (offsets as the exe's): s[off] for the fields the editor touches.
struct PlayerEdit {
    std::uint16_t id = 0;
    std::uint16_t baseSum = 0; // +4: FCDB skill total (all +0x15..+0x25 except +0x23), the points budget
    std::array<std::uint8_t, 0x3C> s{}; // +0xB..+0xF looks, +0x11/+0x12 positions, +0x15..+0x25 skills, +0x26 shirt, +0x3A initial
    std::string name;          // +0x28
};
PlayerEdit playerEdit(const Game& g, std::uint16_t playerId);
// 0x520914: clamps, then inserts or replaces the cusplyr.db record and re-syncs names. false when full.
bool packCustomPlayer(Game& g, const PlayerEdit& p);
// 0x48A564: base sum minus the current total (+0x15..+0x25 without +0x23).
int pointsLeft(const PlayerEdit& p);

bool hasCustomTeam(const Game& g, std::uint16_t teamId);     // 0x4A8A48 table 3
bool hasCustomPlayer(const Game& g, std::uint16_t playerId); // 0x4A8A48 table 4
void eraseCustomTeam(Game& g, std::uint16_t teamId);         // 0x4A89A8 table 3 (+ re-sync)
void eraseCustomPlayer(Game& g, std::uint16_t playerId);     // 0x4A89A8 table 4 (+ re-sync)

} // namespace f99::gameplay
