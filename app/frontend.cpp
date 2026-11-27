#include "frontend.hpp"
#include "frontend_audio.hpp"

#include "f99/gameplay/save.hpp"
#include "f99/log.hpp"

#include <charconv>
#include <stdexcept>

namespace f99::app {

FrontEndScene::FrontEndScene(const std::filesystem::path& gameDir, std::string_view startScreen)
    : gameDir_(gameDir), game_(gameplay::Game::load(gameDir)), res_(std::make_unique<ui::Resources>(gameDir, ui::Language::English)) {
    if (auto o = gameplay::loadOptions()) game_.options = *o, gameplay::loadDefaultTeams(game_); // 0x43B0D0: after Options_load
    gameplay::loadUserTables(game_);
    game_.selection.controllerSides = {0}; // keyboard/mouse; gamepads are appended by the windowed app
    fe_ = std::make_unique<ui::FrontEnd>(*res_, game_);
    fe_->gotoScreen(startScreen);
    fe_->tick(0);
}

render::Image FrontEndScene::compose() {
    return {ui::kVirtualWidth, ui::kVirtualHeight, ui::composite(fe_->draw())};
}

render::Frame FrontEndScene::frame(render::Renderer& r) {
    // ponytail: one CPU-composited 640x480 texture per frame (exact original glyph/blend behaviour of
    // ui::composite); switch to per-image/glyph sprites if upload cost ever matters.
    if (tex_) r.destroyTexture(tex_);
    render::Image img = compose();
    if (const ui::PlayerPreview* p = ui::playerPreview()) {
        if (!preview_) preview_ = std::make_unique<PlayerPreviewRenderer>(gameDir_);
        preview_->draw(r, *p, fe_->clock(), img);
    } else if (preview_) preview_->close();
    tex_ = r.createTexture(img, render::Wrap::Clamp);
    batch_.clear();
    batch_.draw(tex_, {0, 0, render::SpriteBatch::kWidth, render::SpriteBatch::kHeight});
    return {{}, {}, &batch_, {0, 0, 0, 1}, {}, nullptr, {}};
}

std::pair<int, int> toVirtual(int px, int py, std::uint32_t outW, std::uint32_t outH) {
    render::Rect r = render::fit4x3(outW, outH);
    if (!r.w || !r.h) return {-1, -1};
    return {int((px - r.x) * 640 / int(r.w)), int((py - r.y) * 480 / int(r.h))};
}

void runFrontEndScript(FrontEndScene& s, std::string_view script, const std::function<void(const std::string&)>& onShot) {
    ui::FrontEnd& fe = s.fe();
    auto centre = [&](std::string_view name) {
        int o = fe.screen().find(name);
        if (o < 0) throw std::invalid_argument("fe-script: no object '" + std::string(name) + "' on " + fe.currentName());
        ui::Rect b = fe.screen().bounds(o);
        return std::pair{b.x + b.w / 2, b.y + b.h / 2};
    };
    auto frame = [&] { fe.tick(20); };
    while (!script.empty()) {
        auto semi = script.find(';');
        std::string_view step = script.substr(0, semi);
        script = semi == std::string_view::npos ? std::string_view{} : script.substr(semi + 1);
        if (step.empty()) continue;
        auto colon = step.find(':');
        std::string_view cmd = step.substr(0, colon), arg = colon == std::string_view::npos ? std::string_view{} : step.substr(colon + 1);
        if (cmd == "click" || cmd == "clickxy" || cmd == "move") {
            std::pair<int, int> p;
            if (cmd == "clickxy") {
                auto comma = arg.find(',');
                std::from_chars(arg.data(), arg.data() + comma, p.first);
                std::from_chars(arg.data() + comma + 1, arg.data() + arg.size(), p.second);
            } else p = centre(arg);
            fe.pointerMove(p.first, p.second);
            if (cmd != "move") {
                fe.pointerDown(p.first, p.second);
                frame();
                fe.pointerUp(p.first, p.second);
            }
            frame();
        } else if (cmd == "key") {
            std::uint32_t bit = ui::fejBit(arg);
            if (!bit) throw std::invalid_argument("fe-script: unknown key '" + std::string(arg) + "'");
            fe.key(bit);
            frame();
        } else if (cmd == "wait") {
            int n = 0;
            std::from_chars(arg.data(), arg.data() + arg.size(), n);
            for (int i = 0; i < n; ++i) frame();
        } else if (cmd == "goto") {
            fe.gotoScreen(arg);
            frame();
        } else if (cmd == "shot") {
            onShot(std::string(arg));
        } else throw std::invalid_argument("fe-script: unknown step '" + std::string(step) + "'");
    }
}

} // namespace f99::app

