#include "frontend.hpp"
#include "frontend_audio.hpp"

#include "f99/gameplay/save.hpp"
#include "f99/log.hpp"

#include <charconv>
#include <chrono>
#include <stdexcept>
#include <thread>

namespace f99::app {

FrontEndScene::FrontEndScene(const std::filesystem::path& gameDir, std::string_view startScreen, ui::FrontEnd::NetConfig net)
    : gameDir_(gameDir), game_(gameplay::Game::load(gameDir)), res_(std::make_unique<ui::Resources>(gameDir, ui::Language::English)) {
    if (auto o = gameplay::loadOptions()) game_.options = *o, gameplay::loadDefaultTeams(game_); // 0x43B0D0: after Options_load
    gameplay::loadUserTables(game_);
    fe_ = std::make_unique<ui::FrontEnd>(*res_, game_);
    fe_->netConfig = std::move(net);
    fe_->gotoScreen(startScreen);
    fe_->tick(0);
}

void FrontEndScene::finishMatch(const gameplay::MatchSetup& setup, const std::optional<gameplay::MatchResult>& result) {
    if (result) gameplay::ingestResult(game_, setup, *result);
    else if (setup.competitionFixture >= 0) game_.competition.abandonUserMatch(game_);
    fe_->matchFinished(result.has_value());
}

render::Image FrontEndScene::compose() {
    return {ui::kVirtualWidth, ui::kVirtualHeight, ui::composite(fe_->draw())};
}

render::Frame FrontEndScene::frame(render::Renderer& r) {
    batch_.clear();
    if (pointerWindow_) pointer_.update(pointerWindow_, r.settings().mode == render::PresentMode::Enhanced);
    render::Frame frame{};
    frame.ui = &batch_;
    const ui::PlayerPreview* p = ui::playerPreview();
    if (!p && preview_) preview_->close(r);
    const auto [width, height] = outSize_;
    const bool enhanced = r.settings().mode == render::PresentMode::Enhanced;
    auto* below = fe_->below();
    // MESSAGE overlaps PLY1's feet. Keep it above the animated editor preview, not inside its backing image.
    const bool previewDialog = enhanced && p && below && !below->layout().isPopup;
    if (!previewDialog && dialogTex_) {
        r.destroyTexture(dialogTex_);
        dialogTex_ = 0;
        previewDialog_.reset();
    }
    if (enhanced) {
        const auto layered = art_.draw(r, batch_, *fe_, width, height);
        if (layered) {
            photo_.reset(r);
            if (!below) return frame;
        }
        auto commands = layered ? fe_->screen().draw() : previewDialog ? below->draw() : fe_->draw();
        const bool transparent = layered || photo_.draw(r, batch_, commands, width, height);
        if (transparent && commands.empty() && !p) return frame;

        // Enhanced sprites also apply at 1x. The photo is already in the batch; never resample it into the controls.
        const int s = render::uiSupersample(r.settings(), width, height);
        if (!hires_) hires_ = std::make_unique<ui::HiResCompositor>();
        const auto* px = hires_->compose(commands, s, transparent);
        if (px) {
            hiImg_.width = std::uint32_t(ui::kVirtualWidth * s);
            hiImg_.height = std::uint32_t(ui::kVirtualHeight * s);
            hiImg_.rgba = *px;
        }
        if (px || p || !tex_) { // unchanged static screens keep their texture
            if (tex_) r.destroyTexture(tex_);
            if (p) {
                if (!preview_) preview_ = std::make_unique<PlayerPreviewRenderer>(gameDir_);
                render::Image img = hiImg_;
                preview_->draw(r, *p, fe_->clock(), img);
                tex_ = r.createTexture(img, render::Wrap::Clamp);
            } else
                tex_ = r.createTexture(hiImg_, render::Wrap::Clamp);
        }
        const auto menu = ScenePhoto::menuRect(r, width, height);
        batch_.draw(tex_, menu);
        if (previewDialog) {
            if (!previewDialog_) previewDialog_ = std::make_unique<ui::HiResCompositor>();
            if (const auto* dialog = previewDialog_->compose(fe_->screen().draw(), s, true)) {
                if (dialogTex_) r.destroyTexture(dialogTex_);
                dialogTex_ = r.createTexture({hiImg_.width, hiImg_.height, *dialog}, render::Wrap::Clamp);
            }
            batch_.draw(dialogTex_, menu);
        }
    } else {
        // The original composite replaces tex_, invalidating any cached pop-up texture.
        photo_.reset(r);
        hires_.reset();
        if (tex_) r.destroyTexture(tex_);
        render::Image img = compose();
        if (p) {
            if (!preview_) preview_ = std::make_unique<PlayerPreviewRenderer>(gameDir_);
            preview_->draw(r, *p, fe_->clock(), img);
        }
        tex_ = r.createTexture(img, render::Wrap::Clamp);
        batch_.draw(tex_, {0, 0, render::SpriteBatch::kWidth, render::SpriteBatch::kHeight});
    }
    return frame;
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
            if (cmd == "clickxy" || (cmd == "move" && arg.find(',') != std::string_view::npos)) { // move:X,Y or move:OBJECT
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
        } else if (cmd == "drag") { // drag:X1,Y1,X2,Y2 (press, move, release)
            int v[4] = {};
            const char* q = arg.data();
            for (int& n : v) q = std::from_chars(q, arg.data() + arg.size(), n).ptr + 1;
            fe.pointerMove(v[0], v[1]);
            fe.pointerDown(v[0], v[1]);
            frame();
            fe.pointerMove(v[2], v[3]);
            frame();
            fe.pointerUp(v[2], v[3]);
            frame();
        } else if (cmd == "type") { // type:TEXT: one key word per character (the focused Edit types it in input mode)
            for (char ch : arg) fe.key(std::uint8_t(ch));
            frame();
        } else if (cmd == "key") {
            // FEJ_* bits, or the key words an Edit box reads: FEJ_CR (Enter), FEJ_ESC, FEJ_BACKSPACE
            std::uint32_t bit = arg == "FEJ_CR" ? 0x0D : arg == "FEJ_ESC" ? 0x1B : arg == "FEJ_BACKSPACE" ? 8 : ui::fejBit(arg);
            if (!bit) throw std::invalid_argument("fe-script: unknown key '" + std::string(arg) + "'");
            fe.key(bit);
            frame();
        } else if (cmd == "wait") {
            int n = 0;
            std::from_chars(arg.data(), arg.data() + arg.size(), n);
            for (int i = 0; i < n; ++i) frame();
        } else if (cmd == "sleep" || cmd == "waitmatch") { // real time (network peers): 20 ms frames for <arg> ms;
            int n = 0;                                    // waitmatch stops early once a kick-off is requested
            std::from_chars(arg.data(), arg.data() + arg.size(), n);
            for (int t = 0; t < n && !(cmd == "waitmatch" && fe.hasMatchRequest()); t += 20) {
                frame();
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            if (cmd == "waitmatch" && !fe.hasMatchRequest())
                throw std::runtime_error("fe-script: '" + std::string(step) + "' timed out on " + fe.currentName());
        } else if (cmd == "waitrows" || cmd == "waitscreen" || cmd == "waitpicks") { // real time: waitrows:LIST,N,MS until LIST
            const auto c1 = arg.find(',');                     // has N rows; waitscreen:NAME,MS until NAME is current;
            const auto c2 = cmd == "waitrows" ? arg.find(',', c1 + 1) : c1; // waitpicks:N,MS until the Controller Select
            const std::string_view what = arg.substr(0, c1);   // table holds N devices. Timeout throws.
            int rows = 0, ms = 0;
            if (cmd == "waitrows") std::from_chars(arg.data() + c1 + 1, arg.data() + c2, rows);
            if (cmd == "waitpicks") std::from_chars(what.data(), what.data() + what.size(), rows);
            std::from_chars(arg.data() + c2 + 1, arg.data() + arg.size(), ms);
            auto ready = [&] {
                if (cmd == "waitpicks") return s.game().selection.controllers.total >= rows;
                return cmd == "waitrows" ? fe.screen().find(what) >= 0 && fe.screen().list(what).size() >= rows : fe.currentName() == what;
            };
            for (int t = 0; !ready(); t += 20) {
                if (t >= ms) throw std::runtime_error("fe-script: '" + std::string(step) + "' timed out on " + fe.currentName());
                frame();
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        } else if (cmd == "goto") {
            fe.gotoScreen(arg);
            frame();
        } else if (cmd == "popup") { // push a screen over the current one without a frame (before its first SM_TICK)
            fe.pushPopup(arg);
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
#include "f99/perf/perf.hpp"
#include "match_play.hpp"
#include "graphics.hpp"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_vulkan.h>

namespace f99::app {

namespace {

void logMatch(const gameplay::MatchSetup& m, const gameplay::Game& g) {
    log::info("front end: kick-off requested: mode {} {} (kit {}) v {} (kit {}), stadium {}", m.mode,
              g.data.teamName(std::size_t(m.teams[0])), m.kits[0], g.data.teamName(std::size_t(m.teams[1])), m.kits[1], m.stadium);
    std::string c; // Controller Select bindings, 0x466600 order: machine, slot, side, device key/type
    for (const auto& r : m.controllers) c += std::format(" m{}s{}{}k{}t{}", r.machine, r.slot, r.side ? 'a' : 'h', r.key, r.devType);
    log::info("front end: controllers{} seed {:08x}", c.empty() ? " none" : c, m.seed);
}

} // namespace

int runFrontEnd(const FrontEndRun& run, render::VulkanConfig cfg, const render::RenderSettings& settings) {
    FrontEndScene scene(run.gameDir, run.start, {run.netPort, run.netJoin, run.netPortGiven,
                                               run.joltBall ? sim::BallPhysics::Jolt : sim::BallPhysics::Original});
    scene.setOutputSize(run.width, run.height);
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
            if (auto* ng = scene.fe().netGame.get(); ng && ng->session && ng->session->state() == net::State::Running) {
                // network game: the lockstep match headless with idle local pads; both machines log the final hash
                const long ticks = run.matchTicks > 0 ? run.matchTicks : 0;
                const auto h = runNetMatchHeadless(*ng->session, *m, run.gameDir, ticks, "");
                if (h) log::info("net: match done, state hash {:016x}", *h);
                else log::error("net: match ended: {}", ng->session->endReason());
                const std::uint64_t until = net::nowMs() + 1000; // let the peer get our last records
                while (!ng->session->settled() && net::nowMs() < until) ng->session->poll(net::nowMs()), std::this_thread::sleep_for(std::chrono::milliseconds(2));
                scene.fe().endNetGame();
                scene.fe().matchFinished(false);
                if (!h) return 4;
                scene.fe().tick(20);
            } else if (run.matchTicks >= 0) { // play the requested match offscreen, then back to the front end
                MatchOffscreen o;
                o.gameDir = run.gameDir;
                o.maxTicks = run.matchTicks;
                o.width = run.width, o.height = run.height;
                const std::string stem = run.screenshot.ends_with(".png") ? run.screenshot.substr(0, run.screenshot.size() - 4) : run.screenshot;
                o.shotStem = stem + "_match";
                o.shotTicks = {run.matchTicks > 0 ? run.matchTicks : 1L << 30};
                const auto& ob = scene.game().useMatchOptions ? scene.game().matchOptions : scene.game().options; // 0x44E908
                o.radar = ob[gameplay::opt::Radar] != 0, o.numbers = ob[gameplay::opt::PlayerNumbers] != 0;
                o.indicators = ob[gameplay::opt::Indicators] != 0;
                o.enhanced = renderer->settings().mode == render::PresentMode::Enhanced;
                o.joltBall = run.joltBall;
                o.refereeModel = run.refereeModel;
                scene.finishMatch(*m, runMatchOffscreen(*renderer, *m, o));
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
    scene.showPointer(window.sdl());
    GraphicsApply graphics(*renderer, window); // FOPTION's graphics pages (app/graphics.cpp)
    scene.fe().graphics = &graphics;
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
    // Windowed `shot:` steps: the screen is presented for 2 s first (live checks of what the script changed, e.g. the
    // graphics pages), then written like an offscreen shot.
    runFrontEndScript(scene, run.script, [&](const std::string& path) {
        for (const std::uint64_t t0 = SDL_GetTicks(); SDL_GetTicks() - t0 < 2000;) {
            SDL_PumpEvents();
            const auto [w, h] = window.pixelSize();
            scene.setOutputSize(w, h);
            if (window.minimized() || !renderer->present(scene.frame(*renderer))) SDL_Delay(16);
        }
        scene.setOutputSize(run.width, run.height);
        render::Image img = renderer->renderOffscreen(scene.frame(*renderer), run.width, run.height);
        writeFile(path, formats::encodePng(img.width, img.height, img.rgba));
        log::info("wrote {} (screen {})", path, scene.fe().currentName());
    });
    const auto config = config::load(config::defaultPath()).settings;
    input::Input input(config); // keyboard + gamepads (hot-plug events arrive in this loop too)
    std::uint64_t last = SDL_GetTicks();
    std::optional<perf::Report> report;
    if (!run.perfReport.empty())
        report.emplace(std::format("front end {} windowed {}x{} {}", run.start, run.width, run.height,
                                   settings.mode == render::PresentMode::Enhanced ? "enhanced" : "original"));
    perf::Report* const rep = report ? &*report : nullptr;
    while (!scene.fe().quitRequested() && !(run.frames && rep && rep->frames() >= run.frames)) {
        const double startMs = rep ? perf::nowMs() : 0;
        const double cpu0 = rep ? perf::threadCpuMs() : 0;
        const std::uint64_t allocs0 = rep ? perf::threadAllocations() : 0;
        // Read input once the last frame is on screen, not right after queueing it: vsync otherwise shows a hover or
        // key 4 refreshes later (measured 67 ms at 60 Hz) while the hardware cursor moves at once.
        renderer->waitPresented();
        SDL_Event e;
        bool quit = false;
        auto [w, h] = window.pixelSize();
        scene.setOutputSize(w, h);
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
                if (e.key.repeat) break; // the FE repeats held buttons itself (0x45B860)
                if (e.key.key == SDLK_F11 || (e.key.key == SDLK_RETURN && (e.key.mod & SDL_KMOD_ALT))) window.toggleFullscreen();
                else if (int sc = pcScanCode(int(e.key.scancode)))
                    scene.fe().keyboardKey(sc, e.key.mod & SDL_KMOD_SHIFT, e.key.mod & SDL_KMOD_CAPS, e.key.mod & SDL_KMOD_CTRL, e.key.mod & SDL_KMOD_ALT, true);
                break;
            case SDL_EVENT_KEY_UP:
                if (int sc = pcScanCode(int(e.key.scancode))) scene.fe().keyboardKeyUp(sc);
                break;
            default: break;
            }
        }
        if (quit) break;
        std::uint64_t now = SDL_GetTicks();
        scene.fe().setGamepadPads(input.sampleGamepads());
        {
            perf::Scope t(rep, perf::M::Scene); // FE logic + jukebox; the composite build is added below
            scene.fe().tick(std::uint32_t(now - last));
            if (feAudio) feAudio->update(std::uint32_t(now - last));
        }
        last = now;
        if (auto m = scene.fe().takeMatchRequest()) { // kick-off: play the match, then back to the front end
            logMatch(*m, scene.game());
            MatchPlayOptions mo;
            bool exitRequested = false;
            mo.game = &scene.game(), mo.exitRequested = &exitRequested;
            const auto& ob = scene.game().useMatchOptions ? scene.game().matchOptions : scene.game().options; // 0x44E908
            mo.radar = ob[gameplay::opt::Radar] != 0, mo.numbers = ob[gameplay::opt::PlayerNumbers] != 0;
            mo.indicators = ob[gameplay::opt::Indicators] != 0;
            mo.enhanced = renderer->settings().mode == render::PresentMode::Enhanced;
            mo.joltBall = run.joltBall;
            mo.refereeModel = run.refereeModel;
            if (feAudio) feAudio->attach(nullptr), mixer.reset(); // the match opens its own Mixer
            net::Session* ns = scene.fe().netGame && scene.fe().netGame->session && scene.fe().netGame->session->state() == net::State::Running
                                   ? scene.fe().netGame->session.get() : nullptr;
            if (ns) mo.net = ns; // playMatch binds this machine's devices from the Controller Select table
            // One 0x49715C stream: jukebox -> match audio -> jukebox. Its draws feed the sim (w.rand2), and each machine's
            // jukebox state is its own, so a network match starts every machine from the match's default state.
            std::optional<audio::Rand49715c::State> rand;
            if (feAudio) rand = feAudio->randState();
            if (rand && !ns) mo.audioRand = &*rand;
            const auto r = playMatch(*renderer, window, input, run.gameDir, *m, mo);
            input.handoff(input::Focus::FrontEnd);
            scene.fe().resetInput();
            if (ns) scene.fe().endNetGame();
            if (feAudio) {
                feAudio->setRandState(*rand);
                try {
                    mixer = std::make_unique<audio::Mixer>();
                    feAudio->attach(mixer.get());
                    feAudio->music("loop"); // back in the FE loop: 0x43AD37 -> 0x43AD46
                } catch (const std::exception& e) {
                    log::warn("front-end audio disabled: {}", e.what());
                }
            }
            if (exitRequested) break; // pause menu Exit to Windows (0x57C604 = 4)
            scene.finishMatch(*m, r);
            last = SDL_GetTicks();
        }
        bool shown = false;
        if (window.minimized()) SDL_Delay(16);
        else {
            const render::Frame f = [&] {
                perf::Scope t(rep, perf::M::Scene);
                perf::AllocScope a(rep, perf::M::SceneAllocs);
                return scene.frame(*renderer);
            }();
            {
                perf::Scope t(rep, perf::M::Present);
                perf::AllocScope a(rep, perf::M::PresentAllocs);
                shown = renderer->present(f);
            }
            if (!shown) SDL_Delay(16);
        }
        if (rep) {
            using perf::M;
            rep->set(M::FrameCpu, perf::threadCpuMs() - cpu0), rep->set(M::Allocs, double(perf::threadAllocations() - allocs0));
            if (shown) {
                const render::RenderStats s = renderer->stats();
                rep->recordRender(startMs, s.generatedFrame);
                rep->set(M::Draws, s.draws), rep->set(M::Record, s.recordMs), rep->set(M::StreamKB, double(s.streamBytes) / 1024.0);
                if (s.gpuMs >= 0) rep->set(M::Gpu, s.gpuMs);
                if (s.presented) rep->set(M::Presented, s.presented);
                rep->set(M::ImageMB, double(s.imageBytes) / 1048576.0), rep->set(M::BufferMB, double(s.bufferBytes) / 1048576.0);
            }
            rep->set(M::RssMB, perf::rssMB());
            rep->endFrame();
        }
    }
    if (rep) {
        rep->notes = std::format("device {}, SDL video driver {}\n\n{}", renderer->deviceName(),
                                 SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "?", perf::threadCpuTable());
        const std::string md = rep->markdown();
        writeFile(run.perfReport, std::vector<std::uint8_t>(md.begin(), md.end()));
        log::info("perf report written to {}:\n{}", run.perfReport, md);
    }
    renderer.reset();
    return cfg.validationCounter && *cfg.validationCounter ? 3 : 0;
}

} // namespace f99::app
