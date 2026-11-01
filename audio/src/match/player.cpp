// Timeline -> f99_audio voices (see match_audio.hpp). Commentary fragments stream from the .STR
// files; SFX/whistles are decoded BNK patches; the crowd is the CROWD.BNK loops weighted by the
// CROWD.CRD curves at the SNDcrowdcontrol level (0..511) plus SNDcrowdevent swells.
#include "f99/audio/match_audio.hpp"
#include "f99/audio/mixer.hpp"
#include <algorithm>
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
