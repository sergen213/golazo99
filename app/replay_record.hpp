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

} // namespace f99::app
