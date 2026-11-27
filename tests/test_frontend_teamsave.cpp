// Team management transfers, SAVEGAME/LOADGAME slots and the original game%04d.sav export/import (RefPack
// compressor round trip, CRC-16/ARC 0xFBEA header checksums) through the front-end controllers.
#include "check.hpp"
#include "f99/file.hpp"
#include "f99/formats/refpack.hpp"
#include "f99/gameplay/save.hpp"
#include "f99/gameplay/tactics.hpp"
#include "f99/gameplay/team_management.hpp"
#include "f99/ui/frontend.hpp"

#include <cstdio>
#include <cstring>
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
    { // 0x4EE5EC rows "I.Name;position;value" and 0x4EE684 bank "£%s" (FCLG 0xA43)
        const auto& row = fe.screen().list("LST1").items[0];
        CHECK(row.size() == 3 && row[0].size() > 2 && row[0][1] == '.' && !row[1].empty() && std::atoi(row[2].c_str()) > 0);
        CHECK(fe.screen().text("BNK3").starts_with(game.data.string(0xA43).substr(0, 1)));
    }
    select(fe, "LST1", 0);
    ok(fe); // "You have 3000 transfers left. Sell ... ?" -> yes
    CHECK(game.teamManagement.transfers.size() == 1);
    click(fe, "IC03");
    CHECK(fe.currentName() == "TMMENU");
    // IGM strategy (0x49012C): one more defender (BTN2 -> TXT6 OMLIST_CURRIGHT, 0x525A80 compensates midfield /
    // attack), IC03 saves it into tmmng.db (0x49066C -> 0x525668); the line-up (0x490D0C) swaps a starter and a sub.
    auto managed = game.data.teamIndex(game.competition.humanTeams()[0]);
    auto before = gameplay::buildTacticsBlock(game, managed);
    click(fe, "IGMS");
    CHECK(fe.currentName() == "TMFORMA");
    int def = fe.screen().list("TXT6").selected;
    click(fe, "BTN2");
    CHECK(fe.screen().list("TXT6").selected == (def < 5 ? def + 1 : 1));
    click(fe, "BTR1");
    CHECK(fe.currentName() == "TMPOSITN" && fe.screen().field("FELD").players.size() == 11);
    click(fe, "IC03");
    CHECK(fe.currentName() == "TMMENU" && gameplay::findTmmng(game, game.data.db.teams[managed].id));
    auto after = gameplay::buildTacticsBlock(game, managed);
    CHECK(after[0xA + 3] + after[0xA + 2] != before[0xA + 3] + before[0xA + 2]); // formation 0 defenders changed
    click(fe, "STRT");
    CHECK(fe.currentName() == "TMSTART");
    int rows = fe.screen().list("LST1").size();
    CHECK(rows >= 16);
    select(fe, "LST1", 1);
    select(fe, "LST1", rows - 1);
    click(fe, "IC03");
    auto swapped = gameplay::buildTacticsBlock(game, managed);
    CHECK(swapped != after);
    click(fe, "IC03");
    CHECK(fe.currentName() == "SLEASTND");

    // SAVEGAME (IC05) slot 3, then the "Game Saved" message.
    click(fe, "IC05");
    CHECK(fe.currentName() == "SAVEGAME" && fe.screen().list("TEAM").size() == 100);
    fe.screen().list("TEAM").selected = 3;
    click(fe, "IC05");
    ok(fe);
    CHECK(std::filesystem::exists(gameplay::slotPath(3)));
    { // native save v1 (TMGT = packed xfer records only) still loads after the v2 container change
        auto v2 = f99::readFile(gameplay::slotPath(3));
        std::vector<std::uint8_t> v1(v2.begin(), v2.begin() + 8);
        v1.insert(v1.end(), {1, 0, 0, 0});
        for (std::size_t p = 12; p + 8 <= v2.size();) {
            std::string tag(v2.begin() + std::ptrdiff_t(p), v2.begin() + std::ptrdiff_t(p + 4));
            std::uint32_t n = v2[p + 4] | v2[p + 5] << 8 | v2[p + 6] << 16 | std::uint32_t(v2[p + 7]) << 24;
            std::vector<std::uint8_t> body(v2.begin() + std::ptrdiff_t(p + 8), v2.begin() + std::ptrdiff_t(p + 8 + n));
            if (tag == "TMGT") {
                body.clear();
                for (const auto& t : game.teamManagement.transfers)
                    for (int i = 0; i < 4; ++i) body.push_back(std::uint8_t(t.pack() >> (8 * i)));
            }
            v1.insert(v1.end(), tag.begin(), tag.end());
            for (int i = 0; i < 4; ++i) v1.push_back(std::uint8_t(body.size() >> (8 * i)));
            v1.insert(v1.end(), body.begin(), body.end());
            p += 8 + n;
        }
        f99::writeFile("/tmp/f99_test_frontend_teamsave/v1.f99s", v1);
        auto old = gameplay::Game::load(root);
        gameplay::readSave("/tmp/f99_test_frontend_teamsave/v1.f99s", old);
        CHECK(old.teamManagement.transfers.size() == game.teamManagement.transfers.size() && old.competition.save(old) == game.competition.save(game));
    }
    { // 0x4FCD9D: "home v away" of the current match | competition title
        const auto* m = game.competition.currentMatch();
        CHECK(m != nullptr);
        auto team = [&](std::uint16_t id) { return game.data.teamName(game.data.teamIndex(id)); };
        const auto& row = fe.screen().list("TEAM").items[3];
        CHECK(fe.currentName() == "SAVEGAME" && row[1] == gameplay::competitionTitle(game));
        CHECK(row[0] == team(m->home) + " " + game.data.string(0xA3F) + " " + team(m->away));
    }
    click(fe, "IC03");
    CHECK(fe.currentName() == "SLEASTND");

    // Original game%04d.sav: header magics/checksums and an import that restores the same competition block
    // and all four user tables (0x439B88 mask 0xF).
    game.teamManagement.tmmng.push_back({0x123});
    game.teamManagement.customTeams.push_back({1, 2, 3});
    game.teamManagement.customPlayers.push_back({4, 5});
    auto sav = gameplay::exportOriginalSave(game);
    CHECK(sav.size() > 0xA0 && sav[0x88] == 'a' && sav[0x8B] == 'F' && sav[0x8C] == 'c' && sav[0x8F] == '9');
    std::ofstream("/tmp/f99_test_frontend_teamsave/game0000.sav", std::ios::binary).write(reinterpret_cast<const char*>(sav.data()), std::streamsize(sav.size())); // reverse/gameplay/oracle/osave.py input
    auto rawState = game.competition.save(game);
    std::ofstream("/tmp/f99_test_frontend_teamsave/state.bin", std::ios::binary).write(reinterpret_cast<const char*>(rawState.data()), std::streamsize(rawState.size()));
    auto fresh = gameplay::Game::load(root);
    gameplay::importOriginalSave(sav, fresh);
    CHECK(fresh.competition.save(fresh) == game.competition.save(game));
    CHECK(fresh.teamManagement.transfers.size() == 1 && std::uint8_t(fresh.mode) == 11);
    CHECK(fresh.teamManagement.tmmng == game.teamManagement.tmmng && fresh.teamManagement.customTeams == game.teamManagement.customTeams);
    CHECK(fresh.teamManagement.customPlayers == game.teamManagement.customPlayers);
    // user\*.db files (0x439DEC / 0x439EA4).
    gameplay::saveUserTables(game, 0xF, "/tmp/f99_test_frontend_teamsave/user");
    auto users = gameplay::Game::load(root);
    gameplay::loadUserTables(users, "/tmp/f99_test_frontend_teamsave/user");
    CHECK(users.teamManagement.transfers.size() == 1 && users.teamManagement.tmmng == game.teamManagement.tmmng);
    CHECK(users.teamManagement.customPlayers == game.teamManagement.customPlayers);
    CHECK(users.data.db.teams[users.teamManagement.transfers[0].currentTeam].roster == game.data.db.teams[game.teamManagement.transfers[0].currentTeam].roster);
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
    { // cusplyr.db record folded into the FCDB words (0x5202B0 custom branch)
        const auto& pl = game.data.db.players[0];
        std::array<std::uint32_t, 8> c{};
        c[0] = pl.id | 5u << 23 | 17u << 16; // club position 5, shirt 17
        c[1] = 0xF0000000u | 9u << 8;        // +0x1E = 15, +0x21 = 9
        c[2] = 3u | 12u << 24;               // +0x15 = 3, +0x1A = 12
        c[3] = 11u | 7u << 8;                // +0x23 = 11, national position 7
        game.teamManagement.customPlayers = {c};
        auto r = gameplay::playerRecord(game, pl.id);
        CHECK(r && r->position == 5 && r->position2 == 7 && r->shirtNumber == 17);
        CHECK((r->raw[3] >> 12 & 0xF) == 15 && (r->raw[3] >> 28) == 9 && (r->raw[2] & 0xF) == 3 && (r->raw[2] >> 24 & 0xF) == 12);
        CHECK(r->attributes[14] == 11 && r->attributes[0] == 3);
        CHECK(r->raw[0] == pl.raw[0] && (r->raw[3] >> 8 & 0xF) == (pl.raw[3] >> 8 & 0xF)); // +0x24 not overridden
        game.teamManagement.customPlayers.clear();
        CHECK(gameplay::playerRecord(game, pl.id)->raw == pl.raw);
    }
    { // custom.db record folded into the team (0x4ABD90 custom branch)
        const auto& o = game.original.db.teams[0];
        std::array<std::uint32_t, 11> c{};
        c[0] = 1234u | 7u << 20;          // bankroll, stadium 7
        c[1] = 3u | 4u << 5 | 2u << 30;   // home kit colours 3/4, +0x7D = 2
        c[4] = o.id | 9u << 11;           // key, +0x89 = 9
        const char nm[] = "Native FC";
        for (std::size_t i = 0; i < sizeof nm - 1; ++i) c[(0x18 + i) / 4] |= std::uint32_t(std::uint8_t(nm[i])) << ((0x18 + i) % 4 * 8);
        game.teamManagement.customTeams = {c};
        gameplay::syncRosters(game);
        const auto& t = game.data.db.teams[0];
        CHECK(t.budget == 1234 && (t.raw[6] >> 6 & 0x1F) == 7 && (t.raw[1] & 0x3FF) == (3u | 4u << 5) && (t.raw[2] >> 30) == 2);
        CHECK((t.raw[4] >> 16 & 0x1F) == 9 && game.data.teamNames.teams[0].fullName == "Native FC" && game.data.teamNames.teams[0].abbreviation == "Nativ");
        game.teamManagement.customTeams.clear();
        gameplay::syncRosters(game);
        CHECK(game.data.db.teams[0].raw == o.raw && game.data.teamNames.teams[0].fullName == game.original.teamNames.teams[0].fullName);
    }
    // LOADHIGH (0x4FE2D4): reel in slot 2 (header name "REEL1", mode 6, teams of db 0/1, CRC 0x4994D0) is listed
    // and loading it routes to FLOAD with the slot in the match request; slot 0 is "Empty" and refuses (0x33C).
    {
        std::vector<std::uint8_t> f(0x10ADC);
        auto put = [&](std::size_t o, std::uint32_t v) { for (int i = 0; i < 4; ++i) f[o + std::size_t(i)] = std::uint8_t(v >> (8 * i)); };
        std::memcpy(f.data() + 4, "REEL1", 5);
        put(0x10, 6), put(0x18, game.data.db.teams[0].id | std::uint32_t(game.data.db.teams[1].id) << 16), put(0x1C, 0x46494641);
        f[0x30] = 0x5A;
        std::uint32_t crc = 0xFBEA;
        for (std::size_t i = 0x24; i < f.size(); ++i) {
            crc ^= f[i];
            for (int k = 0; k < 8; ++k) crc = crc & 1 ? crc >> 1 ^ 0xA001 : crc >> 1;
        }
        put(0x20, crc);
        std::filesystem::create_directories(gameplay::dataDir() / "user");
        std::ofstream(gameplay::dataDir() / "user/replay02.sav", std::ios::binary).write(reinterpret_cast<const char*>(f.data()), std::streamsize(f.size()));
        fe.gotoScreen("LOADHIGH");
        fe.tick(20);
        auto& l = fe.screen().list("HIGH");
        CHECK(l.size() == 128 && l.items[2][0] == "REEL1" && l.items[0][0] == game.data.string(0x321) && l.status[0] == 4 && l.status[2] == 0);
        select(fe, "HIGH", 0);
        ok(fe);
        CHECK(fe.currentName() == "LOADHIGH");
        game.mode = gameplay::GameMode::Highlights;
        select(fe, "HIGH", 2);
        fe.tick(20);
        auto m = fe.takeMatchRequest();
        CHECK(m && m->highlightSlot == 2 && m->teams[0] == 0 && m->teams[1] == 1 && game.highlightSlot == -1);
    }
    std::puts("team management + saves ok");
    return 0;
}
