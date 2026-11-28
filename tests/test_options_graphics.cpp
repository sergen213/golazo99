// In-game graphics settings (port addition, docs/FRONTEND.md FOPTION): the Audio/Visual tab's entry rows and the four
// graphics pages of FOPTION and PMOPTION driven with a fake ui::GraphicsHost - page selector, value changes reaching the
// host, dimming by presentation / capabilities, ADVD / IC02 back to the A/V rows, keyboard reach, hidden without a host.
#include "check.hpp"
#include "f99/formats/png.hpp"
#include "f99/gameplay/match_setup.hpp"
#include "f99/ui/frontend.hpp"
#include "f99/ui/pause.hpp"

#include <cstdio>
#include <fstream>

using namespace f99;

namespace {

struct Gfx : ui::GraphicsHost {
    config::GraphicsSettings g;
    Caps c;
    int applied = 0;
    config::GraphicsSettings graphics() override { return g; }
    Caps caps() override { return c; }
    std::vector<std::pair<std::uint32_t, std::uint32_t>> resolutions() override { return {{1920, 1080}, {1280, 720}}; }
    void apply(const config::GraphicsSettings& n) override { g = n, ++applied; }
};

struct Host : ui::MatchHost {
    sim::World w;
    sim::World& world() override { return w; }
    std::array<int, 2> teams() const override { return {0, 1}; }
    std::string playerName(int, int) const override { return "P"; }
    bool network() const override { return false; }
    bool server() const override { return true; }
    bool hasReplay() const override { return false; }
    int humans(int side) const override { return side == 0 ? 1 : 0; }
    int camera() const override { return 0; }
    void setCamera(int) override {}
    void request(int) override {}
    void closeMenu() override { menuMode = 0; }
    void startReplay() override {}
    void replayMenu() override {}
    void setGoldenGoalTarget(int) override {}
    bool startTrainingDrill(const ui::TrainingBlock&) override { return true; }
    std::string highlightName(int) const override { return {}; }
    bool saveHighlight(int, const std::string&) override { return true; }
};

void click(ui::FrontEnd& fe, std::string_view obj) {
    const int o = fe.screen().find(obj);
    if (o < 0) std::fprintf(stderr, "no %.*s on %s\n", int(obj.size()), obj.data(), fe.currentName().c_str());
    CHECK(o >= 0);
    const auto b = fe.screen().bounds(o);
    fe.pointerMove(b.x + b.w / 2, b.y + b.h / 2);
    fe.pointerDown(b.x + b.w / 2, b.y + b.h / 2);
    fe.tick(20);
    fe.pointerUp(b.x + b.w / 2, b.y + b.h / 2);
    fe.tick(20);
}
bool shown(ui::FrontEnd& fe, std::string_view obj) { return fe.screen().visible(fe.screen().find(obj)); }
bool enabled(ui::FrontEnd& fe, std::string_view obj) { return fe.screen().enabled(fe.screen().find(obj)); }
std::string text(ui::FrontEnd& fe, std::string_view obj) {
    const int o = fe.screen().find(obj);
    CHECK(o >= 0);
    for (auto& c : fe.draw())
        if (auto* t = std::get_if<ui::DrawText>(&c.cmd); t && c.object == o) return t->text;
    return {};
}
std::string focusName(ui::FrontEnd& fe) { return fe.screen().focus() >= 0 ? fe.screen().name(fe.screen().focus()) : std::string(); }

// F99_SHOT_DIR set: the composited screen as <dir>/<name>.png for visual checks.
void shot(ui::FrontEnd& fe, const char* name) {
    const char* dir = std::getenv("F99_SHOT_DIR");
    if (!dir) return;
    const auto png = formats::encodePng(ui::kVirtualWidth, ui::kVirtualHeight, ui::composite(fe.draw()));
    std::ofstream(std::string(dir) + "/" + name + ".png", std::ios::binary).write(reinterpret_cast<const char*>(png.data()), std::streamsize(png.size()));
}

// The graphics rows on an FOPTION-family screen with `gfx` attached (shared by FOPTION and PMOPTION).
void graphicsRows(ui::FrontEnd& fe, Gfx& gfx, const char* prefix) {
    const std::string screen = fe.currentName();
    click(fe, "ADVD");
    CHECK(shown(fe, "AH06") && shown(fe, "MH07") && shown(fe, "MH10") && !shown(fe, "MH11") && !shown(fe, "MH06"));
    CHECK(text(fe, "TX08") == "Graphics" && text(fe, "MH07") == "Display" && text(fe, "MH10") == "Effects");
    shot(fe, (std::string(prefix) + "_av").c_str());

    click(fe, "AR16"); // row 7 (Display) next arrow: opens the page
    CHECK(ui::optionsGraphicsPage());
    CHECK(text(fe, "MH00") == "Display" && text(fe, "TX02") == "Presentation" && !shown(fe, "AH00") && !shown(fe, "SLI1"));
    CHECK(shown(fe, "MH10") && !shown(fe, "MH11")); // 1 selector + 10 settings
    // Original presentation: the enhanced-only rows are dimmed, the original output filter is not.
    CHECK(!enabled(fe, "MH04") && !enabled(fe, "AR09") && !enabled(fe, "AR10") && enabled(fe, "MH10") && enabled(fe, "MH01"));
    shot(fe, (std::string(prefix) + "_display_original").c_str());
    click(fe, "AR10"); // dimmed row: nothing applies
    CHECK(gfx.applied == 0);
    click(fe, "AR04"); // presentation -> Enhanced
    CHECK(gfx.applied == 1 && gfx.g.presentation == config::Presentation::Enhanced && text(fe, "MH01") == "Enhanced");
    CHECK(enabled(fe, "MH04") && !enabled(fe, "MH10"));
    const bool vsync = gfx.g.vsync;
    click(fe, "MH05"); // a click on the value button steps forward
    CHECK(gfx.applied == 2 && gfx.g.vsync != vsync);
    click(fe, "AR06"); // resolution: Desktop -> the first display mode
    CHECK(gfx.g.width == 1920 && gfx.g.height == 1080 && text(fe, "MH02") == "1920x1080");
    shot(fe, (std::string(prefix) + "_display").c_str());

    // Row 0 cycles the pages: Display -> Quality, back, -> Effects (wraps).
    click(fe, "AR02");
    CHECK(text(fe, "MH00") == "Quality" && text(fe, "TX02") == "Multisampling");
    CHECK(enabled(fe, "MH03")); // anisotropy with the anisotropic filter
    CHECK(!enabled(fe, "MH10")); // frame generation needs FSR (default upscaler TAA)
    shot(fe, (std::string(prefix) + "_quality").c_str());
    click(fe, "AR04"); // MSAA 4x -> 8x
    CHECK(gfx.g.msaa == 8);
    click(fe, "AR02");
    CHECK(text(fe, "MH00") == "Lighting");
    CHECK(!enabled(fe, "MH03") && !enabled(fe, "MH08") && !enabled(fe, "MH09")); // no ray query, no HDR surface
    shot(fe, (std::string(prefix) + "_lighting").c_str());
    click(fe, "AR02");
    CHECK(text(fe, "MH00") == "Effects" && shown(fe, "MH05") && !shown(fe, "MH06"));
    const bool grain = gfx.g.filmGrain;
    click(fe, "AR04");
    CHECK(gfx.g.filmGrain != grain);
    shot(fe, (std::string(prefix) + "_effects").c_str());
    click(fe, "AR02");
    CHECK(text(fe, "MH00") == "Display");
    click(fe, "AR01");
    click(fe, "AR01");
    CHECK(text(fe, "MH00") == "Lighting");
    // Capabilities undim the ray-traced and HDR rows.
    gfx.c = {true, true};
    click(fe, "AR02"), click(fe, "AR01");
    CHECK(enabled(fe, "MH03") && enabled(fe, "MH08") && !enabled(fe, "MH09")); // nits only with HDR output on
    click(fe, "AR18"); // HDR output on
    CHECK(gfx.g.hdrOutput && enabled(fe, "MH09"));

    // ADVD returns to the A/V rows, with every row object enabled again.
    click(fe, "ADVD");
    CHECK(!ui::optionsGraphicsPage() && shown(fe, "AH00") && shown(fe, "MH07") && !shown(fe, "MH00") && text(fe, "TX01") != "Graphics");
    // The value button of an entry row opens its page too; IC02 then only returns to the A/V rows.
    click(fe, "MH09");
    CHECK(ui::optionsGraphicsPage() && text(fe, "MH00") == "Lighting");
    click(fe, "IC02");
    CHECK(fe.currentName() == screen && !ui::optionsGraphicsPage() && shown(fe, "AH00"));

    // Keyboard: AH06 down reaches the entry rows, MH07 up returns, the last entry row does not run off.
    fe.setFocus(fe.screen().find("AH06"));
    fe.key(ui::FEJ_DOWN);
    CHECK(focusName(fe) == "MH07");
    fe.key(ui::FEJ_UP);
    CHECK(focusName(fe) == "AH06");
    fe.setFocus(fe.screen().find("MH10"));
    fe.key(ui::FEJ_DOWN);
    CHECK(focusName(fe) == "MH10");
    fe.key(ui::FEJ_BUTC); // Enter on an entry row opens its page
    CHECK(ui::optionsGraphicsPage() && text(fe, "MH00") == "Effects");
    fe.setFocus(fe.screen().find("MH05"));
    fe.key(ui::FEJ_DOWN);
    CHECK(focusName(fe) == "MH05");
    click(fe, "ADVD");
}

} // namespace

