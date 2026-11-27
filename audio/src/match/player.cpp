// Timeline -> f99_audio voices (see match_audio.hpp). Commentary fragments stream from the .STR
// files; SFX/whistles are decoded BNK patches; the crowd is the CROWD.BNK loops weighted by the
// CROWD.CRD curves at the SNDcrowdcontrol level (0..511) plus SNDcrowdevent swells; chants are CHANTS banks
// played by the CHANT.EAM MIDx sequence on the 100 Hz SND sequencer (0x49BCF8).
#include "f99/audio/match_audio.hpp"
#include "f99/audio/mixer.hpp"
#include "f99/formats/midx.hpp"
#include <algorithm>
#include <fstream>
#include <map>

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

    // chants: one MIDx sequence per ChantStart (seq slot 0x66D61C), stepped per SND tick
    // Chant banks hold one recording in programs 0 and 1 with patch pan (PT tag 0x0C) 0 / 127: the sequence's
    // two notes 2 ticks apart give a hard-left / hard-right pair.
    struct Patch { formats::Pcm pcm; std::optional<std::pair<std::uint32_t, std::uint32_t>> loop; float pan = 0; }; // loop [start, end)
    using ChantBank = std::array<std::optional<Patch>, 2>; // bank programs 0 / 1
    struct Seq {
        int id = 0;
        std::shared_ptr<const ChantBank> slots;
        SeqVolume vol;
        std::size_t next = 0;      // next MIDx event
        std::uint32_t ticks = 0;   // sequencer ticks run
        std::array<std::uint8_t, 16> program{}, chanVol{};
        struct Voice { SoundId id; int ch; int vel; };
        std::vector<Voice> voices;
        bool ended = false;
    };
    std::optional<formats::Midx> eam;
    std::vector<std::uint32_t> eamAt;   // event times: each MIDx delta is the wait after its event (0x49BD7D)
    std::vector<Entry> chantQ;          // chant cues not yet reached by the sequencer clock
    std::vector<Seq> seqs;
    std::map<std::string, std::shared_ptr<const ChantBank>> chantCache;
    std::uint32_t sndLast = 0;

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

    std::shared_ptr<const ChantBank> chantBank(const std::string& name) {
        if (auto it = chantCache.find(name); it != chantCache.end()) return it->second;
        auto slots = std::make_shared<ChantBank>();
        std::string up = name + ".BNK";
        std::ranges::transform(up, up.begin(), [](unsigned char c) { return char(std::toupper(c)); });
        std::ifstream f(data.chantDir / up, std::ios::binary);
        if (f) {
            std::vector<std::uint8_t> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            for (const auto& s : formats::Bnk::parse(b).sounds) {
                if (s.slot >= 2) continue;
                Patch p{formats::Bnk::decode(b, s), {}, (float(s.header.tag(0x0C).value_or(64)) - 64.0f) / 63.5f};
                if (s.header.loopStart && s.header.loopEnd) p.loop = std::pair{*s.header.loopStart, *s.header.loopEnd + 1};
                (*slots)[s.slot] = std::move(p);
            }
        }
        return chantCache.emplace(name, std::move(slots)).first->second;
    }

    void stopSeq(Seq& s) {
        for (auto& v : s.voices) mixer.stop(v.id);
        s.voices.clear();
        s.ended = true;
    }
    float voiceGain(const Seq& s, const Seq::Voice& v) const {
        // vol = channel volume * seq volume / 127 (0x49BC33); level = vol * (patch volume tag 0x0E = 127 * velocity
        // / 127) * envelope (default table 0x593500: 127) * master 0x681AE5 (127) / 127^3 (0x54FFD0); the software
        // mixer scales samples linearly by the panned level / 127 (0x55C170 balance, 0x552DDE: level * 1/127).
        int vol = s.chanVol[std::size_t(v.ch)] * std::max(0, s.vol.level()) / 127;
        int level = vol * (127 * v.vel / 127) * 127 * 127 / 0x1F417F;
        return float(level) / 127.0f;
    }
    void seqTick(Seq& s) {
        // 0x49BCF8: volume step first (stops the sequence below 0), then every event due this tick.
        if (s.ended) return;
        if (eam && s.next >= eam->events.size()) { stopSeq(s); return; } // next is F0 2F (peek at 0x49BD5E)
        if (s.vol.step && !s.vol.tick()) { stopSeq(s); return; }
        while (eam && s.next < eam->events.size() && eamAt[s.next] <= s.ticks) {
            const auto& e = eam->events[s.next++];
            int ch = e.status & 15, kind = e.status & 0xF0;
            if (e.status == 0xFF) continue; // F8 markers: waits only
            if (kind == 0xC0) s.program[std::size_t(ch)] = e.data1;
            else if (kind == 0xB0 && e.data1 == 7) s.chanVol[std::size_t(ch)] = e.data2;
            else if (kind == 0x80 || (kind == 0x90 && !e.data2)) {
                std::erase_if(s.voices, [&](auto& v) { if (v.ch != ch) return false; mixer.stop(v.id); return true; });
            } else if (kind == 0x90) { // note 0x3C = the patch's own pitch
                auto p = s.program[std::size_t(ch)];
                if (p < 2 && (*s.slots)[p]) {
                    const auto& patch = *(*s.slots)[p];
                    Seq::Voice v{0, ch, e.data2};
                    v.id = mixer.play(patch.pcm, voiceGain(s, v), patch.loop.has_value(), patch.loop);
                    mixer.setPan(v.id, patch.pan);
                    s.voices.push_back(v);
                }
            }
        }
        ++s.ticks;
        for (const auto& v : s.voices) mixer.setGain(v.id, voiceGain(s, v));
    }
    void chantCue(const Entry& e) {
        if (e.cue == Cue::ChantStart) {
            if (!eam && data.chantEam) {
                eam = formats::Midx::parse(*data.chantEam);
                std::uint32_t prev = 0;
                for (const auto& ev : eam->events) eamAt.push_back(prev), prev = ev.tick;
            }
            Seq s;
            s.id = e.chant;
            s.slots = chantBank(e.name);
            seqs.push_back(std::move(s));
            return;
        }
        auto it = std::ranges::find_if(seqs, [&](auto& s) { return s.id == e.chant; });
        if (it == seqs.end()) return;
        if (e.cue == Cue::ChantVolume) it->vol.autovol(std::int32_t(e.frames), e.value);
        else { stopSeq(*it); seqs.erase(it); }
    }
    void chantTicks(std::uint32_t now) {
        for (; sndLast < now; ++sndLast) {
            for (const auto& e : chantQ) if (e.tick <= sndLast) chantCue(e);
            std::erase_if(chantQ, [&](auto& e) { return e.tick <= sndLast; });
            for (auto& s : seqs) seqTick(s);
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
        chantTicks(sndTick(frame) + 1);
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
