// Scripted season / custom competition / Dream League flows through the front-end controllers on the original
// data: creation via the team pickers, tables, fixtures, the simulate path to the end of a season and the
// play-match hand-off (MatchSetup with the competition fixture, result folded back by ingestResult).
#include "check.hpp"
#include "f99/ui/frontend.hpp"

#include <cstdio>
#include <format>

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

void yes(ui::FrontEnd& fe) {
    CHECK(fe.currentName() == "MESSAGE");
    click(fe, "BTN1");
}

// From a table screen: simulate human matches via the fixtures screen until the competition ends.
int simulateToEnd(ui::FrontEnd& fe, gameplay::Game& g, int limit) {
    int steps = 0;
    while (!g.competition.finished() && steps++ < limit) {
        if (g.competition.waitingForTable() || fe.screen().find("IC10") < 0) {
            fe.send({.id = ui::SM_FORWARD});
            fe.tick(20);
            if (fe.currentName() == "SSTADIUM" || fe.currentName() == "ESTADIUM") fe.send({.id = ui::SM_BACKWARD}), fe.tick(20);
            continue;
        }
        click(fe, "IC10");
        CHECK(fe.currentName() == "SFIXTURE" || fe.currentName() == "EFIXTURE");
        if (g.competition.finished()) break;
        if (!g.competition.waitingForTable()) {
            click(fe, "SIMU");
            yes(fe);
            CHECK(fe.currentName() == "MESSAGE"); // result
            click(fe, "BTN1");
        }
        fe.send({.id = ui::SM_FORWARD});
        fe.tick(20);
        if (fe.currentName() == "SFIXTURE" || fe.currentName() == "EFIXTURE") fe.send({.id = ui::SM_BACKWARD}), fe.tick(20);
    }
    return steps;
}

} // namespace

