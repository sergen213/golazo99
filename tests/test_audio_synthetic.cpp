// Synthetic (self-built byte) tests for the audio formats: PT header, SCHl blocks, EA-XA,
// MicroTalk, BNKl, speech indexes, MIDx and CRDl. No game data needed.
#include "check.hpp"
#include "f99/bytes.hpp"
#include "f99/formats/bnk.hpp"
#include "f99/formats/crd.hpp"
#include "f99/formats/midx.hpp"
#include "f99/formats/schl.hpp"
#include "f99/formats/speech.hpp"
#include "f99/formats/utk.hpp"
#include <cmath>
#include <cstring>
#include <numbers>
#include <string>
#include <vector>

using namespace f99::formats;
using Bytes = std::vector<std::uint8_t>;

static void le32(Bytes& b, std::uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back(std::uint8_t(v >> (8 * i))); }
static void le16(Bytes& b, std::uint16_t v) { b.push_back(std::uint8_t(v)); b.push_back(std::uint8_t(v >> 8)); }
static void chunk(Bytes& b, const char* id, const Bytes& payload) {
    b.insert(b.end(), id, id + 4);
    le32(b, std::uint32_t(8 + payload.size()));
    b.insert(b.end(), payload.begin(), payload.end());
}
// "PT\0\0" + (tag, len, big-endian value) list + 0xFF, padded to 4 bytes.
static Bytes pt(std::initializer_list<std::pair<std::uint8_t, std::uint32_t>> tags) {
    Bytes b = {'P', 'T', 0, 0, 0xFD};
    for (auto [t, v] : tags) {
        int len = v > 0xFFFFFF ? 4 : v > 0xFFFF ? 3 : v > 0xFF ? 2 : 1;
        b.push_back(t);
        b.push_back(std::uint8_t(len));
        for (int s = (len - 1) * 8; s >= 0; s -= 8) b.push_back(std::uint8_t(v >> s));
    }
    b.push_back(0xFF);
    while (b.size() % 4) b.push_back(0);
    return b;
}

static void ptHeader() {
    auto b = pt({{0x82, 2}, {0x83, 7}, {0x84, 48000}, {0x85, 0x020952}, {0x86, 5}, {0x87, 99}});
    auto h = PtHeader::parse(b, 0);
    CHECK(h.channels == 2 && h.sampleRate == 48000 && h.numSamples == 0x020952);
    CHECK(h.codec() == EaCodec::EaXa && *h.loopStart == 5 && *h.loopEnd == 99);
    auto d = PtHeader::parse(pt({{0x85, 10}}), 0); // defaults: mono, 22050 Hz, no codec tag = PCM
    CHECK(d.channels == 1 && d.sampleRate == 22050 && d.codec() == EaCodec::Pcm16);
    CHECK_THROWS(PtHeader::parse(pt({{0x83, 5}}), 0).codec()); // codec not used by FIFA 99
    CHECK_THROWS(PtHeader::parse(pt({{0x82, 6}}), 0));         // channel count rejected
    Bytes cut = {'P', 'T', 0, 0, 0x85, 3, 1};                  // value runs past the end
    CHECK_THROWS(PtHeader::parse(cut, 0));
}

static void eaxaVectors() {
    // Hand-computed: shift nibble 0 -> nibble << 20, then (x + c1*h1 + c2*h2 + 0x80) >> 8.
    Bytes f(60, 0);
    f[0] = 0x00; f[1] = 0x00; f[2] = 0x7F;  // L nibble 7 -> 28672, R nibble -1 -> -4096
    std::int32_t hist[4] = {};
    std::vector<std::int16_t> out;
    eaxa::decodeFrames(f, 2, 2, hist, out);
    CHECK(out.size() == 112);
    CHECK(out[0] == 28672 && out[1] == -4096);
    CHECK(out[2] == 0 && out[3] == 0);       // zero nibbles, coef 0
    // Coefficients with non-zero history: mono frame, coef set 1, shift 0, nibbles 7 then 0.
    Bytes m(15, 0);
    m[0] = 0x10; m[1] = 0x70;
    std::int32_t mh[2] = {};
    out.clear();
    eaxa::decodeFrames(m, 1, 1, mh, out);
    CHECK(out[0] == 28672);                  // (7<<20 + 0 + 128) >> 8
    CHECK(out[1] == 26880);                  // (240*28672 + 128) >> 8
    CHECK(out[2] == 25200);                  // (240*26880 + 128) >> 8
    CHECK_THROWS(eaxa::decodeFrames(Bytes(14), 1, 1, mh, out)); // truncated frame

    // Round trip through the reference encoder: a 440 Hz tone must come back with > 30 dB SNR.
    std::vector<std::int16_t> pcm(28 * 200);
    for (std::size_t i = 0; i < pcm.size(); ++i) pcm[i] = std::int16_t(12000 * std::sin(2 * std::numbers::pi * 440 * double(i) / 22050));
    auto enc = eaxa::encodeMono(pcm);
    CHECK(enc.size() == 200 * 15);
    std::int32_t h2[2] = {};
    out.clear();
    eaxa::decodeFrames(enc, 1, 200, h2, out);
    double sig = 0, err = 0;
    for (std::size_t i = 0; i < pcm.size(); ++i) { sig += double(pcm[i]) * pcm[i]; err += double(pcm[i] - out[i]) * (pcm[i] - out[i]); }
    CHECK(10 * std::log10(sig / err) > 30);
}

