#pragma once
// Front-end music jukebox and menu sounds (ui::AudioSink) on an f99_audio Mixer.
//  Music 0x4335E4/0x433794/0x4336EC/0x433820: up to 10 DATA/AUDIO/MUSC/*.ASF in directory order, played in
//  shuffled rounds (rand 0x49715C, a round never starts with the last track), next track when one ends.
//  music("") = fade out over 500 ms then stop (hook 0x4ADFAC -> 0x4338F8(500)); music("title") = resume with a
//  599 ms ramp (hook 0x4ADF98 -> 0x433974(0x257, 100)); music("loop") = FE loop entry 0x433974(0x2BC, 100).
//  Sounds 0x4AE0A8/0x433B90: FESFX n plays GAME00.BNK patch 80 + n (table 0x587938) at the menu SFX volume; the
//  same patch again within 20 timer ticks (200 ms) is dropped (0x433BA8). The per-frame queue 0x4AE054 is ui::FrontEnd's.
#include "f99/audio/mixer.hpp"
#include "f99/audio/rand.hpp"
#include "f99/formats/bnk.hpp"
#include "f99/gameplay/game.hpp"
#include "f99/ui/frontend.hpp"

#include <filesystem>
#include <map>

namespace f99::app {

class FrontEndAudio : public ui::AudioSink {
public:
    FrontEndAudio(audio::Mixer& mixer, const std::filesystem::path& gameDir, gameplay::Game& game);
    void sfx(int fesfx) override;
    void music(std::string_view track) override;
    // FE video sound: the MAD's SCHl stream (0x4B0FB0 -> 0x49E2FC, no volume argument: full gain [inferred]).
    void videoAudio(std::shared_ptr<const std::vector<std::uint8_t>> file, const formats::SchlStream* stream) override;
    void update(std::uint32_t ms); // fades and the next track (0x433820, polled every frame)
    // The match opens its own Mixer (one OpenAL context per process): detach before, attach after. The jukebox
    // order / RNG state is kept, as the exe's is across a match.
    void attach(audio::Mixer* mixer);

    [[nodiscard]] const std::vector<std::filesystem::path>& tracks() const { return tracks_; }
    int nextTrack(); // 0x433794 + 0x4336EC bookkeeping: index into tracks()
    // The one 0x49715C stream (0x586860..0x586874) shared with the match audio: handed to the match at kick-off and
    // taken back after it.
    [[nodiscard]] const audio::Rand49715c::State& randState() const { return rand_.state(); }
    void setRandState(const audio::Rand49715c::State& s) { rand_ = audio::Rand49715c(s); }

private:
    void start(int fadeMs);
    audio::Mixer* mixer_;
    gameplay::Game& game_;
    audio::Rand49715c rand_;
    std::vector<std::filesystem::path> tracks_;
    std::vector<int> order_;          // 0x62C02C
    int left_ = 0, last_ = 0;         // 0x62C028, 0x62C024
    audio::SoundId voice_ = 0, video_ = 0;
    int state_ = 2;                   // 0x62C018: 0 playing, 1 fading out, 2 stopped
    float gain_ = 0, target_ = 0, step_ = 0; // gain per ms while fading
    int stopIn_ = 0;                          // ms until a fade-out stops the stream
    std::uint64_t clockMs_ = 0, guardUntil_ = 0; // timer 0x65FAA4 (100 Hz, 0x45D510(100) from 0x435A95) in ms; 0x62C1B4
    int lastPatch_ = -1;                         // 0x62C1B8
    std::shared_ptr<const std::vector<std::uint8_t>> bank_;
    std::optional<formats::Bnk> bnk_;
    std::map<int, formats::Pcm> pcm_;
};

} // namespace f99::app
