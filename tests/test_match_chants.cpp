// Crowd chants on the original data (docs/MATCH_AUDIO.md "Chants"): the crowd mode machine 0x4A12D8 and the chant
// callbacks start chants in the pre-match, in stoppages and at the end, fade them once play has run 240 frames,
// pick banks of the playing teams / leagues / generic set (0x4320B8 patterns), and the 100 Hz CHANT.EAM sequence
// renders the bank with the SNDseqautovol envelope (offline mixdown, RMS per window).
// F99_CHANT_WAV=<path> also writes the rendered chant as a WAV.
#include "check.hpp"
#include "f99/audio/match_audio.hpp"
#include "f99/formats/midx.hpp"
#include <cmath>
#include <fstream>
#include <map>
#include <set>

using namespace f99::audio::match;

static double rms(const std::vector<std::int16_t>& s, std::size_t a, std::size_t b) {
    double acc = 0;
    b = std::min(b, s.size());
    for (std::size_t i = a; i < b; ++i) acc += double(s[i]) * s[i];
    return b > a ? std::sqrt(acc / double(b - a)) : 0;
}

int main() {
    auto dir = gameDirOrSkip();
    auto data = AudioData::load(dir);
    CHECK(data.chantBanks.size() == 298 && data.chantEam);
    auto eam = f99::formats::Midx::parse(*data.chantEam);
    CHECK(eam.events.size() >= 6 && eam.events[4].status == 0x90 && eam.events[4].data1 == 0x3C && eam.events[4].data2 == 0x78);

    Teams teams; // default friendly: Manchester Utd (215, England 37) v AC Milan (143, Italy 38)
    teams.team = {215, 143};
    teams.league = {37, 38};
    Options o;
    o.seed = 7;
    Director d(data, teams, o);
    const std::int32_t hw = o.halfWidth;
    // Script (60 Hz frames, one update per 2-frame sim tick): pre-match until 1500, open play with a throw-in
    // stoppage (ball out) every 3000 frames for 600 frames, final whistle at 90000.
    for (std::uint32_t f = 0; f <= 91000; f += 2) {
        Director::Live l;
        if (f < 1500) l.phase = 0;
        else if (f >= 90000) l.phase = 0x10;
        else if (f % 3000 >= 2400) l.phase = 1, l.ballX = hw + 20;
        else l.phase = 9, l.ballX = 100, l.ballZ = 200;
        d.update(f, l);
    }

    struct Chant { std::uint32_t start = 0, startTick = 0, fadeIn = 0, out = 0, stop = 0; std::string name; int vol = -2; bool faded = false; };
    std::map<int, Chant> ch;
    int live = 0, maxLive = 0;
    for (const auto& e : d.timeline()) {
        if (e.cue == Cue::ChantStart) {
            CHECK(e.tick == sndTick(e.frame));
            ch[e.chant] = {e.frame, e.tick, 0, 0, 0, e.name};
            maxLive = std::max(maxLive, ++live);
        } else if (e.cue == Cue::ChantVolume) {
            auto& c = ch.at(e.chant);
            if (e.value > 0) {
                c.fadeIn = e.frames, c.vol = e.value;
                CHECK(e.frame == c.start);
            } else if (e.value < 0) {
                c.out = e.frame;
            } else {
                c.faded = true;
                CHECK(e.frames == 0x1A4 * 100 / 60);
            }
        } else if (e.cue == Cue::ChantStop) {
            ch.at(e.chant).stop = e.frame;
            --live;
        }
    }
    CHECK(ch.size() >= 20 && maxLive <= 3);
    // Mode A (0x4A2048): the first chant waits rand[480, 1200] frames and is generic (type 2 from 0x4A1508).
    const auto& first = ch.begin()->second;
    CHECK(first.start >= 480 && first.start <= 1202 && first.name.starts_with("cgener"));
    std::set<std::string> kinds;
    for (const auto& [id, c] : ch) {
        // Fade in rand[240, 420] frames -> ticks, volume 45 % * game SFX 80 * 100 * 127 / 1e6 = 45.
        CHECK(c.vol == 45 && c.fadeIn >= 400 && c.fadeIn <= 700);
        bool home = c.name.starts_with("c00215") || c.name.starts_with("cl0037"), away = c.name.starts_with("c00143");
        CHECK(home || away || c.name.starts_with("cgener"));
        kinds.insert(home ? "home" : away ? "away" : "generic");
        // Mode B starts after the pre-match only in stoppages (ball out of play): the stoppage's first tick, or
        // later in it when the 27..40 s gap since the last chant runs out there.
        if (c.start >= 1500 && c.start < 90000) CHECK(c.start % 3000 >= 2400);
    }
    CHECK(kinds.size() == 3);
    // Play resumed 240 frames (0x5872E4 > 0xF0) -> 0x432580(0x1A4) on chants still running.
    bool fadeSeen = false;
    for (const auto& [id, c] : ch) fadeSeen |= c.faded;
    CHECK(fadeSeen);
    // Mode D at the final whistle: a chant rand[276, 420] frames later (+ the stoppage holdover rules).
    CHECK(std::ranges::any_of(ch, [](auto& kv) { return kv.second.start >= 90276 && kv.second.start <= 90424; }));

    // Render the first chant that ran its own fade out (not cut by 0x432580) alone and check its envelope:
    // silence, fade in, hold, fade out, silence.
    auto it = std::ranges::find_if(ch, [](auto& kv) { return kv.second.out > kv.second.start && kv.second.stop > kv.second.out; });
    CHECK(it != ch.end());
    int id = it->first;
    std::vector<Entry> tl;
    for (const auto& e : d.timeline())
        if (e.chant == id) tl.push_back(e);
    // Shift to 2 s into the render by a multiple of 3 frames (= 5 SND ticks) so the tick grid is unchanged.
    const std::uint32_t base = (it->second.start - 120) / 3 * 3;
    Chant c = it->second;
    c.start -= base, c.out -= base, c.stop -= base;
    for (auto& e : tl) e.frame -= base, e.tick -= base * kSndHz / kFps;
    const std::uint32_t rate = 22050;
    auto pcm = renderOffline(data, tl, c.stop + 120, rate);
    // The Player always runs the CROWD.BNK layers: subtract a render without the chant (loopback is deterministic).
    auto bed = renderOffline(data, {}, c.stop + 120, rate);
    CHECK(bed.samples.size() == pcm.samples.size());
    for (std::size_t i = 0; i < pcm.samples.size(); ++i)
        pcm.samples[i] = std::int16_t(std::clamp(int(pcm.samples[i]) - int(bed.samples[i]), -32768, 32767));
    if (const char* w = std::getenv("F99_CHANT_WAV")) {
        auto bytes = f99::formats::toWav(pcm);
        std::ofstream(w, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    }
    auto at = [&](double frame) { return std::size_t(frame * rate / 60.0) * 2; };
    double fadeInFrames = c.fadeIn * 0.6;
    double before = rms(pcm.samples, at(c.start - 60.0), at(c.start));
    double early = rms(pcm.samples, at(c.start + fadeInFrames * 0.15), at(c.start + fadeInFrames * 0.3));
    double hold = rms(pcm.samples, at(c.start + fadeInFrames + 30), at(c.out));
    double late = rms(pcm.samples, at(c.out + 0.85 * (c.stop - c.out)), at(c.stop));
    double after = rms(pcm.samples, at(c.stop + 30.0), at(c.stop + 120.0));
    std::printf("chant %s (start %u, fade in %u ticks, out %u, stop %u): rms before %.0f early %.0f hold %.0f late %.0f after %.0f\n",
                c.name.c_str(), c.start + base, c.fadeIn, c.out + base, c.stop + base, before, early, hold, late, after);
    CHECK(hold > 300 && hold > 4 * before && hold > 4 * after);
    CHECK(early < 0.6 * hold && late < 0.6 * hold);
    std::puts("test_match_chants: ok");
    return 0;
}