#include "f99/file.hpp"
#include "f99/formats/png.hpp"
#include "f99/platform/window.hpp"
#include "f99/config/settings.hpp"
#include "f99/input/input.hpp"
#include "match_play.hpp"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_vulkan.h>

namespace f99::app {

namespace {

// SDL (USB HID) scan code -> the PC set-1 scan code the exe's keyboard tables are indexed by (extended keys fold onto
// their base code: arrows 0x48 / 0x50 / 0x4B / 0x4D, Ins 0x52 ...). 0 = no table entry.
int pcScanCode(SDL_Scancode s) {
    static constexpr std::uint8_t kLetters[26] = {0x1E, 0x30, 0x2E, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26, 0x32,
                                                  0x31, 0x18, 0x19, 0x10, 0x13, 0x1F, 0x14, 0x16, 0x2F, 0x11, 0x2D, 0x15, 0x2C};
    if (s >= SDL_SCANCODE_A && s <= SDL_SCANCODE_Z) return kLetters[s - SDL_SCANCODE_A];
    if (s >= SDL_SCANCODE_1 && s <= SDL_SCANCODE_0) return 2 + (s - SDL_SCANCODE_1);
    if (s >= SDL_SCANCODE_F1 && s <= SDL_SCANCODE_F10) return 0x3B + (s - SDL_SCANCODE_F1);
    switch (s) {
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: return 0x1C;
    case SDL_SCANCODE_ESCAPE: return 0x01;
    case SDL_SCANCODE_BACKSPACE: return 0x0E;
    case SDL_SCANCODE_TAB: return 0x0F;
    case SDL_SCANCODE_SPACE: return 0x39;
    case SDL_SCANCODE_MINUS: return 0x0C;
    case SDL_SCANCODE_EQUALS: return 0x0D;
    case SDL_SCANCODE_LEFTBRACKET: return 0x1A;
    case SDL_SCANCODE_RIGHTBRACKET: return 0x1B;
    case SDL_SCANCODE_BACKSLASH: return 0x2B;
    case SDL_SCANCODE_SEMICOLON: return 0x27;
    case SDL_SCANCODE_APOSTROPHE: return 0x28;
    case SDL_SCANCODE_GRAVE: return 0x29;
    case SDL_SCANCODE_COMMA: return 0x33;
    case SDL_SCANCODE_PERIOD: return 0x34;
    case SDL_SCANCODE_SLASH: case SDL_SCANCODE_KP_DIVIDE: return 0x35;
    case SDL_SCANCODE_KP_MULTIPLY: return 0x37;
    case SDL_SCANCODE_CAPSLOCK: return 0x3A;
    case SDL_SCANCODE_LCTRL: case SDL_SCANCODE_RCTRL: return 0x1D;
    case SDL_SCANCODE_LSHIFT: return 0x2A;
    case SDL_SCANCODE_RSHIFT: return 0x36;
    case SDL_SCANCODE_LALT: case SDL_SCANCODE_RALT: return 0x38;
    case SDL_SCANCODE_UP: case SDL_SCANCODE_KP_8: return 0x48;
    case SDL_SCANCODE_DOWN: case SDL_SCANCODE_KP_2: return 0x50;
    case SDL_SCANCODE_LEFT: case SDL_SCANCODE_KP_4: return 0x4B;
    case SDL_SCANCODE_RIGHT: case SDL_SCANCODE_KP_6: return 0x4D;
    case SDL_SCANCODE_HOME: case SDL_SCANCODE_KP_7: return 0x47;
    case SDL_SCANCODE_PAGEUP: case SDL_SCANCODE_KP_9: return 0x49;
    case SDL_SCANCODE_KP_MINUS: return 0x4A;
    case SDL_SCANCODE_KP_5: return 0x4C;
    case SDL_SCANCODE_KP_PLUS: return 0x4E;
    case SDL_SCANCODE_END: case SDL_SCANCODE_KP_1: return 0x4F;
    case SDL_SCANCODE_PAGEDOWN: case SDL_SCANCODE_KP_3: return 0x51;
    case SDL_SCANCODE_INSERT: case SDL_SCANCODE_KP_0: return 0x52;
    case SDL_SCANCODE_DELETE: case SDL_SCANCODE_KP_PERIOD: return 0x53;
    case SDL_SCANCODE_F11: return 0x57;
    case SDL_SCANCODE_F12: return 0x58;
    default: return 0;
    }
}

void logMatch(const gameplay::MatchSetup& m, const gameplay::Game& g) {
    log::info("front end: kick-off requested: mode {} {} (kit {}) v {} (kit {}), stadium {}", m.mode,
              g.data.teamName(std::size_t(m.teams[0])), m.kits[0], g.data.teamName(std::size_t(m.teams[1])), m.kits[1], m.stadium);
}

} // namespace

int runFrontEnd(const FrontEndRun& run, render::VulkanConfig cfg, const render::RenderSettings& settings) {
    FrontEndScene scene(run.gameDir, run.start);
    if (!run.screenshot.empty()) {
        auto renderer = render::createVulkanRenderer(cfg, settings);
        auto shoot = [&](const std::string& path) {
            render::Image img = renderer->renderOffscreen(scene.frame(*renderer), run.width, run.height);
            writeFile(path, formats::encodePng(img.width, img.height, img.rgba));
            log::info("wrote {} (screen {})", path, scene.fe().currentName());
        };
        runFrontEndScript(scene, run.script, shoot);
        if (auto m = scene.fe().takeMatchRequest()) {
            logMatch(*m, scene.game());
            if (run.matchTicks >= 0) { // play the requested match offscreen, then back to the front end
                MatchOffscreen o;
                o.gameDir = run.gameDir;
                o.maxTicks = run.matchTicks;
                o.width = run.width, o.height = run.height;
                const std::string stem = run.screenshot.ends_with(".png") ? run.screenshot.substr(0, run.screenshot.size() - 4) : run.screenshot;
                o.shotStem = stem + "_match";
                o.shotTicks = {run.matchTicks > 0 ? run.matchTicks : 1L << 30};
                const auto& ob = scene.game().useMatchOptions ? scene.game().matchOptions : scene.game().options; // 0x44E908
                o.radar = ob[gameplay::opt::Radar] != 0, o.numbers = ob[gameplay::opt::PlayerNumbers] != 0;
                const gameplay::MatchResult r = runMatchOffscreen(*renderer, *m, o);
                gameplay::ingestResult(scene.game(), *m, r);
                scene.fe().matchFinished(true);
                scene.fe().tick(20);
            }
        }
        shoot(run.screenshot);
        renderer.reset();
        return cfg.validationCounter && *cfg.validationCounter ? 3 : 0;
    }
    platform::Window window("FIFA 99", int(run.width), int(run.height), run.fullscreen);
    cfg.instanceExtensions = platform::Window::vulkanInstanceExtensions();
    cfg.createSurface = [&](VkInstance inst) {
        VkSurfaceKHR surface = VK_NULL_HANDLE;
        if (!SDL_Vulkan_CreateSurface(window.sdl(), inst, nullptr, &surface)) log::error("SDL_Vulkan_CreateSurface: {}", SDL_GetError());
        return surface;
    };
    cfg.drawableSize = [&] { return window.pixelSize(); };
    auto renderer = render::createVulkanRenderer(cfg, settings);
    scene.game().seed = std::uint32_t(SDL_GetTicksNS()); // 0x43AA06: the exe seeds the input RNG from rdtsc
    std::unique_ptr<audio::Mixer> mixer;
    std::unique_ptr<FrontEndAudio> feAudio;
    try {
        mixer = std::make_unique<audio::Mixer>();
        feAudio = std::make_unique<FrontEndAudio>(*mixer, run.gameDir, scene.game());
        scene.fe().setAudio(feAudio.get());
        feAudio->music("loop"); // 0x43ACF8 -> 0x43AD46: FE loop entry starts the jukebox
    } catch (const std::exception& e) {
        log::warn("front-end audio disabled: {}", e.what());
    }
    runFrontEndScript(scene, run.script, [](const std::string&) {});
    const auto config = config::load(config::defaultPath()).settings;
    input::Input input(config); // keyboard + gamepads (hot-plug events arrive in this loop too)
    std::uint64_t last = SDL_GetTicks();
    while (!scene.fe().quitRequested()) {
        SDL_Event e;
        bool quit = false;
        auto [w, h] = window.pixelSize();
        float scale = SDL_GetWindowPixelDensity(window.sdl());
        while (SDL_PollEvent(&e)) {
            input.handle(e);
            auto virt = [&](float x, float y) { return toVirtual(int(x * scale), int(y * scale), w, h); };
            switch (e.type) {
            case SDL_EVENT_QUIT: quit = true; break;
            case SDL_EVENT_MOUSE_MOTION: { auto [x, y] = virt(e.motion.x, e.motion.y); scene.fe().pointerMove(x, y); break; }
            case SDL_EVENT_MOUSE_BUTTON_DOWN: if (e.button.button == SDL_BUTTON_LEFT) { auto [x, y] = virt(e.button.x, e.button.y); scene.fe().pointerDown(x, y); } break;
            case SDL_EVENT_MOUSE_BUTTON_UP: if (e.button.button == SDL_BUTTON_LEFT) { auto [x, y] = virt(e.button.x, e.button.y); scene.fe().pointerUp(x, y); } break;
            case SDL_EVENT_KEY_DOWN:
                if (e.key.key == SDLK_F11 || (e.key.key == SDLK_RETURN && (e.key.mod & SDL_KMOD_ALT))) window.toggleFullscreen();
                else if (int sc = pcScanCode(e.key.scancode))
                    scene.fe().keyboardKey(sc, e.key.mod & SDL_KMOD_SHIFT, e.key.mod & SDL_KMOD_CAPS, e.key.mod & SDL_KMOD_CTRL, e.key.mod & SDL_KMOD_ALT);
                break;
            default: break;
            }
        }
        if (quit) break;
        std::uint64_t now = SDL_GetTicks();
        scene.fe().tick(std::uint32_t(now - last));
        if (feAudio) feAudio->update(std::uint32_t(now - last));
        last = now;
        if (auto m = scene.fe().takeMatchRequest()) { // kick-off: play the match, then back to the front end
            logMatch(*m, scene.game());
            MatchPlayOptions mo;
            const auto& ob = scene.game().useMatchOptions ? scene.game().matchOptions : scene.game().options; // 0x44E908
            mo.radar = ob[gameplay::opt::Radar] != 0, mo.numbers = ob[gameplay::opt::PlayerNumbers] != 0;
            if (feAudio) feAudio->attach(nullptr), mixer.reset(); // the match opens its own Mixer
            const auto r = playMatch(*renderer, window, input, run.gameDir, *m, mo);
            if (feAudio) {
                try {
                    mixer = std::make_unique<audio::Mixer>();
                    feAudio->attach(mixer.get());
                    feAudio->music("loop"); // back in the FE loop: 0x43AD37 -> 0x43AD46
                } catch (const std::exception& e) {
                    log::warn("front-end audio disabled: {}", e.what());
                }
            }
            if (r) gameplay::ingestResult(scene.game(), *m, *r);
            scene.fe().matchFinished(r.has_value());
            last = SDL_GetTicks();
        }
        if (window.minimized() || !renderer->present(scene.frame(*renderer))) SDL_Delay(16);
    }
    renderer.reset();
    return cfg.validationCounter && *cfg.validationCounter ? 3 : 0;
}

} // namespace f99::app
