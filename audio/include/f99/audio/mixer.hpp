#pragma once
// OpenAL-soft playback: one-shot sounds from decoded PCM and SCHl streams (music, commentary)
// refilled block-by-block by a background thread. One Mixer per process (it owns the current
// OpenAL context).
#include "f99/formats/schl.hpp"
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <thread>
#include <vector>

namespace f99::audio {

using SoundId = std::uint32_t;

class Mixer {
public:
    // Opens the default output device. With `loopbackRate` an OpenAL-soft loopback device is used
    // instead (no hardware; output is pulled with render()), e.g. for tests and offline mixing.
    explicit Mixer(std::optional<std::uint32_t> loopbackRate = std::nullopt);
    ~Mixer();
    Mixer(const Mixer&) = delete;
    Mixer& operator=(const Mixer&) = delete;

    // `loopRange` [start, end) in sample frames (AL_SOFT_loop_points), used with `loop`.
    SoundId play(const formats::Pcm& pcm, float gain = 1.0f, bool loop = false,
                 std::optional<std::pair<std::uint32_t, std::uint32_t>> loopRange = std::nullopt);
    // Streams `s` from `file` (kept alive by the mixer while playing).
    SoundId stream(std::shared_ptr<const std::vector<std::uint8_t>> file, const formats::SchlStream& s, float gain = 1.0f, bool loop = false);
    void stop(SoundId id);
    [[nodiscard]] bool playing(SoundId id) const;
    void setGain(SoundId id, float gain);
    // Mono voices: -1 left .. 1 right (listener-relative source position).
    void setPan(SoundId id, float pan);
    // Playback rate multiplier (AL_PITCH).
    void setPitch(SoundId id, float ratio);
    void setMasterGain(float gain);
    // Pauses every playing voice (the in-match menu); false resumes exactly those. Voices started meanwhile play.
    void pauseAll(bool pause);
    // Loopback devices only: refills streams and renders interleaved stereo output.
    void render(std::span<std::int16_t> stereo);

private:
    struct Voice;
    void pumpLocked();
    void refill(Voice& v, unsigned buffer);

    void* device_ = nullptr;  // ALCdevice*
    void* context_ = nullptr; // ALCcontext*
    bool loopback_ = false;
    mutable std::mutex mu_;
    std::vector<std::unique_ptr<Voice>> voices_;
    SoundId nextId_ = 1;
    std::jthread pump_; // last member: stops before the rest is destroyed
};

} // namespace f99::audio
