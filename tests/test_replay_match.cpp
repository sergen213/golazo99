// Instant replay on real match data (docs/REPLAY_CUTSCENES.md): every record the ring plays back
// (forward and rewinding) is byte-identical to the record FUN_004688CC built in that tick, two runs
// record identical streams, and an auto replay after a goal leaves the play untouched; only the commentary
// stream moves (the replay line 0x4809D0 rule-checks with a 0x49715C draw), deterministically.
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
    g.selection.controllers.place(0, 0, 1, 0);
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
    audio::match::SessionStatics session;
    m.setAudioSession(session);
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

    // Auto replay: same play after the same number of sim frames with and without replays. The replay start
    // 0x41B9CC says 0x201 (0x4809D0), whose rule check 0x5044CC draws the commentary rand 0x49715C (w.rand2),
    // so the commentary state and later commentary choices differ from the run without replays, as in the exe;
    // a second run with replays must match the first exactly.
    MatchPlay off(root, setup, {{0, 0, 0}}), on(root, setup, {{0, 0, 0}}), on2(root, setup, {{0, 0, 0}}); // idle keyboard human (home)
    on.setReplayEnabled(true);
    on2.setReplayEnabled(true);
    audio::match::SessionStatics sOff, sOn, sOn2; // equal runs need equal process statics 0x582E44..
    off.setAudioSession(sOff), on.setAudioSession(sOn), on2.setAudioSession(sOn2);
    long replayTicks = 0;
    struct T { int grey; std::int32_t frames; bool replaying; std::size_t cutTriggers; };
    std::vector<T> trace;
    auto cutTriggers = [](const sim::World& w) {
        std::size_t n = 0;
        for (const auto& e : w.events)
            n += e.type == sim::EventType::Trigger && (e.a == 0xc || e.a == 0x21 || e.a == 0x24 || e.a == 0x30);
        return n;
    };
    // until the first replay has played and 300 more sim frames ran (the CPU sides score within a half)
    std::int32_t endFrame = 2 * 60000;
    while (on.world().time.totalFrames < endFrame && on.tick()) {
        replayTicks += on.replaying();
        trace.push_back({on.screenGrey(), on.world().time.totalFrames, on.replaying(), cutTriggers(on.world())});
        if (replayTicks && !on.replaying() && endFrame == 2 * 60000) endFrame = on.world().time.totalFrames + 300;
    }
    while (off.world().time.totalFrames < on.world().time.totalFrames && off.tick()) {
    }
    for (long t = 0; t < on.ticks() && on2.tick(); ++t) {
    }
    std::printf("auto replay ticks %ld, sim frames %d\n", replayTicks, on.world().time.totalFrames);
    CHECK(replayTicks > 60); // a goal fell and its replay played
    auto playHash = [](const sim::World& w) { // everything stateHash covers but the commentary and its rand
        sim::World c = w;
        c.commentary = {};
        c.rand2 = {};
        return sim::stateHash(c);
    };
    CHECK(off.world().time.totalFrames == on.world().time.totalFrames && playHash(off.world()) == playHash(on.world()));
    CHECK(on2.ticks() == on.ticks() && sim::stateHash(on2.world()) == sim::stateHash(on.world()));

    // Fade-cut 0x41BC5C: the first cut trigger (kick-off cut-scene 0x30) -> 13 frozen presents fading out,
    // 10 hidden sim ticks on a black screen, a tick mode 5 tick, 13 frozen presents fading in, the second
    // mode 5 tick and the change tick, then play.
    std::size_t c = 1;
    while (c < trace.size() && trace[c].grey != 227) ++c;
    CHECK(c + 45 < trace.size());
    const std::size_t s0 = c - 1;
    std::printf("fade-cut at tick %zu (sim frame %d)\n", s0 + 1, trace[s0].frames);
    CHECK(trace[s0].cutTriggers > trace[s0 - 1].cutTriggers); // fired by the tick that started the cut
    int out[13]; // 0x4051B4 fade-out: 0xFF - k * 0xFF / 9 for k = 0..9, then three black presents
    for (int k = 0; k < 13; ++k) out[k] = k < 10 ? 0xFF - k * 0xFF / 9 : 0;
    for (std::size_t k = 0; k < 13; ++k) CHECK(trace[s0 + k].grey == out[k] && trace[s0 + k].frames == trace[s0].frames);
    for (std::size_t k = 13; k < 23; ++k) CHECK(trace[s0 + k].grey == 0 && trace[s0 + k].frames > trace[s0 + k - 1].frames);
    const std::int32_t f = trace[s0 + 22].frames;
    for (std::size_t k = 0; k < 13; ++k) CHECK(!trace[s0 + 23 + k].replaying && trace[s0 + 23 + k].grey == 255 - out[k] && trace[s0 + 23 + k].frames == f);
    CHECK(trace[s0 + 36].grey == 255 && trace[s0 + 36].frames == f && trace[s0 + 37].frames == f && trace[s0 + 38].frames > f);
    return 0;
}
