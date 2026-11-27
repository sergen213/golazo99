// gameplay: competition RNG / round robin / table, transfers, options.sav import, native save round trip.
#include "check.hpp"
#include "f99/file.hpp"
#include "f99/gameplay/game.hpp"
#include "f99/gameplay/match_setup.hpp"
#include "f99/gameplay/save.hpp"
#include "f99/gameplay/team_management.hpp"

#include <algorithm>
#include <cstdlib>
#include <set>

using namespace f99::gameplay;

static void synthetic() {
    // 0x44F3E8 by hand: state all zero -> every lane stays 0 until the s5 counter carries.
    CompetitionRng r;
    CHECK(r.next() == 0 && r.s[5] == 1);
    r.s = {1, 2, 3, 4, 5, 6};
    // a = 6+5 = 11 -> s4; a = 11+4 = 15 -> s3; 15+3 = 18 -> s2; 18+2 = 20 -> s1; 20+1 = 21 -> s0
    CHECK(r.next() == 21 && r.s[0] == 21 && r.s[1] == 20 && r.s[4] == 11 && r.s[5] == 7);

    // Options defaults (0x44E200) and the sim mapping (0x44E330 / 0x44E4A4).
    auto o = OptionsBlock::defaults();
    CHECK(o.raw[0] == 'A' && o.raw[7] == 'F' && o[opt::RefereeStrictness] == 50 && o[opt::MusicVolume] == 80);
    o[opt::HalfLength] = 5, o[opt::RefereeRandom] = 0, o[opt::GameSpeed] = 2, o[opt::Offside] = 0;
    auto s = toSimOptions(o, 2);
    CHECK(s.halfLengthMinutes == 45 && s.refereeStrictness == 50 && s.gameSpeed == 2 && (s.rules & 2) == 0 && (s.rules & 1));
    CHECK(serialize(deserializeTeamManagement(serialize(TeamManagementState{{{5, 1, 2}}}))) == serialize(TeamManagementState{{{5, 1, 2}}}));
}

