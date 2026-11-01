// fifa99: native FIFA 99 front end. Currently renders the asset demo scenes.
//   fifa99 --scene pitch                       window (F11 / Alt+Enter fullscreen, ESC quits)
//   fifa99 --screenshot out.png --scene ui     offscreen render to PNG, no window
#include "scenes.hpp"

#include "f99/file.hpp"
#include "f99/formats/png.hpp"
#include "f99/log.hpp"
#include "f99/platform/window.hpp"
#include "f99/renderer/vulkan.hpp"

#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_vulkan.h>

#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <string>
#include <string_view>

using namespace f99;

namespace {

constexpr const char* kUsage =
    "usage: fifa99 [--scene pitch|ui] [--mode original|enhanced] [--aspect 4:3|wide] [--no-msaa]\n"
    "              [--screenshot out.png --width W --height H] [--fullscreen] [--frames N] [--smoke]\n"
    "              [--pitch NM|CD|...] [--game-dir DIR] [--vk-validation]\n"
    "  The original game directory comes from --game-dir or F99_GAME_DIR.\n"
    "  Validation is also enabled by F99_VK_VALIDATION=1. --smoke resizes and toggles\n"
    "  fullscreen during the first 90 frames (swapchain recreation check).\n";

std::uint32_t parseUint(std::string_view s) {
    std::uint32_t v = 0;
    auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || p != s.data() + s.size() || v == 0) throw std::invalid_argument("expected a positive integer, got '" + std::string(s) + "'");
    return v;
}

int run(int argc, char** argv) {
    std::string scene = "pitch", screenshot, pitch = "NM", gameDir;
    std::uint32_t width = 1280, height = 960, frames = 0;
    bool fullscreen = false, smoke = false;
    render::RenderSettings settings;
    render::VulkanConfig cfg;
    cfg.validation = render::validationRequestedByEnv();
    cfg.validationCounter = std::make_shared<std::atomic<std::uint32_t>>(0);
    if (const char* g = std::getenv("F99_GAME_DIR")) gameDir = g;

    for (int i = 1; i < argc; ++i) {
        std::string_view a = argv[i];
        auto next = [&]() -> std::string_view {
            if (i + 1 >= argc) throw std::invalid_argument(std::string(a) + " needs a value");
            return argv[++i];
        };
        if (a == "--scene") scene = next();
        else if (a == "--screenshot") screenshot = next();
        else if (a == "--width") width = parseUint(next());
        else if (a == "--height") height = parseUint(next());
        else if (a == "--frames") frames = parseUint(next());
        else if (a == "--pitch") pitch = next();
        else if (a == "--game-dir") gameDir = next();
        else if (a == "--fullscreen") fullscreen = true;
        else if (a == "--smoke") smoke = true;
        else if (a == "--no-msaa") settings.msaa = false;
        else if (a == "--vk-validation") cfg.validation = true;
        else if (a == "--mode") {
            auto m = next();
            if (m == "original") settings.mode = render::PresentMode::Original;
            else if (m == "enhanced") settings.mode = render::PresentMode::Enhanced;
            else throw std::invalid_argument("--mode original|enhanced");
        } else if (a == "--aspect") {
            auto m = next();
            if (m == "4:3") settings.aspect = render::Aspect::Pillarbox4x3;
            else if (m == "wide") settings.aspect = render::Aspect::Widescreen;
            else throw std::invalid_argument("--aspect 4:3|wide");
        } else if (a == "-h" || a == "--help") {
            std::fputs(kUsage, stdout);
            return 0;
        } else throw std::invalid_argument("unknown argument '" + std::string(a) + "'\n" + kUsage);
    }
    if (gameDir.empty()) throw std::invalid_argument("original game directory not set (--game-dir or F99_GAME_DIR)");

    if (!screenshot.empty()) {
        auto renderer = render::createVulkanRenderer(cfg, settings);
        app::Scene s = app::buildScene(scene, *renderer, gameDir, pitch);
        render::Image img = renderer->renderOffscreen(s.frame(), width, height);
        writeFile(screenshot, formats::encodePng(img.width, img.height, img.rgba));
        log::info("wrote {} ({}x{}, {})", screenshot, width, height, renderer->deviceName());
        renderer.reset(); // shutdown messages count too
        if (*cfg.validationCounter) log::error("{} validation messages", cfg.validationCounter->load());
        return *cfg.validationCounter ? 3 : 0;
    }

    platform::Window window("FIFA 99", int(width), int(height), fullscreen);
    cfg.instanceExtensions = platform::Window::vulkanInstanceExtensions();
    cfg.createSurface = [&](VkInstance inst) {
        VkSurfaceKHR surface = VK_NULL_HANDLE;
        if (!SDL_Vulkan_CreateSurface(window.sdl(), inst, nullptr, &surface)) log::error("SDL_Vulkan_CreateSurface: {}", SDL_GetError());
        return surface;
    };
    cfg.drawableSize = [&] { return window.pixelSize(); };
    auto renderer = render::createVulkanRenderer(cfg, settings);
    app::Scene s = app::buildScene(scene, *renderer, gameDir, pitch);
    std::uint32_t presented = 0;
    while (!frames || presented < frames) {
        if (window.poll().quit) break;
        if (window.minimized() || !renderer->present(s.frame())) {
            SDL_Delay(16);
            continue;
        }
        ++presented;
        if (smoke) { // exercises swapchain recreation: resize, fullscreen on, fullscreen off
            if (presented == 30) SDL_SetWindowSize(window.sdl(), 800, 450);
            if (presented == 60 || presented == 90) window.toggleFullscreen();
        }
    }
    auto [pw, ph] = window.pixelSize();
    log::info("presented {} frames, final drawable {}x{}", presented, pw, ph);
    renderer.reset();
    if (*cfg.validationCounter) log::error("{} validation messages", cfg.validationCounter->load());
    return *cfg.validationCounter ? 3 : 0;
}

} // namespace

int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& e) {
        log::error("{}", e.what());
        return 1;
    }
}
