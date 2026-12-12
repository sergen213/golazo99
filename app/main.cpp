// fifa99: native FIFA 99 front end. Currently renders the asset demo scenes.
//   fifa99 --scene pitch                       window (F11 / Alt+Enter fullscreen, ESC quits)
//   fifa99 --screenshot out.png --scene ui     offscreen render to PNG, no window
#include "match_demo.hpp"
#include "graphics.hpp"
#include "match_play.hpp"
#include "frontend.hpp"
#include "scenes.hpp"
#include "self_test.hpp"

#include "f99/file.hpp"
#include "f99/config/settings.hpp"
#include "f99/formats/png.hpp"
#include "f99/log.hpp"
#include "f99/platform/process.hpp"
#include "f99/platform/window.hpp"
#include "f99/renderer/vulkan.hpp"

#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_vulkan.h>

#include <cctype>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <string>
#include <string_view>

using namespace f99;

namespace {

constexpr const char* kUsage =
    "usage: fifa99 --self-test FILE.json [--game-dir DIR]\n"
    "usage: fifa99 [--scene frontend|match|match-demo|pitch|ui (default frontend: the game)] [--fe-script STEPS] [--fe-start SCREEN] [--camera tele|sideline|action|end|stadium|shoulder|ball|tower|replay]\n"
    "              [--home N --away N --seed N --half 0..6 --tie-break N --match-ticks N --match-shots T1,T2,.. --match-input FILE --match-audio out.wav --no-audio]\n"
    "              [--ball-physics jolt|original (independent of --mode; network host decides)]\n"
    "              [--referee fifa99|PACK (referee model: FIFA 99's or a model pack id, docs/MODELS.md)]\n"
    "              [--stadium MANC|GEN1..GEN6|MILA|MUNI|PARI|PRAC] [--night] [--weather c|h|r|s|w]\n"
    "              [--mode original|enhanced] [--aspect 4:3|wide] [--no-msaa] [--msaa 1|2|4|8] [--render-scale F] [--aa off|fxaa]\n"
    "              [--filter nearest|bilinear|trilinear|aniso] [--anisotropy N] [--shadows on|off] [--shadow-res N]\n"
    "              [--hud-scale PCT] [--hud-anchor on|off] [--ui-upscale on|off] [--output-filter nearest|integer|sharp|crt]\n"
    "              [--vsync on|off] [--fps-limit N (0 = off)] [--gfx KEY=VALUE ...]\n"
    "  --gfx sets one lit-pipeline [graphics] key of settings.ini (upscaler, sharpness, frame_generation, ao,\n"
    "  contact_shadows, rt_shadows, gi, bloom, auto_exposure, tonemapper, hdr_output, hdr_peak_nits, ...; docs/RENDERER.md).\n"
    "              [--screenshot out.png --width W --height H] [--fullscreen] [--frames N] [--smoke]\n"
    "              [--pitch NM|CD|...] [--game-dir DIR] [--vk-validation] [--windowed]\n"
    "  Defaults come from settings.ini (fifa99-launcher; $F99_CONFIG overrides its path); the\n"
    "  game directory from [game] data, F99_GAME_DIR or --game-dir (later wins), as do flags.\n"
    "  Validation is also enabled by F99_VK_VALIDATION=1. --smoke resizes and toggles\n"
    "  fullscreen during the first 90 frames (swapchain recreation check), then changes MSAA, shadow\n"
    "  maps, FSR, frame generation, vsync, presentation and window mode up to frame 240.\n"
    "  --scene match: playable match (FCDB team indices --home/--away, default 110 v 69); with\n"
    "  --screenshot or --match-ticks it runs offscreen: N ticks (0 = full time), PNGs <stem>_t<tick>.png.\n"
    "  network (docs/NETWORK_PROTOCOL.md): --scene match --net-host | --net-join ADDR[:PORT]|JOINCODE|lan\n"
    "              [--net-port 1106 (0: any free port, logged)] [--net-machines 2..8] [--net-sides h,a] [--net-name NAME];\n"
    "  with --match-ticks N the lockstep match runs headless and logs the final state hash.\n"
    "  --scene frontend: the MLTIPLYR lobby uses --net-port (else settings.ini [network] port) and asks each\n"
    "  --net-join ADDR[:PORT] directly; fe-script steps sleep:MS / waitmatch:MS tick in real time (waitmatch stops\n"
    "  at a kick-off request), type:TEXT types into the focused edit box.\n"
    "  profiling (docs/PERFORMANCE.md): --scene match --perf-report out.md [--present fifo|mailbox|immediate]\n"
    "  (windowed with --smoke --match-ticks N; offscreen renders + reads back every tick; also with --net-host/--net-join);\n"
    "  --scene frontend --perf-report out.md --frames N profiles N windowed front-end frames (--fe-start SCREEN).\n";

std::uint32_t parseUint(std::string_view s) {
    std::uint32_t v = 0;
    auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || p != s.data() + s.size() || v == 0) throw std::invalid_argument("expected a positive integer, got '" + std::string(s) + "'");
    return v;
}

