#include "frontend_audio.hpp"

#include "f99/formats/schl.hpp"
#include "f99/gameplay/options.hpp"
#include "f99/log.hpp"

#include <algorithm>
#include <fstream>

namespace f99::app {

namespace {
std::shared_ptr<const std::vector<std::uint8_t>> readAll(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return nullptr;
    return std::make_shared<const std::vector<std::uint8_t>>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}
constexpr int kFadeOutMs = 500; // 0x43B004: 0x4338F8(500)
constexpr int kStopMs = 1000;   // 0x4338F8: stop at rate*ms/1000 + rate/2 ticks, i.e. 500 ms + 0.5 s
} // namespace

Rand49715c::Rand49715c(std::uint32_t seed) { // 0x4971C2
    const std::uint32_t k[6] = {0xF22D0E56, 0x96041893, 0x3DF3B646, 0x40DDE76D, 0x97327AE1, 0xD1A9FBE7};
    std::uint32_t a = seed;
    for (int i = 0; i < 6; ++i) s_[i] = a += k[i];
}

std::uint32_t Rand49715c::next() { // 0x49715C
    std::uint64_t t = std::uint64_t(s_[5]) + s_[4];
    std::uint32_t a = s_[4] = std::uint32_t(t);
    for (int i = 3; i >= 1; --i) t = std::uint64_t(a) + s_[i] + (t >> 32), a = s_[i] = std::uint32_t(t);
    t = std::uint64_t(a) + s_[0] + (t >> 32), a = std::uint32_t(t);
    if (++s_[5] == 0 && ++s_[4] == 0 && ++s_[3] == 0 && ++s_[2] == 0 && ++s_[1] == 0) ++a;
    return s_[0] = a;
}

FrontEndAudio::FrontEndAudio(audio::Mixer& mixer, const std::filesystem::path& gameDir, gameplay::Game& game)
    : mixer_(&mixer), game_(game), rand_(game.seed << 25) {
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(gameDir / "DATA/AUDIO/MUSC", ec)) { // "%s\\*.asf" 0x56DB5C
        auto ext = e.path().extension().string();
        std::ranges::transform(ext, ext.begin(), ::toupper);
        if (ext == ".ASF") tracks_.push_back(e.path());
    }
    std::ranges::sort(tracks_); // CD directory order (ISO 9660 sorts names)
    if (tracks_.size() > 10) tracks_.resize(10); // 0x433690: at most 10
    for (int i = 0; i < int(tracks_.size()); ++i) order_.push_back(i);
    bank_ = readAll(gameDir / "DATA/AUDIO/SFXS/GAME00.BNK"); // slot 0, 0x433D2C ("game00.bnk" 0x56DB84)
    if (bank_) bnk_ = formats::Bnk::parse(*bank_);
    else log::warn("front-end sounds: GAME00.BNK not found");
}

int FrontEndAudio::nextTrack() {
    const int n = int(order_.size());
    if (!n) return -1;
    if (left_ == 0) {
        do
            for (int i = 0; i < n; ++i) std::swap(order_[std::size_t(i)], order_[rand_.next() % std::uint32_t(n)]);
        while (n > 1 && last_ == order_[0]); // shortcut: n == 1 never leaves the exe's loop; guarded here
        left_ = n;
    }
    last_ = order_[std::size_t(n - left_--)];
    return last_;
}

void FrontEndAudio::attach(audio::Mixer* mixer) {
    if (mixer_ && state_ != 2) mixer_->stop(voice_);
    if (mixer_ && video_) mixer_->stop(video_);
    mixer_ = mixer, state_ = 2, video_ = 0, pcm_.clear();
}

void FrontEndAudio::start(int fadeMs) { // 0x433974
    if (!mixer_) return;
    target_ = game_.options[gameplay::opt::MusicVolume] / 100.0f; // 0x4354D0(4, 100): 100*vol[4]*127/10000, vol[4] = options +0x1A (0x44E5A4 kind 1 -> 0x43AF80)
    if (state_ == 2) {
        int t = nextTrack();
        if (t < 0) return;
        auto file = readAll(tracks_[std::size_t(t)]);
        if (!file) return;
        gain_ = 0; // 0x4336EC opens at volume 0, 0x49E7E0 ramps to the target
        voice_ = mixer_->stream(file, formats::parseSchl(*file, 0), 0.0f);
    }
    state_ = 0;
    step_ = (target_ - gain_) / float(std::max(1, fadeMs));
}

void FrontEndAudio::music(std::string_view track) {
    if (!track.empty()) return start(track == "loop" ? 0x2BC : 0x257);
    if (state_ != 0) return;
    state_ = 1, target_ = 0, step_ = -gain_ / kFadeOutMs, stopIn_ = kStopMs;
}

void FrontEndAudio::update(std::uint32_t ms) {
    clockMs_ += ms;
    if (state_ == 2 || !mixer_) return;
    gain_ = step_ > 0 ? std::min(target_, gain_ + step_ * float(ms)) : std::max(target_, gain_ + step_ * float(ms));
    mixer_->setGain(voice_, gain_);
    if (state_ == 1 && (stopIn_ -= int(ms)) <= 0) { mixer_->stop(voice_), state_ = 2; return; }
    if (state_ == 0 && !mixer_->playing(voice_)) { // 0x433820: stream finished -> next track at the current volume
        int t = nextTrack();
        if (auto file = t >= 0 ? readAll(tracks_[std::size_t(t)]) : nullptr) voice_ = mixer_->stream(file, formats::parseSchl(*file, 0), gain_);
        else state_ = 2;
    }
}

void FrontEndAudio::videoAudio(std::shared_ptr<const std::vector<std::uint8_t>> file, const formats::SchlStream* stream) {
    if (!mixer_) return;
    if (video_) mixer_->stop(video_), video_ = 0;
    if (stream) video_ = mixer_->stream(std::move(file), *stream, 1.0f);
}

void FrontEndAudio::sfx(int fesfx) { // 0x4AE0A8 -> 0x433B90 with patch 0x587938[fesfx] = 80 + fesfx
    if (!mixer_ || !bnk_ || fesfx < 0 || fesfx >= 7) return;
    const int patch = 80 + fesfx;
    const int vol = game_.options[gameplay::opt::MenuSfxVolume];
    if (vol <= 0 || (patch == lastPatch_ && clockMs_ < guardUntil_)) return; // 0x433B96..0x433BBB
    lastPatch_ = patch, guardUntil_ = clockMs_ + 20 * 10;                   // 0x433BC3: timer + 0x14
    auto it = pcm_.find(patch);
    if (it == pcm_.end()) {
        auto s = std::ranges::find_if(bnk_->sounds, [&](const auto& x) { return int(x.slot) == patch; });
        if (s == bnk_->sounds.end()) return;
        it = pcm_.emplace(patch, formats::Bnk::decode(*bank_, *s)).first;
    }
    mixer_->play(it->second, vol / 100.0f); // 0x433BF4: vol * 127 / 100
}

} // namespace f99::app
