// Timeline -> f99_audio voices (see match_audio.hpp). Commentary fragments stream from the .STR
// files; SFX/whistles are decoded BNK patches; the crowd is the CROWD.BNK loops weighted by the
// CROWD.CRD curves at the SNDcrowdcontrol level (0..511) plus SNDcrowdevent swells; chants are CHANTS banks
// played by the CHANT.EAM MIDx sequence on the 100 Hz SND sequencer (0x49BCF8).
#include "f99/audio/match_audio.hpp"
#include "f99/audio/mixer.hpp"
#include "f99/formats/midx.hpp"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <tuple>

namespace f99::audio::match {

namespace {
// FIFA99.EXE 0x5A01AB..0x5A02AC: 256 * (2^(i / 256) - 1) for i = -1..256 (entries -1 and 256 are 0).
constexpr std::uint8_t kPitchTab[258] = {
    0, 0, 1, 2, 2, 3, 4, 4, 5, 6, 7, 7, 8, 9, 9, 10, 11, 12, 12, 13, 14, 14, 15, 16,
    17, 17, 18, 19, 20, 20, 21, 22, 23, 23, 24, 25, 26, 26, 27, 28, 29, 30, 30, 31, 32, 33, 33, 34,
    35, 36, 37, 37, 38, 39, 40, 41, 41, 42, 43, 44, 45, 45, 46, 47, 48, 49, 50, 50, 51, 52, 53, 54,
    55, 55, 56, 57, 58, 59, 60, 61, 61, 62, 63, 64, 65, 66, 67, 67, 68, 69, 70, 71, 72, 73, 74, 75,
    75, 76, 77, 78, 79, 80, 81, 82, 83, 84, 85, 86, 86, 87, 88, 89, 90, 91, 92, 93, 94, 95, 96, 97,
    98, 99, 100, 101, 102, 103, 104, 105, 106, 107, 108, 108, 109, 110, 111, 112, 113, 114, 115, 116, 117, 119, 120, 121,
    122, 123, 124, 125, 126, 127, 128, 129, 130, 131, 132, 133, 134, 135, 136, 137, 138, 139, 140, 142, 143, 144, 145, 146,
    147, 148, 149, 150, 151, 152, 154, 155, 156, 157, 158, 159, 160, 161, 163, 164, 165, 166, 167, 168, 169, 171, 172, 173,
    174, 175, 176, 178, 179, 180, 181, 182, 183, 185, 186, 187, 188, 189, 191, 192, 193, 194, 196, 197, 198, 199, 200, 202,
    203, 204, 205, 207, 208, 209, 210, 212, 213, 214, 216, 217, 218, 219, 221, 222, 223, 225, 226, 227, 229, 230, 231, 232,
    234, 235, 236, 238, 239, 240, 242, 243, 245, 246, 247, 249, 250, 251, 253, 254, 255, 0,
};
} // namespace

int pitchRate(int cents) {
    // 0x54FDC0: 4.12 rate (0x1000 = 1.0); whole octaves (1200 cents) double / halve, the rest via the table at
    // index cents * 0x369D >> 16 (floor): >= 0 -> (256 + T[i]) * r >> 8, < 0 -> (256 + T[256 + i]) * r >> 9.
    // The voice rate (0x54FE30) = rate * param +0xC (0x1000, 0x49A720) >> 12, i.e. this value.
    int r = 0x1000;
    while (cents >= 0x4B0) cents -= 0x4B0, r += r;
    while (cents <= -0x4B0) r >>= 1, cents += 0x4B0;
    int i = (cents * 0x369D) >> 16;
    if (i >= 0) return (0x100 + kPitchTab[i + 1]) * r >> 8;
    return (0x100 + kPitchTab[0x101 + i]) * r >> 9;
}

namespace {
// FIFA99.EXE 0x582EB4: 65536 * sin(i * 90 deg / 256), i = 0..256.
constexpr std::uint32_t kSin[257] = {
    0, 402, 804, 1206, 1608, 2010, 2412, 2814, 3215, 3617, 4018, 4420, 4821, 5222, 5622, 6023,
    6423, 6823, 7223, 7623, 8022, 8421, 8819, 9218, 9616, 10013, 10410, 10807, 11204, 11600, 11995, 12390,
    12785, 13179, 13573, 13966, 14359, 14751, 15142, 15533, 15923, 16313, 16702, 17091, 17479, 17866, 18253, 18638,
    19024, 19408, 19792, 20175, 20557, 20938, 21319, 21699, 22078, 22456, 22833, 23210, 23586, 23960, 24334, 24707,
    25079, 25450, 25820, 26189, 26557, 26925, 27291, 27656, 28020, 28383, 28745, 29105, 29465, 29824, 30181, 30538,
    30893, 31247, 31600, 31952, 32302, 32651, 32999, 33346, 33692, 34036, 34379, 34721, 35061, 35400, 35738, 36074,
    36409, 36743, 37075, 37406, 37736, 38064, 38390, 38716, 39039, 39361, 39682, 40002, 40319, 40636, 40950, 41263,
    41575, 41885, 42194, 42501, 42806, 43110, 43412, 43712, 44011, 44308, 44603, 44897, 45189, 45480, 45768, 46055,
    46340, 46624, 46906, 47186, 47464, 47740, 48015, 48288, 48558, 48828, 49095, 49360, 49624, 49886, 50145, 50403,
    50659, 50914, 51166, 51416, 51665, 51911, 52155, 52398, 52639, 52877, 53114, 53348, 53581, 53811, 54040, 54266,
    54491, 54713, 54933, 55152, 55368, 55582, 55794, 56004, 56212, 56417, 56621, 56822, 57022, 57219, 57414, 57606,
    57797, 57986, 58172, 58356, 58538, 58718, 58895, 59070, 59243, 59414, 59583, 59749, 59913, 60075, 60235, 60392,
    60547, 60700, 60850, 60998, 61144, 61288, 61429, 61568, 61705, 61839, 61971, 62100, 62228, 62353, 62475, 62596,
    62714, 62829, 62942, 63053, 63162, 63268, 63371, 63473, 63571, 63668, 63762, 63854, 63943, 64030, 64114, 64197,
    64276, 64353, 64428, 64501, 64571, 64638, 64703, 64766, 64826, 64884, 64939, 64992, 65043, 65091, 65136, 65179,
    65220, 65258, 65294, 65327, 65358, 65386, 65412, 65436, 65457, 65475, 65491, 65505, 65516, 65524, 65531, 65534,
    65536,
};

void angleLevels(int angle, int level, int& l, int& r) {
    // 0x55C200: a = angle >> 6 (10 bits); quarter index i = bit 8 ? 256 - (a & 0xFF) : a & 0xFF, s = sin[i],
    // negative with bit 9; L = (0x10000 - s) * level >> 16, R = (0x10000 + s) * level >> 16, each clamped to 127.
    int a = (angle & 0xFFFF) >> 6;
    int i = (a & 0x100) ? 0x100 - (a & 0xFF) : a & 0xFF;
    auto s = std::int32_t(kSin[i]);
    if (a & 0x200) s = -s;
    l = std::min(0x7F, int(std::uint32_t((0x10000 - s) * level) >> 16));
    r = std::min(0x7F, int(std::uint32_t((0x10000 + s) * level) >> 16));
}
} // namespace

struct Player::Impl {
    Mixer& mixer;
    const AudioData& data;
    std::vector<bool> handled;
    std::size_t low = 0;
    SoundId speech = 0;
    float speechGain = 1;                 // commentary stream volume / 127 (SpeechVolume)
    // SND crowd mixer (0x49CEBC start, 0x49D45C service per 100 Hz SND tick, 0x49D860 loop levels): CRD loops
    // with patch pan / volume (tag 0x0E) / fine tune (0x10) / bend range (0x0A); level and bend curves indexed by
    // c = (ambience * (512 - w) + controller * w) >> 9, w = CRD byte 7 * 512 / 100 (0x49CDCF).
    struct Layer { SoundId l = 0, r = 0; int pan = 64, vol = 127, fine = 0, bendRange = 0; const std::uint8_t* lev = nullptr; const std::int8_t* bend = nullptr; int lastLev = 0, lastBend = -1; };
    std::vector<Layer> layers;
    std::int32_t master = 0;              // 0x586A98 (16.16, SNDcrowdvol)
    int ctrl = 0, ctrlTarget = 0;         // 0x586AAA slewed +-4 per tick toward 0x586AB8 (SNDcrowdcontrol)
    std::int32_t amb = 0, ambTarget = 0, ambStep = 0; // 0x586AAC / 0x586AB0 / 0x586AB4 (16.16)
    int ambState = 1, ambEvent = 0;       // 0x586A97 / 0x586A96
    bool crowdOn = false;                 // 0x586A94 == 2 (after SNDcrowdstart)
    // shortcut: the sound thread's 0x52A840 draws share rand 0x49715C with the game in timing-dependent order;
    // a separate stream keeps the sim's draws intact. Upgrade only if a thread-interleaving model ever exists.
    Rand49715c sndRand{1u << 25};

