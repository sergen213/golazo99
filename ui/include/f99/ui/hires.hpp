#pragma once
// Enhanced presentation: the 640x480 draw list composited at (640 * scale) x (480 * scale). Same painter's
// order and blend rules as composite() (straight alpha, and the exe's premultiplied rule for 0x2A-palette
// shapes), but every bitmap is upscaled with Lanczos-3 on premultiplied alpha and every glyph's coverage is
// resampled and re-sharpened, so art and text are smooth at output resolution instead of chunky pixels.
// Upscaled bitmaps are cached by content (bitmaps are rebuilt every frame by the screens, and video frames
// change in place), and an unchanged draw list is detected so static menus cost nothing.
#include "f99/ui/ui.hpp"

#include <cstdint>
#include <memory>
#include <vector>

namespace f99::ui {

class HiResCompositor {
public:
    HiResCompositor();
    ~HiResCompositor();
    // RGBA8, (640 * scale) x (480 * scale), scale 1..4. Returns nullptr when `cmds`, `scale` and `transparent`
    // produce the same image as the previous call (the caller keeps using its previous result). `transparent`: as
    // composite().
    const std::vector<std::uint8_t>* compose(const std::vector<DrawCommand>& cmds, int scale, bool transparent = false);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Lanczos-3 upscale of a premultiplied RGBA8 image by an integer factor (exposed for tests).
std::vector<std::uint8_t> lanczosUpscale(const std::uint8_t* rgba, int w, int h, int scale);

} // namespace f99::ui
