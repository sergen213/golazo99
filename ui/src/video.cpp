#include "video.hpp"

#include "f99/file.hpp"
#include "f99/ui/ui.hpp"

#include <algorithm>
#include <array>

namespace f99::ui {

namespace {

#include "exe_tables.inc"

// Scale mode (0x43D848): the row of kVideoModes whose bound exceeds the CPU clock measured at start-up
// (0x587324 -> 0x57E7B0, a 32-bit Hz count); modes 1..3 draw 2x (0x4B1230), 3 interpolating (0x52EF6E/0x52EFCA).
// A modern CPU's clock wraps that count, so the native player fixes the 200 MHz..1 GHz row (mode 3), the
// fastest machines the game was built for.
constexpr std::uint32_t kMode = kVideoModes[3][2];
static_assert(kMode == 3);
constexpr int kCreditsVideo = 0x17; // id placed at the object (not centred) and always looped (0x43DA58, 0x43DC6E)

} // namespace

VideoPlayer::VideoPlayer(const std::filesystem::path& gameRoot, int id, int objX, int objY, bool repeat)
    : repeat_(repeat || id == kCreditsVideo) {
    if (id < 0 || id >= int(std::size(kVideoFiles)) || !formats::madVideoSupported()) return;
    auto p = findCaseInsensitive(gameRoot, kVideoFiles[id]);
    if (p.empty()) return;
    try {
        file_ = std::make_shared<const std::vector<std::uint8_t>>(readFile(p));
        mad_ = formats::Mad::parse(*file_);
    } catch (const std::exception&) {
        return;
    }
    // 0x43D998: frame time and size from the first key frame (+0xC u32 16.16 ms, +0x10/+0x12 width/height).
    const auto& f0 = mad_.frames.front();
    const auto* h = file_->data() + f0.offset;
    step_ = std::uint32_t(h[12] | h[13] << 8 | h[14] << 16 | std::uint32_t(h[15]) << 24);
    const int w = f0.width, hh = f0.height;
    if (id == kCreditsVideo) x_ = objX, y_ = objY; // object position (obj +0x8C/+0x90 -> 0x62D56C/0x62D570)
    else x_ = kVirtualWidth / 2 - w, y_ = kVirtualHeight / 2 - hh; // mode != 0: 2x picture centred (0x43DAB3)
    std::uint64_t audioMs = 0;
    if (mad_.audio && mad_.audio->header.sampleRate)
        audioMs = std::uint64_t(mad_.audio->header.numSamples) * 1000 / mad_.audio->header.sampleRate;
    endMs_ = std::max((std::uint64_t(mad_.frames.size()) * step_) >> 16, audioMs);
    if (step_ == 0 || endMs_ == 0) return;
    out_->width = std::uint16_t(w * 2), out_->height = std::uint16_t(hh * 2);
    out_->rgba.assign(std::size_t(out_->width) * out_->height * 4, 0);
    restart();
    ok_ = playing_ = true;
}

void VideoPlayer::restart() {
    dec_ = std::make_unique<formats::MadVideoDecoder>(*file_, mad_);
    t_ = 0, decoded_ = -1, shown_ = -1;
    restarted_ = true;
    tick(0);
}

void VideoPlayer::tick(std::uint32_t ms) {
    if (!dec_) return;
    t_ += ms;
    if (t_ >= endMs_) { // 0x43DC04: end of stream -> loop (REPEAT / credits) or stop with status 0
        if (repeat_) return restart();
        playing_ = false, dec_.reset();
        return;
    }
    // 0x43E34C: the newest decoded frame whose time (frame index * step, 16.16 ms) has come.
    const auto due = int(std::min<std::uint64_t>((t_ << 16) / std::max<std::uint32_t>(step_, 1), mad_.frames.size() - 1));
    while (decoded_ < due && dec_->next(cur_)) ++decoded_;
    if (decoded_ == shown_ || decoded_ < 0) return;
    shown_ = decoded_;
    // Mode 3 (0x4B1230): even rows: pixels doubled with the odd pixel the mean of its neighbours (0x52EF6E); odd rows:
    // mean of the even rows above and below (0x52EFCA); the last odd row is not written.
    const int w = cur_.width, h = cur_.height, ow = out_->width;
    auto* o = out_->rgba.data();
    auto src = [&](int x, int y) { return &cur_.rgba[(std::size_t(y) * w + std::size_t(std::min(x, w - 1))) * 4]; };
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const auto *a = src(x, y), *b = src(x + 1, y);
            auto* d = &o[(std::size_t(2 * y) * ow + 2 * x) * 4];
            for (int c = 0; c < 3; ++c) d[c] = a[c], d[4 + c] = std::uint8_t((a[c] + b[c]) >> 1);
            d[3] = d[7] = 255;
        }
    for (int y = 0; y + 1 < h; ++y) {
        const auto* a = &o[std::size_t(2 * y) * ow * 4];
        const auto* b = a + std::size_t(2) * ow * 4;
        auto* d = &o[std::size_t(2 * y + 1) * ow * 4];
        for (int i = 0; i < ow * 4; ++i) d[i] = (i & 3) == 3 ? 255 : std::uint8_t((a[i] + b[i]) >> 1);
    }
}

} // namespace f99::ui