    // SND sequencer (0x49BCF8, one 100 Hz tick per step): chants (CHANT.EAM on a CHANTS bank, programs 0 / 1 with
    // patch pan 0 / 127) and crowd sequences (CRWD.BIG / COMO.BIG on CMIDI.BNK, programs 20..33).
    // Every voice is two hard-panned sources (left / right sample channel; mono: both) whose gains are the
    // linear balance of 0x55C170, so the output equals the SND software mixer's L / R levels.
    struct Patch {
        formats::Pcm l, r;
        std::optional<std::pair<std::uint32_t, std::uint32_t>> loop; // [start, end)
        int pan = 64, vol = 127, root = 0x3C, fine = 0;               // PT tags 0x0C, 0x0E, 0x07, 0x10 (defaults 0x5293E8)
    };
    using Bank = std::vector<std::optional<Patch>>; // by program
    struct Track { formats::Midx midx; std::vector<std::uint32_t> at; }; // at: each MIDx delta is the wait after its event (0x49BD7D)
    struct Seq {
        int id = 0;
        std::shared_ptr<const Bank> slots;
        const Track* track = nullptr;
        SeqVolume vol;
        int raw = 0;               // crowd sequence 0x432D9C volume argument (0x62BFC8 node +4)
        std::size_t next = 0;      // next MIDx event
        std::uint32_t ticks = 0;   // sequencer ticks run
        std::array<std::uint8_t, 16> program{}, chanVol{};
        std::array<std::uint8_t, 16> chanPan = [] { std::array<std::uint8_t, 16> a; a.fill(64); return a; }();
        struct Voice { SoundId l, r; int ch; int vel; const Patch* p; };
        std::vector<Voice> voices;
        bool ended = false;
    };
    std::optional<Track> eam;
    std::map<int, Track> crowdTracks;   // group << 8 | entry
    std::shared_ptr<const Bank> cmidi;
    std::array<std::shared_ptr<const Bank>, 2> sfxBanks; // GAME0x / PLRS0x (0x62C1C0 bank handles)
    std::vector<Entry> chantQ;          // sequencer cues not yet reached by the SND clock
    std::vector<Seq> seqs;
    std::map<std::string, std::shared_ptr<const Bank>> chantCache;
    std::uint32_t sndLast = 0;
    int nextCrowdSeq = -1;

