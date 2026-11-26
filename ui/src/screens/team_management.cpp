// Team management screens (docs/FRONTEND.md "Team management"). Transfers use the traced xfer.db rules in
// gameplay/team_management.cpp; line-up/formation/strategy/kick-taker storage (tmmng.db) is untraced, so those
// screens only show the current squad.
#include "f99/gameplay/team_management.hpp"
#include "f99/gameplay/team_select.hpp"
#include "f99/ui/frontend.hpp"

#include <algorithm>
#include <format>

namespace f99::ui {

using gameplay::Game;

namespace {

// Screen table 0x58654C (front-end context 0x586548 = 0): tmmenu, tmforma, tmpositn, tmstratg, tmkickrs, tmstart, tmtranfr.
std::string g_tmExit = "MATCHSEL"; // where TMMENU returns (seasons enter from the table screens, IC08)
std::size_t g_tmTeam = 0;          // db.teams index managed
int g_dialog = 0;
struct Pending { std::uint16_t player = 0; std::size_t from = 0, to = 0; } g_pending;

bool isTm(const std::string& s) { return s.starts_with("TM") || s == "PLYREDIT" || s == "TEAMEDIT"; }

// League / team list pair (same model as x TEAM, 0x51EFB0): league list `lg`, team list `tm`.
std::vector<std::size_t> fillTeams(FrontEnd& fe, const char* lg, const char* tm, std::size_t current) {
    Screen& s = fe.screen();
    Game& g = fe.game();
    auto leagues = gameplay::teamSelectLeagues(g.options[gameplay::opt::Language]);
    auto& ll = s.list(lg);
    if (ll.size() == 0) {
        std::uint16_t want = 0;
        for (const auto& l : g.data.db.leagues)
            if (std::ranges::find(l.teamIds, g.data.db.teams.at(current).id) != l.teamIds.end()) { want = l.id; break; }
        for (std::size_t i = 0; i < leagues.size(); ++i) {
            auto li = gameplay::leagueIndex(g.data, leagues[i]);
            ll.add({li < g.data.teamNames.leagues.size() ? g.data.teamNames.leagues[li] : std::string()});
            if (leagues[i] == want) ll.selected = ll.top = int(i);
        }
    }
    auto teams = gameplay::leagueTeams(g.data, leagues[std::size_t(std::clamp(ll.selected, 0, int(leagues.size()) - 1))]);
    auto& tl = s.list(tm);
    int keep = tl.selected;
    tl.reset();
    for (std::size_t i = 0; i < teams.size(); ++i) {
        tl.add({g.data.teamName(teams[i])});
        if (teams[i] == current) keep = int(i);
    }
    tl.selected = tl.top = std::clamp(keep, 0, std::max(0, tl.size() - 1));
    return teams;
}
std::size_t pickTeam(FrontEnd& fe, const char* lg, const char* tm, std::size_t current) {
    auto teams = fillTeams(fe, lg, tm, current);
    int t = fe.screen().list(tm).selected;
    return t >= 0 && t < int(teams.size()) ? teams[std::size_t(t)] : current;
}

void quit(FrontEnd& fe) { g_dialog = 100, fe.messageBox(fe.game().data.string(0x11C), 2); }

// ---- TMMENU 0x48E4B4 --------------------------------------------------------------------------------------
bool tmMenu(FrontEnd& fe, const ScreenMsg& m) {
    Game& g = fe.game();
    switch (m.id) {
    case SM_INIT:
        if (!isTm(fe.previousName()) && !fe.previousName().empty() && fe.previousName() != "MESSAGE") g_tmExit = fe.previousName();
        if (g.competition.active() && !g.competition.humanTeams().empty() && !isTm(fe.previousName()))
            if (auto i = g.data.teamIndex(g.competition.humanTeams()[0]); i != std::size_t(-1)) g_tmTeam = i;
        g_tmTeam = pickTeam(fe, "LEAG", "TEAM", g_tmTeam);
        fe.screen().setText("TXT1", g.data.teamName(g_tmTeam));
        return false;
    case SM_PROCESS_SELECTION:
        g_tmTeam = pickTeam(fe, "LEAG", "TEAM", g_tmTeam);
        fe.screen().setText("TXT1", g.data.teamName(g_tmTeam));
        if (m.from("TRAN")) fe.gotoScreen("TMTRANFR");
        else if (m.from("KICK")) fe.gotoScreen("TMKICKRS");
        else if (m.from("IGMS")) fe.gotoScreen("TMFORMA"); // 0x66C748 = 0: formation tab first
        else if (m.from("STRT")) fe.gotoScreen("TMSTART");
        return true;
    case SM_FORWARD: case SM_BACKWARD: fe.gotoScreen(g_tmExit); return true;
    case SM_GOTO_SCREEN:
        if (m.from("TRAN") || m.from("KICK") || m.from("IGMS") || m.from("STRT")) return tmMenu(fe, {.id = SM_PROCESS_SELECTION, .senderName = m.senderName});
        if (m.from("IC03") || m.from("IC02")) fe.gotoScreen(g_tmExit);
        else if (m.from("IC01")) quit(fe);
        return true; // IC05 save tmmng (0x525668) / IC14 / RSTA / RSTT reset dialogs: untraced data
    case SM_DIALOG_RETURN:
        if (g_dialog == 100 && m.param1 == 0) fe.quit();
        g_dialog = 0;
        return true;
    default: return false;
    }
}

// ---- TMTRANFR 0x4EE12C: club-to-club transfers (checks 0x52D084, confirm 0x4EEB00) -------------------------
std::size_t g_otherTeam = 1;
void paintSquad(FrontEnd& fe, const char* list, const char* bank, std::size_t team) {
    Screen& s = fe.screen();
    Game& g = fe.game();
    auto& l = s.list(list);
    l.reset();
    for (auto p : gameplay::squad(g, team)) {
        auto pi = g.data.playerIndex(p);
        if (pi == std::size_t(-1)) continue;
        l.add({g.data.playerName(pi), std::string(), std::to_string(g.data.db.players[pi].value)}); // position column "%c." untraced
    }
    s.setText(bank, std::to_string(gameplay::bankroll(g, team)));
}
void paintTransfers(FrontEnd& fe) {
    g_tmTeam = pickTeam(fe, "LEAG", "TEAM", g_tmTeam);
    g_otherTeam = pickTeam(fe, "LEA2", "TEA2", g_otherTeam);
    paintSquad(fe, "LST1", "BNK3", g_tmTeam);
    paintSquad(fe, "LST2", "BNK4", g_otherTeam);
}
void proposeTransfer(FrontEnd& fe, std::size_t from, std::size_t to, const char* list) {
    Game& g = fe.game();
    auto sq = gameplay::squad(g, from);
    int i = fe.screen().list(list).selected;
    if (i < 0 || i >= int(sq.size())) return;
    if (!g.data.db.teams[from].isClub || !g.data.db.teams[to].isClub) return; // both teams must be clubs (buf +0x6E)
    g_pending = {sq[std::size_t(i)], from, to};
    auto r = gameplay::checkTransfer(g, g_pending.player, from, to);
    int left = int(gameplay::kTransferCapacity - g.teamManagement.transfers.size());
    std::string text;
    switch (r) {
    case gameplay::TransferResult::Ok:
        g_dialog = 7;
        text = g.data.string(0xA0D);
        if (auto p = text.find("%d"); p != std::string::npos) text.replace(p, 2, std::to_string(left));
        if (auto p = text.find("%s"); p != std::string::npos) text.replace(p, 2, g.data.playerName(g.data.playerIndex(g_pending.player)));
        if (auto p = text.find("%s"); p != std::string::npos) text.replace(p, 2, g.data.teamName(to));
        fe.messageBox(text, 2);
        return;
    case gameplay::TransferResult::BuyerFull: text = g.data.string(0xA03); break;
    case gameplay::TransferResult::SellerTooFew: text = g.data.string(0xA21); break;
    case gameplay::TransferResult::NoMoney: text = g.data.string(0xA0A); break;
    default:
        text = g.data.string(0xA0E);
        if (auto p = text.find("%d"); p != std::string::npos) text.replace(p, 2, std::to_string(g.teamManagement.transfers.size()));
    }
    g_dialog = 8;
    fe.messageBox(text, 1);
}
bool tmTransfer(FrontEnd& fe, const ScreenMsg& m) {
    switch (m.id) {
    case SM_INIT:
        g_otherTeam = g_tmTeam + 1 < fe.game().data.db.teams.size() ? g_tmTeam + 1 : 0;
        paintTransfers(fe);
        return false;
    case SM_PROCESS_SELECTION:
        // The exe picks a player from LST1/LST2 and drops him on the other list (0x4EE910 / 0x4EEA14); here
        // selecting a player offers him to the other team, then the same confirm (0x4EEB00) follows.
        if (m.from("LST1")) proposeTransfer(fe, g_tmTeam, g_otherTeam, "LST1");
        else if (m.from("LST2")) proposeTransfer(fe, g_otherTeam, g_tmTeam, "LST2");
        else paintTransfers(fe);
        return true;
    case SM_FORWARD: case SM_BACKWARD: fe.gotoScreen("TMMENU"); return true;
    case SM_GOTO_SCREEN:
        if (m.from("IC03") || m.from("IC02")) fe.gotoScreen("TMMENU");
        else if (m.from("IC01")) quit(fe);
        return true;
    case SM_DIALOG_RETURN:
        if (g_dialog == 100 && m.param1 == 0) fe.quit();
        if (g_dialog == 7 && m.param1 == 0) { // case 7, ECX 1: perform (0x52CFE4)
            gameplay::transferPlayer(fe.game(), g_pending.player, g_pending.from, g_pending.to);
            paintTransfers(fe);
        }
        g_dialog = 0;
        return true;
    default: return false;
    }
}

// ---- TMSTART 0x490D0C, TMFORMA 0x49012C, TMSTRATG 0x490980, TMPOSITN 0x48F8C4, TMKICKRS 0x48F054 ---------
// tmmng.db storage is untraced: the squad (current order = match line-up) is listed, nothing is edited.
bool tmSub(FrontEnd& fe, const ScreenMsg& m) {
    Game& g = fe.game();
    switch (m.id) {
    case SM_INIT: {
        Screen& s = fe.screen();
        for (const char* n : {"LST1", "LIST", "LST2"})
            if (s.find(n) >= 0 && s.layout().objects[std::size_t(s.find(n))].type == int(formats::LayoutObjectType::List)) {
                auto& l = s.list(n);
                l.reset();
                for (auto p : gameplay::lineup(g, g_tmTeam))
                    if (auto pi = g.data.playerIndex(p); pi != std::size_t(-1)) l.add({g.data.playerName(pi)});
                break;
            }
        return false;
    }
    case SM_FORWARD: case SM_BACKWARD: fe.gotoScreen("TMMENU"); return true; // 0x4900EC
    case SM_GOTO_SCREEN:
        if (m.from("IC03") || m.from("IC02")) fe.gotoScreen("TMMENU");
        else if (m.from("IC01")) quit(fe);
        return true;
    case SM_DIALOG_RETURN:
        if (g_dialog == 100 && m.param1 == 0) fe.quit();
        g_dialog = 0;
        return true;
    default: return false;
    }
}

// ---- PLYREDIT 0x4F4E7C / TEAMEDIT 0x4F437C: entered from Match Select; edit packers untraced (exit only) -----
bool editScreen(FrontEnd& fe, const ScreenMsg& m) {
    switch (m.id) {
    case SM_FORWARD: case SM_BACKWARD: fe.gotoScreen("MATCHSEL"); return true;
    case SM_GOTO_SCREEN:
        if (m.from("IC03") || m.from("IC02")) fe.gotoScreen("MATCHSEL");
        else if (m.from("IC01")) quit(fe);
        return true;
    case SM_DIALOG_RETURN:
        if (g_dialog == 100 && m.param1 == 0) fe.quit();
        g_dialog = 0;
        return true;
    default: return false;
    }
}

} // namespace

void registerTeamManagementScreens(Registry& r) {
    add(r, "TMMENU", 0x48E4B4, tmMenu);
    add(r, "TMTRANFR", 0x4EE12C, tmTransfer);
    add(r, "TMSTART", 0x490D0C, tmSub);
    add(r, "TMFORMA", 0x49012C, tmSub);
    add(r, "TMSTRATG", 0x490980, tmSub);
    add(r, "TMPOSITN", 0x48F8C4, tmSub);
    add(r, "TMKICKRS", 0x48F054, tmSub);
    add(r, "PLYREDIT", 0x4F4E7C, editScreen);
    add(r, "TEAMEDIT", 0x4F437C, editScreen);
}

} // namespace f99::ui