int main() {
    auto root = gameDirOrSkip();
    setenv("XDG_DATA_HOME", "/tmp/f99_test_options_graphics", 1);
    auto game = gameplay::Game::load(root);
    ui::Resources res(root, ui::Language::English);
    { // FOPTION in the front end
        ui::FrontEnd fe(res, game);
        fe.gotoScreen("MATCHSEL");
        fe.tick(20);
        click(fe, "OPBN");
        CHECK(fe.currentName() == "FOPTION");
        click(fe, "ADVD"); // no host: the original seven rows only
        CHECK(shown(fe, "AH06") && !shown(fe, "MH07") && !shown(fe, "TX08") && !shown(fe, "AR16"));
        click(fe, "AR16"); // a hidden arrow is no entry
        CHECK(!ui::optionsGraphicsPage());
        Gfx gfx;
        fe.graphics = &gfx;
        graphicsRows(fe, gfx, "foption");
        click(fe, "MACH"); // the original tabs are untouched
        CHECK(shown(fe, "MH00") && shown(fe, "MH11") && text(fe, "TX01") != "Graphics" && enabled(fe, "MH04"));
        click(fe, "IC02"); // no option changed: straight back
        CHECK(fe.currentName() == "MATCHSEL");
    }
    { // PMOPTION in the pause menu
        game.selection.sides[0].team = game.selection.sides[0].matchTeam = 0, game.selection.sides[1].team = game.selection.sides[1].matchTeam = 1;
        game.mode = gameplay::GameMode::Friendly;
        gameplay::startOneOffMatch(game);
        ui::FrontEnd fe(res, game, nullptr, true);
        Host h;
        fe.match = &h;
        fe.gotoScreen(ui::pauseMenuScreen(h.w, 1, h));
        fe.tick(20);
        click(fe, "OPTN");
        CHECK(fe.currentName() == "PMOPTION");
        click(fe, "ADVD");
        CHECK(shown(fe, "AH06") && !shown(fe, "MH07"));
        Gfx gfx;
        fe.graphics = &gfx;
        graphicsRows(fe, gfx, "pmoption");
        click(fe, "IC03");
        CHECK(fe.currentName() == "PMPAUSG");
    }
    return 0;
}