    Impl(Mixer& m, const AudioData& d) : mixer(m), data(d) {}
    ~Impl() {
        for (auto& L : layers) mixer.stop(L.l), mixer.stop(L.r);
        if (speech) mixer.stop(speech);
        for (auto& s : seqs) stopSeq(s);
    }

    const Patch* patch(int b, int slot) {
        const auto& bnk = b ? data.plrsBnk : data.gameBnk;
        const auto& bytes = b ? data.plrs : data.game;
        if (!bnk || !bytes) return nullptr;
        auto& s = sfxBanks[std::size_t(b != 0)];
        if (!s) s = bank(*bytes, *bnk, bnk->slots);
        return slot >= 0 && std::size_t(slot) < s->size() && (*s)[std::size_t(slot)] ? &*(*s)[std::size_t(slot)] : nullptr;
    }
    void playSfx(const Entry& e) {
        // 0x49A760 one-shot: level 0x54FFD0 = vol (param +8) * patch volume * velocity 0x7F / 127 ... / 127^3, pitch
        // cents = fine - (root - key 0x3C) * 100 (param +5), pan = patch pan + param pan - 64 -> balance 0x55C170;
        // with a 3D angle (PLRS, 0x49E870 -> 0x52B360) L / R = 0x55C200(angle, level) instead.
        const Patch* p = patch(e.bank, e.value);
        if (!p) return;
        int level = e.vol * (p->vol * 0x7F / 127) * 127 * 127 / 0x1F417F;
        int l = level, r = level;
        if (e.angle >= 0) {
            angleLevels(e.angle, level, l, r);
        } else {
            int pan = std::clamp(p->pan + e.panByte - 64, 0, 127);
            if (pan < 64) r = pan * level >> 6;
            else if (pan > 64) l = (127 - pan) * level >> 6;
        }
        float ratio = float(pitchRate(p->fine - (p->root - 0x3C) * 100)) / 4096.0f;
        for (auto [pcm, side, g] : {std::tuple{&p->l, -1.0f, l}, std::tuple{&p->r, 1.0f, r}}) {
            SoundId id = mixer.play(*pcm, float(g) / 127.0f, p->loop.has_value(), p->loop);
            mixer.setPan(id, side);
            if (ratio != 1.0f) mixer.setPitch(id, ratio);
        }
    }

