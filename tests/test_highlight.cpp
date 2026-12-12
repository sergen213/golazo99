// Highlight save/load (presentation/replay.hpp): the replay block 0x44DC3C taken from a wrapped ring,
// the user\replay%02.2d.sav container (0x4369EC / 0x436788: 'FIFA', CRC-16 0x4994D0), and type-3
// playback of the loaded block reproducing every exported record. No game data needed.
#include "check.hpp"

#include "f99/presentation/replay.hpp"

#include <cstdio>
#include <random>
#include <vector>

using namespace f99::presentation;

namespace {
void fill(ReplayRecord& r, int tick, std::mt19937& rng) {
    std::uniform_int_distribution<int> step(-20, 20);
    for (std::size_t i = 0; i < 23; ++i) {
        const std::size_t po = i < 11 ? rec::kPosTeam0 + i * 8 : i < 22 ? rec::kPosTeam1 + (i - 11) * 8 : rec::kPosRef;
        r.set16(po, int(i) * 100 + tick * 3 + step(rng));
        r.set16(po + 4, int(i) * -50 + tick * 2);
    }
    r.set16(rec::kBall, tick * 11), r.set16(rec::kBall + 4, -tick * 5);
    r.set16(rec::kCounts, 11 | 11 << 4);
    r.set32(rec::kFrame, std::uint32_t(tick * 2));
}
} // namespace

int main() {
    const std::uint8_t digits[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    CHECK(highlight::checksum(digits) == 0x28C4); // CRC-16/ARC table 0x586888, initial 0xFBEA

    std::mt19937 rng(3);
    ReplayDirector live;
    std::vector<ReplayRecord> all;
    for (int t = 0; t < 3000; ++t) {
        ReplayRecord& r = live.buffer.beginRecord();
        fill(r, t, rng);
        all.push_back(r);
        live.buffer.commitRecord();
    }
    const int frames = live.buffer.frames();
    CHECK(live.buffer.exportBlock(1).size() == 4 + rec::kSize); // n = 0: the latest record only
    CHECK(live.buffer.exportBlock(frames, 0x2000).size() <= 0x2000);
    const auto block = live.buffer.exportBlock(frames, highlight::kData);
    CHECK(block.size() <= highlight::kData);
    const int n = int(block[0] | block[1] << 8);
    std::printf("ring %d frames, block %zu bytes holds %d deltas\n", frames, block.size(), n);
    CHECK(n == frames - 1); // a full ring always fits 0x10000 (it is 0x10000 - guard)

    highlight::Header h{};
    h[0] = 0x31323334;
    const auto file = highlight::encode(h, block, std::vector<std::uint8_t>(highlight::kExtra, 0x5A));
    CHECK(file.size() == highlight::kFileSize);
    auto bad = file;
    bad[0x24 + 100] ^= 1;
    CHECK(!highlight::decode(bad)); // checksum mismatch (-2)
    bad = file;
    bad[0x1C] = 0;
    CHECK(!highlight::decode(bad)); // no 'FIFA' header
    h[7] = highlight::kMagic;
    const auto ok = highlight::encode(h, block, std::vector<std::uint8_t>(highlight::kExtra, 0x5A));
    const auto f = highlight::decode(ok);
    CHECK(f && f->header == h && f->extra[0] == 0x5A && f->block.size() == highlight::kData);
    CHECK(std::equal(block.begin(), block.end(), f->block.begin()));

    ReplayDirector play;
    CHECK(play.startLoaded(f->block));
    CHECK(play.type() == 3 && play.mode() == ReplayDirector::Mode::User);
    // Playback positions run 1..n (0x44D744 stops at 1): the oldest exported frame is not shown.
    std::size_t idx = all.size() - std::size_t(n);
    CHECK(play.buffer.current() == all[idx]);
    for (int k = 1; k < n; ++k) {
        CHECK(play.selectMode(false) == ReplayDirector::Mode::User);
        play.stepReplay();
        CHECK(play.buffer.current() == all[++idx]);
    }
    CHECK(idx == all.size() - 1);
    CHECK(play.selectMode(false) == ReplayDirector::Mode::Play && !play.buffer.playing() && play.type() == 0);

    // With zero or one delta the first displayable record is also the last.
    for (int count : {1, 2}) {
        CHECK(play.startLoaded(live.buffer.exportBlock(count)));
        CHECK(play.buffer.current() == all.back());
        CHECK(play.selectMode(false) == ReplayDirector::Mode::Play);
    }
    CHECK(play.startLoaded(live.buffer.exportBlock(4)));
    play.setSpeed(0x8000);
    for (int half = 1; half <= 4; ++half) {
        CHECK(play.selectMode(false) == ReplayDirector::Mode::User);
        play.stepReplay();
        CHECK(play.buffer.current() == all[all.size() - 3 + std::size_t(half / 2)]);
        CHECK(play.buffer.alpha16() == (half & 1) * 0x8000);
    }
    CHECK(play.selectMode(false) == ReplayDirector::Mode::Play);
    CHECK(play.startLoaded(f->block));
    CHECK(play.selectMode(true) == ReplayDirector::Mode::Play && !play.buffer.playing());

    // A declared entry length cannot be shorter than the payload its flags request.
    auto truncated = live.buffer.exportBlock(2);
    constexpr std::size_t first = 4 + rec::kSize;
    truncated.resize(first + 0x60);
    truncated[first] = 0;
    truncated[first + 1] = 0x60;
    truncated[first + 2] = 0x80;
    CHECK(!play.startLoaded(truncated));
    std::vector<std::uint8_t> junk(0x400, 0xFF);
    ReplayDirector none;
    CHECK(!none.startLoaded(junk)); // bad entry lengths are rejected, not trusted
    return 0;
}
