// Match audio on the original data: every speech group resolves to decodable SPEECH.STR streams
// with the handler layout the director expects, every group the detectors request (also after
// the 0x504648 remaps) has recordings, SFX/crowd patches exist, and a scripted goal renders
// commentary with the scorer's name over the crowd.
#include "check.hpp"
#include "f99/audio/match_audio.hpp"
#include <algorithm>
#include <cmath>

using namespace f99::audio::match;
using T = f99::sim::EventType;

static double rms(const std::vector<std::int16_t>& s, std::size_t a, std::size_t b) {
    double acc = 0;
    b = std::min(b, s.size());
    for (std::size_t i = a; i < b; ++i) acc += double(s[i]) * s[i];
    return b > a ? std::sqrt(acc / double(b - a)) : 0;
}

int main() {
    auto dir = gameDirOrSkip();
    auto data = AudioData::load(dir);

    // Streams and handlers.
    std::size_t streams = 0;
    for (int g = 0; g < int(data.inf.groupStart.size()); ++g) {
        auto n = data.variants(g);
        for (std::uint32_t v = 0; v < n; ++v) {
            auto s = data.inf.groupStart[std::size_t(g)] + v;
            auto h = data.inf.flags[s] & 0x7F;
            CHECK(h == 0 || h == 1 || h == 5);
            if (h == 5) CHECK(g >= 526 && g <= 717); // team-pair phrases (148 groups)
            if (h == 1) CHECK(g >= 741 && g <= 759); // team-name prefix (18 groups)
            auto schl = f99::formats::parseSchl(*data.speech, data.inf.offsets[s]);
            CHECK(schl.header.numSamples > 0);
            ++streams;
        }
    }
    CHECK(streams == data.inf.offsets.size());

    // Detector groups exist under every remap combination.
    for (int alt = 0; alt < 4; ++alt) {
        Options o;
        o.cupFinalAltClips = alt & 1;
        o.cupFinalAltGroups = alt & 2;
        Director d(data, {}, o);
        for (int g : requestedGroups()) {
            int r = d.remap(g);
            if (data.variants(r) == 0) std::fprintf(stderr, "group %#x -> %#x has no recordings (alt %d)\n", g, r, alt);
            CHECK(data.variants(r) > 0);
        }
    }

    // AIAUD parameters (AUDSFX.W) and patches used by the director.
    CHECK(data.audsfx.size() == 484);
    CHECK(data.audsfx[0xC2] == 20 && data.audsfx[0xC3] == 100 && data.audsfx[0xC4] == 30 && data.audsfx[0xC5] == 80);
    auto has = [](const f99::formats::Bnk& b, unsigned slot) {
        return std::any_of(b.sounds.begin(), b.sounds.end(), [&](auto& s) { return s.slot == slot; });
    };
    for (unsigned p : {0x22u, 0x23u, 0x1Au, 0x2Bu, 0x1Bu, 0x3u, 0x21u, 0x4u, 0x13u, 0x17u}) CHECK(has(*data.gameBnk, p));
    for (unsigned p = 0; p < 17; ++p) CHECK(has(*data.plrsBnk, p));
    for (auto slot : data.crowdCrd->bankSlots)
        if (slot != 0xFF) CHECK(has(*data.crowdBank, slot));

    // A scripted half-minute: kick-off, passes, a goal by a player with a stitched name.
    Teams teams;
    teams.team = {data.teamsOff.ids[10], data.teamsOff.ids[20]};
    int scorer = 9;
    std::size_t pi = 0;
    for (int i = 0; i < 22; ++i) {
        while (pi < data.playersOff.ids.size() && (i == scorer) != !data.stitchedOff.clips(data.playersOff.ids[pi]).empty()) ++pi;
        CHECK(pi < data.playersOff.ids.size());
        teams.player[std::size_t(i)] = data.playersOff.ids[pi++];
    }
    for (std::uint32_t seed = 1;; ++seed) {
        CHECK(seed < 64);
        Options opt;
        opt.seed = seed;
        Director d(data, teams, opt);
        d.intro(); // crowd start 0x433030 (Match_run 0x40A4AB)
        auto ev = [&](std::uint32_t f, T t, int team, int player, int a = 0) {
            MatchEvent e;
            e.ev = {.frame = f, .type = t, .team = std::int8_t(team), .player = std::int8_t(player), .a = a};
            e.ballZ = 1500, e.ballSpeed = 0x1C0000, e.shotDistance = 0x500, e.kickPower = 0x300;
            d.update(f);
            d.onEvent(e);
        };
        ev(60, T::KickOff, 0, -1);
        ev(120, T::Pass, 0, 9);
        ev(130, T::Possession, 0, -1, 7);
        ev(400, T::Possession, 0, -1, scorer);
        ev(500, T::Shot, 0, scorer);
        ev(530, T::Goal, 0, scorer);
        for (std::uint32_t f = 530; f < 1800; f += 2) d.update(f);
        auto& tl = d.timeline();
        bool named = std::any_of(tl.begin(), tl.end(), [&](auto& e) {
            return e.cue == Cue::Speech && !e.cancelled && (e.frag.src == Src::Stitched || e.frag.src == Src::PlayerName) &&
                   e.frag.id == teams.player[std::size_t(scorer)];
        });
        if (!named) continue; // the scorer's name is a 48 % branch (0x4D8BC8)
        auto pcm = renderOffline(data, tl, 1800, 22050);
        CHECK(pcm.channels == 2 && pcm.frames() == 1800u * 22050 / 60);
        auto at = [&](std::uint32_t f) { return std::size_t(f) * 22050 / 60 * 2; };
        auto sp = std::find_if(tl.begin(), tl.end(), [](auto& e) { return e.cue == Cue::Speech && !e.cancelled && e.frame >= 530; });
        CHECK(sp != tl.end());
        CHECK(rms(pcm.samples, at(sp->frame), at(sp->frame + sp->frames)) > 500); // commentary over the crowd
        CHECK(rms(pcm.samples, at(200), at(380)) > 30);                           // crowd ambience
        break;
    }
    {   // SND crowd mixer: full controller at volume 65 (default options) stays below full scale (0x49D860:
        // level = curve * master >> 23, patch volume 80 / 127), and silence before SNDcrowdstart.
        std::vector<Entry> tl(2);
        tl[0].cue = Cue::CrowdStart, tl[0].value = 65, tl[0].frame = 60;
        tl[1].cue = Cue::Crowd, tl[1].value = 100, tl[1].frame = 60;
        auto pcm = renderOffline(data, tl, 900, 22050);
        auto at = [&](std::uint32_t f) { return std::size_t(f) * 22050 / 60 * 2; };
        CHECK(rms(pcm.samples, 0, at(59)) < 2); // the mixer's output carries +-1 LSB before any voice
        double r = rms(pcm.samples, at(600), at(900));
        CHECK(r > 300 && r < 12000);
        CHECK(std::none_of(pcm.samples.begin() + std::ptrdiff_t(at(60)), pcm.samples.end(), [](auto s) { return s == 32767 || s == -32768; }));
    }
    std::puts("test_match_audio_original: ok");
    return 0;
}