    static std::shared_ptr<const Bank> bank(std::span<const std::uint8_t> b, const formats::Bnk& bnk, std::size_t programs) {
        auto slots = std::make_shared<Bank>(programs);
        for (const auto& s : bnk.sounds) {
            if (s.slot >= programs) continue;
            auto pcm = formats::Bnk::decode(b, s);
            Patch p;
            p.l = p.r = formats::Pcm{pcm.sampleRate, 1, {}};
            for (std::size_t i = 0; i < pcm.frames(); ++i) {
                p.l.samples.push_back(pcm.samples[i * pcm.channels]);
                p.r.samples.push_back(pcm.samples[i * pcm.channels + pcm.channels - 1]);
            }
            auto tag = [&](std::uint8_t t, int def) { return int(s.header.tag(t).value_or(std::uint32_t(def))); };
            p.pan = tag(0x0C, 64), p.vol = tag(0x0E, 0x7F), p.root = tag(0x07, 0x3C), p.fine = std::int16_t(tag(0x10, 0));
            if (s.header.loopStart && s.header.loopEnd) p.loop = std::pair{*s.header.loopStart, *s.header.loopEnd + 1};
            (*slots)[s.slot] = std::move(p);
        }
        return slots;
    }
    std::shared_ptr<const Bank> chantBank(const std::string& name) {
        if (auto it = chantCache.find(name); it != chantCache.end()) return it->second;
        std::string up = name + ".BNK";
        std::ranges::transform(up, up.begin(), [](unsigned char c) { return char(std::toupper(c)); });
        std::ifstream f(data.chantDir / up, std::ios::binary);
        std::shared_ptr<const Bank> slots = std::make_shared<Bank>(2);
        if (f) {
            std::vector<std::uint8_t> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            slots = bank(b, formats::Bnk::parse(b), 2);
        }
        return chantCache.emplace(name, std::move(slots)).first->second;
    }
    static Track track(std::span<const std::uint8_t> b) {
        Track t{formats::Midx::parse(b), {}};
        std::uint32_t prev = 0;
        for (const auto& ev : t.midx.events) t.at.push_back(prev), prev = ev.tick;
        return t;
    }

