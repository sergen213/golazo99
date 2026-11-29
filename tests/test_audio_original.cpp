// Original-file coverage for the audio/video formats: every SCHl stream, bank sound, speech index,
// MIDx/CRDl structure and MAD video on the CD (F99_GAME_DIR).
#include "check.hpp"
#include "f99/bytes.hpp"
#include "f99/file.hpp"
#include "f99/formats/big.hpp"
#include "f99/formats/bnk.hpp"
#include "f99/formats/crd.hpp"
#include "f99/formats/mad.hpp"
#include "f99/formats/midx.hpp"
#include "f99/formats/schl.hpp"
#include "f99/formats/speech.hpp"
#include "f99/formats/utk.hpp"
#include <algorithm>
#include <cstdio>
#include <functional>
#include <set>

namespace fs = std::filesystem;
using namespace f99::formats;

static std::vector<fs::path> filesWithExt(const fs::path& root, const std::string& ext) {
    std::vector<fs::path> out;
    for (auto& e : fs::recursive_directory_iterator(root)) {
        std::string x = e.path().extension().string();
        std::ranges::transform(x, x.begin(), [](unsigned char c) { return char(std::toupper(c)); });
        if (e.is_regular_file() && x == ext) out.push_back(e.path());
    }
    std::ranges::sort(out);
    return out;
}

static std::size_t clipped(const std::vector<std::int16_t>& s) {
    return std::size_t(std::ranges::count_if(s, [](std::int16_t v) { return v == 32767 || v == -32768; }));
}

// Every .ASF/.STR stream decodes to exactly its header sample count. MicroTalk blocks must
// consume their payload up to the 4-byte block padding (validates codebooks + block framing).
static void streams(const fs::path& root) {
    std::size_t files = 0, count = 0, mtSamples = 0, mtClipped = 0;
    std::vector<fs::path> all = filesWithExt(root, ".ASF");
    for (auto& p : filesWithExt(root, ".STR")) all.push_back(p);
    for (auto& p : all) {
        auto d = f99::readFile(p);
        auto ss = scanSchl(d);
        CHECK(!ss.empty());
        for (auto& s : ss) {
            if (s.header.codec() != EaCodec::MicroTalk) {
                CHECK(decodeSchl(d, s).frames() == s.header.numSamples);
            } else {
                utk::Decoder dec;
                std::vector<std::int16_t> out;
                for (auto b : s.dataBlocks) {
                    std::uint32_t size = f99::ByteReader(d, b + 4).u32le();
                    f99::ByteReader r(std::span<const std::uint8_t>(d).subspan(b, size), 8);
                    std::uint32_t n = r.u32le();
                    auto payload = r.bytes(r.remaining());
                    std::size_t slack = payload.size() * 8 - dec.decodeBlock(payload, n, out);
                    if (slack < 8 || slack >= 40) {
                        std::fprintf(stderr, "%s @%zu: MicroTalk block slack %zu bits\n", p.string().c_str(), b, slack);
                        CHECK(false);
                    }
                }
                CHECK(out.size() == s.header.numSamples);
                mtSamples += out.size();
                mtClipped += clipped(out);
            }
            ++count;
        }
        ++files;
    }
    std::fprintf(stderr, "streams: %zu files, %zu streams, MicroTalk clipped %zu of %zu samples\n", files, count, mtClipped, mtSamples);
    CHECK(files == 10 && count == 4676 + 5700 + 1165 + 535 + 6);
    CHECK(mtClipped * 1000 < mtSamples); // < 0.1%: commentary is mastered hot but not broken
}

static void banks(const fs::path& root) {
    std::size_t files = 0, sounds = 0, xaSamples = 0, xaClipped = 0;
    for (auto& p : filesWithExt(root, ".BNK")) {
        auto d = f99::readFile(p);
        auto b = Bnk::parse(d);
        for (auto& s : b.sounds) {
            auto pcm = Bnk::decode(d, s);
            CHECK(pcm.frames() == s.header.numSamples);
            if (s.header.codec() == EaCodec::EaXa) {
                xaSamples += pcm.samples.size();
                xaClipped += clipped(pcm.samples);
            }
            ++sounds;
        }
        ++files;
    }
    std::fprintf(stderr, "banks: %zu files, %zu sounds, EA-XA clipped %zu of %zu\n", files, sounds, xaClipped, xaSamples);
    CHECK(files == 305 && sounds == 751);
    CHECK(xaClipped * 100000 < xaSamples); // wrong nibble order / coefficients clip massively
}

