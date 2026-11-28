#pragma once
// settings.ini [graphics] <-> renderer / window: the start-up mapping and the in-game graphics pages (ui::GraphicsHost).
#include "f99/config/settings.hpp"
#include "f99/platform/window.hpp"
#include "f99/renderer/renderer.hpp"
#include "f99/ui/frontend.hpp"

namespace f99::app {

// Every [graphics] key the renderer reads -> RenderSettings (the enums of the lit keys share their order).
void applyGraphics(const config::GraphicsSettings& g, render::RenderSettings& s);
// The lit-pipeline keys only (`--gfx KEY=VALUE` overrides).
void applyLit(const config::GraphicsSettings& g, render::RenderSettings& s);

// The game's graphics pages over a live renderer and window: apply() saves settings.ini (fresh load, [graphics]
// replaced, atomic save) and changes the renderer, the swapchain pacing and the window at once.
class GraphicsApply final : public ui::GraphicsHost {
public:
    GraphicsApply(render::Renderer& r, platform::Window& w) : r_(r), w_(w) {}
    config::GraphicsSettings graphics() override;
    Caps caps() override;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> resolutions() override;
    void apply(const config::GraphicsSettings& g) override;

private:
    render::Renderer& r_;
    platform::Window& w_;
};

} // namespace f99::app