    void stopSeq(Seq& s) {
        for (auto& v : s.voices) mixer.stop(v.l), mixer.stop(v.r);
        s.voices.clear();
        s.ended = true;
    }
    void voiceGains(const Seq& s, const Seq::Voice& v) {
        // vol = channel volume * seq volume / 127 (0x49BC33); level = vol * (patch volume tag 0x0E * velocity
        // / 127) * envelope (default table 0x593500: 127) * master 0x681AE5 (127) / 127^3 (0x54FFD0); pan = patch
        // pan + channel pan - 64 clamped (0x5297BB); balance 0x55C170 (pan < 64: R = pan * level >> 6, pan > 64:
        // L = (127 - pan) * level >> 6); the software mixer scales samples linearly by level / 127 (0x552DDE).
        int vol = s.chanVol[std::size_t(v.ch)] * std::max(0, s.vol.level()) / 127;
        int level = vol * (v.p->vol * v.vel / 127) * 127 * 127 / 0x1F417F;
        int pan = std::clamp(v.p->pan + s.chanPan[std::size_t(v.ch)] - 64, 0, 127);
        int l = level, r = level;
        if (pan < 64) r = pan * level >> 6;
        else if (pan > 64) l = (127 - pan) * level >> 6;
        mixer.setGain(v.l, float(l) / 127.0f);
        mixer.setGain(v.r, float(r) / 127.0f);
    }
    void seqTick(Seq& s) {
        // 0x49BCF8: volume step first (stops the sequence below 0), then every event due this tick.
        if (s.ended) return;
        const auto& ev = s.track->midx.events;
        if (s.next >= ev.size()) { stopSeq(s); return; } // next is F0 2F (peek at 0x49BD5E)
        if (s.vol.step && !s.vol.tick()) { stopSeq(s); return; }
        while (s.next < ev.size() && s.track->at[s.next] <= s.ticks) {
            const auto& e = ev[s.next++];
            int ch = e.status & 15, kind = e.status & 0xF0;
            if (e.status == 0xFF) continue; // F8 markers: waits only
            if (kind == 0xC0) s.program[std::size_t(ch)] = e.data1;
            else if (kind == 0xB0 && e.data1 == 7) s.chanVol[std::size_t(ch)] = e.data2;
            else if (kind == 0xB0 && e.data1 == 10) s.chanPan[std::size_t(ch)] = e.data2;
            else if (kind == 0x80 || (kind == 0x90 && !e.data2)) {
                std::erase_if(s.voices, [&](auto& v) { if (v.ch != ch) return false; mixer.stop(v.l), mixer.stop(v.r); return true; });
            } else if (kind == 0x90) {
                auto p = s.program[std::size_t(ch)];
                if (p < s.slots->size() && (*s.slots)[p]) {
                    const auto& patch = *(*s.slots)[p];
                    // pitch in cents = tag 0x10 - (root key tag 0x07 - key) * 100 (0x529733) -> rate 0x54FDC0
                    float ratio = float(pitchRate(patch.fine - (patch.root - e.data1) * 100)) / 4096.0f;
                    Seq::Voice v{0, 0, ch, e.data2, &patch};
                    for (auto [id, pcm, side] : {std::tuple{&v.l, &patch.l, -1.0f}, std::tuple{&v.r, &patch.r, 1.0f}}) {
                        *id = mixer.play(*pcm, 0.0f, patch.loop.has_value(), patch.loop);
                        mixer.setPan(*id, side);
                        if (ratio != 1.0f) mixer.setPitch(*id, ratio);
                    }
                    s.voices.push_back(v);
                }
            }
        }
        ++s.ticks;
        for (const auto& v : s.voices) voiceGains(s, v);
    }
    void seqCue(const Entry& e) {
        if (e.cue == Cue::ChantStart || e.cue == Cue::CrowdSeq) {
            Seq s;
            if (e.cue == Cue::ChantStart) {
                if (!eam && data.chantEam) eam = track(*data.chantEam);
                if (!eam) return;
                s.id = e.chant, s.slots = chantBank(e.name), s.track = &*eam;
            } else {
                auto g = std::size_t(e.bank), i = std::size_t(e.chant);
                if (g >= data.crowdSeqs.size() || i >= data.crowdSeqs[g].size() || !data.cmidiBnk) return;
                if (!cmidi) cmidi = bank(*data.cmidi, *data.cmidiBnk, data.cmidiBnk->slots);
                auto key = int(g << 8 | i);
                auto it = crowdTracks.find(key);
                if (it == crowdTracks.end()) it = crowdTracks.emplace(key, track(data.crowdSeqs[g][i])).first;
                s.id = nextCrowdSeq--, s.slots = cmidi, s.track = &it->second, s.raw = e.raw;
                s.vol.autovol(std::int32_t(e.frames), e.value); // 0x432E09: SNDseqautovol(0x10 ticks) from volume 0
            }
            seqs.push_back(std::move(s));
            return;
        }
        if (e.cue == Cue::CrowdSeqVolume) { // 0x432C00 per node of 0x62BFC8 (finished sequences already removed)
            for (auto& s : seqs)
                if (s.id < 0 && !s.ended) s.vol.autovol(std::int32_t(e.frames), s.raw * e.value * 127 / 1000000);
            return;
        }
        auto it = std::ranges::find_if(seqs, [&](auto& s) { return s.id == e.chant; });
        if (it == seqs.end()) return;
        if (e.cue == Cue::ChantVolume) it->vol.autovol(std::int32_t(e.frames), e.value);
        else { stopSeq(*it); seqs.erase(it); }
    }
    void seqTicks(std::uint32_t now) {
        for (; sndLast < now; ++sndLast) {
            for (const auto& e : chantQ) if (e.tick <= sndLast) seqCue(e);
            std::erase_if(chantQ, [&](auto& e) { return e.tick <= sndLast; });
            for (auto& s : seqs) seqTick(s);
            crowdService(); // 0x49D45C, registered with the same SND server (0x49CE51)
            std::erase_if(seqs, [](auto& s) { return s.ended && s.id < 0; }); // finished crowd sequences
        }
    }

