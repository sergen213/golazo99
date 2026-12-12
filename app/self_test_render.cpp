// SPDX-License-Identifier: GPL-3.0-or-later
#include "self_test.hpp"

#include "match_play.hpp"
#include "f99/gameplay/game.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <string_view>

namespace f99::app {
namespace {

// PUCONSCR (HUD_drawScoreClock 0x4379FC): at 480 lines the original font is 1:1 in both modes.
// Check the ink of each expected glyph against the readback, not the number of submitted sprites.
bool hasText(const render::Image& image, const formats::FfnFont& font, int x, std::string_view text, bool white) {
    for (char ch : text) {
        const auto glyph = std::ranges::find(font.glyphs, ch, &formats::FfnGlyph::code);
        if (glyph == font.glyphs.end()) return false;
        int ink = 0;
        for (int row = 0; row < glyph->height; ++row) {
            for (int col = 0; col < glyph->width; ++col) {
                const auto texel = std::size_t(glyph->y + row) * font.atlas.width + glyph->x + col;
                if (font.atlas.rgba[4 * texel + 3] < 221) continue;
                const int px = x + glyph->xOffset + col, py = 6 + glyph->yOffset + row;
                if (px < 0 || py < 0 || px >= int(image.width) || py >= int(image.height)) return false;
                const auto* rgb = &image.rgba[4 * (std::size_t(py) * image.width + px)];
                if (white ? std::min({rgb[0], rgb[1], rgb[2]}) < 205 : std::max({rgb[0], rgb[1], rgb[2]}) > 100) return false;
                ++ink;
            }
        }
        if (!ink) return false;
        x += glyph->advance;
    }
    return true;
}

// Measure the 3D picture below the scoreboard; a clear frame with a working HUD must still fail.
int colours(const render::Image& image) {
    std::array<bool, 4096> seen{};
    int count = 0;
    for (std::size_t i = 4 * 25 * image.width; i < image.rgba.size(); i += 4) {
        const auto* rgb = &image.rgba[i];
        const auto key = std::size_t((rgb[0] >> 4) << 8 | (rgb[1] >> 4) << 4 | (rgb[2] >> 4));
        if (!seen[key]) seen[key] = true, ++count;
    }
    return count;
}

int changedPixels(const render::Image& a, const render::Image& b, int x, int y, int w, int h) {
    int changed = 0;
    for (int row = y; row < y + h; ++row)
        for (int col = x; col < x + w; ++col) {
            const auto i = 4 * (std::size_t(row) * a.width + col);
            for (auto k : {i, i + 1, i + 2})
                if (std::abs(int(a.rgba[k]) - b.rgba[k]) > 3) { ++changed; break; }
        }
    return changed;
}

} // namespace

void testRender(SelfTest& test) {
    constexpr const char* steps[] = {"original", "enhanced", "hud", "ray_tracing"};
    render::VulkanConfig config;
    config.validation = render::validationRequestedByEnv();
    std::unique_ptr<render::Renderer> renderer;
    try {
        renderer = render::createVulkanRenderer(config);
    } catch (const render::NoVulkanDevice& e) {
        for (const auto* step : steps) test.missing(step, e.what());
        return;
    }
    const bool rayQuery = renderer->caps().rayQuery;
    const auto font = formats::FfnFont::parse(presentation::GameData(test.root).file("DATA/FE/TRIP8B.FFN"));
    auto game = gameplay::Game::load(test.root);
    game.mode = gameplay::GameMode::Friendly;
    game.selection.sides[0].team = 110;
    game.selection.sides[1].team = 69;
    game.selection.controllers.place(0, 0, 1, 0);
    game.seed = 0x4242;
    auto setup = gameplay::makeMatchSetup(game);
    setup.options.surfaceColumn = 0; // no moving weather between the two marker captures
    int original = 0, enhanced = 0, hud = 0, traced = 0;
    std::string pictures, overlays, queries;
    for (bool jolt : {false, true}) {
        const char* physics = jolt ? "Jolt" : "Original";
        setup.options.ballPhysics = jolt ? sim::BallPhysics::Jolt : sim::BallPhysics::Original;
        renderer->setSettings({});
        audio::match::SessionStatics session;
        MatchPlay match(test.root, setup, {{0, 0, 0}});
        match.setAudioSession(session);
        match.attachRenderer(*renderer, presentation::CameraMode::Tele);
        const auto& world = match.world();
        const auto& snapshot = match.snapshot();
        int footX = 0, footY = 0;
        for (int t = 0; t < 1800; ++t) {
            match.setPad(0, t % 60 < 2 ? 0x20 : 0); // tap Pass/Switch to take kick-off
            if (!match.tick()) break;
            const int player = world.controllers[0].player - 1;
            if (world.match.phase != 9 || world.match.elapsedSec < 1 || match.scriptView() ||
                player < 0 || player >= sim::kPlayers || !snapshot.players[std::size_t(player)].visible) continue;
            const auto camera = match.viewCamera();
            const auto pos = snapshot.players[std::size_t(player)].pos;
            const auto clip = camera.projection(4.f / 3) * camera.view() * glm::vec4(pos.x, 0, pos.z, 1);
            if (clip.w <= 0 || std::abs(clip.x) > 0.9f * clip.w || std::abs(clip.y) > 0.8f * clip.w) continue;
            footX = int(320 * (1 + clip.x / clip.w));
            footY = int(240 * (1 - clip.y / clip.w));
            break;
        }
        if (!footX) {
            pictures += std::format("{}: no visible controlled player in open play; ", physics);
            continue;
        }
        const auto hash = sim::stateHash(world);
        const bool correctPhysics = world.opt.ballPhysics == setup.options.ballPhysics && snapshot.ball.spun == jolt;
        const auto& state = world.match;
        // First half of MatchClock_toGameSeconds (0x437BF8); do not write its added-time global.
        const int seconds = state.durationSec > 0 ? (state.elapsedSec * 60 + state.clockFrames) * 45 / state.durationSec : 0;
        const auto clock = std::format("{:02}:{:02}", seconds / 60, seconds % 60);
        auto scoreboard = [&](const render::Image& image) {
            return seconds > 0 && snapshot.hud.clockSeconds == float(seconds) &&
                   hasText(image, font, 39, clock, false) && hasText(image, font, 165, std::to_string(state.score[0]), true) &&
                   hasText(image, font, 282, std::to_string(state.score[1]), true);
        };

        // 0x43D608 suppresses indicators in the menu. Allow the two post-cut frames (0x4172F0)
        // to elapse, then compare the same tick at the controlled player's projected feet.
        match.menuOpen = true;
        match.frame(1, false);
        const auto hidden = renderer->renderOffscreen(match.frame(1, false), 640, 480);
        match.menuOpen = false;
        const auto& classic = match.frame(1, false);
        const auto plain = renderer->renderOffscreen(classic, 640, 480);
        const int marker = changedPixels(plain, hidden, footX - 20, footY - 20, 40, 40);
        const int flatColours = colours(plain);
        original += correctPhysics && !classic.lighting.enabled && !classic.joints.empty() && flatColours > 60 &&
                    !renderer->stats().rayQueriesDispatched && hash == sim::stateHash(world);

        render::RenderSettings settings{render::PresentMode::Enhanced, render::Aspect::Widescreen};
        settings.rtShadows = false;
        settings.gi = render::GlobalIllumination::Ambient;
        renderer->setSettings(settings);
        match.viewAspect = 854.f / 480;
        auto lit = match.frame(1, true);
        lit.cameraCut = true; // both renders start at sample zero, no prior lighting history
        const auto ambient = renderer->renderOffscreen(lit, 854, 480);
        const bool raster = !renderer->stats().rayQueriesDispatched;
        const int litColours = colours(ambient);
        enhanced += correctPhysics && lit.lighting.enabled && !lit.joints.empty() && litColours > 60 && raster && hash == sim::stateHash(world);
        pictures += std::format("{} physics: {} Original / {} Enhanced colour buckets, tick {}; ", physics, flatColours, litColours, match.ticks());
        const bool flatHud = scoreboard(plain), litHud = scoreboard(ambient);
        hud += flatHud && litHud && snapshot.hud.controlled[0] == world.controllers[0].player - 1 && marker >= 4;
        overlays += std::format("{}: {}-{} {}, score/clock Original={} Enhanced={}, {} marker pixels; ",
                                physics, state.score[0], state.score[1], clock, flatHud, litHud, marker);
        if (rayQuery) {
            settings.gi = render::GlobalIllumination::RayTraced;
            settings.rtShadows = true;
            renderer->setSettings(settings);
            const auto rays = renderer->renderOffscreen(lit, 854, 480);
            const bool dispatched = renderer->stats().rayQueriesDispatched;
            const int changed = changedPixels(rays, ambient, 0, 25, 854, 455);
            traced += raster && dispatched && changed > 100 && colours(rays) > 60 && hash == sim::stateHash(world);
            queries += std::format("{}: dispatched={}, {} pixels changed vs ambient + shadow maps; ", physics, dispatched, changed);
        }
    }
    test.check("original", original == 2, pictures);
    test.check("enhanced", enhanced == 2, pictures);
    test.check("hud", hud == 2, overlays.empty() ? pictures : overlays);
    if (rayQuery) test.check("ray_tracing", traced == 2, queries.empty() ? pictures : queries);
    else test.unsupported("ray_tracing", renderer->deviceName() + ": Vulkan ray queries unavailable");
    if (renderer->validationMessageCount()) test.check("vulkan_validation", false, std::format("{} validation messages", renderer->validationMessageCount()));
}

} // namespace f99::app
