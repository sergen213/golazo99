// Scripted season / custom competition / Dream League flows through the front-end controllers on the original
// data: creation via the team pickers, tables, fixtures, the simulate path to the end of a season and the
// play-match hand-off (MatchSetup with the competition fixture, result folded back by ingestResult).
#include "check.hpp"
#include "f99/ui/frontend.hpp"
#include "f99/formats/png.hpp"

#include <cstdio>
#include <format>
#include <fstream>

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
    fe.send({.id = ui::SM_FORWARD}); // finished -> 0x4AF920: trophy match (sfload) for a human champion, else matchsel
    fe.tick(20);
    // the trophy decision itself: test_frontend_gameplay. SFLOAD's first SM_TICK requests the match and resumes on
    // MATCHSEL at once (matchFinished(false)), so the loading screen is gone after the ticks; its painter moved 2 -> 3.
    const bool trophy = game.trophyState >= 2;
    CHECK(fe.currentName() == "MATCHSEL");
    if (trophy) { // 0x4AAAA8: type 0x17; SFLOAD's match: the trophy team on both sides, presentation 1
        CHECK(game.trophyState == 3 && game.competition.type() == 0x17 && game.trophyTeam == game.competition.humanTeams()[0]);
        auto t = fe.takeMatchRequest();
        CHECK(t && t->competitionFixture < 0 && t->teams[0] == t->teams[1]);
        CHECK(t->options.presentationMode == 1 && t->options.presentationResult == (game.trophySide == 0 ? 2 : 0));
        fe.matchFinished(true);
        fe.tick(20);
        CHECK(fe.currentName() == "MATCHSEL");
    }
    { // loading painter 0x4ED560 (SM_INIT only): trophy team, state 2 -> 3 (0x4AF7AC), 11 starters + position labels
        game.trophyState = 2, game.trophyTeam = game.competition.humanTeams()[0];
        fe.pushPopup("SFLOAD");
        auto& s = fe.screen();
        const auto ti = game.data.teamIndex(game.trophyTeam);
        std::printf("trophy load: %s, %d names, first '%s' / '%s'\n", s.text("T1TX").c_str(), s.list("TMT1").size(),
                    s.list("TMT1").size() ? s.list("TMT1").items[0][0].c_str() : "", s.list("P1TX").size() ? s.list("P1TX").items[0][0].c_str() : "");
        CHECK(game.trophyState == 3 && s.text("T1TX") == game.data.teamName(ti));
        CHECK(s.list("TMT1").size() == 11 && s.list("P1TX").size() == 11 && s.find("FLG2") < 0); // SFLOAD: one side only
        game.trophyState = 0;
        fe.gotoScreen("MATCHSEL");
        fe.tick(20);
    }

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
    CHECK(m->options.tieBreak == 0); // a league fixture can finish level
    { // 0x52D530 intro / setup inputs on the custom league's first human fixture (8 teams, nothing played)
        CHECK(m->introEf3c == 0); // the first date of the stage (0x52DABE)
        CHECK(m->setupC0[0] == 8 && m->setupC0[1] == 8); // +0xC0 = phase team count (0x52D930)
        // 0x554324 with every other team winning out: never alone first / second, always alone last (bits 3..5);
        // flag 0x200 (last league match) clear
        CHECK(m->setupFlags[0] == 0x38 && m->setupFlags[1] == 0x38);
        const auto& db = game.data.db.teams;
        const bool derby = db[std::size_t(m->teams[0])].rivalTeamId == db[std::size_t(m->teams[1])].id ||
                           db[std::size_t(m->teams[1])].rivalTeamId == db[std::size_t(m->teams[0])].id;
        CHECK(m->introEf4c == (derby ? 2 : 0));
    }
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
    { // SCPKNOC AREA bracket (0x51B85C / 0x51C24C) of the finished cup's knock-out stage
        const int kind = game.competition.structureKind();
        fe.gotoScreen("SCPKNOC");
        fe.tick(20);
        const auto& bm = fe.screen().bracket("AREA");
        std::size_t drawn = 0, bubbles = 0, lines = 0;
        for (const auto& r : bm.rounds) drawn += r.size() && r[0].drawn;
        for (const auto& c : fe.screen().draw()) {
            if (c.object < 0 || fe.screen().name(c.object) != "AREA") continue;
            bubbles += std::holds_alternative<ui::DrawImage>(c.cmd), lines += std::holds_alternative<ui::DrawRect>(c.cmd);
        }
        std::printf("bracket: kind %d, %zu rounds (%zu drawn), winner %s, %zu bubbles, %zu lines\n", kind, bm.rounds.size(), drawn,
                    bm.winner ? bm.winner->c_str() : "-", bubbles, lines);
        if (const char* dir = std::getenv("F99_SHOT_DIR")) { // visual check: <dir>/scpknoc.png
            const auto png = formats::encodePng(ui::kVirtualWidth, ui::kVirtualHeight, ui::composite(fe.draw()));
            std::ofstream(std::string(dir) + "/scpknoc.png", std::ios::binary).write(reinterpret_cast<const char*>(png.data()), std::streamsize(png.size()));
        }
        // the finished group stage is no knock-out stage (kind != 1): one column of 16 brackets (0x51BA9E)
        CHECK(kind != 1 && bm.rounds.size() == 1 && bm.rounds[0].size() == 16 && bubbles > 0 && lines > 0);
    }
    { // knock-out only cup (SCPCREAT LST1 1, 16 teams): SCPKNOC AREA bracket before and after the rounds
        fe.gotoScreen("MATCHSEL");
        fe.tick(20);
        click(fe, "SEBN");
        click(fe, "CUP2");
        fe.screen().list("LST1").selected = 1;
        fe.screen().list("LST3").selected = 2;
        click(fe, "IC03");
        CHECK(fe.currentName() == "STEAM");
        click(fe, "CPUS");
        yes(fe);
        click(fe, "IC03");
        std::printf("knock-out cup: %s, kind %d\n", fe.currentName().c_str(), game.competition.structureKind());
        CHECK(game.competition.structureKind() == 1);
        fe.gotoScreen("SCPKNOC");
        fe.tick(20);
        {
            const auto& bm = fe.screen().bracket("AREA");
            CHECK(bm.rounds.size() == 4 && bm.rounds[0].size() == 8 && bm.rounds[3].size() == 1); // 0x592B96 row 3
            CHECK(bm.rounds[0][0].drawn && !bm.rounds[1][0].drawn && !bm.winner);
            CHECK(bm.rounds[0][0].homeScore[0] == -1 && !bm.rounds[0][0].home.empty());
        }
        simulateToEnd(fe, game, 300);
        CHECK(game.competition.finished());
        fe.gotoScreen("SCPKNOC");
        fe.tick(20);
        const auto& bm = fe.screen().bracket("AREA");
        CHECK(bm.rounds.size() == 4 && bm.rounds[3][0].drawn && bm.rounds[3][0].homeScore[0] >= 0 && bm.winner && !bm.winner->empty());
        const auto& f = bm.rounds[3][0]; // the final's winner is the champion
        const int hg = f.homeScore[0] + std::max(f.homeScore[1], 0), ag = f.awayScore[0] + std::max(f.awayScore[1], 0);
        if (hg != ag) CHECK(*bm.winner == (hg > ag ? f.home : f.away));
        { // SBAR (vertical) / SBR2 (horizontal) scroll bars (class 0x51831C, TargetID AREA): a press past the thumb pages
          // the bracket (OMSBAR_PAGEDOWN / PAGERIGHT, 0x51B775 / 0x51B37E), a thumb drag sets its position (SETPOSV)
            auto& s = fe.screen();
            (void)s.draw();
            const int areaH = s.layout().object("AREA")->height, areaW = s.layout().object("AREA")->width;
            std::printf("bracket scroll: content %dx%d, limits %d,%d\n", bm.contentW, bm.contentH, bm.maxX, bm.maxY);
            CHECK(bm.contentH > areaH && bm.maxY == bm.contentH + 20 - areaH); // 8 brackets in round 0: TELLHEIGHT - 20
            const ui::Rect v = s.bounds(s.find("SBAR")), h = s.bounds(s.find("SBR2"));
            fe.pointerMove(v.x + 6, v.y + v.h - 10), fe.pointerDown(v.x + 6, v.y + v.h - 10), fe.pointerUp(v.x + 6, v.y + v.h - 10);
            CHECK(bm.scrollY == std::min(100, bm.contentH - areaH));
            const ui::Screen::ScrollBarGeom g = s.scrollBar(s.find("SBAR"));
            CHECK(g.thumb > g.start);
            const int ty = v.y + int(g.thumb) + 5;
            fe.pointerMove(v.x + 6, ty), fe.pointerDown(v.x + 6, ty), fe.pointerMove(v.x + 6, ty - 1000), fe.pointerUp(v.x + 6, ty - 1000);
            CHECK(bm.scrollY == 0 && s.scrollBar(s.find("SBAR")).thumb == g.start);
            if (bm.maxX > 0) {
                fe.pointerMove(h.x + h.w - 10, h.y + 6), fe.pointerDown(h.x + h.w - 10, h.y + 6), fe.pointerUp(h.x + h.w - 10, h.y + 6);
                CHECK(bm.scrollX == std::min(100, bm.contentW - areaW));
            }
        }
        if (const char* dir = std::getenv("F99_SHOT_DIR")) {
            const auto png = formats::encodePng(ui::kVirtualWidth, ui::kVirtualHeight, ui::composite(fe.draw()));
            std::ofstream(std::string(dir) + "/scpknoc_ko.png", std::ios::binary).write(reinterpret_cast<const char*>(png.data()), std::streamsize(png.size()));
        }
    }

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
    { // 0x52D760: a friendly between rivals sets 0x65EF4C bit 1; the one-off record (stage kind 8) keeps 0x65EF10
        gameplay::Game g = gameplay::Game::load(root);
        g.mode = gameplay::GameMode::Friendly;
        std::size_t a = 0;
        while (a < g.data.db.teams.size() && (g.data.db.teams[a].rivalTeamId == 0 || g.data.teamIndex(g.data.db.teams[a].rivalTeamId) == std::size_t(-1))) ++a;
        CHECK(a < g.data.db.teams.size());
        g.selection.sides[0].team = int(a), g.selection.sides[1].team = int(g.data.teamIndex(g.data.db.teams[a].rivalTeamId));
        g.selection.timeOfDay = 2;
        gameplay::startOneOffMatch(g);
        auto s = gameplay::makeMatchSetup(g);
        CHECK(s.introEf4c == 2 && s.timeOfDay == 2);
        g.selection.sides[1].team = int(a == 0 ? 1 : 0);
        if (g.data.db.teams[std::size_t(g.selection.sides[1].team)].id != g.data.db.teams[a].rivalTeamId) {
            gameplay::startOneOffMatch(g);
            CHECK(gameplay::makeMatchSetup(g).introEf4c == 0);
        }
    }
    return 0;
}
