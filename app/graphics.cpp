#include "graphics.hpp"

#include "f99/log.hpp"

#include <exception>

namespace f99::app {

void applyLit(const config::GraphicsSettings& g, render::RenderSettings& s) {
    s.upscaler = render::Upscaler(int(g.upscaler));
    s.sharpness = g.sharpness;
    s.frameGeneration = g.frameGeneration;
    s.ao = render::AmbientOcclusion(int(g.ao));
    s.contactShadows = g.contactShadows;
    s.rtShadows = g.rtShadows;
    s.gi = render::GlobalIllumination(int(g.gi));
    s.bloom = g.bloom;
    s.autoExposure = g.autoExposure;
    s.tonemapper = render::Tonemapper(int(g.tonemapper));
    s.hdrOutput = g.hdrOutput;
    s.hdrPeakNits = float(g.hdrPeakNits), s.hdrPaperWhiteNits = float(g.hdrPaperWhiteNits);
    s.filmGrain = g.filmGrain, s.vignette = g.vignette, s.chromaticAberration = g.chromaticAberration;
    s.depthOfField = g.depthOfField, s.motionBlur = g.motionBlur;
}

void applyGraphics(const config::GraphicsSettings& g, render::RenderSettings& s) {
    s.mode = g.presentation == config::Presentation::Enhanced ? render::PresentMode::Enhanced : render::PresentMode::Original;
    s.aspect = g.aspect == config::Aspect::R4x3 ? render::Aspect::Pillarbox4x3 : render::Aspect::Widescreen;
    s.msaa = g.msaa > 1;
    s.msaaSamples = g.msaa;
    s.filter = g.filter == config::TextureFilter::Nearest    ? render::TextureFilter::Nearest
               : g.filter == config::TextureFilter::Bilinear ? render::TextureFilter::Bilinear
                                                              : render::TextureFilter::Trilinear;
    s.anisotropy = g.filter == config::TextureFilter::Anisotropic ? g.anisotropy : 1;
    s.renderScale = g.renderScale;
    s.postAA = g.postAA == config::PostAA::Fxaa ? render::PostAA::Fxaa : render::PostAA::None;
    s.shadows = g.shadows;
    s.shadowMapSize = g.shadowResolution;
    s.hudScale = float(g.hudScale) / 100.0f;
    s.hudAnchor = g.hudAnchor;
    s.uiUpscale = g.uiUpscale;
    s.outputFilter = render::OutputFilter(int(g.outputFilter));
    applyLit(g, s);
}

config::GraphicsSettings GraphicsApply::graphics() {
    config::GraphicsSettings g;
    try {
        g = config::load(config::defaultPath()).settings.graphics;
    } catch (const std::exception& e) {
        log::warn("settings: {}", e.what());
    }
    // The presentation actually running (--mode overrides the file).
    g.presentation = r_.settings().mode == render::PresentMode::Enhanced ? config::Presentation::Enhanced : config::Presentation::Original;
    return g;
}

ui::GraphicsHost::Caps GraphicsApply::caps() {
    const render::RenderCaps c = r_.caps();
    return {c.rayQuery, c.hdrOutput};
}

std::vector<std::pair<std::uint32_t, std::uint32_t>> GraphicsApply::resolutions() {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> out;
    for (auto [w, h] : w_.displayModes()) out.emplace_back(std::uint32_t(w), std::uint32_t(h));
    return out;
}

void GraphicsApply::apply(const config::GraphicsSettings& g) {
    const config::GraphicsSettings old = graphics();
    try { // fresh load: the launcher (or another key) may have changed the file meanwhile
        const auto path = config::defaultPath();
        auto file = config::load(path).settings;
        file.graphics = g;
        config::save(path, file);
    } catch (const std::exception& e) {
        log::warn("settings: not saved: {}", e.what());
    }
    render::RenderSettings s = r_.settings();
    applyGraphics(g, s);
    r_.setSettings(s);
    if (g.vsync != old.vsync || g.fpsLimit != old.fpsLimit) r_.setPresentMode(g.vsync, g.fpsLimit);
    if (g.window != old.window || g.width != old.width || g.height != old.height) {
        // 0x0: the desktop mode in fullscreen, 1280x960 in a window (config::GraphicsSettings)
        const bool windowed = g.window == config::WindowMode::Windowed;
        const int w = g.width ? int(g.width) : windowed ? 1280 : 0, h = g.height ? int(g.height) : windowed ? 960 : 0;
        try {
            w_.setMode(platform::Window::Mode(int(g.window)), w, h);
        } catch (const std::exception& e) {
            log::warn("window: {}", e.what());
        }
    }
}

} // namespace f99::app
