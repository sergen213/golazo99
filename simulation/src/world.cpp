#include <cstddef>
#include <type_traits>

#include "f99/sim/world.hpp"

namespace f99::sim {

namespace {

template <class T>
void hashBytes(std::uint64_t& h, const T& v) {
    static_assert(std::is_trivially_copyable_v<T>, "sim state must be trivially copyable");
    static_assert(std::has_unique_object_representations_v<T>, "sim state must have no padding");
    const auto* bytes = reinterpret_cast<const unsigned char*>(&v);
    for (std::size_t i = 0; i < sizeof(T); ++i) h = (h ^ bytes[i]) * 0x100000001b3ull;
}

} // namespace

std::uint64_t stateHash(const World& w, StateHashGroups* groups) {
    std::uint64_t h = 0xcbf29ce484222325ull;
    const auto checkpoint = [&](std::size_t i) { if (groups) (*groups)[i] = std::uint32_t(h); };
    // Options has ABI padding between the byte flags and the next word. Hash only the named values.
    const auto& o = w.opt;
    for (std::int32_t value : {o.halfLengthMinutes, o.gameSpeed, o.pitchSize, o.surfaceColumn, o.surfaceRow,
             o.clockMode, std::int32_t(o.rules), std::int32_t(o.funModes), o.refereeStrictness, o.maxSubs,
             std::int32_t(o.fatigueInjuries), o.goldenGoalTarget, o.gameMode, o.tieBreak, o.presentationMode,
             o.handicapMode, o.skillLevel, o.aiAssist, o.presentationResult, o.competitionKind, o.leagueResult,
             o.competitionStage, std::int32_t(o.ballPhysics)}) hashBytes(h, value);
    hashBytes(h, o.firstLegGoals);
    hashBytes(h, o.winTarget);
    hashBytes(h, o.teamPlayers);
    hashBytes(h, w.pitch);
    checkpoint(0);
    hashBytes(h, w.rng);
    hashBytes(h, w.time);
    hashBytes(h, w.territory);
    checkpoint(1);
    // The angular integrator, forecast and played spin are the final fields of BallState.
    static_assert(offsetof(BallState, tomega) + sizeof(w.ball.tomega) + sizeof(w.ball.omegaRing) + sizeof(w.ball.omega) == sizeof(BallState));
    const auto* ball = reinterpret_cast<const unsigned char*>(&w.ball);
    static_assert(std::has_unique_object_representations_v<BallState>);
    for (std::size_t i = 0; i < offsetof(BallState, tomega); ++i) h = (h ^ ball[i]) * 0x100000001b3ull;
    checkpoint(2);
    hashBytes(h, w.ball.tomega);
    hashBytes(h, w.ball.omegaRing);
    hashBytes(h, w.ball.omega);
    checkpoint(3);
    hashBytes(h, w.match);
    hashBytes(h, w.teams);
    hashBytes(h, w.formation);
    checkpoint(4);
    hashBytes(h, w.players);
    hashBytes(h, w.controllers);
    hashBytes(h, w.attrs);
    hashBytes(h, w.pl);
    checkpoint(5);
    hashBytes(h, w.anim);
    hashBytes(h, w.script);
    hashBytes(h, w.triggers);
    checkpoint(6);
    hashBytes(h, w.commentary);
    hashBytes(h, w.rand2);
    checkpoint(7);
    for (std::uint8_t c : w.scriptArena) h = (h ^ c) * 0x100000001b3ull;
    return h;
}

} // namespace f99::sim