int run(int argc, char** argv) {
    std::string scene = "frontend", screenshot, pitch = "NM", gameDir, feScript, feStart = "LEGALSCR";
    std::vector<std::string> feJoin; // --net-join addresses for the MLTIPLYR browser (direct connect)
    bool netPortGiven = false;
    std::string selfTestReport;
    app::MatchSceneRun matchRun;
    bool matchOffscreen = false;
    presentation::MatchSetup match;
    presentation::CameraMode camera = presentation::CameraMode::Tele;
    std::uint32_t width = 1280, height = 960, frames = 0;
    bool fullscreen = false, smoke = false;
    render::RenderSettings settings;
    render::VulkanConfig cfg;
    cfg.validation = render::validationRequestedByEnv();
    cfg.validationCounter = std::make_shared<std::atomic<std::uint32_t>>(0);
    // settings.ini < F99_GAME_DIR < command-line flags
    auto loaded = config::load(config::defaultPath());
    for (auto& w : loaded.warnings) log::warn("settings: {}", w);
    const auto& gs = loaded.settings.graphics;
    for (auto& d : loaded.settings.game.data)
        if (std::filesystem::is_directory(d)) { gameDir = d.string(); break; }
    if (gs.width) width = gs.width, height = gs.height;
    fullscreen = gs.window != config::WindowMode::Windowed;
    app::applyGraphics(gs, settings); // app/graphics.cpp: shared with the in-game graphics pages
    std::string gfxOverrides; // --gfx lines, applied over settings.ini
    cfg.presentMode = gs.vsync ? VK_PRESENT_MODE_FIFO_KHR : VK_PRESENT_MODE_MAILBOX_KHR;
    cfg.frameLimit = gs.fpsLimit;
    cfg.validation = cfg.validation || gs.validation;
    if (const char* g = std::getenv("F99_GAME_DIR"); g && *g) gameDir = g;
    matchRun.joltBall = loaded.settings.game.ballPhysics == config::BallPhysics::Jolt;
    matchRun.refereeModel = match.refereeModel = gs.refereeModel == "fifa99" ? std::string() : gs.refereeModel;

    for (int i = 1; i < argc; ++i) {
        std::string_view a = argv[i];
        auto next = [&]() -> std::string_view {
            if (i + 1 >= argc) throw std::invalid_argument(std::string(a) + " needs a value");
            return argv[++i];
        };
        if (a == "--scene") scene = next();
        else if (a == "--screenshot") screenshot = next();
        else if (a == "--self-test") {
            selfTestReport = next();
            if (selfTestReport.empty()) throw std::invalid_argument("--self-test needs an output path");
        }
        else if (a == "--width") width = parseUint(next());
        else if (a == "--height") height = parseUint(next());
        else if (a == "--frames") frames = parseUint(next());
        else if (a == "--pitch") pitch = next();
        else if (a == "--camera") {
            if (!presentation::parseCameraName(next(), camera)) throw std::invalid_argument("--camera tele|sideline|action|end|stadium|shoulder|ball|tower|replay");
        } else if (a == "--stadium") match.stadium = next();
        else if (a == "--night") match.time = presentation::TimeOfDay::Night;
        else if (a == "--weather") {
            auto w = next();
            static constexpr std::string_view kW = "chrsw";
            if (w.size() != 1 || kW.find(char(std::tolower(w[0]))) == std::string_view::npos) throw std::invalid_argument("--weather c|h|r|s|w");
            match.pitch = presentation::Pitch(kW.find(char(std::tolower(w[0]))));
            matchRun.surface = int(match.pitch);
        }
        else if (a == "--game-dir") gameDir = next();
        else if (a == "--fullscreen") fullscreen = true;
        else if (a == "--windowed") fullscreen = false;
        else if (a == "--fe-script") feScript = next();
        else if (a == "--fe-start") feStart = next();
        else if (a == "--smoke") smoke = true;
        else if (a == "--home") matchRun.home = std::stoi(std::string(next()));
        else if (a == "--away") matchRun.away = std::stoi(std::string(next()));
        else if (a == "--seed") matchRun.seed = std::uint32_t(std::stoul(std::string(next()), nullptr, 0));
        else if (a == "--half") matchRun.halfIndex = std::stoi(std::string(next()));
        else if (a == "--tie-break") matchRun.tieBreak = std::stoi(std::string(next())); // != 0: extra time + shoot-out on a draw
        else if (a == "--match-ticks") matchRun.offscreen.maxTicks = std::stol(std::string(next())), matchOffscreen = true;
        else if (a == "--match-input") matchRun.offscreen.inputScript = next();
        else if (a == "--match-audio") matchRun.offscreen.audioWav = next();
        else if (a == "--no-audio") matchRun.audio = false;
        else if (a == "--ball-physics") {
            const auto v = next();
            if (v != "jolt" && v != "original") throw std::invalid_argument("--ball-physics jolt|original");
            matchRun.joltBall = v == "jolt";
        } else if (a == "--referee") {
            const auto v = next();
            matchRun.refereeModel = match.refereeModel = v == "fifa99" ? std::string() : v;
        }
        else if (a == "--net-host") matchRun.netHost = true;
        else if (a == "--net-join") matchRun.netJoin = next(), feJoin.push_back(matchRun.netJoin);
        else if (a == "--net-port") {
            const std::string_view s = next();
            const std::uint32_t v = s == "0" ? 0 : parseUint(s); // 0: the system picks a free port
            if (v > 0xFFFF) throw std::invalid_argument("--net-port out of range: " + std::string(s));
            matchRun.netPort = std::uint16_t(v);
            netPortGiven = true;
        }
        else if (a == "--net-machines") matchRun.netMachines = int(parseUint(next()));
        else if (a == "--net-sides") matchRun.netSides = next();
        else if (a == "--net-name") matchRun.machineName = next();
        else if (a == "--perf-report") matchRun.perfReport = next();
        else if (a == "--present") {
            auto m = next();
            if (m == "fifo") cfg.presentMode = VK_PRESENT_MODE_FIFO_KHR;
            else if (m == "mailbox") cfg.presentMode = VK_PRESENT_MODE_MAILBOX_KHR;
            else if (m == "immediate") cfg.presentMode = VK_PRESENT_MODE_IMMEDIATE_KHR;
            else throw std::invalid_argument("--present fifo|mailbox|immediate");
        }
        else if (a == "--match-shots") {
            std::string v(next());
            for (std::size_t p = 0; p < v.size();) {
                std::size_t c = v.find(',', p);
                matchRun.offscreen.shotTicks.push_back(std::stol(v.substr(p, c - p)));
                p = c == std::string::npos ? v.size() : c + 1;
            }
        }
        else if (a == "--no-msaa") settings.msaa = false;
        else if (a == "--msaa") settings.msaaSamples = parseUint(next()), settings.msaa = settings.msaaSamples > 1;
        else if (a == "--render-scale") settings.renderScale = std::stof(std::string(next()));
        else if (a == "--anisotropy") settings.anisotropy = parseUint(next());
        else if (a == "--shadow-res") settings.shadowMapSize = parseUint(next());
        else if (a == "--hud-scale") settings.hudScale = float(parseUint(next())) / 100.0f;
        else if (a == "--fps-limit") cfg.frameLimit = next() == "0" ? 0 : parseUint(argv[i]);
        else if (a == "--shadows" || a == "--hud-anchor" || a == "--ui-upscale" || a == "--vsync") {
            auto v = next();
            if (v != "on" && v != "off") throw std::invalid_argument(std::string(a) + " on|off");
            const bool on = v == "on";
            if (a == "--shadows") settings.shadows = on;
            else if (a == "--hud-anchor") settings.hudAnchor = on;
            else if (a == "--ui-upscale") settings.uiUpscale = on;
            else cfg.presentMode = on ? VK_PRESENT_MODE_FIFO_KHR : VK_PRESENT_MODE_MAILBOX_KHR;
        } else if (a == "--gfx") {
            const std::string_view kv = next();
            if (kv.find('=') == std::string_view::npos) throw std::invalid_argument("--gfx KEY=VALUE");
            gfxOverrides += std::string(kv) + "\n";
            auto r = config::parse(config::serialize(loaded.settings) + "\n[graphics]\n" + gfxOverrides);
            if (!r.warnings.empty()) throw std::invalid_argument("--gfx " + std::string(kv) + ": " + r.warnings.front());
            app::applyLit(r.settings.graphics, settings);
        } else if (a == "--aa") {
            auto v = next();
            if (v == "off") settings.postAA = render::PostAA::None;
            else if (v == "fxaa") settings.postAA = render::PostAA::Fxaa;
            else throw std::invalid_argument("--aa off|fxaa");
        } else if (a == "--filter") {
            auto v = next();
            if (v == "nearest") settings.filter = render::TextureFilter::Nearest;
            else if (v == "bilinear") settings.filter = render::TextureFilter::Bilinear;
            else if (v == "trilinear") settings.filter = render::TextureFilter::Trilinear, settings.anisotropy = 1;
            else if (v == "aniso") settings.filter = render::TextureFilter::Trilinear, settings.anisotropy = std::max(settings.anisotropy, 2u);
            else throw std::invalid_argument("--filter nearest|bilinear|trilinear|aniso");
        } else if (a == "--output-filter") {
            auto v = next();
            if (v == "nearest") settings.outputFilter = render::OutputFilter::Nearest;
            else if (v == "integer") settings.outputFilter = render::OutputFilter::Integer;
            else if (v == "sharp") settings.outputFilter = render::OutputFilter::SharpBilinear;
            else if (v == "crt") settings.outputFilter = render::OutputFilter::Crt;
            else throw std::invalid_argument("--output-filter nearest|integer|sharp|crt");
        }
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
    if (!selfTestReport.empty()) return app::runSelfTest(gameDir, selfTestReport);
    if (gameDir.empty()) throw std::invalid_argument("original game directory not set (--game-dir or F99_GAME_DIR)");
    if (scene == "frontend")
        return app::runFrontEnd({gameDir, screenshot, feScript, feStart, width, height, fullscreen, matchOffscreen ? matchRun.offscreen.maxTicks : -1,
                                 matchRun.netPort, feJoin, matchRun.perfReport, frames, matchRun.joltBall, netPortGiven, matchRun.refereeModel},
                                cfg, settings);
    if (scene == "match") {
        matchRun.gameDir = gameDir;
        matchRun.camera = camera;
        matchRun.fullscreen = fullscreen;
        matchRun.offscreen.width = width, matchRun.offscreen.height = height;
        if (!screenshot.empty()) {
            matchOffscreen = true;
            matchRun.offscreen.shotStem = screenshot.ends_with(".png") ? screenshot.substr(0, screenshot.size() - 4) : screenshot;
        }
        matchRun.windowed = !matchOffscreen || smoke; // --smoke: window run limited by --match-ticks
        return app::runMatchScene(matchRun, cfg, settings, loaded.settings);
    }

    // Frame source: the asset demo scenes are static; match-demo ticks at 30 Hz (F1..F8 cameras, F9 replay orbit).
    auto makeSource = [&](render::Renderer& r) {
        struct Source {
            std::unique_ptr<app::Scene> still;
            std::unique_ptr<app::MatchDemo> demo;
        } src;
        if (scene == "match-demo") {
            src.demo = std::make_unique<app::MatchDemo>(r, gameDir, match, camera);
            src.demo->settle(150); // 5 s: the cameras' follow filters converge from the kick-off snap
        } else {
            src.still = std::make_unique<app::Scene>(app::buildScene(scene, r, gameDir, pitch));
        }
        return src;
    };
    const bool enhanced = settings.mode == render::PresentMode::Enhanced;

    if (!screenshot.empty()) {
        auto renderer = render::createVulkanRenderer(cfg, settings);
        auto src = makeSource(*renderer);
        render::Image img = app::renderStill(*renderer, src.demo ? src.demo->frame(enhanced) : src.still->frame(), width, height);
        writeFile(screenshot, formats::encodePng(img.width, img.height, img.rgba));
        log::info("wrote {} ({}x{}, {})", screenshot, width, height, renderer->deviceName());
        src.demo.reset();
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
    auto src = makeSource(*renderer);
    std::uint32_t presented = 0;
    std::uint64_t lastTick = SDL_GetTicks(), tickAcc = 0;
    while (!frames || presented < frames) {
        auto ev = window.poll();
        if (ev.quit) break;
        if (src.demo) {
            if (ev.functionKey >= 1 && ev.functionKey <= 9) src.demo->camera.setMode(presentation::CameraMode(ev.functionKey - 1));
            std::uint64_t now = SDL_GetTicks();
            for (tickAcc += (now - lastTick) * 30; tickAcc >= 1000; tickAcc -= 1000) src.demo->tick(); // 30 Hz game ticks
            lastTick = now;
        }
        if (window.minimized() || !renderer->present(src.demo ? src.demo->frame(enhanced) : src.still->frame())) {
            SDL_Delay(16);
            continue;
        }
        ++presented;
        if (smoke) { // exercises swapchain recreation: resize, fullscreen on, fullscreen off
            if (presented == 30) SDL_SetWindowSize(window.sdl(), 800, 450);
            if (presented == 60 || presented == 90) window.toggleFullscreen();
            // then runtime graphics changes as the in-game graphics pages make them (frames 120..240)
            render::RenderSettings s = renderer->settings();
            using U = render::Upscaler;
            if (presented == 120) s.msaaSamples = 8, s.shadowMapSize = 4096, s.upscaler = U::FsrQuality;
            if (presented == 150) s.msaaSamples = 2, s.shadowMapSize = 1024, s.upscaler = U::FsrPerformance, s.hdrOutput = true, renderer->setPresentMode(false, 0);
            if (presented == 180) s.upscaler = U::FsrNative, s.frameGeneration = true, s.renderScale = 0.5f, s.ao = render::AmbientOcclusion::Ssao;
            if (presented == 210) s.mode = render::PresentMode::Original, renderer->setPresentMode(true, 30), window.setMode(platform::Window::Mode::Borderless, 0, 0);
            if (presented == 240) {
                s.mode = render::PresentMode::Enhanced, s.upscaler = U::Taa, s.frameGeneration = false, s.renderScale = 1.0f;
                renderer->setPresentMode(true, 0), window.setMode(platform::Window::Mode::Windowed, 1024, 768);
            }
            renderer->setSettings(s);
        }
    }
    auto [pw, ph] = window.pixelSize();
    log::info("presented {} frames, final drawable {}x{}", presented, pw, ph);
    src.demo.reset();
    renderer.reset();
    if (*cfg.validationCounter) log::error("{} validation messages", cfg.validationCounter->load());
    return *cfg.validationCounter ? 3 : 0;
}

} // namespace

int main(int argc, char** argv) {
    f99::platform::initProcess();
    try {
        return run(argc, argv);
    } catch (const std::exception& e) {
        log::error("{}", e.what());
        return 1;
    }
}