    void startSpeech(const Entry& e) {
        const AudioData::Bytes* file = nullptr;
        std::size_t off = 0;
        auto clip = [](std::span<const std::uint32_t> c, std::size_t i) -> std::optional<std::size_t> {
            return i < c.size() ? std::optional<std::size_t>(c[i]) : std::nullopt;
        };
        std::optional<std::size_t> o;
        switch (e.frag.src) {
        case Src::Phrase: file = &data.speech; o = clip(data.inf.offsets, e.frag.id); break;
        case Src::TeamName: file = &data.teams; o = clip(data.teamsOff.clips(e.frag.id), e.frag.clip); break;
        case Src::PlayerName: file = &data.players; o = clip(data.playersOff.clips(e.frag.id), e.frag.clip); break;
        case Src::Stitched: file = &data.stitched; o = clip(data.stitchedOff.clips(e.frag.id), 0); break;
        }
        if (!file || !*file || !o) return;
        off = *o;
        if (speech) mixer.stop(speech);
        speech = mixer.stream(*file, formats::parseSchl(**file, off), speechGain);
    }

    int sndRandom(int x) { // 0x52A840: ((rand & 0x7FFF) - 0x4000) * x >> 14, |x| <= 0x10000
        x = std::min(x, 0x10000);
        return int((std::int64_t(sndRand.next() & 0x7FFF) - 0x4000) * x >> 14);
    }
    void crowdStart(int vol) {
        // 0x49CEBC: ambience 0 falling (state 1), controller 0, master = vol (0x49D34C), loops of the CRD bank slots
        // started (0x49A7B8), then SNDcrowdevent(CRD byte 6) (0x49CF96).
        if (crowdOn || !data.crowdBank || !data.crowdCrd || !data.crowdBnk) return;
        const auto& crd = *data.crowdCrd;
        const auto* tables = crd.tables.empty() ? nullptr : crd.tables.front().data();
        auto curve = [&](std::size_t ref) -> const std::uint8_t* { // 0x49CE0E: pointer = &ref + ref value; tables start at 0x168
            if (!tables || !crd.tableRefs[ref]) return nullptr;
            auto off = std::int64_t(0x128 + 4 * ref) + crd.tableRefs[ref] - 0x168;
            return off >= 0 && off + 512 <= std::int64_t(crd.tables.size() * 512) ? tables + off : nullptr;
        };
        for (std::size_t i = 0; i < 8; ++i) {
            auto slot = crd.bankSlots[i];
            if (slot == 0xFF) continue;
            auto it = std::find_if(data.crowdBank->sounds.begin(), data.crowdBank->sounds.end(), [&](auto& s) { return s.slot == slot; });
            if (it == data.crowdBank->sounds.end()) continue;
            auto pcm = formats::Bnk::decode(*data.crowdBnk, *it);
            formats::Pcm l{pcm.sampleRate, 1, {}}, r = l;
            for (std::size_t k = 0; k < pcm.frames(); ++k)
                l.samples.push_back(pcm.samples[k * pcm.channels]), r.samples.push_back(pcm.samples[k * pcm.channels + pcm.channels - 1]);
            const auto& h = it->header;
            auto tag = [&](std::uint8_t t, int def) { return int(h.tag(t).value_or(std::uint32_t(def))); };
            Layer L;
            L.pan = tag(0x0C, 64), L.vol = tag(0x0E, 0x7F), L.fine = std::int16_t(tag(0x10, 0)), L.bendRange = tag(0x0A, 0) * 100;
            L.lev = curve(i);
            L.bend = reinterpret_cast<const std::int8_t*>(curve(8 + i));
            std::optional<std::pair<std::uint32_t, std::uint32_t>> loop;
            if (h.loopStart && h.loopEnd) loop = std::pair{*h.loopStart, *h.loopEnd + 1};
            L.l = mixer.play(l, 0.0f, true, loop), L.r = mixer.play(r, 0.0f, true, loop);
            mixer.setPan(L.l, -1.0f), mixer.setPan(L.r, 1.0f);
            layers.push_back(L);
        }
        master = vol << 16, ctrl = ctrlTarget = 0, amb = ambTarget = ambStep = 0, ambState = 1;
        crowdOn = true;
        crowdEvent(crd.byte6);
    }
    void crowdEvent(int e) {
        // SNDcrowdevent 0x49D000: record e (CRD 0x28 + 16e): when its peak (u16 +6) is above the ambience, rise by
        // u16 +4 (capped at the peak) at u32 +8 per tick (state 0); byte +1 >= 0 would also start that bank slot
        // (0xFF in every CROWD.CRD record).
        if (!crowdOn) return;
        const auto& recs = data.crowdCrd->records;
        auto it = std::ranges::find(recs, std::uint8_t(e), &formats::CrdRecord::index);
        if (e < 0 || e > 15 || it == recs.end()) return; // record byte 0 == 0: error -8, nothing happens
        const auto& r = it->values;
        std::int32_t peak = std::int32_t(r[1]) << 16;
        if (peak > amb) {
            ambTarget = std::min(amb + (std::int32_t(r[0]) << 16), peak);
            ambEvent = e;
            ambStep = std::int32_t(r[2] | std::uint32_t(r[3]) << 16);
            ambState = 0;
        }
    }
    void ambience() {
        // 0x49D540: 0 rise to the event target, then fall to group 1 (a + random(b)) over record u32 +0xC * 33 >> 16
        // ticks; 1 fall, then rise to group 2 over c + random(d) ticks; 2 rise / 3 fall alternate group 1 / group 2.
        const auto& p = data.crowdCrd->params;
        auto pick = [&](const formats::CrdParams& g) { return std::clamp(int(g.a) + sndRandom(int(g.b)), 0, 0x1FF) << 16; };
        auto ticks = [&](const formats::CrdParams& g) { return std::max(1, int(g.c) + sndRandom(int(g.d))); };
        if (ambState == 0 || ambState == 2) {
            amb += ambStep;
            if (amb < ambTarget) return;
            amb = ambTarget;
            ambTarget = pick(p[0]);
            if (ambState == 0) {
                const auto& r = std::ranges::find(data.crowdCrd->records, std::uint8_t(ambEvent), &formats::CrdRecord::index)->values;
                int n = int((std::int64_t(r[4] | std::uint32_t(r[5]) << 16) * 33) >> 16);
                ambStep = std::max(1, (ambTarget >= amb ? 0x10000 : amb - ambTarget) / std::max(1, n));
                ambState = 1;
            } else {
                ambStep = (amb - ambTarget) / ticks(p[0]);
                ambState = 3;
            }
        } else {
            amb -= ambStep;
            if (amb > ambTarget) return;
            amb = ambTarget;
            ambTarget = pick(p[1]);
            ambStep = (ambTarget - amb) / ticks(p[1]);
            ambState = 2;
        }
    }
    void crowdService() {
        // 0x49D45C: controller slew, ambience 0x49D540, loop levels 0x49D860 (level = curve * master >> 23 via
        // SNDvoicevol 0x52A030; bend byte via 0x52A160 -> 0x54FE30: cents = fine + (bend - 64) * range >> 6).
        if (!crowdOn) return;
        if (ctrl > ctrlTarget) ctrl = std::max(ctrlTarget, ctrl - 4);
        else if (ctrl < ctrlTarget) ctrl = std::min(ctrlTarget, ctrl + 4);
        ambience();
        int w = int(data.crowdCrd->byte7) * 512 / 100;
        int c = std::clamp(((amb >> 16) * (512 - w) + ctrl * w) >> 9, 0, 511);
        for (auto& L : layers) {
            L.lastLev = L.lev ? int((std::int64_t(L.lev[c]) * master) >> 23) : 0;
            int bend = L.bend ? L.bend[c] : 64;
            if (bend != L.lastBend && L.bendRange) {
                float ratio = float(pitchRate(L.fine + ((bend - 64) * L.bendRange >> 6))) / 4096.0f;
                mixer.setPitch(L.l, ratio), mixer.setPitch(L.r, ratio);
            }
            L.lastBend = bend;
        }
    }
    void crowdGains() {
        // Voice level = lev * patch volume / 127 (0x54FFD0), linear balance by patch pan (0x55C170).
        for (auto& L : layers) {
            int level = L.lastLev * L.vol / 127;
            int l = level, r = level;
            if (L.pan < 64) r = L.pan * level >> 6;
            else if (L.pan > 64) l = (127 - L.pan) * level >> 6;
            mixer.setGain(L.l, float(l) / 127.0f), mixer.setGain(L.r, float(r) / 127.0f);
        }
    }

