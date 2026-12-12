// Team management screens (docs/FRONTEND.md "Team management"). Transfers use the traced xfer.db rules in
// gameplay/team_management.cpp; line-up, formations, strategy, positions and kick takers edit the tactics block of
// the team-management module (gameplay/tm_editor.hpp, exe [0x592FB0]) which IC03/IC05 store into tmmng.db.
#include "f99/gameplay/editor.hpp"
#include "f99/gameplay/save.hpp"
#include "f99/gameplay/tactics.hpp"
#include "f99/gameplay/team_management.hpp"
#include "f99/gameplay/team_select.hpp"
#include "f99/gameplay/tm_editor.hpp"
#include "f99/ui/frontend.hpp"
#include "f99/ui/pause.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <filesystem>
#include <functional>
#include <tuple>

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
    auto teams = gameplay::teamSelectTeams(g.data, leagues[std::size_t(std::clamp(ll.selected, 0, int(leagues.size()) - 1))]);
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

void quit(FrontEnd& fe) { g_dialog = 100, fe.messageBox(fe.game().data.string(0x11C), 1); }

// Team-management module state (0x592FB0) shared by the sub screens; 0x66C760 IGM preset, 0x66C6E8 screen copy of
// the line sets, 0x66C748 last IGM tab (0 tmforma, 1 tmpositn, 2 tmstratg; screen table 0x58654C).
gameplay::TmEditor g_tm;
bool g_tmLoaded = false;
int g_preset = 0, g_tab = 0, g_matchSide = 0;
std::array<gameplay::TmLines, 3> g_lines{};
constexpr const char* kTabs[3] = {"TMFORMA", "TMPOSITN", "TMSTRATG"};

void loadTm(FrontEnd& fe) { // 0x48E3F4: 0x52507C(team, preset, 0x66C6E8, 0x66C750)
    if (fe.inGame()) {
        g_tm.loadMatch(fe.match->world(), g_matchSide);
        g_preset = g_tm.formation();
    } else g_tm.load(fe.game(), g_tmTeam, g_preset);
    g_lines = g_tm.lines();
    g_tmLoaded = true;
}
std::string fclgFmt(FrontEnd& fe, int id, int v) {
    std::string t = fe.game().data.string(std::size_t(id));
    if (auto p = t.find("%d"); p != std::string::npos) t.replace(p, 2, std::to_string(v));
    return t;
}

void paintField(FrontEnd& fe, int arrow = -1);

// 0x521344 (ids 5 / 6 / 7 -> 0x43B578 / 0x43B5A0 / 0x43B5C8): write the user tables of `mask`, send SM_IORESULT 0 on
// success; returns the result box text (FCLG 0x1F9 saved, 0x1A disk full, 0x32D error).
int saveUserTablesResult(FrontEnd& fe, unsigned mask) {
    try {
        gameplay::saveUserTables(fe.game(), mask);
    } catch (const std::filesystem::filesystem_error& e) {
        return e.code() == std::errc::no_space_on_device ? 0x1A : 0x32D;
    } catch (const std::exception&) {
        return 0x32D;
    }
    fe.send(ScreenMsg{.id = SM_IORESULT, .param1 = 0});
    return 0x1F9;
}

// 0x466410 / 0x51F564: the pause owner's controllers select home, away or both, never the league browser.
void matchTeam(FrontEnd& fe, bool menu) {
    auto& s = fe.screen();
    auto& list = s.list("TEAM");
    const auto teams = fe.match->teams();
    if (menu) {
        bool controls[2]{};
        for (const auto& c : fe.game().selection.controllers.entries.at(fe.inputOwner()))
            if (c.side < 2) controls[c.side] = true;
        if (!controls[0] && !controls[1]) {
            controls[0] = fe.match->humans(0) > 0;
            controls[1] = fe.match->humans(1) > 0;
        }
        const bool both = controls[0] == controls[1];
        if (list.size() == 0) {
            if (fe.previousName() == "PMPAUSG" || fe.previousName() == "PMPAUST") g_matchSide = g_tab = 0;
            if (!both) g_matchSide = controls[1] ? 1 : 0;
            for (int side = 0; side < 2; ++side)
                if (both || controls[side]) list.add({fe.game().data.teamName(teams[side])});
            for (auto arrow : {"BTL3", "BTL4"}) s.show(arrow, both);
            list.selected = both ? g_matchSide : 0;
        }
        if (both) g_matchSide = list.selected;
        list.top = list.selected;
        loadTm(fe);
        for (auto button : {"IGMS", "STRT", "KICK"}) s.enable(button, g_tm.players() >= 7); // 0x48EAC8
        paintField(fe);
    } else list.add({fe.game().data.teamName(teams[g_matchSide])});
    s.show("LEAG", false);
    const auto sw = gameplay::teamSwatch(fe.game().data, teams[g_matchSide]);
    s.setShapeName("FLG1", sw.club ? "0000" : std::format("{:04d}", sw.teamId));
    if (sw.club)
        for (int i = 0; i < 3; ++i) s.setPaletteEntry("FLG1", i, sw.palette[i]);
}

// ---- TMMENU 0x48E4B4 --------------------------------------------------------------------------------------
bool tmMenu(FrontEnd& fe, const ScreenMsg& m) {
    Game& g = fe.game();
    auto team = [&] {
        std::size_t t = pickTeam(fe, "LEAG", "TEAM", g_tmTeam);
        if (t != g_tmTeam || !g_tmLoaded) g_tmTeam = t, loadTm(fe);
        fe.screen().setText("TXT1", g.data.teamName(g_tmTeam));
        paintField(fe); // 0x48E3F4 -> OMFIELD_UPDATE
    };
    switch (m.id) {
    case SM_INIT:
        if (fe.inGame()) {
            matchTeam(fe, true);
            return false;
        }
        if (!isTm(fe.previousName()) && !fe.previousName().empty() && fe.previousName() != "MESSAGE") g_tmExit = fe.previousName();
        g_tmLoaded = false; // SM_INIT runs 0x48E3F4: the module reloads the managed team
        if (g.competition.active() && !g.competition.humanTeams().empty() && !isTm(fe.previousName()))
            if (auto i = g.data.teamIndex(g.competition.humanTeams()[0]); i != std::size_t(-1)) g_tmTeam = i;
        team();
        return false;
    case SM_PROCESS_SELECTION:
        if (!fe.inGame()) team();
        else if (m.from("BTL3") || m.from("BTL4")) matchTeam(fe, true);
        if (m.from("TRAN")) fe.gotoScreen("TMTRANFR");
        else if (m.from("KICK")) fe.gotoScreen("TMKICKRS");
        else if (m.from("IGMS")) fe.gotoScreen(kTabs[g_tab]);
        else if (m.from("STRT")) fe.gotoScreen("TMSTART");
        return true;
    case SM_FORWARD: case SM_BACKWARD: fe.gotoScreen(g_tmExit); return true;
    case SM_GOTO_SCREEN:
        if (m.from("TRAN") || m.from("KICK") || m.from("IGMS") || m.from("STRT")) return tmMenu(fe, {.id = SM_PROCESS_SELECTION, .senderName = m.senderName});
        if (m.from("IC03") || m.from("IC02")) fe.gotoScreen(g_tmExit);
        else if (m.from("IC01")) quit(fe);
        // 0x487710(string, set 1, dialog): IC05 save to disk, RSTT reset team, IC14 reset all tactics, RSTA reset transfers.
        else if (m.from("IC05")) g_dialog = 5, fe.messageBox(g.data.string(0x827), 1);
        else if (m.from("RSTT")) g_dialog = 3, fe.messageBox(g.data.string(0x7A0), 1);
        else if (m.from("IC14")) g_dialog = 4, fe.messageBox(g.data.string(0x79A), 1);
        else if (m.from("RSTA")) g_dialog = 6, fe.messageBox(g.data.string(0x79C), 1);
        return true;
    case SM_DIALOG_RETURN:
        if (m.param1 == 0) switch (g_dialog) { // Yes (ECX 1)
            case 100: fe.quit(); break;
            case 3: gameplay::eraseTmmng(g, g.data.db.teams[g_tmTeam].id), loadTm(fe); break; // 0x4A89A8
            case 4: g.teamManagement.tmmng.clear(), loadTm(fe); break;                         // 0x4A8F3C(0x5874F4)
            case 6: g.teamManagement.transfers.clear(), gameplay::syncRosters(g), loadTm(fe); break; // 0x4A8F3C(0x5874C8)
            case 5: fe.messageBox(g.data.string(std::size_t(saveUserTablesResult(fe, gameplay::kUserXfer | gameplay::kUserTmmng))), 0); break; // 0x521344(5) -> 0x43B578
            default: break;
            }
        g_dialog = 0;
        return true;
    default: return false;
    }
}

// Attribute columns of TMSTART (0x586640: runtime slot, long name, short name); values are slot + 1 (0x4914B4).
constexpr int kAttrCols[11][3] = {{12, 2261, 2262}, {10, 2213, 2199}, {11, 2207, 2198}, {0, 229, 229}, {13, 2357, 2364}, {7, 1159, 1156},
                                  {4, 380, 346}, {1, 264, 264}, {6, 953, 954}, {5, 642, 642}, {14, 261, 261}};
