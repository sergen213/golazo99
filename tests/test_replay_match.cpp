// Instant replay on real match data (docs/REPLAY_CUTSCENES.md): every record the ring plays back
// (forward and rewinding) is byte-identical to the record FUN_004688CC built in that tick, two runs
// record identical streams, and an auto replay after a goal leaves the simulation untouched.
#include "check.hpp"
#include "match_play.hpp"
#include "replay_record.hpp"

#include "f99/gameplay/game.hpp"

#include <cstdio>
#include <cstdlib>

#include <cstring>
#include <map>

using namespace f99;
using namespace f99::app;
namespace pr = f99::presentation;

namespace {

gameplay::MatchSetup setupOf(const std::filesystem::path& root) {
    gameplay::Game g = gameplay::Game::load(root);
    g.mode = gameplay::GameMode::Friendly;
    g.selection.sides[0].team = 110, g.selection.sides[1].team = 69;
    g.selection.controllerSides = {-1};
    g.seed = 0x4242; // a goal falls early (with the cut-scene engine running, 0x1234 ends 0-0)
    auto s = gameplay::makeMatchSetup(g);
    s.options.rules |= 0x20; // options +0x25 auto replay on
    return s;
}

bool same(const pr::ReplayRecord& a, const pr::ReplayRecord& b) { return std::memcmp(&a, &b, sizeof a) == 0; }

// Records of `ticks` sim ticks, keyed by |frame| (0x65F1D4 is unique per tick).
std::map<std::int32_t, pr::ReplayRecord> run(const gameplay::MatchSetup& s, const std::filesystem::path& root, long ticks, pr::ReplayBuffer& buf) {
    std::map<std::int32_t, pr::ReplayRecord> out;
    MatchPlay m(root, s, {{0, 0, 0}});
    for (long t = 0; t < ticks && m.tick(); ++t) {
        pr::ReplayRecord& r = buf.beginRecord();
        recordOf(m.world(), r);
        out[std::abs(r.frame())] = r;
        buf.commitRecord();
    }
    return out;
}

} // namespace

int main() {
    const auto root = gameDirOrSkip();
    const auto setup = setupOf(root);

    pr::ReplayBuffer a, b;
    const auto ra = run(setup, root, 900, a), rb = run(setup, root, 900, b);
    CHECK(ra.size() == rb.size());
    for (const auto& [f, r] : ra) CHECK(rb.contains(f) && same(r, rb.at(f)));

    // Start at the newest record (0x44DAB0), rewind to the oldest, then play forward again: every decoded
    // record equals the original.
    CHECK(a.start() == 0 || a.playing());
    int checked = 0;
    auto check = [&] {
        const auto it = ra.find(std::abs(a.current().frame()));
        CHECK(it != ra.end() && same(it->second, a.current()));
        ++checked;
    };
    check();
    while (a.stepBack(0x10000) == 0) check();
    check();
    const int back = checked;
    while (a.stepForward(0x10000) == 0) check();
    std::printf("ring: %d frames, %d checked rewinding, %d total\n", a.frames(), back, checked);
    CHECK(back >= a.frames() - 1 && checked >= 2 * back - 2);
    a.stop();

    // Auto replay: same sim state after the same number of sim frames with and without replays.
    MatchPlay off(root, setup, {{0, 0, 0}}), on(root, setup, {{0, 0, 0}}); // idle keyboard human (home)
    on.setReplayEnabled(true);
    long replayTicks = 0;
    // until the first replay has played and 300 more sim frames ran (the CPU sides score within a half)
    std::int32_t endFrame = 2 * 60000;
    while (on.world().time.totalFrames < endFrame && on.tick()) {
        replayTicks += on.replaying();
        if (replayTicks && !on.replaying() && endFrame == 2 * 60000) endFrame = on.world().time.totalFrames + 300;
    }
    while (off.world().time.totalFrames < on.world().time.totalFrames && off.tick()) {
    }
    std::printf("auto replay ticks %ld, sim frames %d\n", replayTicks, on.world().time.totalFrames);
    CHECK(replayTicks > 60); // a goal fell and its replay played
    CHECK(off.world().time.totalFrames == on.world().time.totalFrames && sim::stateHash(off.world()) == sim::stateHash(on.world()));
    return 0;
}
