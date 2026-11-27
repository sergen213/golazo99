#pragma once
// Front-end video player behind the video object (objecttype 18, class 0x4AFA44): the exe's play / stop /
// update callbacks 0x43D944 / 0x43DB68 / 0x43DBD0 registered by 0x43AB10 via 0x4AFD20. docs/FRONTEND.md.
#include "f99/formats/fsh.hpp"
#include "f99/formats/mad.hpp"

#include <filesystem>
#include <memory>
#include <utility>
#include <vector>

namespace f99::ui {

class VideoPlayer {
public:
    // 0x43D944 + 0x43D998: opens video `id` (table 0x57EC90) for an object at (objX, objY); ok() is false when the
    // file is missing or this build cannot decode MAD frames (the exe's play then fails and the status stays 0).
    VideoPlayer(const std::filesystem::path& gameRoot, int id, int objX, int objY, bool repeat);
    [[nodiscard]] bool ok() const { return ok_; }
    // 0x43DBD0 per frame: advances the video clock, shows the newest frame due, loops (REPEAT or id 23) or ends.
    void tick(std::uint32_t ms);
    [[nodiscard]] bool playing() const { return playing_; }
    [[nodiscard]] bool restarted() { return std::exchange(restarted_, false); } // looped: audio starts again
    [[nodiscard]] bool hasFrame() const { return shown_ >= 0; }
    [[nodiscard]] const std::shared_ptr<formats::FshBitmap>& frame() const { return out_; }
    [[nodiscard]] int x() const { return x_; }
    [[nodiscard]] int y() const { return y_; }
    [[nodiscard]] const std::shared_ptr<const std::vector<std::uint8_t>>& file() const { return file_; }
    [[nodiscard]] const formats::Mad& mad() const { return mad_; }

private:
    void restart();
    std::shared_ptr<const std::vector<std::uint8_t>> file_;
    formats::Mad mad_;
    std::unique_ptr<formats::MadVideoDecoder> dec_;
    formats::VideoFrame cur_;
    std::shared_ptr<formats::FshBitmap> out_ = std::make_shared<formats::FshBitmap>();
    std::uint32_t step_ = 0;       // 0x62FF28: frame time, 16.16 ms (key frame header +0xC)
    std::uint64_t endMs_ = 0;      // frames and audio both done (0x43DE78 / SNDSTRM status 3)
    std::uint64_t t_ = 0;          // video clock in ms (0x43E120)
    int decoded_ = -1, shown_ = -1;
    int x_ = 0, y_ = 0;
    bool repeat_ = false, ok_ = false, playing_ = false, restarted_ = false;
};

} // namespace f99::ui
