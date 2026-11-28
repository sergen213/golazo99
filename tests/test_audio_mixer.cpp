// f99_audio mixer on an OpenAL-soft loopback device (no audio hardware): one-shot playback,
// streaming refill across many queued buffers, stop and reclamation.
#include "check.hpp"
#include "f99/audio/mixer.hpp"
#include <cmath>
#include <numbers>

using namespace f99::formats;

static void le32(std::vector<std::uint8_t>& b, std::uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back(std::uint8_t(v >> (8 * i))); }
static void chunk(std::vector<std::uint8_t>& b, const char* id, const std::vector<std::uint8_t>& p) {
    b.insert(b.end(), id, id + 4);
    le32(b, std::uint32_t(8 + p.size()));
    b.insert(b.end(), p.begin(), p.end());
}

static double rms(std::span<const std::int16_t> s) {
    double a = 0;
    for (auto v : s) a += double(v) * v;
    return s.empty() ? 0 : std::sqrt(a / double(s.size()));
}

int main() {
    constexpr std::uint32_t rate = 22050;
    f99::audio::Mixer mixer(rate);
    std::vector<std::int16_t> out(rate * 2); // 1 s stereo

    // Silence when nothing plays.
    mixer.render(out);
    CHECK(rms(out) < 1);

    // One-shot: 0.5 s mono tone.
    Pcm tone{rate, 1, std::vector<std::int16_t>(rate / 2)};
    for (std::size_t i = 0; i < tone.samples.size(); ++i) tone.samples[i] = std::int16_t(10000 * std::sin(2 * std::numbers::pi * 440 * double(i) / rate));
    auto id = mixer.play(tone);
    CHECK(mixer.playing(id));
    mixer.render(out);
    CHECK(rms(std::span(out).first(rate / 2)) > 2000);     // audible during the first half
    CHECK(rms(std::span(out).subspan(rate + 2000)) < 1);   // silent after it ended
    CHECK(!mixer.playing(id));                             // voice reclaimed

    // Streaming: a 3 s PCM16 SCHl in 0.1 s blocks needs many buffer refills (8192-frame buffers).
    std::vector<std::uint8_t> f;
    std::vector<std::uint8_t> hdr = {'P', 'T', 0, 0, 0xFD, 0x85, 3, 0x01, 0x02, 0x7A, 0xFF, 0, 0}; // 66170 samples
    chunk(f, "SCHl", hdr);
    std::vector<std::uint8_t> cnt;
    std::uint32_t total = 0x01027A, blocks = 0;
    for (std::uint32_t done = 0; done < total; ++blocks) done += std::min<std::uint32_t>(2205, total - done);
    le32(cnt, blocks);
    chunk(f, "SCCl", cnt);
    for (std::uint32_t done = 0; done < total;) {
        std::uint32_t n = std::min<std::uint32_t>(2205, total - done);
        std::vector<std::uint8_t> blk;
        le32(blk, n);
        for (std::uint32_t i = 0; i < n; ++i) {
            auto v = std::uint16_t(std::int16_t(8000 * std::sin(2 * std::numbers::pi * 300 * double(done + i) / rate)));
            blk.push_back(std::uint8_t(v));
            blk.push_back(std::uint8_t(v >> 8));
        }
        chunk(f, "SCDl", blk);
        done += n;
    }
    chunk(f, "SCEl", {});
    auto file = std::make_shared<const std::vector<std::uint8_t>>(f);
    auto s = parseSchl(*file, 0);
    auto sid = mixer.stream(file, s);
    for (int sec = 0; sec < 3; ++sec) {
        mixer.render(out);
        CHECK(rms(out) > 2000); // no underrun gaps across refills
    }
    mixer.render(out);
    CHECK(rms(std::span(out).subspan(4000)) < 1);
    CHECK(!mixer.playing(sid));

    // Looping stream keeps playing until stopped.
    auto lid = mixer.stream(file, s, 1.0f, true);
    for (int sec = 0; sec < 4; ++sec) mixer.render(out);
    CHECK(mixer.playing(lid) && rms(out) > 2000);

    // pauseAll (in-match menu): silent while held, the stream survives the hold and resumes.
    mixer.pauseAll(true);
    for (int sec = 0; sec < 2; ++sec) mixer.render(out);
    CHECK(mixer.playing(lid) && rms(std::span(out).subspan(2048)) < 1);
    mixer.pauseAll(false);
    mixer.render(out);
    CHECK(rms(std::span(out).subspan(2048)) > 2000);
    mixer.stop(lid);
    CHECK(!mixer.playing(lid));
    mixer.render(out);
    CHECK(rms(std::span(out).subspan(2048)) < 1); // OpenAL-soft fades a stopped source out over a few ms
    return 0;
}