static Bytes schlFile(const Bytes& header, const std::vector<Bytes>& blocks) {
    Bytes f;
    chunk(f, "SCHl", header);
    Bytes cnt;
    le32(cnt, std::uint32_t(blocks.size()));
    chunk(f, "SCCl", cnt);
    for (auto& b : blocks) chunk(f, "SCDl", b);
    chunk(f, "SCEl", {});
    return f;
}

static void schlStreams() {
    // PCM16 stereo, two blocks of 3 and 2 frames, followed by a second stream (STR concatenation).
    auto blk = [](std::vector<std::int16_t> s) { Bytes b; le32(b, std::uint32_t(s.size() / 2)); for (auto v : s) le16(b, std::uint16_t(v)); return b; };
    Bytes file = schlFile(pt({{0x82, 2}, {0x85, 5}}), {blk({1, -1, 2, -2, 3, -3}), blk({4, -4, 5, -5})});
    Bytes xa;
    le32(xa, 28);
    le16(xa, 0); le16(xa, 0); le16(xa, 0); le16(xa, 0); // L/R history
    Bytes frame(30, 0); frame[2] = 0x7F;
    xa.insert(xa.end(), frame.begin(), frame.end());
    le16(xa, 0); // block terminator present in MAD audio
    Bytes second = schlFile(pt({{0x82, 2}, {0x83, 7}, {0x84, 48000}, {0x85, 28}}), {xa});
    file.insert(file.end(), second.begin(), second.end());

    auto streams = scanSchl(file);
    CHECK(streams.size() == 2 && streams[0].dataBlocks.size() == 2 && streams[1].offset == streams[0].end);
    auto a = decodeSchl(file, streams[0]);
    CHECK(a.frames() == 5 && a.samples[0] == 1 && a.samples[9] == -5);
    auto b = decodeSchl(file, streams[1]);
    CHECK(b.sampleRate == 48000 && b.frames() == 28 && b.samples[0] == 28672 && b.samples[1] == -4096);

    // Streaming decoder produces the same samples block by block and can rewind.
    SchlDecoder dec(file, streams[0]);
    std::vector<std::int16_t> s;
    CHECK(dec.next(s) && s.size() == 6 && dec.next(s) && !dec.next(s) && s == a.samples);
    dec.rewind();
    s.clear();
    CHECK(dec.next(s) && s.size() == 6);

    auto wav = toWav(a);
    CHECK(wav.size() == 44 + 20 && std::memcmp(wav.data(), "RIFF", 4) == 0 && wav[22] == 2);

    Bytes bad = schlFile(pt({{0x82, 2}, {0x85, 6}}), {blk({1, -1, 2, -2, 3, -3}), blk({4, -4, 5, -5})});
    CHECK_THROWS(decodeSchl(bad, parseSchl(bad, 0)));           // header count disagrees with blocks
    Bytes odd = schlFile(pt({{0x85, 2}}), {Bytes{2, 0, 0, 0, 1, 0}}); // 2 samples, 1 sample of data
    CHECK_THROWS(decodeSchl(odd, parseSchl(odd, 0)));
    Bytes lie = file;
    lie[streams[0].offset + 8 + pt({{0x82, 2}, {0x85, 5}}).size() + 8] = 9; // SCCl block count 9
    CHECK_THROWS(parseSchl(lie, 0));
}

// LSB-first bit writer for MicroTalk vectors.
struct Bits {
    Bytes b{1}; // leading block flag byte
    int n = 0;
    void put(std::uint32_t v, int count) {
        for (int i = 0; i < count; ++i, ++n) {
            if (n % 8 == 0) b.push_back(0);
            b.back() |= std::uint8_t(((v >> i) & 1) << (n % 8));
        }
    }
};

