// In-match pause screens (DATA/BEART pm*, ui/src/screens/pause.cpp) on the original data with a fake match host:
// menu chooser 0x43CC24, pmpausg header / resume / quit confirm (0x426588), pmcamera (0x42975C), pmgold (0x4280C4),
// the training chain pmscene -> pmnumber -> pmobjec2 (0x428AE8 / 0x42A96C / 0x428464) and pmtie (0x42C650).
#include "check.hpp"
#include "f99/gameplay/match_setup.hpp"
#include "f99/sim/sim.hpp"
#include "f99/ui/frontend.hpp"
#include "f99/ui/hires.hpp"
#include "f99/ui/pause.hpp"
#include "f99/formats/png.hpp"

#include <fstream>

#include <cstdio>

using namespace f99;

namespace {

struct Host : ui::MatchHost {
    explicit Host(sim::World& world) : w(world) {}
    sim::World& w;
    int closed = 0, code = 0, cam = 0, gold = 0, drills = 0;
    ui::TrainingBlock drill;
    sim::World& world() override { return w; }
    std::array<int, 2> teams() const override { return {0, 1}; }
    std::string playerName(int, int) const override { return "P"; }
    bool network() const override { return false; }
    bool server() const override { return true; }
    bool hasReplay() const override { return false; }
    int humans(int side) const override { return side == 0 ? 1 : 0; }
    int camera() const override { return cam; }
    void setCamera(int m) override { cam = m; }
    void request(int c) override { code = c; }
    void closeMenu() override { ++closed, menuMode = 0; }
    void startReplay() override {}
    void replayMenu() override {}
    void setGoldenGoalTarget(int g) override { gold = g; }
    bool startTrainingDrill(const ui::TrainingBlock& b) override { return ++drills, drill = b, true; }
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

std::string text(ui::FrontEnd& fe, std::string_view obj) {
    const int o = fe.screen().find(obj);
    if (o < 0) {
        std::fprintf(stderr, "no %.*s on %s:", int(obj.size()), obj.data(), fe.currentName().c_str());
        for (const auto& ob : fe.screen().layout().objects) std::fprintf(stderr, " %s", ob.name.c_str());
        std::fputc('\n', stderr);
    }
    CHECK(o >= 0);
    for (auto& c : fe.draw())
        if (auto* t = std::get_if<ui::DrawText>(&c.cmd); t && c.object == o) return t->text;
    return {};
}

// F99_SHOT_DIR set: the composited screen (no match frame under it) as <dir>/<name>.png for visual checks.
void shot(ui::FrontEnd& fe, const char* name) {
    const char* dir = std::getenv("F99_SHOT_DIR");
    if (!dir) return;
    const auto px = ui::composite(fe.draw());
    const auto png = formats::encodePng(ui::kVirtualWidth, ui::kVirtualHeight, px);
    std::ofstream(std::string(dir) + "/" + name + ".png", std::ios::binary).write(reinterpret_cast<const char*>(png.data()), std::streamsize(png.size()));
}

void open(ui::FrontEnd& fe, Host& h, int reason) {
    fe.gotoScreen(ui::pauseMenuScreen(h.w, reason, h));
    fe.tick(20);
}

} // namespace

int main() {
    auto root = gameDirOrSkip();
    setenv("XDG_DATA_HOME", "/tmp/f99_test_pause_screens", 1);
    auto game = gameplay::Game::load(root);
    // 0x52E280 (table 0x52E220): the sim mode 0x65EEC8 follows the one-off competition type.
    game.selection.sides[0].team = game.selection.sides[0].matchTeam = 0, game.selection.sides[1].team = game.selection.sides[1].matchTeam = 1; // 0x66C642 / 0x66C64A
    for (auto [mode, sim] : {std::pair{gameplay::GameMode::Friendly, 0}, {gameplay::GameMode::Training, 1}, {gameplay::GameMode::GoldenGoal, 6}}) {
        game.mode = mode;
        gameplay::startOneOffMatch(game);
        CHECK(gameplay::makeMatchSetup(game).options.gameMode == sim);
    }
    ui::Resources res(root, ui::Language::English);
    ui::FrontEnd fe(res, game, nullptr, true);
    game.mode = gameplay::GameMode::Friendly;
    gameplay::startOneOffMatch(game);
    auto setup = gameplay::makeMatchSetup(game);
    sim::MatchData data;
    for (int side = 0; side < 2; ++side) data.sheets[side] = std::move(setup.sheets[side]);
    CHECK(sim::loadFormationTables(data, root));
    CHECK(sim::loadMatchAnimData(data, root));
    sim::SimRunner run(data, setup.options, 7);
    Host h(run.world());
    fe.match = &h;
    game.selection.controllers.reset();

    // Pause during a friendly: pmpausg with the score, camera select, resume, quit confirm.
    h.w.match.score[0] = 2, h.w.match.score[1] = 1;
    CHECK(ui::pauseMenuScreen(h.w, 1, h) == "PMPAUSG");
    open(fe, h, 1);
    CHECK(fe.currentName() == "PMPAUSG");
    CHECK(!text(fe, "TITL").empty()); // 0x426ABC: friendly title FCLG 0x37A
    shot(fe, "pause_menu");
    CHECK(!fe.screen().enabled(fe.screen().find("INST"))); // no replay recorded
    click(fe, "CAMS");
    CHECK(fe.currentName() == "PMCAMERA");
    shot(fe, "pause_camera_select");
    CHECK(!fe.screen().enabled(fe.screen().find("CAM1"))); // the current camera is disabled (0x429924)
    click(fe, "CAM3");
    CHECK(h.cam == 2);
    click(fe, "BUT1");
    CHECK(fe.currentName() == "PMPAUSG");
    auto ready = [&](const char* screen) {
        CHECK(fe.currentName() == screen);
        for (auto layer : {"WREC", "WPIC", "WAIT"}) CHECK(!fe.screen().visible(fe.screen().find(layer)));
        CHECK(fe.screen().list("TEAM").items.at(0).at(0) == game.data.teamName(0));
        shot(fe, screen);
    };
    const auto saved = game.teamManagement.tmmng;
    click(fe, "TMAN");
    ready("PMTEAM1");
    CHECK(fe.screen().field("FELD").players.size() == 11);
    CHECK(!fe.screen().interactive(fe.screen().find("BTL4")));
    click(fe, "KICK");
    ready("PMKICKRS");
    CHECK(fe.screen().list("LST1").size() == 11 && fe.screen().list("BRS2").size() == 5);
    click(fe, "IC03");
    ready("PMTEAM1");
    click(fe, "IGMS");
    ready("PMFORM1");
    const int def = fe.screen().list("TXT6").selected;
    click(fe, "BTN2");
    const int changed = fe.screen().list("TXT6").selected;
    CHECK(changed == (def < 5 ? def + 1 : 1));
    click(fe, "BTR1");
    ready("PMPOSIT");
    CHECK(fe.screen().list("LST1").size() == 10);
    click(fe, "BTR1");
    ready("PMSTRAT");
    click(fe, "IC03");
    ready("PMTEAM1");
    const auto* formation = h.w.teams[0].rec(h.w.teams[0].formIdx());
    CHECK(formation[2] + formation[3] == changed);

    // Pick an outfield player and the first substitute with the pointer. Cancel, then confirm.
    const int left = sim::Squad_subsLeft_49ED4C(h.w, 0);
    CHECK(left > 0);
    for (bool cancel : {true, false}) {
        click(fe, "STRT");
        ready("PMSUBS");
        auto& list = fe.screen().list("LST1");
        CHECK(list.size() == int(data.sheets[0].squad.size()) && list.size() > 11);
        const auto incoming = list.items[11][1];
        const auto b = fe.screen().bounds(fe.screen().find("LST1"));
        for (int row : {1, 11}) {
            const int x = b.x + 60, y = b.y + row * 19 + 9;
            fe.pointerMove(x, y);
            fe.pointerDown(x, y);
            fe.tick(20);
            fe.pointerUp(x, y);
            fe.tick(20);
        }
        CHECK(list.items[1][1] == incoming);
        if (cancel) {
            click(fe, "IC02");
            CHECK(fe.currentName() == "PMSUBMES");
            click(fe, "BTN1");
        } else click(fe, "IC03");
        ready("PMTEAM1");
        CHECK(sim::Squad_subsLeft_49ED4C(h.w, 0) == left - !cancel);
        CHECK(sim::Squad_pendingCount_66E586(h.w, 0) == !cancel);
    }
    const auto pending = sim::Squad_firstPending_49FA48(h.w, 0);
    CHECK(pending >= 0 && pending < 11);
    const auto replacement = h.w.pl.lineup[0][0xb + pending];
    CHECK(replacement != h.w.pl.lineup[0][pending]);
    click(fe, "IC03");
    CHECK(fe.currentName() == "PMPAUSG");

    // With both sides assigned, changing the away kick taker must not modify the home team.
    auto& controllers = game.selection.controllers;
    controllers.place(0, 0, 1, 0);
    controllers.place(0, 1, 1, 1);
    const auto homeTaker = h.w.teams[0].blk[0x154], awayTaker = h.w.teams[1].blk[0x154];
    click(fe, "TMAN");
    click(fe, "BTL4");
    click(fe, "KICK");
    CHECK(fe.screen().list("TEAM").items.at(0).at(0) == game.data.teamName(1));
    auto select = [&](const char* name, int row) {
        fe.screen().list(name).selected = row;
        fe.send({.id = ui::SM_PROCESS_SELECTION, .senderName = name});
    };
    select("BARS", 0);
    const auto& rows = fe.screen().list("LST1").items;
    const int choice = rows[1][1] == fe.screen().list("BARS").items[0][0] ? 2 : 1;
    select("LST1", choice);
    CHECK(fe.screen().list("BARS").items[0][0] == rows[choice][1]);
    click(fe, "IC03");
    CHECK(h.w.teams[1].blk[0x154] != awayTaker && h.w.teams[0].blk[0x154] == homeTaker);
    CHECK(game.teamManagement.tmmng == saved);
    click(fe, "IC03");
    CHECK(fe.currentName() == "PMPAUSG");
    controllers.reset();
    for (const char* scr : {"MATC", "CTRL", "OPTN"}) { // statistics / controllers / options and back
        click(fe, scr);
        CHECK(fe.currentName() != "PMPAUSG");
        const std::string at = fe.currentName();
        if (std::string_view(scr) == "OPTN") {
            CHECK(at == "PMOPTION");
            shot(fe, "pause_options");
            // The selected football tab must leave its corners clear, including with the bundled 4x art installed.
            const int tab = fe.screen().find("MACH");
            CHECK(tab >= 0);
            bool drawn = false;
            for (auto& c : fe.draw()) {
                auto* image = std::get_if<ui::DrawImage>(&c.cmd);
                if (!image || c.object != tab) continue;
                drawn = true;
                for (const auto& state : image->file->entries)
                    CHECK(state.bitmap && state.bitmap->rgba[3] == 0 && state.bitmap->rgba.back() == 0);
                const int w = image->dst.w, h = image->dst.h;
                image->dst = {0, 0, w, h};
                ui::HiResCompositor hires;
                const auto* px = hires.compose({c}, 4, true, w, h);
                CHECK(px && (*px)[3] == 0 && px->back() == 0);
                const auto center = std::size_t(2 * h) * std::size_t(4 * w) + std::size_t(2 * w);
                CHECK((*px)[center * 4 + 3] == 255);
            }
            CHECK(drawn);
        }
        click(fe, at == "PMMATCH" ? "BUT1" : "IC03");
        if (fe.currentName() != "PMPAUSG") std::fprintf(stderr, "%s -> %s\n", at.c_str(), fe.currentName().c_str());
        CHECK(fe.currentName() == "PMPAUSG");
    }
    // PMCNTRL accepts every machine's slot words, but only this synchronized menu may consume them.
    click(fe, "CTRL");
    CHECK(fe.currentName() == "PMCNTRL");
    fe.setFrameDriven(true, 1);
    auto choose = [&](int scan) {
        fe.keyboardKey(scan, false, false, false, false);
        (void)fe.frameRecord(); // latch the press
        return fe.frameRecord(); // side is reported on release
    };
    auto home = choose(0x4B), away = choose(0x4D);
    auto stale = home;
    stale[1] = 0; // an earlier gameplay pad word with the same low bits
    fe.runFrame({stale, away}, 1);
    auto& table = game.selection.controllers;
    CHECK(fe.ownMachine() == 1 && table.find(0, 0) == -1 && table.find(1, 0) == 0);
    fe.runFrame({home, away}, 1);
    CHECK(table.total == 2 && table.entries[0][0].side == 0 && table.entries[1][0].side == 1);
    fe.setGamepadPads({0x1000u}); // owner's Back -> IC03 -> purge
    fe.runFrame({home, fe.frameRecord()}, 1);
    CHECK(fe.currentName() == "PMPAUSG");
    away[3] = 1; // delayed menu Esc must not close the next screen
    fe.runFrame({home, away}, 1);
    CHECK(h.closed == 0);
    fe.setFrameDriven(false);
    table.reset();
    click(fe, "RESM");
    CHECK(h.closed == 1);
    CHECK(run.tick());
    sim::Team_removeInjured_49F684(h.w, 0); // the restart sequence takes the confirmed substitute
    CHECK(h.w.pl.lineup[0][pending] == replacement);
    open(fe, h, 1);
    click(fe, "QUIT");
    CHECK(fe.currentName() == "PMOVER2");
    CHECK(fe.dialogCode() == 1);
    click(fe, "BTN1");
    if (h.code != 3) std::fprintf(stderr, "code %d closed %d on %s\n", h.code, h.closed, fe.currentName().c_str());
    CHECK(h.code == 3); // 0x57C604 = 3: quit match
    CHECK(h.closed == 2);

    // Golden goal: pmgold before kick-off, target 1..10 committed to 0x65EEF0.
    h.w.opt.gameMode = 6;
    CHECK(ui::pauseMenuScreen(h.w, 0x1C, h) == "PMGOLD");
    open(fe, h, 0x1C);
    CHECK(fe.screen().list("LIN2").size() == 10);
    fe.screen().list("LIN2").selected = 4;
    click(fe, "BUT2");
    CHECK(h.gold == 5);
    CHECK(h.closed == 3);

    // Training: pmscene -> drill LIN4 (type 2) -> pmnumber (one human attacker: min 1 / 1) -> pmobjec2 -> start.
    h.w.opt.gameMode = 1;
    CHECK(ui::pauseMenuScreen(h.w, 1, h) == "PMPAUST");
    open(fe, h, 0x18);
    CHECK(fe.currentName() == "PMSCENE");
    click(fe, "LIN4");
    CHECK(h.training.type == 2);
    CHECK(fe.currentName() == "PMNUMBER");
    CHECK(h.training.minAttackers == 1 && h.training.minDefenders == 1);
    CHECK(fe.screen().list("SWI1").size() == 10);
    click(fe, "BUT2");
    CHECK(fe.currentName() == "PMOBJEC2");
    CHECK(!text(fe, "ATK1").empty());
    click(fe, "BUT1");
    CHECK(h.drills == 1 && h.drill.type == 2);
    CHECK(h.drillStarted == 1);
    CHECK(h.closed == 4);

    // The top button is the penalty shoot-out (type 3): straight to pmobjec2, titled with the penalty drill (English data:
    // button "Penalty Shootout", drill title "Penalties").
    open(fe, h, 0x18);
    CHECK(text(fe, "LIN1").starts_with("Penalt"));
    click(fe, "LIN1");
    CHECK(h.training.type == 3);
    CHECK(fe.currentName() == "PMOBJEC2");
    CHECK(text(fe, "SUBT").starts_with("Penalt"));
    click(fe, "BUT1");
    CHECK(h.drill.type == 3 && h.drill.attackers == 1 && h.drill.keeper2 == 1);

    // Drawn friendly at the end of normal time: pmtie, penalties -> next period 4 and pmhalf.
    h.w.opt.gameMode = 0;
    h.w.match.score[1] = 2, h.w.match.periodIndex = 1;
    CHECK(ui::pauseMenuScreen(h.w, 3, h) == "PMTIE");
    open(fe, h, 3);
    click(fe, "PENT");
    CHECK(h.w.match.nextPeriod == 4);
    CHECK(fe.currentName() == "PMHALF");
    std::puts("pause screens: ok");
    return 0;
}
