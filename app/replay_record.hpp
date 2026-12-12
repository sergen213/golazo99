#pragma once
// World -> exe replay record (FUN_004688CC + FUN_00504730 + FUN_00460818), see docs/REPLAY_CUTSCENES.md.
#include "f99/presentation/replay.hpp"
#include "f99/sim/sim.hpp"

namespace f99::app {

// Fills the (zeroed) record exactly like FUN_004688CC does after the tick's Sim_advance.
void recordOf(const sim::World& w, presentation::ReplayRecord& r);
// Team-list slot identities (team, role, shirt, skin) taken from a live snapshot (snapshotOf indexes by
// player id; the record by team-list position).
presentation::RecordIdentity recordIdentity(const sim::World& w, const presentation::MatchSnapshot& live);
// The SeqTrigger_busy poll the running restart sequence makes this tick (seq 7 step 1 -> 2, seq 4
// step 3 -> 0x14), or -1: the ticked recorder handlers are only evaluated by those polls (0x474A44).
int pollingTrigger(const sim::World& w);
// Highlight match block 0x5A3328 (0xAB8 bytes, 0x402FEC): per team (+t*0x530) players on the pitch +0
// (0x65F048) and team list count +4 (0x65A618); pitch +0xA6C..+0xA84 (0x65F328, 0x65F324, 0x65F330,
// 0x65F32C, 0x65F33C, 0x65F338, 0x65F358), score +0xA88/+0xA8C, period seconds +0xA90 (0x65F1C8), 11 at
// +0xA94, loaded flag +0xA98 = 0. Player entries carry keeper, shirt and skin; the remaining player
// fields, team record, kit and stadium/light/weather words are left zero.
std::vector<std::uint8_t> highlightMatchBlock(const sim::World& w);
// Overlay recorded presentation fields on the current line-up without modifying the simulation.
void applyHighlightMatchBlock(const sim::World& w, std::span<const std::uint8_t> block,
                              presentation::RecordIdentity& identity, presentation::HudView& hud);

} // namespace f99::app
