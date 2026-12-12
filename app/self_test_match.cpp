// SPDX-License-Identifier: GPL-3.0-or-later
#include "replay_record.hpp"
#include "self_test.hpp"

#include "match_play.hpp"
#include "f99/gameplay/game.hpp"

#include <array>
#include <cstdint>
#include <format>
#include <iterator>

namespace f99::app {
namespace {

// test_sim_scripted: three ticks of Shoot/Tackle or Pass/Switch, then Up until the next tap.
constexpr std::uint32_t pad(long tick) {
    if (tick % 40 >= 3) return 1;
    return (tick / 40) % 3 == 0 ? 0x40 : 0x20;
}

constexpr int kSeconds = 20;
using Checkpoints = std::array<std::uint64_t, kSeconds>;

void checkCadence(SelfTest& test, const std::string& id, const gameplay::MatchSetup& setup, const Checkpoints& direct) {
    // MatchLoop_tickTimerCallback (0x41B704) queues 30 ticks per 100 callbacks, not per display frame.
    constexpr int rates[] = {30, 60, 120, 144, 165, 240, 360, 500, 1000};
    std::size_t matched = 0;
    for (int hz : rates) {
        audio::match::SessionStatics session;
        MatchPlay match(test.root, setup, {{0, 0, 0}});
        match.setAudioSession(session);
        TickClock clock;
        int prevMs = 0;
        for (int frame = 1; frame <= hz * kSeconds; ++frame) {
            const int ms = frame * 1000 / hz;
            for (int n = clock.advance(std::uint64_t(ms - prevMs)); n > 0; --n) {
                match.setPad(0, pad(match.ticks()));
                match.tick();
            }
            prevMs = ms;
            if (match.ticks() != (ms / 10) * 30 / 100) {
                test.check(id, false, std::format("{} Hz, frame {}, {} ms, tick {}", hz, frame, ms, match.ticks()));
                return;
            }
            if (frame % hz != 0) continue;
            const auto hash = sim::stateHash(match.world());
            const auto expected = direct[std::size_t(frame / hz - 1)];
            if (hash != expected) {
                test.check(id, false, std::format("{} Hz, tick {}, hash {:016x} instead of {:016x}", hz, match.ticks(), hash, expected));
                return;
            }
            ++matched;
        }
    }
    test.check(id, matched == std::size(rates) * direct.size(),
               std::format("30 Hz input, 30/60/120/144/165/240/360/500/1000 Hz display schedules; {} matching hashes, {} s hash {:016x}",
                           matched, kSeconds, direct.back()));
}

// Exercise the saved-highlight codec and actual playback without writing to a user's replay slot.
bool playRecording(const MatchPlay& source, const gameplay::MatchSetup& setup, const std::filesystem::path& root) {
    namespace hl = presentation::highlight;
    const auto& recording = source.replay().buffer;
    hl::Header header{};
    header[6] = setup.sheets[0].team.id | (std::uint32_t(setup.sheets[1].team.id) << 16);
    header[7] = hl::kMagic;
    const auto file = hl::decode(hl::encode(header, recording.exportBlock(4), highlightMatchBlock(source.world())));
    if (!file || file->header != header) return false;
    MatchPlay viewer(root, setup, {});
    viewer.setReplayEnabled(true);
    const auto before = sim::stateHash(viewer.world());
    // Loaded playback starts at delta 1 and presents through delta 3; the exit must not step the live sim.
    if (!viewer.playHighlight(*file) || viewer.replay().buffer.current().frame() == recording.current().frame()) return false;
    if (!viewer.tick() || !viewer.tick() || viewer.replay().buffer.current() != recording.current()) return false;
    const auto& ball = source.world().ball.posI;
    const auto& view = viewer.snapshot();
    return !viewer.tick() && !viewer.replaying() && view.hud.replay && view.ball.pos.x == float(ball.x) && view.ball.pos.y == float(ball.y) &&
           view.ball.pos.z == float(ball.z) && sim::stateHash(viewer.world()) == before;
}

bool scoreAgrees(const MatchPlay& match) {
    // Stats_recordGoal (0x4D00A0) credits the opposite side for an own goal, but logs the player's team.
    const auto result = match.result();
    std::array<int, 2> credited{};
    for (const auto& goal : result.scorers) {
        if (goal.playerId <= 0 || goal.side < 0 || goal.side > 1) return false;
        ++credited[std::size_t(goal.ownGoal ? 1 - goal.side : goal.side)];
    }
    return credited == result.goals && int(result.scorers.size()) == match.world().match.goalCount;
}

bool keeperStop(const sim::World& w, const sim::SimEvent& e) {
    return (e.type == sim::EventType::Save || e.type == sim::EventType::Catch) && e.player >= 0 && e.player < sim::kPlayers &&
           w.players[std::size_t(e.player)].slot == 0;
}

void checkMatch(SelfTest& test, const gameplay::MatchSetup& setup, const std::string& prefix) {
    using Event = sim::EventType;
    audio::match::SessionStatics session;
    MatchPlay match(test.root, setup, {{0, 0, 0}});
    match.setAudioSession(session);
    const auto& w = match.world();
    const auto& c = w.controllers[0];
    Checkpoints direct{};
    int moves = 0, passes = 0, shots = 0, tackles = 0, carries = 0, changes = 0, aiPasses = 0;
    int flights = 0, bounces = 0, spinning = 0, stops = 0;
    int passPlayer = -1, shootPlayer = -1;
    constexpr long limit = 30 * 60 * 20;
    for (long t = 0; t < limit && !match.finished(); ++t) {
        const int pid = c.player - 1;
        const bool controlled = w.match.phase == 9 && pid >= 0 && pid < sim::kPlayersPerTeam;
        const auto* player = controlled ? &w.players[std::size_t(pid)] : nullptr;
        const int state = player ? player->state : -1;
        const int seq = player ? player->anim.seq : 0;
        const auto pos = player ? player->posI : sim::Vec3{};
        const auto ball = w.ball.posI;
        const int oldBounces = w.ball.bounces;
        const auto first = w.events.size();
        if (t % 40 == 0) passPlayer = shootPlayer = -1;
        match.setPad(0, pad(t));
        match.tick();
        if (t < 30 * kSeconds && (t + 1) % 30 == 0) direct[std::size_t(t / 30)] = sim::stateHash(w);
        if (player) {
            // Input_buttonGesture (0x4E1690) resolves the same button differently on and off the ball.
            if (c.lastAction == 2) passPlayer = pid;
            if (c.lastAction == 3) shootPlayer = pid;
            if (c.lastAction == 21 && state != 0x100 && player->state == 0x100) ++tackles; // Player_tryTackle 0x4D19C8
            if (seq && player->anim.seq && seq != player->anim.seq && player->anim.inst) ++changes;
            const int dx = player->posI.x - pos.x, dz = player->posI.z - pos.z;
            if (c.player == pid + 1 && dx * c.dirX + dz * c.dirZ > 0) {
                ++moves;
                // Player_dribble (0x540658): the possessor steers the ball during open play.
                if (state == 0x308 && w.ball.possessor == pid && player->distBall <= 0xc0 && ball != w.ball.posI) ++carries;
            }
        }
        for (std::size_t i = first; i < w.events.size(); ++i) {
            const auto& e = w.events[i];
            if (keeperStop(w, e)) ++stops;
            if (e.team == 1 && e.type == Event::Pass && e.a == 2) ++aiPasses;
            if (e.team != 0 || e.player < 0) continue;
            // Action_pass (0x4E26C8) requests code 5, kind 2. Action_shoot (0x4E2950) requests 6/18,
            // kind 3, logged as Cross by kickEvent. Count only the initiating player's executed kick.
            if (e.player == passPlayer && e.type == Event::Pass && e.a == 2) ++passes, passPlayer = -1;
            if (e.player == shootPlayer && e.type == Event::Cross && e.a == 3) ++shots, shootPlayer = -1;
        }
        if (w.ball.possessor < 0 && w.ball.posI.y > 0 && w.ball.speed > 0 && w.ball.posI != ball) ++flights;
        if (w.ball.bounces > oldBounces) ++bounces;
        if (w.ball.omega != sim::Vec3{}) ++spinning;
    }
    test.check(prefix + "move", moves > 0, std::format("{} controlled ticks moving with the pad", moves));
    test.check(prefix + "pass", passes > 0, std::format("{} executed pass requests", passes));
    test.check(prefix + "shoot", shots > 0, std::format("{} executed shoot requests", shots));
    test.check(prefix + "tackle", tackles > 0, std::format("{} controlled standing tackle starts", tackles));
    test.check(prefix + "dribble", carries > 0, std::format("{} moving dribble ticks in possession", carries));
    test.check(prefix + "animation", changes > 0, std::format("{} live player sequence transitions", changes));
    test.check(prefix + "ai", aiPasses > 0, std::format("{} away AI passes", aiPasses));
    const bool jolt = setup.options.ballPhysics == sim::BallPhysics::Jolt;
    test.check(prefix + "physics", w.opt.ballPhysics == setup.options.ballPhysics && flights > 0 && bounces > 0 && (spinning > 0) == jolt,
               std::format("{} airborne ticks, {} bounce ticks, {} ticks with Jolt angular velocity", flights, bounces, spinning));
    const auto& timer = w.match;
    test.check(prefix + "timer", match.finished() && timer.periodIndex == 1 && timer.durationSec == 240 && timer.elapsedSec >= timer.durationSec,
               std::format("{} ticks, period {}, {} of {} seconds", match.ticks(), timer.periodIndex + 1, timer.elapsedSec, timer.durationSec));
    if (match.audioData()->inf.offsets.empty() || match.audioData()->streamFrames[0].empty()) {
        test.missing(prefix + "commentary", "Missing speech index or stream headers in DATA/AUDIO/SPEECH");
    } else {
        int half = 0, full = 0;
        for (const auto& cue : match.director()->timeline()) {
            if (cue.cue != audio::match::Cue::Speech || cue.cancelled || cue.frames == 0 || cue.frag.src != audio::match::Src::Phrase) continue;
            const int group = cue.frag.group;
            if (group >= 0x183 && group <= 0x198) ++half; // half-time 0x46C704
            if (group >= 0x1AD && group <= 0x1C2) ++full; // full-time 0x46CAA0
        }
        test.check(prefix + "commentary", half > 0 && full > 0, std::format("{} half-time and {} full-time speech cues", half, full));
    }

    // The idle home keyboard fixture from test_replay_match leaves the away attack free to finish.
    audio::match::SessionStatics idleSession;
    MatchPlay idle(test.root, setup, {{0, 0, 0}});
    idle.setAudioSession(idleSession);
    idle.setReplayEnabled(true);
    const auto& live = idle.world();
    const auto& ring = idle.replay().buffer;
    bool captured = false, roundTrip = false;
    for (long t = 0; t < limit && !idle.finished(); ++t) {
        const auto first = live.events.size();
        idle.tick();
        for (std::size_t i = first; i < live.events.size(); ++i)
            if (keeperStop(live, live.events[i])) ++stops;
        if (!captured && !idle.replaying() && live.match.phase == 9 && !ring.paused() && ring.frames() >= 4 &&
            ring.current().frame() == live.time.totalFrames) {
            captured = true;
            roundTrip = playRecording(idle, setup, test.root);
        }
        if (captured && live.match.goalCount && stops) break;
    }
    test.check(prefix + "goalkeeper", stops > 0, std::format("{} keeper saves or catches", stops));
    test.check(prefix + "goal", timer.goalCount + live.match.goalCount > 0 && scoreAgrees(match) && scoreAgrees(idle),
               std::format("Scripted {}-{}, idle {}-{}; {} recorded goals", timer.score[0], timer.score[1], live.match.score[0], live.match.score[1],
                           timer.goalCount + live.match.goalCount));
    test.check(prefix + "replay", captured && roundTrip, std::format("Four-record highlight, final record and frozen simulation; {} captured", captured));
    checkCadence(test, prefix + "frame_rate", setup, direct);
}

} // namespace

void testMatch(SelfTest& test) {
    auto game = gameplay::Game::load(test.root);
    game.mode = gameplay::GameMode::Friendly;
    game.selection.sides[0].team = 110;
    game.selection.sides[1].team = 69;
    game.selection.controllers.place(0, 0, 1, 0);
    game.seed = 0x4242;
    auto setup = gameplay::makeMatchSetup(game);
    setup.options.rules |= 0x20;
    checkMatch(test, setup, "original_");
    setup.options.ballPhysics = sim::BallPhysics::Jolt;
    checkMatch(test, setup, "jolt_");
}

} // namespace f99::app