// 0x4914B4 row: the 11 attribute values of player `id` ("%d" 0x570C48 of slot + 1, table order) for the NUMITEMSH 11
// grids (TMTRANFR LAT1 / LAT2, TMSTART LST3, TMKICKRS LAT1).
void attrRow(const Game& g, Screen::ListModel& v, std::uint16_t id) {
    auto pi = g.data.playerIndex(id);
    for (const auto& c : kAttrCols)
        v.add({pi == std::size_t(-1) ? std::string() : std::to_string(g.data.db.players[pi].attributes[std::size_t(c[0])] + 1)});
}
// ---- TMTRANFR 0x4EE12C: club-to-club transfers (checks 0x52D084, confirm 0x4EEB00) -------------------------
std::size_t g_otherTeam = 1;
// 0x4A68BC: money in the display currency of language `lang` (16.16 factor, rounded).
std::int64_t money(std::int64_t v, int lang) {
    static constexpr std::int64_t kFactor[8] = {0x326E9, 0x10000, 0x960C4, 0x2CC8B, 0xAC80000, 0x20432, 0xEDE666, 0xD970A};
    const std::int64_t p = v * (lang >= 0 && lang < 8 ? kFactor[lang] : 0x10000);
    return lang == 4 ? p >> 16 : (p >> 16) + (p >> 15 & 1); // case 4 has no rounding term
}
void paintSquad(FrontEnd& fe, const char* list, const char* bank, const char* lat, std::size_t team) {
    Screen& s = fe.screen();
    Game& g = fe.game();
    const int lang = g.options[gameplay::opt::Language];
    static constexpr int kPosName[17] = {0x3EF, 0x81A, 0x760, 0x761, 0x1B1, 0x501, 0x500, 0x772, 0x763, 0x1BE, 0x503, 0x50C, 0x771, 0x762, 0x1B2, 0x502, 0x509};
    auto& l = s.list(list);
    l.reset();
    for (auto p : gameplay::squad(g, team)) {
        auto rec = gameplay::playerRecord(g, p);
        if (!rec) continue;
        // Row callback 0x4EE5EC: "%s%s;%s;%d" = "%c." initial (runtime +0x3A when set and not ' ') + name, position name
        // (0x48F64C table 0x48F600; TMTRANFR lists clubs, so the club position +0x11), value (+6) via 0x4A68BC.
        const char initial = char(rec->raw[4] >> 20 & 0xFF);
        std::string name = (initial && initial != ' ' ? std::format("{}.", initial) : std::string()) + g.data.playerName(g.data.playerIndex(p));
        std::string pos = rec->position < 17 ? g.data.string(std::size_t(kPosName[rec->position])) : std::string();
        l.add({name, pos, std::to_string(money(rec->value, lang))});
    }
    // 0x4EEE1C / 0x4EEE50 -> 0x4914B4 (EBX 1): LAT1 / LAT2 get the 11 attribute values (slot + 1, "%d" 0x570C48, table
    // 0x586640 order) of every squad player into their NUMITEMSH 11 grid; the cursor keeps its column (GETSELECTED
    // % NUMITEMSH, set back on item 0's row), so ARR1 / ARR2 (OMLIST_CURLEFT / CURRIGHT to ATTR, LAT1, LAT2) scroll
    // the one visible column sideways.
    auto& v = s.list(lat);
    const int col = v.selected % 11;
    v.reset();
    for (auto p : gameplay::squad(g, team))
        if (gameplay::playerRecord(g, p)) attrRow(g, v, p);
    v.selected = v.top = col; // OMLIST_SETSELECTED 0x74 on row 0
    // 0x4EE684: BNK3 / BNK4 = FCLG 0xA43 ("£%s") of "%d" bankroll (+0x38) via 0x4A68BC.
    std::string fmt = g.data.string(0xA43), amount = std::to_string(money(gameplay::bankroll(g, team), lang));
    if (auto at = fmt.find("%s"); at != std::string::npos) fmt.replace(at, 2, amount);
    s.setText(bank, fmt);
}
void paintTransfers(FrontEnd& fe) {
    g_tmTeam = pickTeam(fe, "LEAG", "TEAM", g_tmTeam);
    g_otherTeam = pickTeam(fe, "LEA2", "TEA2", g_otherTeam);
    auto& at = fe.screen().list("ATTR"); // ATTR: the attribute names as in TMKICKRS (0x586640 long names)
    if (at.size() == 0)
        for (const auto& c : kAttrCols) at.add({fe.game().data.string(std::size_t(c[1]))});
    paintSquad(fe, "LST1", "BNK3", "LAT1", g_tmTeam);
    paintSquad(fe, "LST2", "BNK4", "LAT2", g_otherTeam);
}
void proposeTransfer(FrontEnd& fe, std::size_t from, std::size_t to, int i) {
    Game& g = fe.game();
    auto sq = gameplay::squad(g, from);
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
        fe.messageBox(text, 1);
        return;
    case gameplay::TransferResult::BuyerFull: text = g.data.string(0xA03); break;
    case gameplay::TransferResult::SellerTooFew: text = g.data.string(0xA21); break;
    case gameplay::TransferResult::NoMoney: text = g.data.string(0xA0A); break;
    default:
        text = g.data.string(0xA0E);
        if (auto p = text.find("%d"); p != std::string::npos) text.replace(p, 2, std::to_string(g.teamManagement.transfers.size()));
    }
    g_dialog = 8;
    fe.messageBox(text, 0);
}
// Drag (0x4EE910 / 0x4EEA14): a mouse press on an LST1 / LST2 row (SM_PROCESS_HIGHLIGHT) grabs that player, item
// status 2 (depressed colour, 0x4915C4); the next release (the list's SM_PROCESS_SELECTION param 0, or SM_BUTTON_UP
// anywhere) offers him to the other team through the confirm 0x4EEB00 and releases the item. The LAT1 / LAT2
// attribute lists' drag messages are commented out in TMTRANFR.INC.
int g_dragItem = -1, g_dragSide = 0; // 0x58E170 / 0x58E174, reset by SM_INIT 0x4EE896
void dragStart(FrontEnd& fe, int side) {
    if (g_dragItem != -1) return;
    auto& l = fe.screen().list(side == 1 ? "LST1" : "LST2");
    g_dragItem = l.selected, g_dragSide = side;
    if (g_dragItem >= 0 && g_dragItem < l.size()) l.status[std::size_t(g_dragItem)] |= 2;
}
bool dragDrop(FrontEnd& fe) {
    if (g_dragItem == -1 || g_dragSide == 0) return false;
    const int item = std::exchange(g_dragItem, -1), side = std::exchange(g_dragSide, 0);
    auto& l = fe.screen().list(side == 1 ? "LST1" : "LST2");
    if (item >= 0 && item < l.size()) l.status[std::size_t(item)] &= ~2u;
    if (side == 1) proposeTransfer(fe, g_tmTeam, g_otherTeam, item);
    else proposeTransfer(fe, g_otherTeam, g_tmTeam, item);
    return true;
}
bool tmTransfer(FrontEnd& fe, const ScreenMsg& m) {
    switch (m.id) {
    case SM_INIT:
        g_otherTeam = g_tmTeam + 1 < fe.game().data.db.teams.size() ? g_tmTeam + 1 : 0;
        g_dragItem = -1, g_dragSide = 0;
        paintTransfers(fe);
        return false;
    case SM_PROCESS_HIGHLIGHT:
        if (m.from("LST1")) dragStart(fe, 1);
        else if (m.from("LST2")) dragStart(fe, 2);
        else return false; // 0x4EE158 default
        return true;
    case SM_BUTTON_UP: dragDrop(fe); return false; // 0x4EE2C1: default first, then the drop
    case SM_PROCESS_SELECTION:
        if (m.from("LST1") || m.from("LST2") || m.from("LAT1") || m.from("LAT2")) {
            if (m.param1 == 0) dragDrop(fe);
            return true;
        }
        { // BTL1..BTR4 only (other senders: 0x4EE16A). 0x4EEDB0: both widgets on one team -> 0x4EEDF0 steps that
          // picker's team list once more (EBX 1 = 0x7B OMLIST_CURLEFT, 0 = 0x7A CURRIGHT): BTL2 / BTL4 left; BTR2 /
          // BTR4 and the league steps BTL1..BTR3 right
            const char* tl = m.from("BTL1") || m.from("BTR1") || m.from("BTL2") || m.from("BTR2") ? "TEAM"
                             : m.from("BTL3") || m.from("BTR3") || m.from("BTL4") || m.from("BTR4") ? "TEA2" : nullptr;
            if (!tl) return true;
            paintTransfers(fe);
            if (g_tmTeam == g_otherTeam && fe.screen().find(tl) >= 0) {
                fe.listOp(fe.screen().find(tl), m.from("BTL2") || m.from("BTL4") ? "OMLIST_CURLEFT" : "OMLIST_CURRIGHT");
                paintTransfers(fe);
            }
        }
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

// ---- Sub screens: TMSTART 0x490D0C, TMFORMA 0x49012C, TMSTRATG 0x490980, TMPOSITN 0x48F8C4, TMKICKRS 0x48F054 -----

// Team widget player entries (0x54F770, mode 0): the used slots of the current preset (starters, +0x44 status 0,
// +0x40 = slot), then squad players that are not in block +0x166 (status 1), then the 9 players of block +0x166
// (status 2); +0x40 of statuses 1 / 2 = the player's position byte (club +0x15, national +0x16; 0x54FA8C).
// +0x48 flags from 0x4A7B10 (0x54FD18 -> 0x54FA43): bit 0 suspended (+0xA), bit 1 injured (+0xB), bit 2 the +9
// flag (suspension field 7); rows greyed by 0x4919C0 (& 7), swaps refused by 0x491C98 (& 5).
struct TmPlayer {
    std::uint16_t id = 0;
    int status = 0, slot = -1;
    std::uint32_t flags = 0;
    bool booked = false;
    int fatigue = 0;
};
std::vector<TmPlayer> tmPlayers(FrontEnd& fe) {
    const auto& g = fe.game();
    const auto& b = g_tm.block();
    auto rd16 = [&](std::size_t o) { return std::uint16_t(b[o] | b[o + 1] << 8); };
    std::vector<TmPlayer> out;
    const std::size_t rec = 0xA + std::size_t(g_preset) * 0x6E + 8;
    for (int s = 0; s < 17; ++s)
        if (b[rec + std::size_t(s) * 6]) out.push_back({rd16(rec + std::size_t(s) * 6 + 4), 0, s});
    if (fe.inGame()) {
        const auto& w = fe.match->world();
        const auto& squad = w.data->sheets[g_matchSide].squad;
        for (std::size_t i = 0; i < squad.size() && i < sim::kSquadMax; ++i) {
            auto it = std::ranges::find(out, squad[i].id, &TmPlayer::id);
            auto& p = it == out.end() ? out.emplace_back(TmPlayer{squad[i].id, 1}) : *it;
            const auto& attr = w.attrs[g_matchSide * sim::kSquadMax + i];
            const auto status = attr.at(0x40);
            p.flags = (status & 0x20 ? 1u : 0u) | (status & 1 ? 2u : 0u) | (status & 0x10 ? 4u : 0u);
            p.booked = status & 2;
            p.fatigue = std::min(4, 5 * attr.at(0x3e) / std::max(1, int(attr.at(0x3d)))); // 0x478FF8 / 0x4912C6
        }
        return out;
    }
    auto taken = [&](std::uint16_t id) {
        if (std::ranges::any_of(out, [&](const TmPlayer& p) { return p.id == id; })) return true;
        for (std::size_t o = 0x166; o < 0x178; o += 2)
            if (rd16(o) == id) return true;
        return false;
    };
    for (auto id : gameplay::squad(g, g_tmTeam))
        if (!taken(id)) out.push_back({id, 1});
    for (std::size_t o = 0x166; o < 0x178; o += 2)
        if (rd16(o)) out.push_back({rd16(o), 2});
    for (auto& p : out) {
        auto st = g.competition.playerStats(p.id);
        p.flags = (st.suspended ? 1u : 0u) | (st.injuryGames ? 2u : 0u) | (st.suspended == 7 ? 4u : 0u);
    }
    return out;
}
std::string tmName(const Game& g, std::uint16_t id) { return g.data.playerName(g.data.playerIndex(id)); }
// "%c." initial (runtime +0x3A when set and not ' ', 0x570C28 / 0x570B88) + name (+0x28), as the row callbacks build it.
std::string tmInitialName(const Game& g, std::uint16_t id) {
    auto rec = gameplay::playerRecord(g, id);
    const char initial = rec ? char(rec->raw[4] >> 20 & 0xFF) : 0;
    return (initial && initial != ' ' ? std::format("{}.", initial) : std::string()) + tmName(g, id);
}

// FELD positions: 0x525918 (default slot 0x592FB4 + line option offset 0x59303C) through 0x525804 (0.001 field
// units over the FELD rect), plus the slot offset in 1/32 player-shape units (+0x384 = -x * w / 32, +0x388 = y * h / 32).
constexpr int kSlotPos[17][2] = {{500, 110}, {500, 225}, {150, 325}, {325, 325}, {500, 325}, {675, 325}, {850, 325},
                                 {150, 490}, {325, 490}, {500, 490}, {675, 490}, {850, 490},
                                 {150, 715}, {325, 715}, {500, 715}, {675, 715}, {850, 715}};
constexpr int kSlotRole[17] = {0, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 3, 3, 3, 3, 3};
constexpr int kLineOffset[60] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 175, -56, 0, 0, -175, 56, 0, 0,
                                 0, 0, 0, 0, 0, -56, 0, 0, 0, 0, 0, 0, 175, -56, 0, 0, -175, 56, 0, 0, 0, 0, 0, 28, 0, -56, 0, 28, 0, 0};
std::pair<int, int> fieldShape(FrontEnd& fe) {
    Screen& s = fe.screen(); // +0x29C / +0x2A0: player shape size (0x510A5C -> 0x525E94)
    const std::string* t = s.layout().objects[std::size_t(s.find("FELD"))].prop("PID");
    auto wh = t ? s.shapeSize("FELD", *t) : std::pair{0, 0};
    return wh.first > 0 ? wh : std::pair{1, 1};
}
std::pair<int, int> slotPixel(FrontEnd& fe, int slot, bool withOffset) {
    Screen& s = fe.screen();
    const auto& o = s.layout().objects[std::size_t(s.find("FELD"))];
    const auto& L = g_lines[std::size_t(g_preset)];
    int role = kSlotRole[slot], x = kSlotPos[slot][0], y = kSlotPos[slot][1];
    if (L[std::size_t(4 + role)] == 1) {
        int k = L[std::size_t(role)] * 5 + slot - (role == 2 ? 7 : 12);
        if (k >= 0 && k < 30) x += kLineOffset[k * 2], y += kLineOffset[k * 2 + 1];
    }
    int X = int(std::lrintf(float(o.width) * (float(x) * 0.001f))) + o.x;
    int Y = int(std::lrintf(float(o.height) * (float(y) * 0.001f))) + o.y;
    if (withOffset) {
        auto [w, h] = fieldShape(fe);
        const auto& b = g_tm.block();
        std::size_t sl = 0xA + std::size_t(g_preset) * 0x6E + 8 + std::size_t(slot) * 6;
        X = int(std::lrintf(float(X) + -(float(std::int8_t(b[sl + 1])) * float(w)) * 0.03125f));
        Y = int(std::lrintf(float(Y) + float(std::int8_t(b[sl + 2])) * float(h) * 0.03125f));
    }
    return {X, Y};
}
int g_fieldHilite = -1; // player entry hilited on FELD (OMFIELD_SETHILITEPLAYER)
bool g_dragging = false;
void paintField(FrontEnd& fe, int arrow) { // OMFIELD_UPDATE 0xBB
    Screen& s = fe.screen();
    if (s.find("FELD") < 0) return;
    auto& fm = s.field("FELD");
    fm.players.clear();
    for (const auto& p : tmPlayers(fe)) {
        if (p.status != 0) break;
        auto [x, y] = slotPixel(fe, p.slot, true);
        auto pi = fe.game().data.playerIndex(p.id);
        fm.players.push_back({x, y, p.slot == 0, pi == std::size_t(-1) ? std::string() : std::to_string(fe.game().data.db.players[pi].shirtNumber)});
    }
    fm.hilite = g_fieldHilite, fm.arrow = arrow;
}
int fieldHit(FrontEnd& fe, int x, int y) { // 0x510EC4: inside half the player shape around a position
    auto [w, h] = fieldShape(fe);
    const auto& ps = fe.screen().field("FELD").players;
    for (std::size_t i = 0; i < ps.size(); ++i)
        if (std::abs(x - ps[i].x) < w / 2 && std::abs(y - ps[i].y) < h / 2) return int(i);
    return -1;
}

// Common header: IGMT presets ("IGM %d", FCLG 0x499), FORM tab title, IGM1..3 summaries.
void tabHeader(FrontEnd& fe, int title) {
    Screen& s = fe.screen();
    if (s.find("IGMT") >= 0) {
        auto& l = s.list("IGMT");
        l.reset();
        for (int i = 1; i <= 3; ++i) l.add({fclgFmt(fe, 0x499, i)});
        l.selected = l.top = g_preset;
    }
    if (s.find("FORM") >= 0) {
        auto& l = s.list("FORM");
        l.reset(), l.add({fe.game().data.string(std::size_t(title))});
    }
}
void formaSummary(FrontEnd& fe) { // 0x49059C "%d-%d-%d"
    for (int f = 0; f < 3; ++f)
        fe.screen().setText(std::format("IGM{}", f + 1), std::format("{}-{}-{}", g_lines[std::size_t(f)][1], g_lines[std::size_t(f)][2], g_lines[std::size_t(f)][3]));
}

// Line option lists TXT3..TXT5 (0x5865E8): values per line from 0x5865C4 {0,2},{0,1},{0,1}, labels Flat 0x3BD /
// Diamond 0x2DE / Sweeper 0x915; count lists TXT6..TXT8 (0x5865DC) hold "0".."9".
constexpr int kOpt[3][2] = {{0, 2}, {0, 1}, {0, 1}};
void formaShow(FrontEnd& fe) { // 0x48FF3C(EDX 0)
    Screen& s = fe.screen();
    const auto& L = g_lines[std::size_t(g_preset)];
    for (int l = 0; l < 3; ++l) {
        auto& cnt = s.list(std::format("TXT{}", 6 + l));
        cnt.selected = cnt.top = std::clamp(L[std::size_t(1 + l)], 0, std::max(0, cnt.size() - 1));
        std::string opt = std::format("TXT{}", 3 + l);
        int v = L[std::size_t(5 + l)];
        s.enable(opt, v != 3);
        for (int k = 0; k < 2; ++k)
            if (kOpt[l][k] == v) s.list(opt).selected = s.list(opt).top = k;
    }
    formaSummary(fe);
    paintField(fe);
}
void formaRead(FrontEnd& fe) { // 0x48FF3C(EDX 1) -> 0x525A80
    Screen& s = fe.screen();
    auto& L = g_lines[std::size_t(g_preset)];
    for (int l = 0; l < 3; ++l) {
        L[std::size_t(1 + l)] = s.list(std::format("TXT{}", 6 + l)).selected;
        L[std::size_t(5 + l)] = kOpt[l][std::clamp(s.list(std::format("TXT{}", 3 + l)).selected, 0, 1)];
    }
    g_tm.setLines(fe.game(), g_lines);
}

bool g_pitch = false; // 0x586630
int g_iconTop = -1;

// PMSUBS places its card and fatigue pictures in LST1's three %o columns, moving with the list.
void matchRowIcons(Screen& s) {
    auto& l = s.list("LST1");
    if (l.top == g_iconTop) return;
    g_iconTop = l.top;
    const auto& list = s.object("LST1");
    const int lines = list.intProp("NUMLINES", 1), height = list.intProp("ITEMHEIGHT", 1);
    for (int i = 0; i < l.size(); ++i) {
        for (int col : {4, 5, 6}) {
            const auto& icon = l.items[i][col];
            if (icon == "NULL") continue;
            const int row = i - l.top;
            s.show(icon, row >= 0 && row < lines);
            s.object(icon).y = list.y + row * height - (col == 6 ? 3 : 2);
        }
    }
}

void fillPlayers(FrontEnd& fe, std::string_view page) { // 0x51FE68 -> LST1 rows; TMSTART also LST2 header (0x49142C) and LST3 grid (0x4914B4)
    Screen& s = fe.screen();
    Game& g = fe.game();
    auto ps = tmPlayers(fe);
    // Position names: FCLG ids by runtime position (0x48F600, 17 entries); club teams use +0x11, national +0x12.
    static constexpr int kPosName[17] = {0x3EF, 0x81A, 0x760, 0x761, 0x1B1, 0x501, 0x500, 0x772, 0x763, 0x1BE, 0x503, 0x50C, 0x771, 0x762, 0x1B2, 0x502, 0x509};
    const bool club = fe.inGame() ? fe.match->world().data->sheets[g_matchSide].team.isClub : g.data.db.teams[g_tmTeam].isClub;
    auto& l = s.list("LST1");
    int keep = l.selected;
    l.reset();
    for (const auto& p : ps) {
        auto pi = g.data.playerIndex(p.id);
        auto info = gameplay::playerSetupInfo(g, p.id);
        // +0x40: the slot for starters, else the position byte; names via 0x48F64C (table 0x48F600).
        int pos = p.status == 0 ? p.slot : club ? info.clubPosition : info.natPosition;
        std::string shirt = pi == std::size_t(-1) ? std::string() : std::to_string(g.data.db.players[pi].shirtNumber);
        std::string posName = pos >= 0 && pos < 17 ? g.data.string(std::size_t(kPosName[pos])) : std::string();
        if (page == "TMSTART") {
            // Row callback 0x491154: "%d;%s%s;%s;%s;%s;%s%s" (0x570C2C) = shirt, initial + name, position, status text
            // (flags & 2 Injured 0x4B6, & 5 Suspended 0x90E, else table 0x5866C4[status]: Playing 0x6F9 / Substitute
            // 0x900 / Reserve 0x78F), the card object names "YE%.2d" / "RE%.2d" (0x570C18) or "NULL" for the %o
            // columns, then ";FA%.2d" only in the in-game context (0x586548; the front end passes 0, so empty).
            // YE<row> is shown when +0x4C (yellow cards % 2 in competition types 0x11..0x14, 0x54FD87; else 0) is
            // set, RE<row> when +0x50 (suspension field +0xA) is; OM_SHOW 0x35 / OM_HIDE 0x36 via 0x4910A8 ids.
            static constexpr int kStatus[3] = {0x6F9, 0x900, 0x78F};
            const int row = l.size();
            const int st = (p.flags & 2) ? 0x4B6 : (p.flags & 5) ? 0x90E : kStatus[std::clamp(p.status, 0, 2)];
            bool ye = p.booked, re = p.flags & 1;
            if (!fe.inGame()) {
                const auto ss = g.competition.playerStats(p.id);
                const std::uint8_t ct = g.competition.active() ? g.competition.type() : 0;
                ye = ct >= 0x11 && ct <= 0x14 && ss.yellow % 2;
                re = ss.suspended != 0;
            }
            const std::string yn = std::format("YE{:02}", row), rn = std::format("RE{:02}", row);
            if (s.find(yn) >= 0) s.show(yn, ye);
            if (s.find(rn) >= 0) s.show(rn, re);
            l.add({shirt, tmInitialName(g, p.id), posName, g.data.string(std::size_t(st)), ye ? yn : "NULL", re ? rn : "NULL"});
            if (fe.inGame()) {
                auto& icon = l.items.back().emplace_back(std::format("FA{:02}", row));
                s.setShapeName(icon, std::format("FR{:02}", p.fatigue));
            }
        } else if (page == "TMPOSITN") {
            // Row callback 0x48F670: only starters (+0x44 0) off slot 0 (+0x40 != 0) get a row, "%d;%s%s;%s"
            // (0x570B8C) = shirt, initial + name, slot position name.
            if (p.status != 0 || p.slot == 0) continue;
            l.add({shirt, tmInitialName(g, p.id), posName});
        } else { // TMKICKRS row callback 0x48ECCC: starters only, "%d;%s%s;%s%s" (0x570B64) = shirt, initial + name,
                 // slot position, ";%s" of table 0x48ECB8[+0x44] (always status 0 here: Playing 0x6F9)
            if (p.status != 0) continue;
            l.add({shirt, tmInitialName(g, p.id), posName, g.data.string(0x6F9)});
        }
        if (page == "TMSTART" && (p.flags & 7)) l.status.back() |= 4; // 0x4919C0 -> 0x4915C4(status 4)
    }
    l.selected = std::clamp(keep, 0, std::max(0, l.size() - 1));
    // OMLIST_RESETITEMS (0x513EB4) keeps the scroll position and cursor of the NUMITEMSH 11 grids, which only
    // OMSBAR_SCROLLLEFT / SCROLLRIGHT (ARR1 / ARR2, AR01 / AR02) move sideways.
    auto grid = [&](const char* name) {
        auto& v = s.list(name);
        const int top = v.top, sel = v.selected;
        v.reset();
        for (const auto& p : ps)
            if (!fe.inGame() || page == "TMSTART" || !p.status) attrRow(g, v, p.id);
        v.top = std::clamp(top, 0, std::max(0, v.size() - 1)), v.selected = std::clamp(sel, 0, std::max(0, v.size() - 1));
    };
    if (page == "TMKICKRS") { // ATTR column names, LAT1 the 11-value grid (0x4914B4)
        auto& at = s.list("ATTR");
        if (at.size() == 0)
            for (const auto& c : kAttrCols) at.add({g.data.string(std::size_t(c[1]))});
        grid("LAT1");
    }
    if (page != "TMSTART") return;
    if (fe.inGame()) g_iconTop = -1, matchRowIcons(s);
    // 0x49142C: LST2 = the 11 short attribute names, LST3 the 11-value grid (NUMITEMSH 11, NumColumns 3).
    auto& h = s.list("LST2");
    if (h.size() == 0)
        for (const auto& c : kAttrCols) h.add({g.data.string(std::size_t(c[2]))});
    grid("LST3");
}
// 0x4917E0: ICON toggles the pitch (FELD) and the attribute grid.
void startView(FrontEnd& fe, bool pitch) {
    Screen& s = fe.screen();
    s.show("FELD", pitch);
    for (const char* n : {"LST2", "LST3", "AR01", "AR02", "ATTR", "DOTS"}) s.show(n, !pitch);
}

// TMSTART pick/swap (0x491A60 / 0x491B70 / 0x491C98 / 0x491ECC): first pick marks a row, picking it again clears,
// a second row swaps the two players (0x525FD8) unless one is suspended (flags & 5) or both share status 1 / 2.
int g_pick = -1;
void startPick(FrontEnd& fe, int row) {
    Game& g = fe.game();
    auto ps = tmPlayers(fe);
    if (row < 0 || row >= int(ps.size())) return;
    auto& status = fe.screen().list("LST1").status;
    if (g_pick < 0) { g_pick = row; status[row] |= 2; return; }
    int a = std::exchange(g_pick, -1);
    status[a] &= ~2u;
    if (a == row) return;
    const auto &x = ps[std::size_t(a)], &y = ps[std::size_t(row)];
    // The match's substitution rules also account for pending changes and the remaining quota.
    if (!fe.inGame() && ((x.flags & 5) || (y.flags & 5) || (x.status != 0 && x.status == y.status))) return;
    g_tm.swap(g, x.id, y.id);
    fillPlayers(fe, "TMSTART");
    if (g_pitch) paintField(fe);
}

// TMKICKRS: BARS rows 0..3 / BRS2 rows 0..4 -> takers 0..3 / 4..8 (0x586584); rows read "%c.%s" (0x570B60/0x570B74).
int g_takerRow = -1, g_takerList = 0, g_takerPlayer = -1; // 0x66C76C, 0x66C768 (0 BARS, 1 BRS2), 0x66C770
void paintTakers(FrontEnd& fe) { // 0x48EDA4
    Screen& s = fe.screen();
    Game& g = fe.game();
    const auto& b = g_tm.block();
    for (int list = 0; list < 2; ++list) {
        auto& l = s.list(list ? "BRS2" : "BARS");
        int keep = l.selected;
        l.reset();
        for (int r = 0; r < (list ? 5 : 4); ++r) {
            std::size_t o = 0x154 + std::size_t(list ? 4 + r : r) * 2;
            std::uint16_t id = std::uint16_t(b[o] | b[o + 1] << 8);
            l.add({tmInitialName(g, id)}); // "%c." initial + name (0x570B60 / 0x570B74)
        }
        l.selected = std::clamp(keep, 0, l.size() - 1);
    }
}
void kickPick(FrontEnd& fe, const ScreenMsg& m) { // 0x48F4F4 / 0x48F3E0 / 0x48F560
    Screen& s = fe.screen();
    if (m.from("BARS") || m.from("BRS2")) g_takerList = m.from("BRS2"), g_takerRow = s.list(m.senderName).selected;
    else if (m.from("LST1")) g_takerPlayer = s.list("LST1").selected;
    else return;
    if (g_takerRow < 0 || g_takerPlayer < 0) return;
    auto ps = tmPlayers(fe);
    if (g_takerPlayer < int(ps.size())) g_tm.setTaker(g_takerList ? 4 + g_takerRow : g_takerRow, ps[std::size_t(g_takerPlayer)].id);
    g_takerRow = g_takerPlayer = -1;
    paintTakers(fe);
}

void leaveTm(FrontEnd& fe, bool forward, std::string_view popup) { // 0x4900EC
    Game& g = fe.game();
    if (g_tm.dirty()) {
        if (!forward) { // 0x490618: "Cancel Changes?" -> Yes reverts (dialog 1)
            g_dialog = 1, fe.messageBox(g.data.string(5), 1, 0, {}, fe.inGame() ? popup : "MESSAGE");
            return;
        }
        // 0x49066C: with room in tmmng.db the change is saved (SM_DIALOG_RETURN 2 -> 0x525668), else 0xA1F (dialog 8)
        if (!fe.inGame() && !gameplay::findTmmng(g, g.data.db.teams[g_tmTeam].id) && g.teamManagement.tmmng.size() >= gameplay::kTmmngCapacity) {
            g_dialog = 8, fe.messageBox(g.data.string(0xA1F), 0);
            return;
        }
        g_tm.save(g);
    }
    fe.gotoScreen("TMMENU");
}
void setPreset(FrontEnd& fe) { // 0x48FC68
    if (fe.screen().find("IGMT") >= 0) g_preset = std::clamp(fe.screen().list("IGMT").selected, 0, 2);
    g_tm.setFormation(g_preset);
    g_fieldHilite = -1;
}

bool tmSub(FrontEnd& fe, const ScreenMsg& m, std::string_view name, std::string_view popup) {
    Game& g = fe.game();
    Screen& s = fe.screen();
    const int tab = name == "TMFORMA" ? 0 : name == "TMPOSITN" ? 1 : name == "TMSTRATG" ? 2 : -1;
    auto repaint = [&] {
        if (tab == 0) formaShow(fe);
        else if (tab == 2) { // 0x490868: BAR1 shape = mentality, IGM1..3 = {4,2,0,-2,-4}[m] (0x49072C), FELD arrow
            static constexpr int kM[5] = {4, 2, 0, -2, -4};
            s.setShapeNo("BAR1", g_tm.mentality(g_preset));
            for (int f = 0; f < 3; ++f) s.setText(std::format("IGM{}", f + 1), std::to_string(kM[std::clamp(g_tm.mentality(f), 0, 4)]));
            paintField(fe, g_tm.mentality(g_preset));
        } else paintField(fe);
    };
    switch (m.id) {
    case SM_INIT:
        if (!g_tmLoaded) loadTm(fe);
        if (fe.inGame()) matchTeam(fe, false);
        if (tab >= 0) g_tab = tab, tabHeader(fe, tab == 0 ? 0x3C1 : tab == 1 ? 0x706 : 0x8FA);
        if (tab == 0) { // 0x48FCFC
            for (int l = 0; l < 3; ++l) {
                auto& cnt = s.list(std::format("TXT{}", 6 + l));
                cnt.reset();
                for (int k = 0; k < 10; ++k) cnt.add({std::to_string(k)});
                auto& opt = s.list(std::format("TXT{}", 3 + l));
                opt.reset();
                for (int k : kOpt[l]) opt.add({g.data.string(k == 0 ? 0x3BD : k == 1 ? 0x2DE : 0x915)});
            }
        }
        if (name == "TMSTART") { // card objects YE<n> / RE<n> start hidden; the row callback 0x491154 shows booked rows
            g_pitch = false, startView(fe, false);
            for (const auto& o : s.layout().objects)
                if ((o.name.starts_with("YE") || o.name.starts_with("RE") || o.name.starts_with("FA")) && o.name.size() == 4 &&
                    o.name[2] >= '0' && o.name[2] <= '9') s.show(o.name, false);
        }
        if (name == "TMSTART" || name == "TMPOSITN" || name == "TMKICKRS") fillPlayers(fe, name);
        if (name == "TMKICKRS") paintTakers(fe);
        g_fieldHilite = -1, g_dragging = false, g_pick = -1, g_takerRow = g_takerPlayer = -1;
        repaint();
        return false;
    case SM_TICK:
        if (fe.inGame() && name == "TMSTART") matchRowIcons(s);
        return false;
    case SM_FORWARD: leaveTm(fe, true, popup); return true;
    case SM_BACKWARD: leaveTm(fe, false, popup); return true;
    case SM_GOTO_SCREEN:
        if (m.from("IC03")) leaveTm(fe, true, popup);
        else if (m.from("IC02")) leaveTm(fe, false, popup);
        else if (m.from("IC01")) quit(fe);
        else if (tab >= 0 && (m.from("BTL1") || m.from("BTR1"))) fe.gotoScreen(kTabs[(tab + (m.from("BTR1") ? 1 : 2)) % 3]);
        return true;
    case SM_PROCESS_SELECTION:
        if (m.from("BTL2") || m.from("BTR2") || m.from("IGMT")) {
            setPreset(fe);
            if (tab == 1) fillPlayers(fe, name);
            repaint();
        }
        else if (tab == 0 && (m.senderName.starts_with("BTN") || m.senderName.starts_with("BAR"))) formaRead(fe), formaShow(fe);
        else if (tab == 2 && (m.from("BUT1") || m.from("BUT2"))) { // 0x4908C8
            g_tm.setMentality(g_tm.mentality(g_preset) + (m.from("BUT1") ? 1 : -1));
            repaint();
        } else if (name == "TMSTART" && (m.from("LST1") || m.from("LST3"))) startPick(fe, m.from("LST3") ? s.list("LST3").selected / 11 : s.list("LST1").selected);
        else if (name == "TMPOSITN" && m.from("LST1")) { // 0x48FBB0: the selected row's entry (rows skip non-starters / slot 0)
            auto ps = tmPlayers(fe);
            int row = s.list("LST1").selected;
            g_fieldHilite = -1;
            for (int i = 0; i < int(ps.size()); ++i)
                if (ps[std::size_t(i)].status == 0 && ps[std::size_t(i)].slot != 0 && row-- == 0) { g_fieldHilite = i; break; }
            repaint();
        }
        else if (name == "TMSTART" && m.from("ICON")) g_pitch = !g_pitch, startView(fe, g_pitch), repaint();
        else if (name == "TMKICKRS" && (m.from("ARR1") || m.from("ARR2") || m.from("ATTR"))) fillPlayers(fe, name);
        else if (name == "TMKICKRS") kickPick(fe, m);
        return true;
    case SM_BUTTON_DOWN:
        if (m.sender >= 0 && s.name(m.sender) == "FELD") { // 0x5200F0: hilite the player under the pointer
            int hit = fieldHit(fe, m.param1, m.param2);
            if (hit >= 0) {
                g_fieldHilite = hit, g_dragging = tab == 1;
                if (s.find("LST1") >= 0 && tab == 1) s.list("LST1").selected = hit;
                repaint();
            }
        }
        return false;
    case SM_BUTTON_UP:
        if (g_dragging && g_fieldHilite >= 0) { // positioning drag end: 0x525EC0 offset, then 0x5255EC
            g_dragging = false;
            auto ps = tmPlayers(fe);
            if (g_fieldHilite < int(ps.size()) && ps[std::size_t(g_fieldHilite)].status == 0) {
                int slot = ps[std::size_t(g_fieldHilite)].slot;
                auto [x0, y0] = slotPixel(fe, slot, false);
                auto [w, h] = fieldShape(fe);
                int ox = std::clamp(int(std::lrint(-double(m.param1 - x0) * 32.0 / w)), -0x20, 0x1F);
                int oy = std::clamp(int(std::lrint(double(m.param2 - y0) * 32.0 / h)), -0x20, 0x1F);
                g_tm.setSlotOffset(slot, ox, oy);
                g_tm.refresh(g);
                repaint();
            }
        }
        return false;
    case SM_DIALOG_RETURN:
        if (g_dialog == 100 && m.param1 == 0) fe.quit();
        else if (g_dialog == 1 && m.param1 == 0) g_tm.revert(g), g_lines = g_tm.lines(), fe.gotoScreen("TMMENU"); // 0x52576C
        g_dialog = 0;
        return true;
    default: return false;
    }
}

// ---- PLYREDIT 0x4F4E7C / TEAMEDIT 0x4F437C (module 0x489D00..0x48BC64, data gameplay/editor.hpp) -----------
// Unsaved flags 0x66C3F0 (players) / 0x66C3F4 (teams) survive leaving the screen; SM_IORESULT 0 clears them.
bool g_unsavedPlayers = false, g_unsavedTeams = false;
struct Editor {
    bool team = false;      // 0x66C3E4 (1 TEAMEDIT)
    bool dirty = false;     // 0x66C3F8
    bool cheat = false;     // 0x66C400 (player name SAUSAGE / sausage)
    bool lock = false;      // 0x66C414 (skill lists capped at their value)
    bool page = false;      // 0x66C3FC (PLYREDIT: attributes page shown)
    bool keeper = false;    // 0x66C410
    int kit = 0, part = 0;  // 0x66C404 home / away, 0x66C408 shirt / shorts / socks
    int shirtDir = 0;       // 0x66C418 (AR01 0, AR02 1)
    std::size_t teamIdx = 0;
    gameplay::TeamEdit buf; // 0x66C46C
    std::array<std::uint8_t, 18> colours{}; // 0x66C56E + kit * 9 + part * 3 + k
    std::array<std::uint8_t, 6> styles{};   // 0x66C580 + kit * 3 + part
    std::uint16_t previewPlayer = 0;        // 0x66C420
    gameplay::PlayerEdit ply;               // *0x66C424
    std::vector<std::uint16_t> squad;       // 0x66C5AC
    std::vector<std::uint8_t> shirts;       // 0x66C58C
    std::vector<std::array<std::uint32_t, 11>> backupTeams; // 0x4A8F6C snapshot
    std::vector<std::array<std::uint32_t, 8>> backupPlayers;
} g_ed;

constexpr std::uint32_t kKitColour[23] = {0xFFE65986, 0xFFB8212E, 0xFF83062E, 0xFFE4B059, 0xFFE66728, 0xFFD95E05, 0xFFECEC40, 0xFFEDD425,
                                          0xFFDF9F0C, 0xFF6CC473, 0xFF2FA418, 0xFF156F31, 0xFF79AED5, 0xFF3D71C2, 0xFF293C9A, 0xFF25246E,
                                          0xFF9A49C6, 0xFF7D248A, 0xFF4F1D7B, 0xFFFFFFFF, 0xFFC6C6C6, 0xFF3F5050, 0xFF000000}; // 0x5863BC
constexpr std::uint32_t kKitColourUnused = 0xFFC2C3B3; // 0x586418 (CBX3 for shorts / socks)
constexpr int kStadiumName[19] = {0x184, 0x272, 0x2ED, 0x424, 0x432, 0x4CC, 0x4F1, 0x52D, 0x533, 0x53F,
                                  0x563, 0x569, 0x59E, 0x5AF, 0x60E, 0x6C9, 0x7CA, 0x99E, 0x9A2}; // 0x489B00
constexpr int kStadiumRow[19] = {8, 0xB, 0x12, 0xC, 0xA, 0, 0xE, 2, 9, 0x10, 7, 0xF, 0xD, 4, 3, 6, 5, 0x11, 1}; // 0x5832EC
constexpr int kKitPartText[3] = {0x899, 0x89D, 0x8C2}; // 0x58E1D0
constexpr const char* kSkillList[10] = {"TXT1", "TXT2", "TXT3", "TXT4", "TXT5", "TXT6", "TXT7", "TXT8", "TXT9", "TX10"}; // 0x583364
constexpr int kSkillOff[10] = {0xC, 0xA, 0xB, 0, 0xD, 7, 4, 1, 6, 5}; // 0x583338 (struct +0x15 + n)
constexpr int kSkillLabel[10] = {0x8D5, 0x8A4, 0x8A1, 0xE6, 0x935, 0x488, 0x17D, 0x106, 0x3B9, 0x286};
constexpr const char* kPageLooks[27] = {"TEX1", "ARRR", "ARRL", "TEX2", "AR02", "AR01", "TEX3", "AR04", "AR03", "TEX4", "AR06", "AR05", "TEX5", "AR08",
                                        "AR07", "TEX6", "AR10", "AR09", "TEX7", "AR12", "AR11", "BRS1", "CALM", "NUTR", "AGGR", "SLID", "PLNM"}; // 0x58E1DC
constexpr const char* kPageSkills[33] = {"TXT1", "AR16", "AR15", "TXT2", "AR18", "AR17", "TXT3", "AR20", "AR19", "TXT4", "AR22",
                                         "AR21", "TXT5", "AR24", "AR23", "TXT6", "AR26", "AR25", "TXT7", "AR28", "AR27", "TXT8",
                                         "AR30", "AR29", "TXT9", "AR32", "AR31", "TX10", "AR34", "AR33", "PNTS", "PNT2", "BARS"}; // 0x58E248
constexpr int kPosName[17] = {0x3EF, 0x81A, 0x760, 0x761, 0x1B1, 0x501, 0x500, 0x772, 0x763, 0x1BE, 0x503, 0x50C, 0x771, 0x762, 0x1B2, 0x502, 0x509}; // 0x48F600

void editText(Screen& s, const char* n, std::string t) { s.setText(n, std::move(t)), s.setValue(n, 0); } // 0x48A0D0 (CLEAR + SETTEXT)
void selectRow(Screen& s, const char* n, int row) { // 0x489DDC OMLIST_SETITEMVISIBLE
    auto& l = s.list(n);
    l.selected = l.top = std::clamp(row, 0, std::max(0, l.size() - 1));
}
void stepRow(Screen& s, const char* n, int d) { // OMLIST_CURRIGHT 0x7A / CURLEFT 0x7B on a WRAPROUND list
    auto& l = s.list(n);
    if (int k = l.size()) l.selected = l.top = ((l.selected + d) % k + k) % k;
}
void fillRows(Screen& s, const char* n, int count, const std::function<std::vector<std::string>(int)>& row) { // 0x6D x count
    auto& l = s.list(n);
    int keep = l.selected;
    l.reset();
    for (int i = 0; i < count; ++i) l.add(row(i));
    selectRow(s, n, keep);
}
std::string fclgD(FrontEnd& fe, int id, std::int64_t v) { // "%d" / "%s" of a number into an FCLG string
    std::string t = fe.game().data.string(std::size_t(id));
    for (const char* f : {"%d", "%s"})
        if (auto p = t.find(f); p != std::string::npos) return t.replace(p, 2, std::to_string(v));
    return t;
}
void hideIconLabels(Screen& s) { // 0x48B910
    for (const char* n : {"IL17", "IL14", "IL05", "IL01", "IL02", "IL03"}) s.show(n, false);
}

void edEnables(FrontEnd& fe) { // 0x48A388
    Screen& s = fe.screen();
    Game& g = fe.game();
    bool rec = g_ed.team ? gameplay::hasCustomTeam(g, g_ed.buf.id) : gameplay::hasCustomPlayer(g, g_ed.ply.id);
    bool any = g_ed.team ? !g.teamManagement.customTeams.empty() : !g.teamManagement.customPlayers.empty();
    s.enable("IC17", rec), s.enable("IC14", any), s.enable("IC05", g_ed.team ? g_unsavedTeams : g_unsavedPlayers);
}

// Team widget 0x51EFB0 (LEAG / TEAM / FLG1) over Game::data; the swatch as the x TEAM widget draws it (0x51F8B5).
void edPickTeam(FrontEnd& fe) {
    g_ed.teamIdx = pickTeam(fe, "LEAG", "TEAM", g_ed.teamIdx);
    Screen& s = fe.screen();
    auto sw = gameplay::teamSwatch(fe.game().data, g_ed.teamIdx);
    if (sw.club) {
        s.setShapeName("FLG1", "0000");
        for (int e = 0; e < 3; ++e) s.setPaletteEntry("FLG1", e, sw.palette[std::size_t(e)]);
    } else s.setShapeName("FLG1", std::format("{:04d}", sw.teamId));
}

// 0x48BA58 data block 0x66C428 for the PLY1 preview (class 0x517AD4 message 0xD2): team mode carries the working kit
// of the shown home / away kit and the looks of squad player 2; player mode the home kit of the buffer re-read by
// 0x4ABD90 and the edited player's looks.
std::optional<PlayerPreview> g_preview;
void edPreview(FrontEnd& fe) { // 0x48BA58 + 0x48BA28
    Game& g = fe.game();
    if (!g_preview) return;
    PlayerPreview& d = *g_preview;
    d.player = g_ed.previewPlayer;
    gameplay::PlayerEdit look;
    gameplay::TeamEdit t;
    if (g_ed.team) {
        t = g_ed.buf;
        for (int k = 0; k < 2; ++k)
            for (int p = 0; p < 3; ++p) {
                for (int c = 0; c < 3; ++c)
                    if (int off = gameplay::kitColourOffset(k, p, c); off >= 0) t.at(off) = g_ed.colours[std::size_t(k * 9 + p * 3 + c)];
                t.at(gameplay::kitStyleOffset(k, p)) = g_ed.styles[std::size_t(k * 3 + p)];
            }
        d.away = g_ed.kit == 1, d.keeper = false;
        look = gameplay::playerEdit(g, g_ed.previewPlayer);
    } else {
        t = gameplay::teamEdit(g, g_ed.teamIdx);
        d.away = false, d.keeper = g_ed.keeper;
        look = g_ed.ply;
    }
    d.team = g.data.db.teams.at(g_ed.teamIdx).raw;
    gameplay::putTeamFields(d.team, t);
    static constexpr int kLook[5] = {0xB, 0xF, 0xE, 0xC, 0xD};
    for (int i = 0; i < 5; ++i) d.looks[std::size_t(i)] = look.s[std::size_t(kLook[i])];
}
void previewOpen(FrontEnd& fe, int mode) { // PLY1 0x405534 on the editor's SM_INIT
    g_preview = PlayerPreview{.mode = mode, .rect = fe.screen().bounds(fe.screen().find("PLY1"))};
}

} // namespace

