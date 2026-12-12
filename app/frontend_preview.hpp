#pragma once
// PLY1 player preview of TEAMEDIT / PLYREDIT (objecttype 19, class 0x517AD4, callbacks 0x405534 / 0x4057CC /
// 0x4058AC / 0x4059F0 registered by 0x48B960): one high-detail player in the edited kit, rendered with the
// match player renderer pieces and composited into the 640x480 front-end image inside the object's rect.
#include "f99/renderer/renderer.hpp"
#include "f99/ui/frontend.hpp"

#include <filesystem>
#include <memory>

namespace f99::app {

class PlayerPreviewRenderer {
public:
    explicit PlayerPreviewRenderer(const std::filesystem::path& gameDir);
    ~PlayerPreviewRenderer();
    // Advances the preview to FE clock `clockCs` (1/100 s) and blends it over `ui` inside p.rect.
    void draw(render::Renderer& r, const ui::PlayerPreview& p, std::uint32_t clockCs, render::Image& ui);
    void close(render::Renderer& r); // 0x4057CC: the next draw starts a new preview (yaw 0xA21C, clip at time 0)

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace f99::app