int main() {
    auto root = gameDirOrSkip();
    setenv("XDG_DATA_HOME", "/tmp/f99_test_frontend_season", 1);
    auto game = gameplay::Game::load(root);
    game.selection.controllerSides = {0};
    game.seed = 1234;
    ui::Resources res(root, ui::Language::English);
    ui::FrontEnd fe(res, game);
    fe.gotoScreen("MATCHSEL");
    fe.tick(20);

    // ---- predefined league season: SEASMENU LEG1 -> SPFTEAM (mode 11), human = first team -> SLEASTND -----
    click(fe, "SEBN");
    CHECK(fe.currentName() == "SEASMENU");
    click(fe, "LEG1");
    CHECK(fe.currentName() == "SPFTEAM" && std::uint8_t(game.mode) == 11);
    CHECK(fe.screen().list("LI01").size() == 12);
    click(fe, "BTN1");
    click(fe, "IC03");
    CHECK(fe.currentName() == "SLEASTND" && game.competition.active());
    CHECK(game.competition.humanTeams().size() == 1);
    CHECK(fe.screen().list("STAT").size() >= 8);
    { // SFIXTURE "Play" checkboxes (0x4AEFF0): toggling a CPU match's box sets its human bit (0x4CA620)
        click(fe, "IC10");
        CHECK(fe.currentName() == "SFIXTURE");
        auto ms = game.competition.matchesInDateOrder();
        int top = fe.screen().list("LIST").top, row = -1;
        for (int r = 0; r < 10 && row < 0; ++r)
            if (std::size_t(top + r) < ms.size() && !ms[std::size_t(top + r)].played && !ms[std::size_t(top + r)].user) row = r;
        CHECK(row >= 0);
        std::string ck = std::format("CK{:02d}", row + 1);
        const auto idx = ms[std::size_t(top + row)].index;
        CHECK(!fe.screen().check(ck));
        click(fe, ck);
        CHECK(fe.screen().check(ck) && game.competition.match(idx).user);
        click(fe, ck);
        CHECK(!fe.screen().check(ck) && !game.competition.match(idx).user);
        fe.send({.id = ui::SM_BACKWARD});
        fe.tick(20);
        CHECK(fe.currentName() == "SLEASTND");
    }
    int steps = simulateToEnd(fe, game, 200);
    std::printf("league season finished after %d steps (type %d)\n", steps, game.competition.type());
    CHECK(game.competition.finished());
    {
        auto ph = game.competition.phases();
        CHECK(!ph.empty() && ph[0].table.size() >= 8 && ph[0].table[0].played > 0);
    }
    fe.gotoScreen("SLEASTND");
    fe.tick(20);
    fe.send({.id = ui::SM_FORWARD}); // finished -> 0x4AF920 -> matchsel
    fe.tick(20);
    CHECK(fe.currentName() == "MATCHSEL");

    // ---- custom league: SLECREAT (8 teams) -> STEAM, CPU select fills, -> SLEASTND; play path ------------
    click(fe, "SEBN");
    click(fe, "LEG2");
    CHECK(fe.currentName() == "SLECREAT" && std::uint8_t(game.mode) == 9);
    fe.screen().list("LST2").selected = 6; // 8 teams
    click(fe, "IC03");
    CHECK(fe.currentName() == "STEAM");
    click(fe, "BTN1"); // CPU
    click(fe, "BTN1"); // human
    click(fe, "CPUS");
    yes(fe);
    CHECK(fe.screen().list("LST1").size() == 8);
    click(fe, "IC03");
    CHECK(fe.currentName() == "SLEASTND" && game.competition.type() == 0x15);
    CHECK(fe.screen().list("STAT").size() == 8);
    // play the human match: table -> SSTADIUM -> SCONTROL -> SLOAD hands over the fixture
    fe.send({.id = ui::SM_FORWARD});
    fe.tick(20);
    CHECK(fe.currentName() == "SSTADIUM");
    click(fe, "IC03");
    CHECK(fe.currentName() == "SCONTROL");
    click(fe, "IC03"); // SLOAD: its first SM_TICK hands the fixture over (0x4ED4BC)
    auto m = fe.takeMatchRequest();
    CHECK(m && m->competitionFixture >= 0 && m->mode == 9);
    auto fixture = game.competition.match(std::uint16_t(m->competitionFixture));
    CHECK(int(game.data.teamIndex(fixture.home)) == m->teams[0]);
    gameplay::MatchResult r;
    r.goals = {3, 1};
    gameplay::ingestResult(game, *m, r);
    fe.matchFinished(true);
    fe.tick(20);
    CHECK(fe.currentName() == "SLEASTND");
    fixture = game.competition.match(std::uint16_t(m->competitionFixture));
    CHECK(fixture.played && fixture.homeGoals == 3 && fixture.awayGoals == 1);
    std::printf("custom league: played %s 3-1\n", game.data.teamName(std::size_t(m->teams[0])).c_str());

    // ---- custom cup with groups: SCPCREAT defaults (16 teams, 2 groups) -> STEAM -> SCGROUP -> SCUPSTND ---
    fe.gotoScreen("MATCHSEL");
    fe.tick(20);
    click(fe, "SEBN");
    click(fe, "CUP2");
    CHECK(fe.currentName() == "SCPCREAT" && std::uint8_t(game.mode) == 8);
    click(fe, "IC03");
    CHECK(fe.currentName() == "STEAM");
    click(fe, "CPUS");
    yes(fe);
    click(fe, "IC03");
    CHECK(fe.currentName() == "SCGROUP" && game.competition.type() == 0x14);
    CHECK(fe.screen().list("GRA1").size() == 16);
    click(fe, "RND1"); // RANDOMISE the draw
    CHECK(fe.currentName() == "SCGROUP" && game.competition.randomiseCount() == 1);
    click(fe, "IC03");
    CHECK(fe.currentName() == "SCUPSTND");
    steps = simulateToEnd(fe, game, 300);
    std::printf("custom cup finished after %d steps\n", steps);
    CHECK(game.competition.finished());

    // ---- European Dream League: ETEAM -> EGROUP (RANDOMISE) -> ESTAND -> simulated to the end -----------
    fe.gotoScreen("MATCHSEL");
    fe.tick(20);
    click(fe, "ESBN");
    CHECK(fe.currentName() == "ETEAM" && game.mode == gameplay::GameMode::DreamLeague);
    click(fe, "BTN2");
    click(fe, "IC03");
    CHECK(fe.currentName() == "EGROUP" && game.competition.type() == 16);
    auto before = game.competition.phases()[0].teams;
    click(fe, "RND1");
    CHECK(game.competition.randomiseCount() == 1);
    CHECK(game.competition.phases()[0].teams != before || game.competition.phases()[1].teams.size() > 0);
    click(fe, "IC03");
    CHECK(fe.currentName() == "ESTAND");
    steps = simulateToEnd(fe, game, 300);
    std::printf("dream league finished after %d steps\n", steps);
    CHECK(game.competition.finished());
    return 0;
}