    void apply(const Entry& e) {
        switch (e.cue) {
        case Cue::Speech: if (!e.cancelled) startSpeech(e); break;
        case Cue::SpeechStop: if (speech) mixer.stop(speech); speech = 0; break;
        case Cue::CrowdStart: crowdStart(e.value); break;
        case Cue::Crowd: ctrlTarget = e.value * 511 / 100; break; // 0x432FE0 -> SNDcrowdcontrol 0x49D12C
        case Cue::CrowdEvent: crowdEvent(e.value); break;
        case Cue::CrowdVolume: if (crowdOn) master = e.value << 16; break; // SNDcrowdvol 0x49D3AA (state 2: at once)
        case Cue::SpeechVolume:
            speechGain = float(e.value) / 127.0f; // 0x49E5E0 on the commentary stream
            if (speech) mixer.setGain(speech, speechGain);
            break;
        case Cue::Sfx:
        case Cue::Whistle:
            playSfx(e);
            break;
        case Cue::ChantStart:
        case Cue::ChantVolume:
        case Cue::ChantStop:
        case Cue::CrowdSeq:
        case Cue::CrowdSeqVolume:
            chantQ.push_back(e);
            break;
        }
    }

    void tick(std::uint32_t frame) {
        seqTicks(sndTick(frame) + 1);
        crowdGains();
    }
};

Player::Player(Mixer& mixer, const AudioData& data) : impl_(std::make_unique<Impl>(mixer, data)) {}
Player::~Player() = default;

void Player::advance(const std::vector<Entry>& tl, std::uint32_t frame) {
    auto& m = *impl_;
    m.handled.resize(tl.size());
    for (std::size_t i = m.low; i < tl.size(); ++i) {
        if (m.handled[i] || tl[i].frame > frame) continue;
        m.handled[i] = true;
        try {
            m.apply(tl[i]);
        } catch (const std::exception&) {
            // Stub / damaged sample data (e.g. the RIP version's .STR stubs): that cue stays silent.
        }
    }
    while (m.low < tl.size() && m.handled[m.low]) ++m.low;
    m.tick(frame);
}

formats::Pcm renderOffline(const AudioData& data, const std::vector<Entry>& tl, std::uint32_t endFrame, std::uint32_t rate) {
    Mixer mixer(rate);
    formats::Pcm out{rate, 2, {}};
    out.samples.reserve(std::size_t(endFrame) * rate / kFps * 2 + 2);
    {
        Player player(mixer, data);
        std::vector<std::int16_t> buf;
        std::uint64_t done = 0;
        for (std::uint32_t f = 0; f < endFrame; ++f) {
            player.advance(tl, f);
            std::uint64_t upTo = std::uint64_t(f + 1) * rate / kFps;
            buf.assign(std::size_t(upTo - done) * 2, 0);
            mixer.render(buf);
            out.samples.insert(out.samples.end(), buf.begin(), buf.end());
            done = upTo;
        }
    }
    return out;
}

} // namespace f99::audio::match
