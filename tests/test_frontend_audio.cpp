// Front-end jukebox / menu sounds (app/frontend_audio): rand 0x49715C against the unicorn oracle
// (reverse/gameplay/oracle/emu.py: 0x4971C2(12345 << 25), then 0x49715C x5), the shuffle rules of 0x433794 and
// audible output of a track and a FESFX on an OpenAL-soft loopback device.
#include "frontend_audio.hpp"
#include "check.hpp"

#include <cstdio>
#include <cstdlib>

#include <set>

using namespace f99;

int main() {
    audio::Rand49715c r(12345u << 25);
    const std::uint32_t want[] = {0x019A51ED, 0x814EA7F6, 0xD827F7E3, 0x92B65639, 0xB71B3FFB};
    for (auto w : want) CHECK(r.next() == w);

    auto root = gameDirOrSkip();
    auto game = gameplay::Game::load(root);
    game.seed = 7;
    audio::Mixer mixer(44100);
    app::FrontEndAudio a(mixer, root, game);
    const int n = int(a.tracks().size());
    CHECK(n >= 1 && n <= 10);
    // A round plays every track once; the first track of the first round is never index 0 (0x62C024 starts at 0).
    std::set<int> round;
    int first = a.nextTrack();
    CHECK(n == 1 || first != 0);
    round.insert(first);
    for (int i = 1; i < n; ++i) round.insert(a.nextTrack());
    CHECK(int(round.size()) == n);

    auto loud = [&] {
        std::vector<std::int16_t> buf(44100 / 5 * 2);
        int peak = 0;
        for (int k = 0; k < 5; ++k) {
            a.update(200);
            mixer.render(buf);
            for (auto s : buf) peak = std::max(peak, std::abs(int(s)));
        }
        return peak;
    };
    a.music("loop");
    CHECK(loud() > 0);
    a.music(""); // fade out, stopped after 1 s
    loud();
    CHECK(loud() <= 1); // OpenAL-soft output dither leaves at most 1 LSB
    a.sfx(2); // FESFX_SELECT -> GAME00.BNK patch 82
    CHECK(loud() > 0);
    std::printf("front-end audio ok (%d tracks)\n", n);
    return 0;
}
