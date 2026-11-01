// f99-play: plays one original FIFA 99 audio asset through f99_audio (OpenAL-soft).
//   f99-play <file> [selector] [--dry-run] [--gain G] [--loop]
// selector: .ASF/.STR stream index (default 0), "g<group>:<variant>" for SPEECH.STR (via
// SPEECH.INF), "id<id>:<clip>" for PLAYERS/TEAMS/STITCHED.STR (via the .OFF); .BNK slot; .MAD
// plays its audio track. --dry-run decodes through the same streaming path without a device.
#include "f99/audio/mixer.hpp"
#include "f99/file.hpp"
#include "f99/formats/bnk.hpp"
#include "f99/formats/mad.hpp"
#include "f99/formats/schl.hpp"
#include "f99/formats/speech.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

namespace fs = std::filesystem;
using namespace f99::formats;

namespace {

std::string upper(std::string s) {
    std::ranges::transform(s, s.begin(), [](unsigned char c) { return char(std::toupper(c)); });
    return s;
}

// Resolves a selector to the SCHl offset inside a .STR/.ASF file.
std::size_t streamOffset(const fs::path& file, const std::vector<SchlStream>& streams, const std::string& sel) {
    auto sibling = [&](const std::string& name) {
        auto p = f99::findCaseInsensitive(file.parent_path(), name);
        if (p.empty()) throw std::runtime_error("missing index " + name + " next to " + file.string());
        return f99::readFile(p);
    };
    if (sel.starts_with("g")) {
        auto d = sibling("SPEECH.INF");
        auto inf = SpeechInf::parse(d);
        auto colon = sel.find(':');
        std::size_t group = std::stoul(sel.substr(1, colon - 1)), variant = colon == std::string::npos ? 0 : std::stoul(sel.substr(colon + 1));
        auto [b, e] = inf.groupRange(group);
        if (b + variant >= e) throw std::runtime_error(std::format("group {} has {} variants", group, e - b));
        return inf.offsets[b + variant];
    }
    if (sel.starts_with("id")) {
        auto d = sibling(upper(file.stem().string()) + ".OFF");
        auto off = SpeechOffIndex::parse(d);
        auto colon = sel.find(':');
        std::uint32_t id = std::uint32_t(std::stoul(sel.substr(2, colon - 2)));
        std::size_t clip = colon == std::string::npos ? 0 : std::stoul(sel.substr(colon + 1));
        auto clips = off.clips(id);
        if (clip >= clips.size()) throw std::runtime_error(std::format("id {} has {} clips", id, clips.size()));
        return clips[clip];
    }
    std::size_t i = sel.empty() ? 0 : std::stoul(sel);
    if (i >= streams.size()) throw std::runtime_error(std::format("stream {} of {}", i, streams.size()));
    return streams[i].offset;
}

void report(std::uint32_t rate, std::uint32_t ch, const std::vector<std::int16_t>& s) {
    int peak = 0;
    for (auto v : s) peak = std::max(peak, std::abs(int(v)));
    std::printf("%u Hz, %u ch, %zu frames (%.2f s), peak %d\n", rate, ch, s.size() / ch, double(s.size() / ch) / rate, peak);
}

} // namespace

int main(int argc, char** argv) try {
    fs::path file;
    std::string sel;
    bool dry = false, loop = false;
    float gain = 1.0f;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--dry-run") dry = true;
        else if (a == "--loop") loop = true;
        else if (a == "--gain" && i + 1 < argc) gain = std::stof(argv[++i]);
        else if (file.empty()) file = a;
        else sel = a;
    }
    if (file.empty()) {
        std::fprintf(stderr, "usage: f99-play <file.asf|.str|.bnk|.mad> [index|slot|g<group>:<variant>|id<id>:<clip>] [--dry-run] [--gain G] [--loop]\n");
        return 2;
    }
    auto data = std::make_shared<const std::vector<std::uint8_t>>(f99::readFile(file));
    std::string ext = upper(file.extension().string());

    std::optional<Pcm> oneShot;
    std::optional<SchlStream> stream;
    if (ext == ".BNK") {
        auto bank = Bnk::parse(*data);
        if (bank.sounds.empty()) throw std::runtime_error("bank has no sounds");
        auto it = sel.empty() ? bank.sounds.begin()
                              : std::ranges::find(bank.sounds, std::uint32_t(std::stoul(sel)), &BnkSound::slot);
        if (it == bank.sounds.end()) throw std::runtime_error("no sound in slot " + sel);
        oneShot = Bnk::decode(*data, *it);
    } else if (ext == ".MAD") {
        auto mad = Mad::parse(*data);
        if (!mad.audio) throw std::runtime_error("video has no audio track");
        stream = mad.audio;
    } else {
        auto streams = scanSchl(*data);
        stream = parseSchl(*data, streamOffset(file, streams, sel));
    }

    if (dry) {
        if (oneShot) {
            report(oneShot->sampleRate, oneShot->channels, oneShot->samples);
        } else {
            SchlDecoder dec(*data, *stream);
            std::vector<std::int16_t> s;
            while (dec.next(s)) {}
            report(stream->header.sampleRate, stream->header.channels, s);
            if (s.size() / stream->header.channels != stream->header.numSamples) throw std::runtime_error("sample count differs from header");
        }
        return 0;
    }

    f99::audio::Mixer mixer;
    auto id = oneShot ? mixer.play(*oneShot, gain, loop) : mixer.stream(data, *stream, gain, loop);
    while (mixer.playing(id)) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "f99-play: %s\n", e.what());
    return 1;
}
