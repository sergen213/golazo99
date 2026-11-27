// Replay ring buffer (presentation/replay.hpp) without game data: records survive the delta codec
// byte-exactly in both directions, the 64 KiB ring drops the oldest entries, pause/resume marks a
// break (negated frame counter), and the auto-replay director plays the clip after a goal.
#include "check.hpp"

#include "f99/presentation/replay.hpp"

#include <cstdio>
#include <random>
#include <vector>

using namespace f99::presentation;

namespace {
// A plausible record: 22 players + ref walking, ball moving, anim words ticking.
void fill(ReplayRecord& r, int tick, std::mt19937& rng) {
    std::uniform_int_distribution<int> step(-20, 20);
    for (std::size_t i = 0; i < 23; ++i) {
        const std::size_t po = i < 11 ? rec::kPosTeam0 + i * 8 : i < 22 ? rec::kPosTeam1 + (i - 11) * 8 : rec::kPosRef;
        const std::size_t ao = i < 11 ? rec::kAnimTeam0 + i * 0x18 : i < 22 ? rec::kAnimTeam1 + (i - 11) * 0x18 : rec::kAnimRef;
        r.set16(po, int(i) * 100 + tick * 3 + step(rng));
        r.set16(po + 4, int(i) * -50 + tick * 2);
        RecordAnimSource a;
        a.clip = std::uint16_t(i * 7 + tick / 40);
        a.time = (tick % 40) * 0x200;
        a.angle = int(i) * 40 + tick;
        a.flags = i & 1;
        a.feet = tick & 0x7FF;
        RecordAnimSource p = a;
        p.clip = std::uint16_t(a.clip + 1);
        p.weight = 0x8000;
        encodeRecordAnim(r, ao, &a, (tick + int(i)) % 9 == 0 ? &p : nullptr);
    }
    r.set16(rec::kBall, tick * 11), r.set16(rec::kBall + 2, (tick * 7) % 300), r.set16(rec::kBall + 4, -tick * 5);
    r.set16(rec::kCounts, 11 | 11 << 4);
    r.set32(rec::kFrame, std::uint32_t(tick * 2));
}
} // namespace

int main() {
    // --- anim block round trip ---
    {
        ReplayRecord r;
        RecordAnimSource a;
        a.clip = 0x123, a.time = 0x1234, a.angle = 0x2ABC, a.flags = 1, a.feet = 0x55, a.headYaw = 0x101, a.headPitch = 0x202;
        encodeRecordAnim(r, 0, &a, nullptr);
        const RecordAnim d = decodeRecordAnim(r, 0);
        CHECK(d.kind == 1 && d.mirror && d.clip == 0x123 && d.time == (0x1234 & ~0x3F) && d.angle == 0x2ABC && d.feet == 0x55 && d.weight == 0x20);
        CHECK((r.u16(8) & 0x3FFF) == 0x101 && (r.u16(0x14) & 0x3FFF) == 0x202);
        encodeRecordAnim(r, 0x18, nullptr, nullptr);
        CHECK(decodeRecordAnim(r, 0x18).kind == 0);
    }
    // --- recording, rewind and forward reproduce every recorded record ---
    std::mt19937 rng(7);
    ReplayDirector dir;
    ReplayBuffer& b = dir.buffer;
    std::vector<ReplayRecord> all;
    for (int t = 0; t < 3000; ++t) {
        ReplayRecord& r = b.beginRecord();
        fill(r, t, rng);
        all.push_back(r);
        b.commitRecord();
        CHECK(b.current() == all.back());
    }
    const int frames = b.frames();
    std::printf("ring holds %d frames (%zu bytes)\n", frames, b.ringBytes());
    CHECK(frames > 30 && frames < 3000); // the 64 KiB ring wrapped and dropped the oldest entries
    CHECK(b.start() == frames);
    CHECK(b.current() == all.back());
    CHECK(b.stepBack(frames << 16) == 1 && b.position() == 1);
    const std::size_t first = all.size() - std::size_t(frames); // frame k of the playback = all[first + k]
    CHECK(b.current() == all[first + 1] && b.next() == all[first + 2]);
    for (int k = 1; k < frames - 1; ++k) {
        CHECK(b.current() == all[first + std::size_t(k)]);
        b.stepForward(0x10000);
    }
    CHECK(b.stepForward(0x10000) == 1 || b.position() == frames - 1);
    // slow motion: half steps interpolate (alpha 0x8000) between current and next
    CHECK(b.stepBack(10 << 16) == 0);
    const int at = b.position();
    b.stepForward(0x8000);
    CHECK(b.position() == at && b.alpha16() == 0x8000);
    b.stepForward(0x8000);
    CHECK(b.position() == at + 1 && b.alpha16() == 0);
    CHECK(b.stop() && !b.playing());

    // --- pause/resume: the first record after a resume carries a negated frame counter ---
    b.setPaused(true);
    for (int t = 3000; t < 3010; ++t) { fill(b.beginRecord(), t, rng); b.commitRecord(); }
    const int held = b.frames();
    b.setPaused(false);
    ReplayRecord& r = b.beginRecord();
    fill(r, 3010, rng);
    b.commitRecord();
    CHECK(b.frames() <= held + 1 && b.current().frame() == -6020);
    b.start();
    b.stepBack(1 << 16); // stepping over the break raises the jump flag (camera snap)
    CHECK(b.jumped());
    b.stop();

    // --- auto replay: goal (2) arms, 0x2A requests, the director plays to the end and resumes ---
    b.reset();
    for (int t = 0; t < 120; ++t) { fill(b.beginRecord(), t, rng); b.commitRecord(); }
    dir.onTrigger(2, 240, true, 0, 0);
    dir.onTrigger(0x2A, 300, true, 0, 0);
    CHECK(dir.type() == 1);
    CHECK(dir.selectMode(false) == ReplayDirector::Mode::Auto && dir.startedAuto);
    int ticks = 0;
    while (dir.selectMode(false) == ReplayDirector::Mode::Auto && ticks < 1000) { dir.stepReplay(); ++ticks; }
    std::printf("auto replay %d ticks\n", ticks);
    // 118 replay steps + 1 hold tick after the start tick (tick modes 0 -> 3 -> 2, 0x41BA40)
    CHECK(ticks == 119 && dir.stoppedAuto && dir.holding() && !b.playing());
    CHECK(dir.selectMode(false) == ReplayDirector::Mode::Play && dir.holding()); // 3 -> 0
    CHECK(dir.selectMode(false) == ReplayDirector::Mode::Play && !dir.holding());
    // without the option nothing plays; event 1 disarms
    dir.onTrigger(2, 0, false, 0, 0), dir.onTrigger(0x2A, 0, false, 0, 0);
    CHECK(dir.type() == 0);
    dir.onTrigger(2, 0, true, 0, 0), dir.onTrigger(1, 0, true, 0, 0), dir.onTrigger(0x2A, 0, true, 0, 0);
    CHECK(dir.type() == 0);
    return 0;
}