static void microTalk() {
    Bits w;
    w.put(0, 1); w.put(0, 4); w.put(0, 4); w.put(0, 6); // full band, multipulse below 32, gain0 = 8, x1.04
    auto rcs = [&](int rc0) { w.put(std::uint32_t(rc0), 6); for (int i = 1; i < 4; ++i) w.put(32, 6); for (int i = 4; i < 12; ++i) w.put(16, 5); };
    auto subHeader = [&] { w.put(100, 8); w.put(0, 4); w.put(0, 6); }; // lag, pitch gain 0, gain index 0
    // Frame 1: RELP model (rc0 index 32 = 0.0): +2, -2, then zeros, in every subframe.
    rcs(32);
    for (int sf = 0; sf < 4; ++sf) {
        subHeader();
        w.put(0b11, 2); w.put(0b01, 2);
        for (int j = 2; j < 108; ++j) w.put(0, 1);
    }
    // Frame 2: multi-pulse model (rc0 index 0 < 32): +1 / big pulse +9, then two zero runs.
    rcs(0);
    for (int sf = 0; sf < 4; ++sf) {
        subHeader();
        if (sf == 0) {
            w.put(1, 2);                           // +1 (normal model)
            w.put(255, 8); w.put(63, 6);           // zero run 70 (normal)
            w.put(255, 8); w.put(30, 6);           // zero run 37
        } else {
            w.put(127, 8); w.put(0b011, 3); w.put(1, 1); // big pulse 7 + 2 = 9, positive -> large model
            w.put(127, 7); w.put(63, 6);           // zero run 70 (large-pulse model code)
            w.put(255, 8); w.put(30, 6);           // back in normal model: zero run 37
        }
    }
    // Frame 3: rc0 index 63 (+0.996776) interpolated over the first three 12-sample blocks; one pulse.
    rcs(63);
    for (int sf = 0; sf < 4; ++sf) {
        subHeader();
        w.put(sf == 0 ? 0b11 : 0, sf == 0 ? 2 : 1);
        for (int j = 1; j < 108; ++j) w.put(0, 1);
    }
    w.b[0] = 1; // header present
    utk::Decoder dec;
    std::vector<std::int16_t> out;
    std::size_t used = dec.decodeBlock(w.b, 3 * 432, out);
    CHECK(out.size() == 3 * 432 && used == std::size_t(8 + w.n));
    for (int sf = 0; sf < 4; ++sf) {
        CHECK(out[108 * sf] == 16 && out[108 * sf + 1] == -16 && out[108 * sf + 2] == 0);
        CHECK(out[432 + 108 * sf] == (sf == 0 ? 8 : 72) && out[432 + 108 * sf + 1] == 0);
    }
    // Frame 3 reference: y[n] = e[n] - k*y[n-1] with k stepping 0.25, 0.5, 0.75, 1.0 of 0.996776.
    double y = 0;
    for (int n = 0; n < 432; ++n) {
        double k = 0.996776 * std::min(4, n / 12 + 1) / 4.0;
        y = (n == 0 ? 16.0 : 0.0) - k * y;
        CHECK(std::abs(out[864 + n] - std::lround(y)) <= 1);
    }
    CHECK_THROWS(utk::Decoder().decodeBlock(Bytes{0, 0, 0}, 432, out)); // no header seen yet
    CHECK_THROWS(utk::Decoder().decodeBlock(Bytes{1, 0}, 432, out));    // runs past the payload
}

static void bank() {
    // v2 bank: 3 slots, slot 1 empty; offsets are relative to their table entry.
    Bytes h0 = pt({{0x83, 7}, {0x85, 28}, {0x88, 0}});
    Bytes h2 = pt({{0x84, 8000}, {0x85, 2}, {0x88, 0}});
    Bytes b = {'B', 'N', 'K', 'l', 2, 0, 3, 0};
    le32(b, 0);
    std::size_t table = b.size();
    le32(b, 0); le32(b, 0); le32(b, 0);
    std::size_t o0 = b.size();
    b.insert(b.end(), h0.begin(), h0.end());
    std::size_t o2 = b.size();
    b.insert(b.end(), h2.begin(), h2.end());
    std::size_t d0 = b.size();
    Bytes xa(15, 0); xa[0] = 0x00; xa[1] = 0x70;
    b.insert(b.end(), xa.begin(), xa.end());
    std::size_t d2 = b.size();
    le16(b, 100); le16(b, std::uint16_t(-100));
    auto patch = [&](std::size_t at, std::uint32_t v) { for (int i = 0; i < 4; ++i) b[at + i] = std::uint8_t(v >> (8 * i)); };
    patch(8, std::uint32_t(d0));
    patch(table, std::uint32_t(o0 - table));
    patch(table + 8, std::uint32_t(o2 - table - 8));
    // tag 0x88 holds the absolute data offset (one-byte values here, all < 256)
    auto set88 = [&](std::size_t hdr, std::size_t value) {
        for (std::size_t i = hdr + 4;; ++i)
            if (b[i] == 0x88 && b[i + 1] == 1) { b[i + 2] = std::uint8_t(value); return; }
    };
    set88(o0, d0);
    set88(o2, d2);
    auto bk = Bnk::parse(b);
    CHECK(bk.version == 2 && bk.slots == 3 && bk.sounds.size() == 2 && bk.sounds[1].slot == 2);
    CHECK(*bk.sounds[0].header.dataOffset == d0 && *bk.sounds[1].header.dataOffset == d2);
    auto p0 = Bnk::decode(b, bk.sounds[0]);
    CHECK(p0.frames() == 28 && p0.samples[0] == 28672);
    auto p2 = Bnk::decode(b, bk.sounds[1]);
    CHECK(p2.sampleRate == 8000 && p2.samples[1] == -100);
    b[4] = 3;
    CHECK_THROWS(Bnk::parse(b));
}