const PlayerPreview* playerPreview() { return g_preview ? &*g_preview : nullptr; }

namespace {

// ---- TEAMEDIT ----
void paintKitLists(Screen& s) { // 0x48A61C styles, 0x48A690 colours
    for (int p = 0; p < 3; ++p) selectRow(s, std::array{"PL01", "PL02", "PL03"}[std::size_t(p)], g_ed.styles[std::size_t(g_ed.kit * 3 + p)]);
    for (int k = 0; k < 3; ++k) selectRow(s, std::array{"CL01", "CL02", "CL03"}[std::size_t(k)], g_ed.colours[std::size_t(g_ed.kit * 9 + g_ed.part * 3 + k)]);
}
void paintColours(Screen& s) { // 0x48B750: lists + CBX swatches (message 0x4F, palette entry 0)
    const int b = g_ed.kit * 9 + g_ed.part * 3;
    auto colour = [&](int k) { return kKitColour[std::min<int>(g_ed.colours[std::size_t(b + k)], 22)]; };
    selectRow(s, "CL01", g_ed.colours[std::size_t(b)]), s.setPaletteEntry("CBX1", 0, colour(0));
    selectRow(s, "CL02", g_ed.colours[std::size_t(b + 1)]), s.setPaletteEntry("CBX2", 0, colour(1));
    if (g_ed.part == 0) selectRow(s, "CL03", g_ed.colours[std::size_t(b + 2)]), s.setPaletteEntry("CBX3", 0, colour(2));
    else s.setPaletteEntry("CBX3", 0, kKitColourUnused);
}
void toggleHome(Screen& s) { // 0x4F4C50
    g_ed.kit ^= 1;
    s.setTextId("HMAW", g_ed.kit ? 0x14D : 0x490);
    paintKitLists(s), paintColours(s);
}
void nextKitPart(Screen& s) { // 0x4F4CB8
    if (++g_ed.part > 2) g_ed.part = 0;
    s.setTextId("KITT", kKitPartText[g_ed.part]);
    paintKitLists(s), paintColours(s);
    s.show("AR03", g_ed.part == 0), s.show("AR04", g_ed.part == 0);
}

void loadTeam(FrontEnd& fe) { // 0x48A764
    Screen& s = fe.screen();
    Game& g = fe.game();
    edPickTeam(fe);
    g_ed.buf = gameplay::teamEdit(g, g_ed.teamIdx);
    auto sq = gameplay::squad(g, g_ed.teamIdx);
    g_ed.previewPlayer = sq.size() > 2 ? sq[2] : 0; // 0x520E40 list +4
    s.setText("BNK2", fclgD(fe, 0xA43, money(gameplay::bankroll(g, g_ed.teamIdx), g.options[gameplay::opt::Language])));
    edEnables(fe);
    selectRow(s, "STDB", kStadiumRow[std::min<int>(g_ed.buf.at(0x71), 18)]);
    if (g_ed.buf.name.size() > 10) g_ed.buf.name.resize(10); // 0x48A850
    editText(s, "TMNM", g_ed.buf.name);
    for (int k = 0; k < 2; ++k)
        for (int p = 0; p < 3; ++p) {
            for (int c = 0; c < 3; ++c) {
                int off = gameplay::kitColourOffset(k, p, c);
                g_ed.colours[std::size_t(k * 9 + p * 3 + c)] = off < 0 ? 0 : g_ed.buf.at(off);
            }
            g_ed.styles[std::size_t(k * 3 + p)] = g_ed.buf.at(gameplay::kitStyleOffset(k, p));
        }
    for (int p = 0; p < 3; ++p) selectRow(s, std::array{"PL01", "PL02", "PL03"}[std::size_t(p)], g_ed.styles[std::size_t(g_ed.kit * 3 + p)]);
    paintColours(s);
    g_ed.keeper = false;
    edPreview(fe);
}

void teamChange(FrontEnd& fe, int code) { // 0x48B2AC
    Screen& s = fe.screen();
    Game& g = fe.game();
    bool pack = false, preview = false;
    const int b = g_ed.kit * 9 + g_ed.part * 3;
    switch (code) {
    case 0: preview = true; break; // HOME (0x4F4C50 already toggled)
    case 1: break;                 // KITB
    case 2: { // STDB -> +0x71 (row back to stadium code, 0x48A038)
        int row = s.list("STDB").selected;
        for (int c = 0; c < 19; ++c)
            if (kStadiumRow[c] == row) g_ed.buf.at(0x71) = std::uint8_t(c);
        pack = true;
        break;
    }
    case 3: case 4: case 5:
        g_ed.colours[std::size_t(b + code - 3)] = std::uint8_t(s.list(std::array{"CL01", "CL02", "CL03"}[std::size_t(code - 3)]).selected);
        pack = true, paintColours(s), preview = true;
        break;
    case 6: case 7: case 8:
        g_ed.styles[std::size_t(g_ed.kit * 3 + code - 6)] = std::uint8_t(s.list(std::array{"PL01", "PL02", "PL03"}[std::size_t(code - 6)]).selected);
        pack = true, preview = true;
        break;
    case 9: { // TMNM: 0x48A130 (an empty name is refused and the buffer name put back)
        std::string t = s.text("TMNM");
        if (t.empty()) editText(s, "TMNM", g_ed.buf.name);
        else g_ed.buf.name = t;
        pack = true;
        break;
    }
    default: break;
    }
    bool allowed = g.teamManagement.customTeams.size() < gameplay::kCustomTeamCapacity || gameplay::hasCustomTeam(g, g_ed.buf.id);
    if (pack) {
        for (int k = 0; k < 2; ++k) // 0x48AD34: working kit back into the buffer
            for (int p = 0; p < 3; ++p) {
                for (int c = 0; c < 3; ++c)
                    if (int off = gameplay::kitColourOffset(k, p, c); off >= 0) g_ed.buf.at(off) = g_ed.colours[std::size_t(k * 9 + p * 3 + c)];
                g_ed.buf.at(gameplay::kitStyleOffset(k, p)) = g_ed.styles[std::size_t(k * 3 + p)];
            }
        if (!gameplay::packCustomTeam(g, g_ed.buf)) g_dialog = 3, fe.messageBox(g.data.string(0xA1E), 0);
        if (allowed) g_ed.dirty = true, g_unsavedTeams = true, edEnables(fe);
        fillTeams(fe, "LEAG", "TEAM", g_ed.teamIdx); // 0x51FCDC
    }
    if (preview) edPreview(fe);
}

// 0x48B6C0: "you may save %d more" when the table has room, else "Save Changes?"; dialog 4.
void savePrompt(FrontEnd& fe) {
    Game& g = fe.game();
    std::size_t used = g_ed.team ? g.teamManagement.customTeams.size() : g.teamManagement.customPlayers.size();
    std::size_t cap = g_ed.team ? gameplay::kCustomTeamCapacity : gameplay::kCustomPlayerCapacity;
    g_dialog = 4;
    fe.messageBox(used < cap ? fclgD(fe, g_ed.team ? 0xA19 : 0xA17, std::int64_t(cap - used)) : g.data.string(0x827), 1);
}

// Editor saves (0x521344 ids 6 / 7): then the editor's enables / label hiding run on the editor screen before the
// result box opens over it.
void saveTables(FrontEnd& fe, unsigned mask) {
    const int msg = saveUserTablesResult(fe, mask);
    edEnables(fe);
    hideIconLabels(fe.screen());
    fe.messageBox(fe.game().data.string(std::size_t(msg)), 0);
}

// Exits and dialogs shared by both editors (handlers 0x4F437C / 0x4F4E7C).
bool editCommon(FrontEnd& fe, const ScreenMsg& m) {
    Game& g = fe.game();
    auto leave = [&] { // BACKWARD / IC02: unsaved edits ask first (FCLG 0x9B1, dialog 5)
        if (g_ed.dirty) g_dialog = 5, fe.messageBox(g.data.string(0x9B1), 1);
        else fe.gotoScreen("MATCHSEL");
    };
    switch (m.id) {
    case SM_FORWARD: fe.gotoScreen("MATCHSEL"); return true;
    case SM_BACKWARD: leave(); return true;
    case SM_GOTO_SCREEN:
        if (m.from("IC02")) leave();
        else if (m.from("IC03")) fe.gotoScreen("MATCHSEL");
        else if (m.from("IC01")) quit(fe);
        return true;
    case SM_DESTROY: g_preview.reset(); return false; // PLY1 0x4057CC
    case SM_IORESULT:
        if (m.param1 == 0) (g_ed.team ? g_unsavedTeams : g_unsavedPlayers) = false;
        return true;
    default: return false;
    }
}

bool teamEditScreen(FrontEnd& fe, const ScreenMsg& m) {
    Screen& s = fe.screen();
    Game& g = fe.game();
    switch (m.id) {
    case SM_INIT: { // 0x4F4B1C
        previewOpen(fe, 0);
        s.setInputMode(s.find("TMNM"), 0);
        g_ed.backupTeams = g.teamManagement.customTeams;
        g_ed.team = true, g_ed.dirty = false;
        auto& side = g.selection.sides[0]; // 0x489D00: widget on the side-0 selection (0x48D604 / 0x48D610)
        g_ed.teamIdx = side.team >= 0 ? std::size_t(side.team) : 0;
        g_ed.kit = 1, toggleHome(s);
        g_ed.part = 2, nextKitPart(s);
        fillRows(s, "STDB", 19, [&](int i) { return std::vector{g.data.string(std::size_t(kStadiumName[i]))}; }); // 0x48A060
        loadTeam(fe);
        s.setTextId("STYL", 0x89A), s.setTextId("BNK1", 0x181);
        for (auto [n, c] : {std::pair{"CL01", 0x17}, {"CL02", 0x17}, {"CL03", 0x17}, {"PL01", 0x32}, {"PL02", 5}, {"PL03", 4}})
            fillRows(s, n, c, [](int) { return std::vector<std::string>{" "}; }); // 0x489F10
        paintKitLists(s);
        fillTeams(fe, "LEAG", "TEAM", g_ed.teamIdx);
        edPreview(fe);
        return false;
    }
    case SM_PROCESS_HIGHLIGHT: // style label
        if (m.from("AR05") || m.from("AR06") || m.from("PL01")) s.setTextId("STYL", 0x89A);
        else if (m.from("AR07") || m.from("AR08") || m.from("PL02")) s.setTextId("STYL", 0x89E);
        else if (m.from("AR09") || m.from("AR10") || m.from("PL03")) s.setTextId("STYL", 0x8C3);
        return true;
    case SM_PROCESS_SELECTION: {
        static constexpr std::pair<const char*, int> kCodes[] = {
            {"AR01", 4}, {"AR02", 4}, {"AR03", 5}, {"AR04", 5}, {"AR05", 6}, {"AR06", 6}, {"AR07", 7}, {"AR08", 7},
            {"AR09", 8}, {"AR10", 8}, {"AR11", 2}, {"AR12", 2}, {"ARRL", 3}, {"ARRR", 3}};
        for (auto [n, c] : kCodes)
            if (m.from(n)) { teamChange(fe, c); return true; }
        if (m.from("BTL1") || m.from("BTR1") || m.from("BTL2") || m.from("BTR2")) loadTeam(fe); // 0x48A740 / 0x48A74C
        else if (m.from("HOME")) toggleHome(s), teamChange(fe, 0);
        else if (m.from("KITB")) {
            if (m.param2 == 4) fe.setFocus(s.find(std::array{"PL01", "PL02", "PL03"}[std::size_t(g_ed.part)])); // 0x4F4DF4
            else nextKitPart(s), teamChange(fe, 1);
        }
        else if (m.from("TMNM")) {
            if (m.param2 == 0) teamChange(fe, 9);
            else if (m.param2 == 2) loadTeam(fe); // Esc: name back from the buffer
        } else if (m.from("IC05")) savePrompt(fe);
        else if (m.from("IC14")) g_dialog = 2, fe.messageBox(g.data.string(0x121), 1);
        else if (m.from("IC17")) g_dialog = 1, fe.messageBox(g.data.string(0x121), 1);
        else if (m.from("LEAG") || m.from("TEAM") || m.from("STDB") || m.from("CL01") || m.from("CL02") || m.from("CL03") ||
                 m.from("PL01") || m.from("PL02") || m.from("PL03")) {
            // 0x4F4D44 (PSX bar helper, the bar argument is unused on PC): 1 / 3 / 4 move the hilite, 5 OM_GETMODE only.
            if (m.param2 == 1) fe.setFocus(s.find(g_ed.part ? "CL02" : "CL03"));      // 0x4F4DC0
            else if (m.param2 == 3) fe.setFocus(s.find(g_ed.part ? "STDB" : "CL03")); // 0x4F4D8C
            else if (m.param2 == 4) fe.setFocus(s.find(std::array{"PL01", "PL02", "PL03"}[std::size_t(g_ed.part)])); // 0x4F4DF4
        }
        return true;
    }
    case SM_DIALOG_RETURN: {
        const bool yes = m.param1 == 0;
        switch (std::exchange(g_dialog, 0)) {
        case 100: if (yes) fe.quit(); break;
        case 1: if (yes) gameplay::eraseCustomTeam(g, g_ed.buf.id), g_unsavedTeams = true, loadTeam(fe), edEnables(fe), fillTeams(fe, "LEAG", "TEAM", g_ed.teamIdx); break; // 0x48B5AC
        case 2: if (yes) g.teamManagement.customTeams.clear(), gameplay::syncRosters(g), g_ed.dirty = false, g_unsavedTeams = true, loadTeam(fe), edEnables(fe), fillTeams(fe, "LEAG", "TEAM", g_ed.teamIdx); break; // 0x48B630
        case 3: s.setInputMode(s.find("TMNM"), 0), gameplay::eraseCustomTeam(g, g_ed.buf.id), loadTeam(fe); return true; // 0x48B560
        case 4: if (yes) saveTables(fe, gameplay::kUserCustom); break;
        case 5: if (yes) g.teamManagement.customTeams = g_ed.backupTeams, gameplay::syncRosters(g), fe.gotoScreen("MATCHSEL"); break; // 0x4A89E4
        default: return true;
        }
        if (fe.hasScreen() && fe.currentName() == "TEAMEDIT") hideIconLabels(fe.screen());
        return true;
    }
    default: return editCommon(fe, m);
    }
}

// ---- PLYREDIT ----
void fillPlayers(FrontEnd& fe, bool keep) { // team widget player list 0x51F1A8, rows 0x489CB4
    Screen& s = fe.screen();
    Game& g = fe.game();
    g_ed.squad = gameplay::squad(g, g_ed.teamIdx);
    auto& l = s.list("PLYR");
    int sel = keep ? l.selected : 0;
    l.reset();
    for (auto p : g_ed.squad) {
        auto e = gameplay::playerEdit(g, p);
        l.add({gameplay::hasCustomPlayer(g, p) ? e.name : std::format("{}. {}", char(e.s[0x3A]), e.name)});
    }
    selectRow(s, "PLYR", sel);
}
void shirtTable(FrontEnd& fe) { // 0x48AE3C
    g_ed.shirts.clear();
    for (auto p : g_ed.squad) g_ed.shirts.push_back(gameplay::playerEdit(fe.game(), p).s[0x26]);
}
void setLock(Screen& s, bool on) { // 0x48A488: skill lists capped at value + 1 items (OMLIST_SETNUMITEMSH 0x82) or 16
    if (on == g_ed.lock) return;
    for (int i = 0; i < 10; ++i) {
        int n = on ? s.list(kSkillList[i]).selected + 1 : 0x10;
        std::string label = s.list(kSkillList[i]).items.empty() ? std::string() : s.list(kSkillList[i]).items[0][0];
        fillRows(s, kSkillList[i], n, [&](int r) { return std::vector{label, std::to_string(r + 1)}; });
    }
    g_ed.lock = on;
}
void showPoints(FrontEnd& fe) { // 0x48A564
    Screen& s = fe.screen();
    int left = gameplay::pointsLeft(g_ed.ply);
    setLock(s, left == 0 && !g_ed.cheat);
    s.setText("PNT2", std::to_string(left));
}
void loadPlayer(FrontEnd& fe) { // 0x48AAD8
    Screen& s = fe.screen();
    Game& g = fe.game();
    setLock(s, false);
    edPickTeam(fe);
    g_ed.buf = gameplay::teamEdit(g, g_ed.teamIdx);
    if (g_ed.squad != gameplay::squad(g, g_ed.teamIdx)) fillPlayers(fe, false);
    int sel = s.list("PLYR").selected;
    g_ed.ply = gameplay::playerEdit(g, sel >= 0 && sel < int(g_ed.squad.size()) ? g_ed.squad[std::size_t(sel)] : 0);
    g_ed.previewPlayer = g_ed.ply.id;
    edEnables(fe);
    if (g_ed.ply.name.size() > 10) g_ed.ply.name.resize(10); // 0x48AB4C
    editText(s, "PLNM", g_ed.ply.name);
    const auto& p = g_ed.ply.s;
    selectRow(s, "TEX2", p[0x26]);
    int pos = g_ed.buf.isClub ? p[0x11] : p[0x12];
    selectRow(s, "TEX1", pos), g_ed.keeper = pos == 0;
    selectRow(s, "TEX3", p[0xD]), selectRow(s, "TEX4", p[0xC]), selectRow(s, "TEX5", p[0xB]);
    selectRow(s, "TEX6", p[0xF]), selectRow(s, "TEX7", p[0xE]);
    for (int i = 0; i < 10; ++i) selectRow(s, kSkillList[i], p[std::size_t(0x15 + kSkillOff[i])]);
    s.setValue("SLID", p[0x23]);
    showPoints(fe);
    edPreview(fe);
}
int pickShirt(FrontEnd& fe) { // 0x48AEAC: taken numbers (any squad entry, the player's own included) and 0 skip on
    Screen& s = fe.screen();
    for (;;) {
        int v = s.list("TEX2").selected;
        bool clash = std::ranges::any_of(g_ed.shirts, [&](std::uint8_t n) { return n == v || v == 0; });
        if (!clash) {
            for (std::size_t i = 0; i < g_ed.squad.size(); ++i)
                if (g_ed.squad[i] == g_ed.ply.id) g_ed.shirts[i] = std::uint8_t(v);
            return v;
        }
        stepRow(s, "TEX2", g_ed.shirtDir ? 1 : -1);
    }
}

void playerChange(FrontEnd& fe, int code) { // 0x48AFC8
    Screen& s = fe.screen();
    Game& g = fe.game();
    auto& p = g_ed.ply.s;
    bool pack = false, preview = false, list = false;
    auto sel = [&](const char* n) { return std::uint8_t(s.list(n).selected); };
    if (code >= 0 && code <= 9) { // skills; refused while locked unless lowered
        auto& b = p[std::size_t(0x15 + kSkillOff[code])];
        std::uint8_t v = sel(kSkillList[code]);
        if (!g_ed.lock || v < b) b = v, pack = true, showPoints(fe);
    } else switch (code) {
        case 0xA: p[0x23] = std::uint8_t(s.value("SLID")), pack = true; break;
        case 0xB: {
            auto& b = p[g_ed.buf.isClub ? 0x11 : 0x12];
            b = sel("TEX1"), g_ed.keeper = b == 0, pack = preview = true;
            break;
        }
        case 0xC: p[0x26] = std::uint8_t(pickShirt(fe)), pack = preview = true; break;
        case 0xD: p[0xD] = sel("TEX3"), pack = preview = true; break;
        case 0xE: p[0xC] = sel("TEX4"), pack = preview = true; break;
        case 0xF: p[0xB] = sel("TEX5"), pack = preview = true; break;
        case 0x10: p[0xF] = sel("TEX6"), pack = preview = true; break;
        case 0x11: p[0xE] = sel("TEX7"), pack = preview = true; break;
        case 0x12: { // PLNM: 0x48A130 (empty refused; SAUSAGE / sausage unlocks the points)
            std::string t = s.text("PLNM");
            if (t.empty()) editText(s, "PLNM", g_ed.ply.name);
            else {
                if (t == "SAUSAGE" || t == "sausage") g_ed.cheat = true, showPoints(fe);
                g_ed.ply.name = t;
            }
            pack = list = true;
            break;
        }
        default: break;
        }
    bool allowed = g.teamManagement.customPlayers.size() < gameplay::kCustomPlayerCapacity || gameplay::hasCustomPlayer(g, g_ed.ply.id);
    if (pack) {
        if (!gameplay::packCustomPlayer(g, g_ed.ply)) g_dialog = 3, fe.messageBox(g.data.string(0xA1C), 0); // 0x48ACF8
        if (allowed) g_ed.dirty = true, g_unsavedPlayers = true, edEnables(fe);
    }
    if (preview) edPreview(fe);
    if (list) fillPlayers(fe, true); // 0x51FC40(1)
}

bool playerEditScreen(FrontEnd& fe, const ScreenMsg& m) {
    Screen& s = fe.screen();
    Game& g = fe.game();
    switch (m.id) {
    case SM_INIT: { // 0x4F5588
        previewOpen(fe, 1);
        g_ed = Editor{};
        g_ed.backupPlayers = g.teamManagement.customPlayers; // 0x4A8F6C
        auto& side = g.selection.sides[0];
        g_ed.teamIdx = side.team >= 0 ? std::size_t(side.team) : 0;
        edPickTeam(fe);
        fillPlayers(fe, false);
        fillRows(s, "TEX1", 17, [&](int i) { return std::vector{g.data.string(0x703) + "   " + g.data.string(std::size_t(kPosName[i]))}; }); // 0x489EB0
        fillRows(s, "TEX2", 100, [&](int i) { return std::vector{g.data.string(0x65B) + "   " + std::to_string(i)}; });                      // 0x489FD0
        for (auto [n, id, c] : {std::tuple{"TEX3", 0x478, 0xE}, {"TEX4", 0x477, 4}, {"TEX5", 0x8BB, 4}, {"TEX6", 0x381, 9}, {"TEX7", 0x382, 7}})
            fillRows(s, n, c, [&](int) { return std::vector{g.data.string(std::size_t(id))}; }); // 0x489E48
        for (int i = 0; i < 10; ++i)
            fillRows(s, kSkillList[i], 0x10, [&](int r) { return std::vector{g.data.string(std::size_t(kSkillLabel[i])), std::to_string(r + 1)}; }); // 0x489F64
        s.setTextId("ATTR", 0x6EB), s.setTextId("PNTS", 0x700), s.setTextId("AGGR", 0x102), s.setTextId("CALM", 0x1E2), s.setTextId("NUTR", 0x666);
        loadPlayer(fe);
        shirtTable(fe);
        edPreview(fe);
        return false;
    }
    case SM_PROCESS_SELECTION: {
        static constexpr std::pair<const char*, int> kCodes[] = {
            {"AR15", 0}, {"AR16", 0}, {"AR17", 1}, {"AR18", 1}, {"AR19", 2}, {"AR20", 2}, {"AR21", 3}, {"AR22", 3}, {"AR23", 4},
            {"AR24", 4}, {"AR25", 5}, {"AR26", 5}, {"AR27", 6}, {"AR28", 6}, {"AR29", 7}, {"AR30", 7}, {"AR31", 8}, {"AR32", 8},
            {"AR33", 9}, {"AR34", 9}, {"SLID", 0xA}, {"ARRL", 0xB}, {"ARRR", 0xB}, {"AR03", 0xD}, {"AR04", 0xD}, {"AR05", 0xE},
            {"AR06", 0xE}, {"AR07", 0xF}, {"AR08", 0xF}, {"AR09", 0x10}, {"AR10", 0x10}, {"AR11", 0x11}, {"AR12", 0x11}};
        for (auto [n, c] : kCodes)
            if (m.from(n)) { playerChange(fe, c); return true; }
        if (m.from("AR01") || m.from("AR02")) g_ed.shirtDir = m.from("AR02"), playerChange(fe, 0xC);
        else if (m.from("ATED")) {
            if (m.param2 != 2) { // 0x4F57B8
                for (const char* n : kPageLooks) s.show(n, g_ed.page);
                for (const char* n : kPageSkills) s.show(n, !g_ed.page);
                g_ed.page = !g_ed.page;
                s.setTextId("ATTR", g_ed.page ? 0x6E1 : 0x6EB);
            }
        } else if (m.from("BTL1") || m.from("BTR1") || m.from("BTL2") || m.from("BTR2"))
            edPickTeam(fe), fillPlayers(fe, false), loadPlayer(fe), shirtTable(fe); // 0x48A740 / 0x48A74C
        else if (m.from("BTL3") || m.from("BTR3")) loadPlayer(fe);
        else if (m.from("PLNM")) {
            if (m.param2 == 1) playerChange(fe, 0x12), loadPlayer(fe);
            else if (m.param2 == 2) loadPlayer(fe);
        } else if (m.from("IC05")) savePrompt(fe);
        else if (m.from("IC14")) g_dialog = 2, fe.messageBox(g.data.string(0x121), 1);
        else if (m.from("IC17")) g_dialog = 1, fe.messageBox(g.data.string(0x121), 1);
        return true;
    }
    case SM_DIALOG_RETURN: {
        const bool yes = m.param1 == 0;
        switch (std::exchange(g_dialog, 0)) {
        case 100: if (yes) fe.quit(); break;
        case 1: if (yes) gameplay::eraseCustomPlayer(g, g_ed.ply.id), fillPlayers(fe, true), g_unsavedPlayers = true, edEnables(fe), loadPlayer(fe); break; // 0x48B5AC
        case 2: if (yes) g.teamManagement.customPlayers.clear(), gameplay::syncRosters(g), fillPlayers(fe, true), g_ed.dirty = false, g_unsavedPlayers = true, edEnables(fe), loadPlayer(fe); break; // 0x48B630
        case 3: s.setInputMode(s.find("PLNM"), 0), gameplay::eraseCustomPlayer(g, g_ed.ply.id), fillPlayers(fe, true), loadPlayer(fe); return true; // 0x48B51C
        case 4: if (yes) saveTables(fe, gameplay::kUserCusplyr); break;
        case 5: if (yes) g.teamManagement.customPlayers = g_ed.backupPlayers, gameplay::syncRosters(g), fe.gotoScreen("MATCHSEL"); break;
        default: return true;
        }
        if (fe.hasScreen() && fe.currentName() == "PLYREDIT") hideIconLabels(fe.screen());
        return true;
    }
    default: return editCommon(fe, m);
    }
}

} // namespace

void registerTeamManagementScreens(Registry& r) {
    add(r, "TMMENU", 0x48E4B4, tmMenu);
    add(r, "TMTRANFR", 0x4EE12C, tmTransfer);
    // The pause wrappers call these same handlers under different layout names (table 0x58654C).
    auto sub = [&](std::string_view name, std::uint32_t address, std::string_view popup) {
        add(r, name, address, [name, popup](FrontEnd& fe, const ScreenMsg& m) { return tmSub(fe, m, name, popup); });
    };
    sub("TMSTART", 0x490D0C, "PMSUBMES");
    sub("TMFORMA", 0x49012C, "PMFORMES");
    sub("TMSTRATG", 0x490980, "PMSTRMES");
    sub("TMPOSITN", 0x48F8C4, "PMPOSMES");
    sub("TMKICKRS", 0x48F054, "PMKICMES");
    add(r, "PLYREDIT", 0x4F4E7C, playerEditScreen);
    add(r, "TEAMEDIT", 0x4F437C, teamEditScreen);
}

} // namespace f99::ui
