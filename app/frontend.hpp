#pragma once
// Interactive front end scene: f99_ui FrontEnd + gameplay::Game, drawn through the SpriteBatch.
#include "f99/gameplay/game.hpp"
#include "frontend_art.hpp"
#include "frontend_preview.hpp"
#include "menu_cursor.hpp"
#include "input_map.hpp"
#include "f99/renderer/renderer.hpp"
#include "f99/ui/frontend.hpp"
#include "f99/ui/hires.hpp"

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace f99::app {

class FrontEndScene {
public:
    // `net` is in place before the start screen's SM_INIT (a lobby start screen opens its UDP service there).
    FrontEndScene(const std::filesystem::path& gameDir, std::string_view startScreen = "LEGALSCR", ui::FrontEnd::NetConfig net = {});
    ui::FrontEnd& fe() { return *fe_; }
    gameplay::Game& game() { return game_; }
    void finishMatch(const gameplay::MatchSetup& setup, const std::optional<gameplay::MatchResult>& result);
    // Software composite of the current draw list (original fonts/art, 640x480) as one UI texture.
    render::Image compose();
    // Frame with the composed UI as a full-screen sprite. Enhanced presentation (RenderSettings::uiUpscale):
    // composited at output resolution, and the texture is kept while the screen does not change.
    render::Frame frame(render::Renderer& r);
    // Output size the next frames are rendered at (picks the hi-res composite scale).
    void setOutputSize(std::uint32_t w, std::uint32_t h) { outSize_ = {w, h}; }
    // Windowed runs: frames draw the menu pointer (fecursor.fsh) at the mouse over `window`.
    void showPointer(SDL_Window* window) { pointerWindow_ = window; }

private:
    std::filesystem::path gameDir_;
    gameplay::Game game_;
    std::unique_ptr<ui::Resources> res_;
    std::unique_ptr<ui::FrontEnd> fe_;
    render::SpriteBatch batch_;
    FrontEndArt art_;
    render::TextureId tex_ = 0;
    std::unique_ptr<PlayerPreviewRenderer> preview_; // PLY1 on TEAMEDIT / PLYREDIT, loaded on first use
    std::unique_ptr<ui::HiResCompositor> hires_;
    render::Image hiImg_; // last hi-res composite
    std::pair<std::uint32_t, std::uint32_t> outSize_{1280, 960};
    MenuCursor pointer_{gameDir_, false};
    SDL_Window* pointerWindow_ = nullptr;
};

// Scripted input, ';'-separated steps (FE time advances 20 ms per frame):
//   click:OBJ  move:OBJ  clickxy:X,Y  key:FEJ_BUTC  wait:FRAMES  goto:SCREEN  shot:FILE.png
// `shot` calls onShot(path). Throws std::invalid_argument on a bad step or unknown object.
void runFrontEndScript(FrontEndScene& s, std::string_view script, const std::function<void(const std::string&)>& onShot);


} // namespace f99::app

#include "f99/renderer/vulkan.hpp"

namespace f99::app {

struct FrontEndRun {
    std::filesystem::path gameDir;
    std::string screenshot;    // non-empty: offscreen, run `script`, write the final frame here
    std::string script;        // --fe-script
    std::string start = "LEGALSCR";
    std::uint32_t width = 1280, height = 960;
    bool fullscreen = false;
    // Offscreen: a kick-off requested by the script is played for this many ticks (0 = to full time;
    // -1 = not played, the request is only logged); screenshot <stem>_match.png at the end.
    long matchTicks = -1;
    // MLTIPLYR network game: UDP port (--net-port) and host addresses asked directly (--net-join, repeatable).
    std::uint16_t netPort = 0x452;
    std::vector<std::string> netJoin;
    // --perf-report (docs/PERFORMANCE.md): windowed per-frame profile written here; `frames` > 0 stops after that many.
    std::string perfReport;
    std::uint32_t frames = 0;
    bool joltBall = true; // [game] ball_physics / --ball-physics: local games and games we host
    bool netPortGiven = false; // --net-port given (else the lobby uses settings.ini [network] port)
    std::string refereeModel; // [graphics] referee_model: model pack id for the referee, empty = FIFA 99 (docs/MODELS.md)
};
// `fifa99 --scene frontend`: windowed interactive front end, or scripted offscreen screenshots.
int runFrontEnd(const FrontEndRun& run, render::VulkanConfig cfg, const render::RenderSettings& settings);

} // namespace f99::app
