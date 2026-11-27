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

struct Player::Impl {
    Mixer& mixer;
    const AudioData& data;
    std::vector<bool> handled;
    std::size_t low = 0;
    SoundId speech = 0;
    std::uint32_t speechUntil = 0;
    std::vector<SoundId> layers;          // per CRD bank slot
    int base = 0;                         // controller 0..511 from the last Crowd cue
    std::int32_t boost = 0, decay = 0;    // SNDcrowdevent swell (controller units, 16.16)
    float duck = 1, duckTarget = 1, duckStep = 0;
    std::map<std::pair<int, int>, formats::Pcm> cache;
    std::uint32_t last = 0;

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
    std::vector<Entry> chantQ;          // sequencer cues not yet reached by the SND clock
    std::vector<Seq> seqs;
    std::map<std::string, std::shared_ptr<const Bank>> chantCache;
    std::uint32_t sndLast = 0;
    int nextCrowdSeq = -1;

    Impl(Mixer& m, const AudioData& d) : mixer(m), data(d) {
        if (!d.crowdBank || !d.crowdCrd || !d.crowdBnk) return;
        for (auto slot : d.crowdCrd->bankSlots) {
            if (slot == 0xFF) continue;
            auto it = std::find_if(d.crowdBank->sounds.begin(), d.crowdBank->sounds.end(), [&](auto& s) { return s.slot == slot; });
            if (it == d.crowdBank->sounds.end()) continue;
            layers.push_back(mixer.play(formats::Bnk::decode(*d.crowdBnk, *it), 0.0f, true));
        }
    }
    ~Impl() {
        for (auto id : layers) mixer.stop(id);
        if (speech) mixer.stop(speech);
        for (auto& s : seqs) stopSeq(s);
    }

    const formats::Pcm* patch(int bank, int slot) {
        auto key = std::pair{bank, slot};
        if (auto it = cache.find(key); it != cache.end()) return &it->second;
        const auto& bnk = bank ? data.plrsBnk : data.gameBnk;
        const auto& bytes = bank ? data.plrs : data.game;
        if (!bnk || !bytes) return nullptr;
        auto s = std::find_if(bnk->sounds.begin(), bnk->sounds.end(), [&](auto& x) { return int(x.slot) == slot; });
        if (s == bnk->sounds.end()) return nullptr;
        return &cache.emplace(key, formats::Bnk::decode(*bytes, *s)).first->second;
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
                    // pitch in cents = tag 0x10 - (root key tag 0x07 - key) * 100 (0x529733) [equal-tempered rate inferred]
                    float ratio = std::exp2(float(patch.fine - (patch.root - e.data1) * 100) / 1200.0f);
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
                s.id = nextCrowdSeq--, s.slots = cmidi, s.track = &it->second;
                s.vol.autovol(std::int32_t(e.frames), e.value); // 0x432E09: SNDseqautovol(0x10 ticks) from volume 0
            }
            seqs.push_back(std::move(s));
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
        speech = mixer.stream(*file, formats::parseSchl(**file, off), 1.0f);
        speechUntil = e.frame + e.frames;
    }

    void crowdGains() {
        if (layers.empty()) return;
        int c = std::clamp(std::max(base, boost >> 16), 0, 511);
        for (std::size_t i = 0; i < layers.size(); ++i) {
            const auto& t = data.crowdCrd->tables;
            float v = i < t.size() ? float(t[i][std::size_t(c)]) / 127.0f : 0.0f; // curve i = layer i volume [inferred]
            mixer.setGain(layers[i], v * duck);
        }
    }

    void apply(const Entry& e) {
        switch (e.cue) {
        case Cue::Speech: if (!e.cancelled) startSpeech(e); break;
        case Cue::SpeechStop: if (speech) mixer.stop(speech); speech = 0; break;
        case Cue::Crowd: base = e.value * 511 / 100; break; // 0x432FE0
        case Cue::CrowdEvent:
            // SNDcrowdevent 0x49D000: swell to min(level + rise, peak), then decay; optional sample.
            if (data.crowdCrd && e.value >= 0 && e.value < 16 && std::size_t(e.value) < data.crowdCrd->records.size()) {
                const auto& r = data.crowdCrd->records[std::size_t(e.value)].values;
                std::int32_t cur = std::max(base << 16, boost), peak = std::int32_t(r[1]) << 16;
                if (cur < peak) boost = std::min(cur + (std::int32_t(r[0]) << 16), peak);
                decay = std::int32_t(r[2] | std::uint32_t(r[3]) << 16);
            }
            break;
        case Cue::Duck:
            duckTarget = 1.0f - float(e.value) / 100.0f;
            duckStep = (duckTarget - duck) / float(std::max<std::uint32_t>(1, e.frames));
            break;
        case Cue::Sfx:
        case Cue::Whistle:
            if (auto* p = patch(e.cue == Cue::Whistle ? 0 : e.bank, e.value)) mixer.play(*p, e.gain);
            break;
        case Cue::ChantStart:
        case Cue::ChantVolume:
        case Cue::ChantStop:
        case Cue::CrowdSeq:
            chantQ.push_back(e);
            break;
        }
    }

    void tick(std::uint32_t frame) {
        for (; last < frame; ++last) {
            boost = std::max(0, boost - decay * 100 / int(kFps)); // decay per 100 Hz tick
            bool talking = speech && last < speechUntil;
            float tgt = talking ? duckTarget : 1.0f;
            float step = talking ? duckStep : (1.0f - duckTarget) / 0x5A; // 0x5A frames back up
            if (duck < tgt) duck = std::min(tgt, duck + std::abs(step));
            else if (duck > tgt) duck = std::max(tgt, duck - std::abs(step));
        }
        crowdGains();
        seqTicks(sndTick(frame) + 1);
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
        m.apply(tl[i]);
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
