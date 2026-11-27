#pragma once
// Frame loop and match driver. Independent of the wall clock: the caller feeds 30 Hz game ticks
// (the exe derives them from a 100 Hz multimedia timer, MatchLoop_tickTimerCallback 0x41B704).
#include <cstdint>
#include <span>

#include "f99/sim/data.hpp"
#include "f99/sim/world.hpp"

namespace f99::sim {

inline constexpr Fixed kTickDt = 0x3c0000 / 30; // 0x20000 = 2 frames of 1/60 s (0x41B7FC)
inline constexpr Fixed kSliceCap = 0x60000;     // Sim_dispatchTimeSlice cap, 6 frames (0x4550A9)

void Sim_frame(World& w, Fixed simDt, Fixed clockDt);    // 0x4550C0
void Sim_dispatchTimeSlice(World& w, Fixed dt, Fixed clockDt, Fixed cap); // 0x4DFED4
void Sim_advance(World& w, Fixed simDt, Fixed clockDt);  // 0x454ED8 (game-speed scaling)
void Sim_initSplitList(World& w);                        // 0x4DFE80 (from Match_setupOptions 0x454652)
// 0x4DFFB8: request a frame boundary `frames` sim frames from now. Returns 1 if accepted (or a
// split already exists at that time), 0 if the list is full or frames <= 0.
int Sim_scheduleSplit(World& w, std::int32_t frames);

// Render interpolation (MatchLoop_runPendingTicks return, stored in DAT_0057c620): frames since
// the last tick in 16.16.
constexpr Fixed renderInterpolation(std::int32_t msSinceLastTick) {
    return static_cast<Fixed>((static_cast<std::int64_t>(msSinceLastTick) * 0x3c0000) / 1000);
}

// Match_run 0x40A664 + MatchLoop_runPeriod 0x41B480 + MatchLoop_stepTick 0x41B8AC without the
// presentation layer. Owns the world; one tick() = one 30 Hz game tick.
// A human pad bound at match start: 0x466600(0x4554C0) runs between Match_init (0x40A354) and the
// first Match_startPeriod (0x40A879) for every configured device, calling Input_assignController
// (EAX controller, EDX team, ECX device type). Skipped by the exe for gameMode 2 (0x40A6D3).
struct HumanBinding {
    int controller = 0;
    int team = 0;
    int devType = 0;
};

class SimRunner {
public:
    // sink / rand2: the commentary engine and the 0x49715C stream state at match load (commentary.hpp); both
    // are in place before Match_init (0x46A704) and the match load 0x46A4F4 run.
    SimRunner(const MatchData& data, const Options& opt, std::uint32_t seed,
              std::span<const HumanBinding> humans = {}, CommentarySink* sink = nullptr,
              const Rand49715c& rand2 = Rand49715c{});
    World& world() { return w_; }
    const World& world() const { return w_; }
    // Set the pad state a controller presents from the next tick on (Input_readPadBits source).
    void setController(int index, const ControllerState& c) { w_.controllers.at(index) = c; }
    // Platform pad word of a controller from the next tick on (ControllerState::padBits).
    void setPadBits(int index, std::uint32_t bits) { w_.controllers.at(index).padBits = bits; }
    // Advance one game tick. Returns false once the match is over (DAT_0057c604 == 2).
    bool tick();
    // Training (gameMode 1): start a drill as PMOBJEC1/2 BUT1 0x4284F0 / PMPAUST RSTS 0x4268CC do:
    // 0x46D420(EAX type [0x62BA78], EDX n0 [0x62BA7C], ECX n1 [0x62BA80], EBX keepers0 [0x62BA84],
    // stack keepers1 [0x62BA88]) then 0x46D570. n0/n1 = outfield players 0..10, keepers 0..1, type 0..3.
    // Returns false (and changes nothing) for values outside those ranges.
    bool startTrainingDrill(int type, int n0, int n1, int keepers0, int keepers1);
    bool finished() const { return finished_; }
    int periodIndex() const { return period_; } // DAT_005aab98

private:
    World w_{}; // value-initialised: the exe's globals start zeroed (members without initialisers included)
    int period_ = 0;
    bool finished_ = false;
};

} // namespace f99::sim