static void speechIndexes() {
    Bytes inf(16, 0);
    std::memcpy(inf.data(), "V1-15-23", 8);
    le32(inf, 0); le16(inf, 2); le16(inf, 3);
    le32(inf, 0); le32(inf, 100); le32(inf, 250);
    le16(inf, 0); le16(inf, 1);
    inf.insert(inf.end(), {0x80, 0x85, 0x80});
    auto s = SpeechInf::parse(inf);
    CHECK(s.version == "V1-15-23" && s.offsets[2] == 250 && s.flags[1] == 0x85);
    CHECK(s.groupRange(0) == std::make_pair(0u, 1u) && s.groupRange(1) == std::make_pair(1u, 3u));
    CHECK_THROWS(s.groupRange(2));
    inf.pop_back();
    CHECK_THROWS(SpeechInf::parse(inf));

    Bytes off; // per-id layout, 2 ids x 2 clips + end
    le32(off, 2); le32(off, 2); le32(off, 7); le32(off, 9);
    for (std::uint32_t v : {0u, 10u, 20u, 30u, 40u}) le32(off, v);
    auto o = SpeechOffIndex::parse(off);
    CHECK(o.clipsPerId == 2 && o.clips(9).size() == 2 && o.clips(9)[1] == 30 && o.clips(8).empty() && o.end == 40);
    Bytes pairs;
    le32(pairs, 2); le32(pairs, 72); le32(pairs, 0); le32(pairs, 74); le32(pairs, 512);
    auto p = SpeechOffIndex::parse(pairs);
    CHECK(p.clipsPerId == 1 && !p.hasEnd && p.clips(74)[0] == 512);
    pairs[12] = 72; // duplicate id
    CHECK_THROWS(SpeechOffIndex::parse(pairs));
}

static void midxAndCrd() {
    Bytes m = {'M', 'I', 'D', 'x', 5, 0xC0, 0x1E, 0, 0x90, 0x3C, 0x7F, 200, 0xFF, 0xF8, 10, 0x80, 0x3C, 0x40, 0, 0xF0, 0x2F, 0, 0, 0};
    auto x = Midx::parse(m);
    CHECK(x.events.size() == 4 && x.events[1].tick == 5 && x.events[2].status == 0xFF && x.events[3].tick == 215);
    CHECK(x.endTick == 215 && x.size == 22);
    m[8] = 0x3C; // running status is not part of the format
    CHECK_THROWS(Midx::parse(m));

    Bytes c = {'C', 'R', 'D', 'l', 2, 0, 0, 4};
    for (int i = 0; i < 2; ++i) { le16(c, 2); le16(c, 1); le32(c, 200); le32(c, 100); }
    c.insert(c.end(), {0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF});
    Bytes rec = {1, 0xFF, 0, 0}; le16(rec, 350); le16(rec, 450); le16(rec, 0x8000); le16(rec, 3); le16(rec, 0); le16(rec, 4);
    c.insert(c.end(), rec.begin(), rec.end());
    c.resize(0x128, 0);
    le32(c, 0x40); le32(c, 0x220);
    c.resize(0x168, 0);
    for (int i = 0; i < 1024; ++i) c.push_back(std::uint8_t(i / 8));
    auto crd = Crd::parse(c);
    CHECK(crd.bankSlots[0] == 0 && crd.bankSlots[1] == 0xFF && crd.records.size() == 1 && crd.records[0].values[0] == 350);
    CHECK(crd.tables.size() == 2 && crd.tables[1][0] == 64 && crd.tableRefs[1] == 0x220);
    c[0x128] = 0x30; // reference into the header
    CHECK_THROWS(Crd::parse(c));
    c[0x128] = 0x40;
    c.pop_back(); // table area no longer a multiple of 512
    CHECK_THROWS(Crd::parse(c));
}

int main() {
    ptHeader();
    eaxaVectors();
    schlStreams();
    microTalk();
    bank();
    speechIndexes();
    midxAndCrd();
    return 0;
}
