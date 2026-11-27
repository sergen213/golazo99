// Scripted front-end navigation on the original data: Match Select -> Friendly -> team select ->
// stadium -> controllers -> loading screen -> kick-off request (MatchSetup), plus the options screen.
#include "check.hpp"
#include "f99/gameplay/team_select.hpp"
#include "f99/ui/frontend.hpp"

#include <cstdio>
#include <cstring>

using namespace f99;

namespace {

void click(ui::FrontEnd& fe, std::string_view obj) {
    int o = fe.screen().find(obj);
    if (o < 0) std::fprintf(stderr, "no %.*s on %s\n", int(obj.size()), obj.data(), fe.currentName().c_str());
    CHECK(o >= 0);
    auto b = fe.screen().bounds(o);
    fe.pointerMove(b.x + b.w / 2, b.y + b.h / 2);
    fe.pointerDown(b.x + b.w / 2, b.y + b.h / 2);
    fe.tick(20);
    fe.pointerUp(b.x + b.w / 2, b.y + b.h / 2);
    fe.tick(20);
}

std::vector<std::string> texts(ui::FrontEnd& fe) {
    std::vector<std::string> out;
    for (auto& c : fe.draw())
        if (auto* t = std::get_if<ui::DrawText>(&c.cmd)) out.push_back(t->text);
    return out;
}

bool hasText(ui::FrontEnd& fe, std::string_view s) {
    for (auto& t : texts(fe))
        if (t == s) return true;
    return false;
}

} // namespace

int main() {
    auto root = gameDirOrSkip();
    setenv("XDG_DATA_HOME", "/tmp/f99_test_frontend_flow", 1);
    auto game = gameplay::Game::load(root);
    game.selection.controllerSides = {0};
    ui::Resources res(root, ui::Language::English);
    ui::FrontEnd fe(res, game);
    fe.gotoScreen("MATCHSEL");
    fe.tick(20);
    CHECK(fe.currentName() == "MATCHSEL");

    // Friendly: mode 2, team select with the English defaults (0x4AE39C: league 37, teams 215 v 203).
    click(fe, "FRBN");
    CHECK(fe.currentName() == "FTEAM");
    CHECK(game.mode == gameplay::GameMode::Friendly);
    auto d = gameplay::defaultFriendlyTeams(0);
    CHECK(game.selection.sides[0].team == int(game.data.teamIndex(d[1])));
    CHECK(game.selection.sides[1].team == int(game.data.teamIndex(d[2])));
    const std::string homeName = game.data.teamName(std::size_t(game.selection.sides[0].team));
    if (getenv("F99_DUMP")) {
        for (auto& c : fe.draw())
            if (auto* t = std::get_if<ui::DrawText>(&c.cmd)) std::printf("text: %s z=%d box=%d,%d,%d,%d argb=%08x\n", t->text.c_str(), c.z, t->box.x, t->box.y, t->box.w, t->box.h, t->argb);
    }
    CHECK(fe.screen().list("LI01").size() > 0);
    // Away side: next team in its league (BTR4 = right team list, next).
    int awayBefore = game.selection.sides[1].team;
    click(fe, "BTR4");
    CHECK(game.selection.sides[1].team != awayBefore && game.selection.sides[1].team >= 0);
    // Continue: stadium, next stadium row, controllers, loading -> kick-off.
    click(fe, "IC03");
    CHECK(fe.currentName() == "FSTADIUM");
    click(fe, "STA1");
    int stadium = game.selection.stadium;
    // 0x4EC637: init selects the row whose code is the home team's stadium (team +0x71); a click = next row.
    auto rows = gameplay::stadiumRows();
    int home = gameplay::homeStadiumCode(game.data, std::size_t(game.selection.sides[0].team));
    std::size_t start = 0;
    while (start < rows.size() && rows[start].code != home) ++start;
    CHECK(start < rows.size());
    CHECK(stadium == rows[(start + 1) % rows.size()].code);
    click(fe, "IC03");
    CHECK(fe.currentName() == "FCONTROL");
    click(fe, "IC03"); // -> FLOAD, whose first SM_TICK hands over to the match (0x4ED4BC -> 0x45C1C0)
    auto m = fe.takeMatchRequest();
    CHECK(m.has_value());
    CHECK(m->mode == 2);
    CHECK(m->teams[0] == game.selection.sides[0].team && m->teams[1] == game.selection.sides[1].team);
    CHECK(m->stadium == stadium);
    CHECK(m->sheets[0].team.id == d[1] && m->sheets[0].squad.size() >= 11);
    CHECK(m->controllerSides.size() == 1 && m->controllerSides[0] == -1);
    CHECK(m->options.halfLengthMinutes == 4); // default options: half length index 0 (0x44E294)
    fe.tick(20);
    CHECK(fe.currentName() == "MATCHSEL");

    // Options: GAME tab, change offside (row 1 -> AR04 = next), forward commits into game.options.
    click(fe, "OPBN");
    CHECK(fe.currentName() == "FOPTION");
    click(fe, "GAME");
    std::uint8_t before = game.options[gameplay::opt::Offside];
    click(fe, "AR04");
    fe.send({.id = ui::SM_FORWARD});
    fe.tick(20);
    CHECK(game.options[gameplay::opt::Offside] == (before ? 0 : 1));
    CHECK(fe.currentName() == "MATCHSEL");

    // CREDITS (0x4FE7D8): first page after 12 ticks (0x4FEABC), title 4767 on FAD1, fading in over FADESPEED frames;
    // after 38 more ticks the page fades out and the next block (4705, one name) comes in.
    click(fe, "IC07");
    CHECK(fe.currentName() == "CREDITS");
    for (int i = 0; i < 12; ++i) fe.tick(20);
    auto& fad1 = fe.screen().fade("FAD1");
    CHECK(fad1.lines.size() == 1 && fad1.lines[0] == *res.text(4767) && fad1.state == 1);
    for (int i = 0; i < 38 + 12; ++i) fe.tick(20);
    CHECK(fad1.lines[0] == *res.text(4705) && fe.screen().fade("FAD2").lines == std::vector<std::string>{"Bruce McMILLAN"});
    fe.pointerDown(100, 100), fe.pointerUp(100, 100);
    fe.tick(20);
    CHECK(fe.currentName() == "MATCHSEL");
    std::printf("friendly %s v %s at stadium %d: ok\n", homeName.c_str(), game.data.teamName(std::size_t(m->teams[1])).c_str(), stadium);
    return 0;
}
