#pragma once
// Team-management working state: the exe's module at [0x592FB0] (init 0x524FD0, load 0x52507C, UI->block 0x525408).
// The exe keeps slot positions as screen-space floats (+0x384/+0x388, scales from the FELD widget 0x510A5C); the
// load -> 0x525408 round trip returns the block unchanged (oracle: all 247 teams), so slot offsets are kept here in
// block units and the FELD drag converts pixels with the widget's own scale (ui/src/screens/team_management.cpp).
#include "f99/gameplay/tactics.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace f99::sim { struct World; }

namespace f99::gameplay {

struct Game;

// Per formation line set (module +0x2F8 + f*0x20, screen copy 0x66C6E8): goalkeepers, defenders (incl. sweeper),
// midfielders, attackers, then four option values (3 = not applicable): +4 unused (always 3), +5 sweeper (2) /
// flat back line (0), +6 midfield flag, +7 attack flag.
using TmLines = std::array<int, 8>;

class TmEditor {
public:
    // 0x52507C: block via 0x52168C, line sets (0x525390 normalised), mentalities (R0), snapshot for dirty().
    void load(const Game& g, std::size_t teamIndex, int formation);
    // 0x4A079C: the paused world must outlive this session. Slots and takers expose DB ids, not squad tags.
    void loadMatch(sim::World& w, int side);
    // 0x525374: current IGM preset (block +4).
    void setFormation(int f);
    // 0x525A80: corrects `lines` in place (range 0x524F90/0x524FA0, neighbour compensation 0x524FB0, 0x525390),
    // stores them and re-derives the block (0x5255EC: 0x525408 + 0x5230D0). Returns true when no correction was made.
    bool setLines(const Game& g, std::array<TmLines, 3>& lines);
    // 0x4908C8 + 0x525FA8: mentality of the current preset, clamped 0..4 (stored into R0 by 0x525408).
    void setMentality(int v);
    // 0x525FD8: exchanges two player ids among formation 0's slots and the subs, then 0x5230D0.
    void swap(const Game& g, std::uint16_t a, std::uint16_t b);
    // 0x526094: taker `i` (0..8). Indices 4..8 (penalty order) refuse an id already in 4..8 (returns false).
    bool setTaker(int i, std::uint16_t id);
    // 0x525EC0 (integer form): slot `s` offset of the current preset, block units (clamped by 0x5230D0 on save).
    void setSlotOffset(int s, int x, int y);
    // 0x5255EC: line sets / mentalities into the block (0x525408), then 0x5230D0 (after a FELD drag).
    void refresh(const Game& g);
    // 0x5256A8: block differs from the loaded snapshot (formation byte +4 ignored).
    [[nodiscard]] bool dirty() const;
    // 0x525668: save to tmmng.db (false when full), or apply only to the paused match.
    bool save(Game& g);
    // 0x52576C: discard edits, including unconfirmed lineup requests.
    void revert(const Game& g);

    [[nodiscard]] std::size_t team() const { return team_; }
    [[nodiscard]] int formation() const { return formation_; }
    [[nodiscard]] const TacticsBlock& block() const { return block_; }
    [[nodiscard]] const std::array<TmLines, 3>& lines() const { return lines_; }
    [[nodiscard]] int mentality(int f) const { return mentality_[std::size_t(f)]; }
    [[nodiscard]] int players() const { return players_; } // +0x368: R1..R5 sum of formation 2 (0x52507C)

private:
    void readUi();
    void matchSlots(std::uint8_t* record) const;
    int squadIndex(std::uint16_t id) const;
    void saveMatch();
    sim::World* match_ = nullptr;
    std::uint8_t lineup_[0x2c]{}; // 0x66E564: stage requests and quota separately from the paused match
    void applyUi(TacticsBlock& b) const; // 0x525408 (descriptor + R0; positions are kept in block units)
    std::size_t team_ = 0;
    int formation_ = 0;
    TacticsBlock saved_{}, block_{};
    std::array<TmLines, 3> lines_{};
    std::array<int, 3> mentality_{};
    int players_ = 11;
};

// 0x525390: option values become 3 when their line is too short (defence < 3, midfield/attack < 2), and 0 when
// a 3 is left on a line long enough; +4 is always 3.
void normaliseLines(std::array<TmLines, 3>& lines);

} // namespace f99::gameplay
