// Instant replay on real match data (docs/REPLAY_CUTSCENES.md): every record the ring plays back
// (forward and rewinding) is byte-identical to the record FUN_004688CC built in that tick, two runs
// record identical streams, and an auto replay after a goal leaves the play untouched; only the commentary
// stream moves (the replay line 0x4809D0 rule-checks with a 0x49715C draw), deterministically.
#include "check.hpp"
#include "match_play.hpp"
#include "replay_record.hpp"

#include "f99/gameplay/game.hpp"

#include <algorithm>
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

// LOADHIGH starts before the first live tick. Even its exit tick must not run the match.
void checkHighlight(const std::filesystem::path& root, const gameplay::MatchSetup& setup, const pr::ReplayBuffer& recording) {
    MatchPlay match(root, setup, {});
    match.setReplayEnabled(true);
    const auto before = sim::stateHash(match.world());
    auto saved = match.world();
    saved.match.score[0] = 2;
    saved.match.score[1] = 1;
    saved.match.elapsedSec = 30;
    const auto time = sim::MatchClock_toGameSeconds(saved, saved.match.elapsedSec);
    // A different team-list order in the recording must override today's starting line-up.
    std::swap(saved.teams[1].players[0], saved.teams[1].players[1]);
    pr::highlight::File reel;
    reel.block = recording.exportBlock(4);
    reel.extra = highlightMatchBlock(saved);
    for (bool legacy : {false, true}) {
        if (legacy) {
            for (std::size_t team : {0u, 1u})
                std::fill_n(reel.extra.begin() + team * 0x530 + 0xCC, 11 * 0x44, 0);
        }
        CHECK(match.playHighlight(reel));
        CHECK(match.snapshot().hud.replay && !match.snapshot().hud.markers);
        CHECK(match.snapshot().hud.score[0] == 2 && match.snapshot().hud.score[1] == 1);
        CHECK(time > 0 && match.snapshot().hud.clockSeconds == float(time));
        const auto& lineup = legacy ? match.world() : saved;
        for (int t = 0; t < 2; ++t) {
            int keepers = 0;
            for (int k = 0; k < 11; ++k) {
                const auto& view = match.snapshot().players[std::size_t(11 * t + k)];
                const auto& player = lineup.players[std::size_t(lineup.teams[t].players[k])];
                const auto& db = lineup.data->sheets[t].squad[std::size_t(player.dbPlayer)];
                CHECK(view.visible && view.team == t && view.shirtNumber == db.shirtNumber);
                CHECK(view.skinTone == int((db.raw[1] >> 16) & 3));
                CHECK((view.role == pr::Role::Goalkeeper) == (player.slot == 0));
                keepers += view.role == pr::Role::Goalkeeper;
            }
            CHECK(keepers == 1);
        }
        CHECK(match.replay().buffer.position() == 1);
        CHECK(match.tick() && match.tick());
        CHECK(match.replaying() && match.replay().buffer.current() == recording.current());
        match.tick();
        CHECK(!match.replaying() && match.snapshot().hud.replay);
        CHECK(match.snapshot().ball.pos.x == recording.current().s16(pr::rec::kBall));
        CHECK(sim::stateHash(match.world()) == before);
    }

    // Run inside the clip: the Enhanced clock follows fractional records, not viewer ticks.
    CHECK(match.playHighlight(reel));
    const double start = match.snapshot().effectsSeconds;
    CHECK(start > 0 && match.tick());
    const double whole = match.snapshot().effectsSeconds;
    CHECK(whole > start);
    match.setReplaySpeed(0);
    CHECK(match.tick() && match.tick() && match.snapshot().effectsSeconds == whole);
    match.setReplaySpeed(-0x8000);
    CHECK(match.tick());
    const double halfway = match.snapshot().effectsSeconds;
    CHECK(halfway > start && halfway < whole);
    match.setReplaySpeed(0x8000);
    CHECK(match.tick() && match.snapshot().effectsSeconds == whole);
    CHECK(sim::stateHash(match.world()) == before);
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
    checkHighlight(root, setup, a);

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
        if (trace.size() > 1 && trace.back().cutTriggers > trace[trace.size() - 2].cutTriggers) { // which trigger cut, at which restart
            int id = -1;
            for (const auto& e : on.world().events)
                if (e.type == sim::EventType::Trigger && (e.a == 0xc || e.a == 0x21 || e.a == 0x24 || e.a == 0x30)) id = e.a;
            std::printf("cut trigger 0x%x at tick %zu (frame %d, restart type %d, replaying %d)\n", id, trace.size(), trace.back().frames,
                        int(on.world().match.restartType), int(on.replaying()));
        }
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

    // Fade-cut 0x41BC5C: the first cut trigger (kick-off cut-scene 0x30). 0x4051B4 flips each step without a
    // timer wait (60 Hz: two presents per 30 Hz tick, read at alpha 0 = even k) while the timer queues ticks;
    // the 10 hidden ticks 0x41BCB4 consume that queue, so they run under the fade-out. Then a tick mode 5
    // tick, the fade-in (13 presents, 6.5 ticks, the sim held), and the queued ticks in one pass: the second
    // mode 5 tick, the change tick and 5 sim ticks.
    std::size_t c = 1;
    while (c < trace.size() && trace[c].grey != 199) ++c;
    CHECK(c + 20 < trace.size());
    const std::size_t s0 = c - 1;
    std::printf("fade-cut at tick %zu (sim frame %d)\n", s0 + 1, trace[s0].frames);
    CHECK(trace[s0].cutTriggers > trace[s0 - 1].cutTriggers); // fired by the tick that started the cut
    int out[13]; // 0x4051B4 fade-out: 0xFF - k * 0xFF / 9 for k = 0..9, then three black presents
    for (int k = 0; k < 13; ++k) out[k] = k < 10 ? 0xFF - k * 0xFF / 9 : 0;
    for (std::size_t j = 0; j < 11; ++j) CHECK(trace[s0 + j].grey == out[std::min<std::size_t>(12, 2 * j)]);
    for (std::size_t j = 1; j < 11; ++j) CHECK(trace[s0 + j].frames > trace[s0 + j - 1].frames); // hidden ticks
    const std::int32_t f = trace[s0 + 10].frames;
    for (std::size_t j = 0; j < 7; ++j) CHECK(!trace[s0 + 11 + j].replaying && trace[s0 + 11 + j].grey == 255 - out[2 * j] && trace[s0 + 11 + j].frames == f);
    CHECK(trace[s0 + 18].grey == 255 && trace[s0 + 18].frames == f + 10 && trace[s0 + 19].frames == f + 12);
    return 0;
}