static void original() {
    auto root = gameDirOrSkip();
    // Original user\options.sav import (sample in the rip install when present).
    std::filesystem::path sample = "/mnt/2nd4TB/FIFA99/original/rip/FIFA_99/user/options.sav";
    if (std::filesystem::exists(sample)) {
        auto o = importOriginalOptions(sample);
        auto raw = f99::readFile(sample);
        CHECK(o[opt::RefereeStrictness] == raw[0x0F] && o[opt::HalfLength] == raw[0x23] && o[opt::Weather] == raw[0x2D]);
        CHECK(o[opt::RefereeStrictness] == 0x32);
    }
    Game g = Game::load(root);
    // Transfers (0x52D084): club to club only, seller keeps > 16, buyer < 25, bankroll covers the value.
    std::size_t from = 0, to = 0;
    for (std::size_t i = 1; i < g.data.db.teams.size() && !from; ++i)
        if (g.data.db.teams[i].isClub && g.data.db.teams[i].roster.size() > 17) from = i;
    for (std::size_t i = from + 1; i < g.data.db.teams.size() && !to; ++i)
        if (g.data.db.teams[i].isClub && g.data.db.teams[i].roster.size() < 24) to = i;
    CHECK(from && to);
    std::uint16_t p = g.data.db.teams[from].roster.back();
    g.data.db.teams[to].budget = 0x1FFFF;
    auto before = bankroll(g, to);
    CHECK(transferPlayer(g, p, from, to) == TransferResult::Ok);
    CHECK(std::ranges::find(g.data.db.teams[to].roster, p) != g.data.db.teams[to].roster.end());
    CHECK(bankroll(g, to) < before && g.teamManagement.transfers.size() == 1);
    CHECK(checkTransfer(g, p, to, to) == TransferResult::Refused);
    Game full = g;
    while (squad(full, to).size() < 25) full.original.db.teams[to].roster.push_back(9999); // squads = FCDB roster + xfer.db (0x4ABD90)
    CHECK(checkTransfer(full, full.data.db.teams[from].roster[0], from, to) == TransferResult::BuyerFull);
    Game few = g;
    few.original.db.teams[from].roster.resize(16);
    CHECK(checkTransfer(few, few.data.db.teams[from].roster[0], from, to) == TransferResult::SellerTooFew);
    Game poor = g;
    poor.data.db.teams[to].budget = 0;
    for (auto& pl : poor.data.db.players) pl.value = 0xFFFF;
    for (auto& pl : poor.original.db.players) pl.value = 0xFFFF; // bankroll = 0 + n * v - (n + 1) * v < 0
    CHECK(checkTransfer(poor, poor.data.db.teams[from].roster[0], from, to) == TransferResult::NoMoney);

    // Native save round trip (competition + transfers + edited player in the per-save database).
    setenv("XDG_DATA_HOME", "/tmp/f99_test_frontend_gameplay", 1);
    {
        // Competition engine (exact port; tests/oracle digests from the original engine in reverse/gameplay/oracle):
        // type 19 season with three human teams, human matches simulated; then a mid-season save/load round trip.
        std::uint16_t human[3] = {79, 100, 148};
        g.competition.create(g, CompetitionSetup::make(19, human, {1, 2, 3, 4, 5, 6}));
        g.competition.advance(g);
        for (int i = 0; i < 3 && !g.competition.finished(); ++i) {
            if (g.competition.waitingForTable()) g.competition.continueAfterTable(g);
            else g.competition.simulateUserMatch(g), g.competition.advance(g);
        }
        { // the rest of the season, then the trophy decision (0x4AF7C0): a human champion gets the type 0x17 match
            Game t = g;
            for (int i = 0; i < 5000 && !t.competition.finished(); ++i) {
                if (t.competition.waitingForTable()) t.competition.continueAfterTable(t);
                else t.competition.simulateUserMatch(t), t.competition.advance(t);
            }
            CHECK(t.competition.finished());
            // stage kind 2 with format code 0x3E: the champion tops phase 30, the final (0x4AAF0C / 0x4AAE38)
            CHECK(t.competition.object[4 + 0x34E] == 2 && t.competition.object[4 + 0x350] == 0x3E && t.competition.phases().size() == 31);
            const std::uint16_t champion = t.competition.phases()[30].table[0].team;
            const bool isHuman = std::ranges::find(human, champion) != std::end(human);
            t.mode = GameMode(11), t.trophyState = 1;
            std::printf("type 19 champion %d human %d\n", champion, int(isHuman));
            CHECK(t.competition.trophyCheck(t) == isHuman);
            CHECK(t.trophyState == (isHuman ? 2 : 0));
            if (isHuman) CHECK(t.competition.type() == 0x17 && t.trophyTeam == champion && t.simCompetitionStage == 8 && t.competition.object[4 + 0x34E] == 7);
            if (isHuman) { // 0x52DB27: presentation match options; type 0x17 keeps game mode 5 (type 19, 0x52E280)
                t.selection.sides[0].matchTeam = t.selection.sides[1].matchTeam = int(t.data.teamIndex(champion));
                const auto o = makeMatchSetup(t).options;
                CHECK(o.presentationMode == 1 && o.presentationResult == 2 && o.gameMode == 5 && o.competitionStage == 8 && o.competitionKind == 3);
            }
        }
        auto pb = g.competition.save(g);
        CHECK(pb.size() == Competition::kPersistSize);
        Game r = g;
        r.competition.load(r, pb);
        // The rebuilt object need not equal the live one (cursor fields); the persistent block must.
        CHECK(r.competition.stats == g.competition.stats);
        CHECK(r.competition.save(r) == pb);
    }
    g.data.db.players[7].attributes[0] = 15;
    g.mode = GameMode::Friendly;
    writeSave(slotPath(3), g, "test slot");
    Game h = Game::load(root);
    readSave(slotPath(3), h);
    CHECK(h.competition.save(h) == g.competition.save(g) && h.data.db.players[7].attributes[0] == 15);
    CHECK(h.data.db.teams[to].roster == g.data.db.teams[to].roster && h.teamManagement.transfers.size() == 1 && h.mode == GameMode::Friendly);
    auto list = listSaves();
    CHECK(std::ranges::any_of(list, [](auto& s) { return s.slot == 3 && s.name == "test slot"; }));
    saveOptions(g.options);
    CHECK(loadOptions()->raw == g.options.raw);
}

int main() {
    synthetic();
    original();
    return 0;
}