static void speech(const fs::path& root) {
    auto dir = f99::findCaseInsensitive(root, "DATA/AUDIO/SPEECH");
    auto offsetsOf = [&](const char* name) {
        auto d = f99::readFile(f99::findCaseInsensitive(dir, name));
        std::vector<std::uint32_t> o;
        for (auto& s : scanSchl(d)) o.push_back(std::uint32_t(s.offset));
        return std::make_pair(o, d.size());
    };
    auto infData = f99::readFile(f99::findCaseInsensitive(dir, "SPEECH.INF"));
    auto inf = SpeechInf::parse(infData);
    auto [speechOffs, speechSize] = offsetsOf("SPEECH.STR");
    CHECK(inf.version == "V1-15-23" && inf.groupStart.size() == 1101);
    CHECK(inf.offsets == speechOffs); // INF lists every stream of SPEECH.STR, in order
    std::size_t covered = 0;
    for (std::size_t g = 0; g < inf.groupStart.size(); ++g) covered += inf.groupRange(g).second - inf.groupRange(g).first;
    CHECK(covered == inf.offsets.size());
    CHECK(std::ranges::all_of(inf.flags, [](std::uint8_t f) { return (f & 0x7F) < 10; })); // exe has 10 handlers

    for (auto [off, str, clips] : {std::tuple{"PLAYERS.OFF", "PLAYERS.STR", 2u}, {"TEAMS.OFF", "TEAMS.STR", 5u}, {"STITCHED.OFF", "STITCHED.STR", 1u}}) {
        auto d = f99::readFile(f99::findCaseInsensitive(dir, off));
        auto x = SpeechOffIndex::parse(d);
        auto [o, size] = offsetsOf(str);
        CHECK(x.clipsPerId == clips && x.offsets == o);
        if (x.hasEnd) CHECK(x.end == size);
    }
}

static void structures(const fs::path& root) {
    std::size_t midx = 0;
    std::function<void(std::span<const std::uint8_t>)> walk = [&](std::span<const std::uint8_t> data) {
        auto a = BigArchive::parse(data);
        for (auto& e : a.entries) {
            auto p = BigArchive::payload(data, e);
            if (BigArchive::isBig(p)) walk(p);
            else { auto m = Midx::parse(p); CHECK(!m.events.empty() && std::all_of(p.begin() + std::ptrdiff_t(m.size), p.end(), [](auto b) { return b == 0; })); ++midx; }
        }
    };
    for (const char* big : {"DATA/AUDIO/CRWD/CRWD.BIG", "DATA/AUDIO/CRWD/COMO.BIG"}) {
        auto d = f99::readFile(f99::findCaseInsensitive(root, big));
        walk(d);
    }
    auto eam = f99::readFile(f99::findCaseInsensitive(root, "DATA/AUDIO/CHANTS/CHANT.EAM"));
    CHECK(Midx::parse(eam).events.size() > 0);
    CHECK(midx == 42);
    for (auto [crdName, bnkName] : {std::pair{"CROWD.CRD", "CROWD.BNK"}, {"TRAFF.CRD", "TRAFF.BNK"}}) {
        auto c = Crd::parse(f99::readFile(f99::findCaseInsensitive(root, std::string("DATA/AUDIO/CRWD/") + crdName)));
        auto bd = f99::readFile(f99::findCaseInsensitive(root, std::string("DATA/AUDIO/CRWD/") + bnkName));
        auto used = std::ranges::count_if(c.bankSlots, [](auto s) { return s != 0xFF; });
        CHECK(std::size_t(used) == Bnk::parse(bd).sounds.size()); // slot list matches the paired bank
        CHECK(!c.tables.empty() && std::ranges::all_of(c.tables, [](auto& t) { return std::ranges::is_sorted(t); }));
    }
}

static void video(const fs::path& root) {
    auto mads = filesWithExt(root, ".MAD");
    CHECK(mads.size() == 22);
    std::size_t withAudio = 0;
    for (auto& p : mads) {
        auto d = f99::readFile(p);
        auto m = Mad::parse(d);
        auto& f0 = m.frames.front(); // 320x240, CREDITS.MAD 160x240
        CHECK((f0.width == 320 || f0.width == 160) && f0.height == 240);
        CHECK(std::ranges::all_of(m.frames, [&](auto& f) { return f.width == f0.width && f.height == f0.height && f.durationMs; }));
        if (m.audio) {
            auto pcm = decodeSchl(d, *m.audio);
            CHECK(pcm.frames() == m.audio->header.numSamples);
            ++withAudio;
        }
    }
    CHECK(withAudio == 21);

    auto d = f99::readFile(f99::findCaseInsensitive(root, "DATA/VIDEO/EALOGO.MAD"));
    auto m = Mad::parse(d);
    CHECK(m.frames.size() == 94);
    // Stereo EA-XA audio: the first 266896 samples are bit-identical to FFmpeg's adpcm_ea output
    // (FNV-1a over FFmpeg 8.x's decode; FFmpeg drops the final 20 samples).
    auto pcm = decodeSchl(d, *m.audio);
    std::uint64_t h = 1469598103934665603ull;
    for (std::size_t i = 0; i < 266896; ++i) { h ^= std::uint16_t(pcm.samples[i]); h *= 1099511628211ull; }
    CHECK(h == 0x9344c39a8d7de70full);
    if (madVideoSupported()) {
        int n = 0;
        bool varied = false;
        decodeMadVideo(d, m, [&](const VideoFrame& f) {
            CHECK(f.width == 320 && f.height == 240 && f.rgba.size() == 320u * 240 * 4);
            if (f.index == 30) varied = std::ranges::any_of(f.rgba, [&](std::uint8_t b) { return b != f.rgba[0]; });
            ++n;
            return true;
        });
        CHECK(n == 94 && varied);
    }
}

int main() {
    auto root = gameDirOrSkip();
    streams(root);
    banks(root);
    speech(root);
    structures(root);
    video(root);
    return 0;
}
