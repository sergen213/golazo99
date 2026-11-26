// Team management transfers, SAVEGAME/LOADGAME slots and the original game%04d.sav export/import (RefPack
// compressor round trip, CRC-16/ARC 0xFBEA header checksums) through the front-end controllers.
#include "check.hpp"
#include "f99/formats/refpack.hpp"
#include "f99/gameplay/save.hpp"
#include "f99/ui/frontend.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>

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
void select(ui::FrontEnd& fe, const char* list, int row) {
    fe.screen().list(list).selected = row;
    fe.send({.id = ui::SM_PROCESS_SELECTION, .senderName = list});
    fe.tick(20);
}
void ok(ui::FrontEnd& fe) {
    CHECK(fe.currentName() == "MESSAGE");
    click(fe, "BTN1");
}

} // namespace

int main() {
    // RefPack compressor: round trip on mixed literal / repetitive data, smaller than the input.
    {
        std::mt19937 rng(7);
        std::vector<std::uint8_t> d;
        for (int i = 0; i < 300000; ++i) d.push_back(i % 3000 < 1500 ? std::uint8_t(rng()) : std::uint8_t(i / 7));
        auto c = formats::refpack::compress(d);
        std::size_t used = 0;
        CHECK(formats::refpack::decompress(c, &used) == d && used == c.size() && c.size() < d.size());
        CHECK(formats::refpack::decompress(formats::refpack::compress(std::vector<std::uint8_t>{1, 2})) == (std::vector<std::uint8_t>{1, 2}));
    }

    auto root = gameDirOrSkip();
    std::filesystem::remove_all("/tmp/f99_test_frontend_teamsave");
    setenv("XDG_DATA_HOME", "/tmp/f99_test_frontend_teamsave", 1);
    auto game = gameplay::Game::load(root);
    game.selection.controllerSides = {0};
    game.seed = 99;
    ui::Resources res(root, ui::Language::English);
    ui::FrontEnd fe(res, game);
    fe.gotoScreen("MATCHSEL");
    fe.tick(20);

    // League season, one simulated day.
    click(fe, "SEBN");
    click(fe, "LEG1");
    click(fe, "BTN1");
    click(fe, "IC03");
    CHECK(fe.currentName() == "SLEASTND");
    click(fe, "IC10");
    click(fe, "SIMU");
    ok(fe);
    ok(fe); // result
    fe.send({.id = ui::SM_BACKWARD});
    fe.tick(20);
    CHECK(fe.currentName() == "SLEASTND" && game.competition.matchDay() > 0);

    // TMMENU (IC08) -> TMTRANFR: sell the first player of the managed team to the right-hand team.
    click(fe, "IC08");
    CHECK(fe.currentName() == "TMMENU");
    click(fe, "TRAN");
    CHECK(fe.currentName() == "TMTRANFR");
    CHECK(fe.screen().list("LST1").size() >= 16 && fe.screen().list("LST2").size() >= 16);
    select(fe, "LST1", 0);
    ok(fe); // "You have 3000 transfers left. Sell ... ?" -> yes
    CHECK(game.teamManagement.transfers.size() == 1);
    click(fe, "IC03");
    CHECK(fe.currentName() == "TMMENU");
    click(fe, "IC03");
    CHECK(fe.currentName() == "SLEASTND");

    // SAVEGAME (IC05) slot 3, then the "Game Saved" message.
    click(fe, "IC05");
    CHECK(fe.currentName() == "SAVEGAME" && fe.screen().list("TEAM").size() == 100);
    fe.screen().list("TEAM").selected = 3;
    click(fe, "IC05");
    ok(fe);
    CHECK(std::filesystem::exists(gameplay::slotPath(3)));
    CHECK(fe.currentName() == "SAVEGAME" && fe.screen().list("TEAM").items[3][0] == gameplay::competitionTitle(game));
    click(fe, "IC03");
    CHECK(fe.currentName() == "SLEASTND");

    // Original game%04d.sav: header magics/checksums and an import that restores the same competition block.
    auto sav = gameplay::exportOriginalSave(game);
    CHECK(sav.size() > 0xA0 && sav[0x88] == 'a' && sav[0x8B] == 'F' && sav[0x8C] == 'c' && sav[0x8F] == '9');
    std::ofstream("/tmp/f99_test_frontend_teamsave/game0000.sav", std::ios::binary).write(reinterpret_cast<const char*>(sav.data()), std::streamsize(sav.size())); // reverse/gameplay/oracle/osave.py input
    auto rawState = game.competition.save(game);
    std::ofstream("/tmp/f99_test_frontend_teamsave/state.bin", std::ios::binary).write(reinterpret_cast<const char*>(rawState.data()), std::streamsize(rawState.size()));
    auto fresh = gameplay::Game::load(root);
    gameplay::importOriginalSave(sav, fresh);
    CHECK(fresh.competition.save(fresh) == game.competition.save(game));
    CHECK(fresh.teamManagement.transfers.size() == 1 && std::uint8_t(fresh.mode) == 11);
    sav[0x30] ^= 1;
    bool threw = false;
    try { gameplay::importOriginalSave(sav, fresh); } catch (const std::runtime_error&) { threw = true; }
    CHECK(threw); // header checksum +0x94

    // LOADGAME from Match Select: slot 3 back to the league table.
    auto day = game.competition.matchDay();
    game.competition = gameplay::Competition{};
    fe.gotoScreen("MATCHSEL");
    fe.tick(20);
    click(fe, "IC06");
    CHECK(fe.currentName() == "LOADGAME");
    fe.screen().list("TEAM").selected = 3;
    click(fe, "IC06");
    CHECK(fe.currentName() == "SLEASTND" && game.competition.active() && game.competition.matchDay() == day);
    std::puts("team management + saves ok");
    return 0;
}
