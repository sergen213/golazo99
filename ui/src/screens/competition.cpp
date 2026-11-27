// Season, custom competition and European Dream League screens (docs/FRONTEND.md "Competitions").
// Controllers ported from the FIFA99.EXE handlers named next to each function; the competition itself is the
// exact engine in gameplay/ (Competition). The team picker (SPFTEAM/STEAM/ETEAM) is the exe's 0x526xxx module.
#include "f99/gameplay/team_management.hpp"
#include "f99/gameplay/team_select.hpp"
#include "f99/ui/frontend.hpp"

#include <algorithm>
#include <array>
#include <format>

namespace f99::ui {

using gameplay::Game;
using gameplay::GameMode;
using u16 = std::uint16_t;

namespace {

std::uint8_t mode(FrontEnd& fe) { return std::uint8_t(fe.game().mode); }
bool seasonMode(std::uint8_t m) { return m == 3 || (m >= 8 && m <= 11); }

std::string teamName(const Game& g, u16 id) {
    auto i = g.data.teamIndex(id);
    return i == std::size_t(-1) ? std::string() : g.data.teamName(i);
}
std::string shortName(const Game& g, u16 id) {
    auto i = g.data.teamIndex(id);
    return i == std::size_t(-1) ? std::string() : g.data.teamNames.teams.at(i).shortName;
}

int g_dialog = 0; // which dialog (exe EBX of 0x487710) is open; SM_DIALOG_RETURN param1 0 = first button

void quitDialog(FrontEnd& fe) { // 0x48A2C0 / 0x487650: FCLG 0x11C "quit?"
    g_dialog = 100;
    fe.messageBox(fe.game().data.string(0x11C), 1);
}
// 0x4876A0: FCLG 0x115 Yes/No box with id EDX (0x66C294); the creators send box 1 from IC04 and leave for matchsel on yes.
void mainMenuDialog(FrontEnd& fe) {
    g_dialog = 101;
    fe.messageBox(fe.game().data.string(0x115), 1);
}
bool quitReturn(FrontEnd& fe, const ScreenMsg& m) {
    if (g_dialog != 100 && g_dialog != 101) return false;
    const int d = std::exchange(g_dialog, 0);
    if (m.param1 == 0) d == 100 ? fe.quit() : fe.gotoScreen("MATCHSEL"); // 0x45C1C0 / 0x45B618("matchsel")
    return true;
}

// ---- creator settings 0x6796D4..0x6798F4 (defaults 0x4F61E0, set on SEASMENU init) -------------------------
struct Creator {
    u16 leagueNew = 0xFFFF, leagueIntl = 0, leagueLegs = 2, leagueMonth = 8;
    int leagueTeams = 20;
    std::string leagueName;
    u16 cupKoOnly = 0, cupIntl = 0, cupGroups = 2, cupLegs = 2, cupQual = 2, cupKoLegs = 2, cupFinalLegs = 1, cupMonth = 8;
    int cupTeams = 16;
    std::string cupName;
} g_cr;
int g_seasonChoice = 0; // 0x6796C4

// FCLG month names, LST4 of SLECREAT / LST9 of SCPCREAT and fixture dates (table 0x5879C8).
constexpr int kMonths[12] = {0x4D6, 0x38C, 0x56B, 0x110, 0x582, 0x4E3, 0x4E1, 0x142, 0x88D, 0x678, 0x659, 0x2CA};

void fillList(Screen& s, std::string_view name, const std::vector<std::string>& items, int cur) {
    if (s.find(name) < 0) return;
    auto& l = s.list(name);
    l.reset();
    for (const auto& i : items) l.add({i});
    l.selected = std::clamp(cur, 0, std::max(0, l.size() - 1));
    l.top = l.selected;
}
int listCur(Screen& s, std::string_view name) { return s.find(name) < 0 ? 0 : s.list(name).selected; }
std::string fclg(FrontEnd& fe, int i) { return fe.game().data.string(std::size_t(i)); }
std::vector<std::string> months(FrontEnd& fe) {
    std::vector<std::string> v;
    for (int m : kMonths) v.push_back(fclg(fe, m));
    return v;
}

// ---- SEASMENU 0x4F5904 ------------------------------------------------------------------------------
bool seasonMenu(FrontEnd& fe, const ScreenMsg& m) {
    auto go = [&](int choice) { // CUP1 mode 10 spfteam, CUP2 mode 8 scpcreat, LEG1 mode 11 spfteam, LEG2 mode 9 slecreat
        static constexpr std::uint8_t kMode[4] = {10, 8, 11, 9};
        static constexpr const char* kScreen[4] = {"SPFTEAM", "SCPCREAT", "SPFTEAM", "SLECREAT"};
        fe.game().mode = GameMode(kMode[choice]); // Game_setMode 0x44E8C4
        fe.gotoScreen(kScreen[choice]);
        return true;
    };
    static constexpr const char* kButtons[4] = {"CUP1", "CUP2", "LEG1", "LEG2"};
    switch (m.id) {
    case SM_INIT: // 0x4F61E0 defaults, choice 0
        g_cr = Creator{};
        g_cr.leagueName = fclg(fe, 0x2F8), g_cr.cupName = fclg(fe, 0x2F6);
        g_seasonChoice = 0;
        return false;
    case SM_PROCESS_HIGHLIGHT:
        for (int i = 0; i < 4; ++i)
            if (m.from(kButtons[i])) g_seasonChoice = i;
        return true;
    case SM_FORWARD: return go(g_seasonChoice);
    case SM_BACKWARD: fe.gotoScreen("MATCHSEL"); return true;
    case SM_GOTO_SCREEN:
        for (int i = 0; i < 4; ++i)
            if (m.from(kButtons[i])) return go(i);
        if (m.from("IC02")) fe.gotoScreen("MATCHSEL");
        if (m.from("IC01")) quitDialog(fe);
        return true;
    case SM_DIALOG_RETURN: return quitReturn(fe, m);
    default: return false;
    }
}

// ---- SLECREAT 0x4F81E0: custom league creator -----------------------------------------------------------
void leagueCreatorInit(FrontEnd& fe) { // 0x4F8424
    Screen& s = fe.screen();
    fillList(s, "LST1", {fclg(fe, 0x20B), fclg(fe, 0x4C6)}, g_cr.leagueIntl);
    std::vector<std::string> n;
    for (int i = 2; i <= 24; ++i) n.push_back(std::to_string(i));
    fillList(s, "LST2", n, g_cr.leagueTeams - 2);
    std::vector<std::string> legs; // "1" only from 4 teams on
    if (g_cr.leagueTeams >= 4) legs.push_back("1");
    legs.push_back("2"), legs.push_back("4");
    fillList(s, "LST3", legs, g_cr.leagueLegs / 2 - (g_cr.leagueTeams < 4 ? 1 : 0));
    fillList(s, "LST4", months(fe), g_cr.leagueMonth);
    s.setText("CPNM", g_cr.leagueName);
}
void leagueCreatorRead(FrontEnd& fe) { // 0x4F8BB4
    Screen& s = fe.screen();
    static constexpr u16 kLegs[3] = {1, 2, 4};
    g_cr.leagueNew = 1;
    g_cr.leagueIntl = u16(listCur(s, "LST1"));
    g_cr.leagueTeams = listCur(s, "LST2") + 2;
    g_cr.leagueLegs = kLegs[std::min(2, listCur(s, "LST3") + (g_cr.leagueTeams < 4 ? 1 : 0))];
    g_cr.leagueMonth = u16(listCur(s, "LST4"));
    g_cr.leagueName = s.text("CPNM"); // OMEDIT_GETTEXT 0xBF -> 0x6796E0
}
// 0x4F8CC4 (LST2 / AR03 / AR04): LST3 legs gain "1" from 4 teams on. The exe keeps the shown variant in the static word
// 0x58E2CC (initial 1, never reset, not set by the init 0x4F8424) and rebuilds only when it changes, shifting the
// selection by one.
std::int16_t g_leagueLegsVariant = 1; // 0x58E2CC
void leagueLegsFix(FrontEnd& fe) {
    Screen& s = fe.screen();
    if (s.find("LST2") < 0) return;
    const std::int16_t big = listCur(s, "LST2") >= 2 ? 1 : 0;
    if (big == g_leagueLegsVariant || s.find("LST3") < 0) return;
    g_leagueLegsVariant = big;
    const int cur = listCur(s, "LST3");
    if (big == 0) fillList(s, "LST3", {"2", "4"}, cur != 0 ? cur - 1 : 0);
    else fillList(s, "LST3", {"1", "2", "4"}, cur + 1);
}
bool leagueCreator(FrontEnd& fe, const ScreenMsg& m) {
    switch (m.id) {
    case SM_INIT: leagueCreatorInit(fe); return false;
    case SM_PROCESS_SELECTION: // 0x4F8242: only the team-count row reacts before SM_FORWARD commits
        if (m.from("AR03") || m.from("AR04") || m.from("LST2")) leagueLegsFix(fe);
        else if (m.from("IC01")) quitDialog(fe);
        return true;
    case SM_FORWARD: leagueCreatorRead(fe); fe.gotoScreen("STEAM"); return true;
    case SM_BACKWARD: fe.gotoScreen("SEASMENU"); return true;
    case SM_GOTO_SCREEN:
        if (m.from("IC03")) return leagueCreator(fe, {.id = SM_FORWARD});
        if (m.from("IC02")) fe.gotoScreen("SEASMENU");
        if (m.from("IC04")) mainMenuDialog(fe); // 0x4876A0(EDX 1)
        return true;
    case SM_DIALOG_RETURN: // 0x4F82D3: ECX 1 and box 0 quit, box 1 -> matchsel; No -> IL01..IL04 hidden (0x4F838C)
        if (m.param1 != 0) for (const char* n : {"IL01", "IL04", "IL02", "IL03"}) fe.screen().show(n, false);
        return quitReturn(fe, m);
    default: return false;
    }
}

// ---- SCPCREAT 0x4F6344: custom cup creator ----------------------------------------------------------------
// Lists (0x4F670C): LST1 League and Knock-Out / Knock-Out Only, LST2 Club / International, LST3 teams, LST4 groups,
// LST5 group legs, LST6 qualifiers per group, LST7 knock-out legs, LST8 final legs, LST9 start month, LS10 name.
void cupCreatorInit(FrontEnd& fe) {
    Screen& s = fe.screen();
    auto& c = g_cr;
    fillList(s, "LST1", {fclg(fe, 0x51F), fclg(fe, 0x4F6)}, c.cupKoOnly);
    fillList(s, "LST2", {fclg(fe, 0x20B), fclg(fe, 0x4C6)}, c.cupIntl);
    std::vector<std::string> teams = {"4", "8", "16"};
    if (c.cupKoOnly == 0) teams.push_back("24");
    teams.push_back("32");
    int tc = c.cupTeams / 8;
    if (c.cupKoOnly && tc > 2) --tc;
    fillList(s, "LST3", teams, tc);
    std::vector<std::string> groups;
    for (int i = 1; i < c.cupTeams && i <= 8; i *= 2) groups.push_back(std::to_string(i));
    int gc = 0;
    for (int v : {1, 2, 4, 8}) { if (v == c.cupGroups) break; ++gc; }
    fillList(s, "LST4", groups, gc);
    fillList(s, "LST5", {"1", "2", "4"}, c.cupLegs / 2);
    int tpg = c.cupGroups ? c.cupTeams / c.cupGroups : 0;
    std::vector<std::string> q;
    if (c.cupGroups != 1) q.push_back("1");
    if (tpg >= 4) q.push_back("2");
    if (tpg >= 8) q.push_back("4");
    if (tpg >= 16) q.push_back("8");
    fillList(s, "LST6", q, c.cupQual / 2 - (c.cupQual / 2 == 4 ? 1 : 0));
    fillList(s, "LST7", {"1", "2"}, c.cupKoLegs - 1);
    fillList(s, "LST8", {"1", "2"}, c.cupFinalLegs - 1);
    fillList(s, "LST9", months(fe), c.cupMonth);
    s.setText("LS10", c.cupName);
    bool ko = c.cupKoOnly == 1; // knock-out only: group rows disabled (0x33), their arrows hidden (0x36)
    for (const char* n : {"LST4", "LST5", "LST6"}) s.enable(n, !ko);
    for (const char* n : {"AR07", "AR08", "AR09", "AR10", "AR11", "AR12"}) s.show(n, !ko);
    bool direct = c.cupQual * c.cupGroups == 2 && !ko; // two qualifiers go straight to the final
    s.enable("LST7", !direct);
    s.show("AR13", !direct), s.show("AR14", !direct);
}
void cupCreatorRead(FrontEnd& fe) { // 0x4F7E50 (value tables 0x4F62C0..0x4F6304)
    Screen& s = fe.screen();
    auto& c = g_cr;
    static constexpr int kTeams[5] = {4, 8, 16, 24, 32};
    static constexpr u16 kPow[5] = {1, 2, 4, 8, 0}, kLegs[3] = {1, 2, 4}, kTwo[2] = {1, 2};
    c.leagueNew = 0;
    c.cupKoOnly = u16(listCur(s, "LST1"));
    c.cupIntl = u16(listCur(s, "LST2"));
    int t = listCur(s, "LST3");
    if (c.cupKoOnly == 1 && t == 3) t = 4;
    c.cupTeams = kTeams[std::clamp(t, 0, 4)];
    c.cupGroups = kPow[std::clamp(listCur(s, "LST4"), 0, 4)];
    c.cupLegs = kLegs[std::clamp(listCur(s, "LST5"), 0, 2)];
    c.cupQual = kPow[std::clamp(listCur(s, "LST6") + (c.cupGroups == 1 ? 1 : 0), 0, 3)];
    c.cupKoLegs = kTwo[std::clamp(listCur(s, "LST7"), 0, 1)];
    c.cupFinalLegs = kTwo[std::clamp(listCur(s, "LST8"), 0, 1)];
    c.cupMonth = u16(listCur(s, "LST9"));
    c.cupName = s.text("LS10"); // OMEDIT_GETTEXT 0xBF -> 0x6797EC
}
// 0x4F7668: rebuilds a list that depends on another row (OMLIST_RESETITEMS, SETITEMVISIBLE 0, ADDITEM..., SETITEMVISIBLE)
// and chains to the next dependent row. `v` is the caller's EBX.
void cupRebuild(FrontEnd& fe, std::string_view target, int v) {
    Screen& s = fe.screen();
    if (s.find(target) < 0) return;
    auto fill = [&](std::vector<std::string> items, int sel) { fillList(s, target, items, sel); };
    auto showArrows = [&](bool on) { s.enable("LST7", on), s.show("AR13", on), s.show("AR14", on); };
    if (target == "LST3") { // 0x4F76AD: "24" only for league + knock-out (EBX = LST1 index 0); item 2 ("16") selected
        std::vector<std::string> t = {"4", "8", "16"};
        if (v == 0) t.push_back("24");
        t.push_back("32");
        fill(t, 2);
        cupRebuild(fe, "LST6", listCur(s, "LST4")); // 0x4F7338
    } else if (target == "LST4") { // 0x4F77BB: 1, 2, 4, 8 below the team count; index teams/8 (above 2: minus 1)
        std::vector<std::string> g;
        for (int i = 1; i < g_cr.cupTeams && i <= 8; i *= 2) g.push_back(std::to_string(i));
        int sel = g_cr.cupTeams / 8;
        if (sel > 2) --sel;
        fill(g, sel);
        cupRebuild(fe, "LST6", sel);
    } else if (target == "LST6") { // 0x4F7865: qualifiers per group by group-count index EBX and LST3 index t
        const int t = listCur(s, "LST3");
        std::vector<std::string> q;
        switch (v) {
        case 0: q = {"2"}; if (t >= 1) q.push_back("4"); if (t >= 2) q.push_back("8"); break;       // jump table 0x4F7648
        case 1: q = {"1"}; if (t >= 1) q.push_back("2"); if (t >= 2) q.push_back("4"); if (t == 4) q.push_back("8"); break; // 0x4F7658
        case 2: q = {"1"}; if (t >= 2) q.push_back("2"); if (t == 4) q.push_back("4"); break;
        case 3: q = {"1"}; if (t == 4) q.push_back("2"); break;
        default: break;
        }
        const int sel = q.size() > 1 ? 1 : 0; // OMLIST_GETNUMITEMS > 1 -> item 1 (0x4F7943)
        fill(q, sel);
        cupRebuild(fe, "LST7", sel);
    } else if (target == "LST7") { // 0x4F7BC6: knock-out legs off when 1 group with 2 qualifiers or 2 groups with 1
        const int g = listCur(s, "LST4");
        showArrows(g > 1 || listCur(s, "LST6") != 0 || g_cr.cupKoOnly != 0);
    }
}
void cupRowsByType(FrontEnd& fe) { // 0x4F7378 (LST1 / AR01 / AR02)
    Screen& s = fe.screen();
    const int sel = listCur(s, "LST1");
    if (sel == 0 || sel == 1) {
        const bool on = sel == 0;
        for (const char* n : {"LST4", "LST5", "LST6"}) s.enable(n, on);
        for (const char* n : {"AR07", "AR08", "AR09", "AR10", "AR11", "AR12"}) s.show(n, on);
        if (on) cupRebuild(fe, "LST3", sel); // the league branch rebuilds LST3 twice (0x4F7627, then 0x4F74E0)
    }
    cupRebuild(fe, "LST3", sel);
}
void cupGroupRowEnable(FrontEnd& fe) { // 0x4F8084: LST6 / AR11 / AR12 off when it offers a single value
    Screen& s = fe.screen();
    if (listCur(s, "LST1") == 1) return;
    const bool on = s.find("LST6") >= 0 && s.list("LST6").size() > 1;
    for (const char* n : {"LST6", "AR11", "AR12"}) s.enable(n, on);
}
void cupSkipFocus(FrontEnd& fe, bool fromTeams) { // 0x4F729C: keyboard skip over rows a knock-out cup disables
    Screen& s = fe.screen();
    const char* to = listCur(s, "LST1") == 0 ? (fromTeams ? "LST4" : "LST6") : (fromTeams ? "LST7" : "LST3");
    if (int o = s.find(to); o >= 0) fe.setFocus(o);
}
// SM_PROCESS_SELECTION 0x4F63A6: per row (LST n or its arrows AR 2n-1 / AR 2n) commit 0x4F7E50 and the fix-ups; ECX != 0
// on LST3/LST7 rows moves the focus instead (0x4F729C), on LST1 rows does nothing.
void cupSelection(FrontEnd& fe, const ScreenMsg& m) {
    const std::string& n = m.senderName;
    auto is = [&](std::initializer_list<const char*> v) { return std::ranges::any_of(v, [&](const char* x) { return formats::iequals(n, x); }); };
    if (is({"IC01"})) return quitDialog(fe);
    if (is({"LST1", "AR01", "AR02"})) {
        if (m.param1 == 0) cupCreatorRead(fe), cupRowsByType(fe), cupGroupRowEnable(fe);
    } else if (is({"LST2", "AR03", "AR04"})) cupCreatorRead(fe);
    else if (is({"LST3", "AR05", "AR06"})) {
        if (m.param1 != 0) return cupSkipFocus(fe, true);
        cupCreatorRead(fe);
        if (g_cr.cupKoOnly == 0) cupRebuild(fe, "LST4", listCur(fe.screen(), "LST3")); // 0x4F7210
        cupGroupRowEnable(fe);
    } else if (is({"LST4", "AR07", "AR08"})) cupCreatorRead(fe), cupRebuild(fe, "LST6", listCur(fe.screen(), "LST4")), cupGroupRowEnable(fe);
    else if (is({"LST6", "AR11", "AR12"})) cupCreatorRead(fe), cupRebuild(fe, "LST7", listCur(fe.screen(), "LST6")), cupGroupRowEnable(fe); // 0x4F725C
    else if (is({"LST7", "AR13", "AR14"})) {
        if (m.param1 != 0) return cupSkipFocus(fe, false);
        cupCreatorRead(fe), cupGroupRowEnable(fe);
    } else if (is({"LST5", "AR09", "AR10", "LST8", "AR15", "AR16", "LST9", "AR17", "AR18"})) cupCreatorRead(fe), cupGroupRowEnable(fe);
}
bool cupCreator(FrontEnd& fe, const ScreenMsg& m) {
    switch (m.id) {
    case SM_INIT: cupCreatorInit(fe); return false;
    case SM_PROCESS_SELECTION: cupSelection(fe, m); return true;
    case SM_FORWARD: cupCreatorRead(fe); fe.gotoScreen("STEAM"); return true;
    case SM_BACKWARD: fe.gotoScreen("SEASMENU"); return true;
    case SM_GOTO_SCREEN:
        if (m.from("IC03")) return cupCreator(fe, {.id = SM_FORWARD});
        if (m.from("IC02")) fe.gotoScreen("SEASMENU");
        if (m.from("IC04")) mainMenuDialog(fe); // 0x4876A0(EDX 1)
        return true;
    case SM_DIALOG_RETURN: // 0x4F6467: ECX 1 and box 0 quit, box 1 -> matchsel; No -> IL01..IL04 hidden (0x4F6674)
        if (m.param1 != 0) for (const char* n : {"IL01", "IL04", "IL02", "IL03"}) fe.screen().show(n, false);
        return quitReturn(fe, m);
    default: return false;
    }
}

// ---- team picker 0x526xxx (globals 0x6806C4..0x681262) ------------------------------------------------------
struct Picker {
    int mode = 0;        // 0x6806C4: 0 toggle human (SPFTEAM/ETEAM), 1 none -> CPU -> human (STEAM)
    int kind = 1;        // 0x6806DC: 0 Dream League, 1 club leagues, 2 national teams, 3 European cups
    int league = 0;      // 0x6806D8 (LI01)
    int top = 0;         // 0x6806E8
    int hilite = 1;      // 0x6806E0
    int count = 0, need = 0, humans = 0, maxHumans = 24; // 0x6806F4, 0x6806F8, 0x6806FC, 0x680700
    std::vector<u16> leagues;                     // 0x681148
    std::vector<std::vector<u16>> teams;          // 0x680AC8 (64 per league)
    std::vector<std::array<std::int8_t, 64>> state; // 0x680788

    static constexpr int kRows = 9; // 0x6806D0

    // 0x5269E4: team ids of one picker league. 0xD5 / 0xE6 are unions of the leagues at 0x593244 (17) / 0x593288 (2);
    // others are the league's DB list sorted by 0x4A9588 (full team name, first letter folded).
    static std::vector<u16> leagueList(const Game& g, u16 id) {
        std::vector<u16> v;
        auto add = [&](u16 l) {
            auto li = gameplay::leagueIndex(g.data, l);
            if (li != std::size_t(-1))
                for (auto t : g.data.db.leagues[li].teamIds) v.push_back(t);
        };
        if (id == 0xD5) for (u16 l = 0xD5; l <= 0xE5; ++l) add(l);
        else if (id == 0xE6) add(0xE6), add(0xE7);
        else add(id), gameplay::sortTeamIdsByName(g.data, v);
        if (v.size() > 64) v.resize(64);
        return v;
    }
    // 0x526B0C
    void build(FrontEnd& fe) {
        const Game& g = fe.game();
        leagues.clear();
        if (kind == 0) leagues = {0xC5};
        else if (kind == 2) leagues = {0x2D};
        else if (kind == 3) leagues = {0xE9, 0xEA, 0xE8};
        else {
            auto order = gameplay::teamSelectLeagues(g.options[gameplay::opt::Language]); // 0x48DC58
            int n = mode == 0 ? 12 : 13; // modes 10/11 (SPFTEAM) offer 12, the custom creators 13
            for (int i = 0; i < n && i < int(order.size()); ++i)
                if (order[std::size_t(i)] != 0x2D) leagues.push_back(order[std::size_t(i)]);
        }
        teams.clear(), state.assign(leagues.size(), {});
        for (auto l : leagues) teams.push_back(leagueList(g, l));
        count = humans = 0;
    }
    int size() const { return league < int(teams.size()) ? int(teams[std::size_t(league)].size()) : 0; }
    // 0x5264F4: BTNn pressed (row = n - 1).
    void press(int row) {
        int i = top + row;
        if (i >= size()) return;
        auto& st = state[std::size_t(league)][std::size_t(i)];
        if (mode == 0) {
            if (st == 0) { if (humans < maxHumans) st = 1, ++humans; }
            else st = 0, --humans;
        } else if (st == 2) st = 0, --humans, --count;
        else if (st == 1) {
            if (humans < maxHumans) st = 2, ++humans;
            else st = 0, --count;
        } else if (count < need) st = 1, ++count;
    }
    // 0x52703C: fill up to `need` with random teams of random leagues.
    void fillRandom(FrontEnd& fe) {
        Game& g = fe.game(); // input RNG 0x466FD0
        while (count < need) {
            auto l = g.random() % leagues.size();
            if (teams[l].empty()) continue;
            auto t = g.random() % teams[l].size();
            if (state[l][t] == 0) state[l][t] = 1, ++count;
        }
    }
    // 0x5271FC: chosen teams (current league first) and the human ones.
    void collect(std::vector<u16>& all, std::vector<u16>& human) const {
        all.clear(), human.clear();
        auto take = [&](std::size_t l) {
            for (std::size_t t = 0; t < teams[l].size(); ++t)
                if (state[l][t] > 0) {
                    all.push_back(teams[l][t]);
                    if (state[l][t] == 2) human.push_back(teams[l][t]);
                }
        };
        take(std::size_t(league));
        for (std::size_t l = 0; l < teams.size(); ++l)
            if (int(l) != league) take(l);
    }
    // Rows 0x526130, LI01 0x526CC4, counters 0x526FAC, chosen list 0x5270CC.
    void paint(FrontEnd& fe) {
        Screen& s = fe.screen();
        const Game& g = fe.game();
        if (s.find("LI01") >= 0) {
            auto& l = s.list("LI01");
            if (l.size() != int(leagues.size())) {
                l.reset();
                for (auto id : leagues) {
                    std::string n;
                    if (id == 0xE8 || id == 0xE9 || id == 0xEA) n = fclg(fe, id == 0xE9 ? 0x1F6 : id == 0xEA ? (g.options[gameplay::opt::Language] == 2 ? 0x290 : 0x291) : 0x302); // 0x526CC4
                    else if (auto li = gameplay::leagueIndex(g.data, id); li < g.data.teamNames.leagues.size()) n = g.data.teamNames.leagues[li];
                    l.add({n});
                }
                l.selected = l.top = league;
            }
        }
        for (int r = 0; r < kRows; ++r) {
            int i = top + r;
            bool on = i < size();
            std::string tx = std::format("TX{:02d}", r + 1);
            for (auto n : {tx, std::format("FLG{}", r + 1), std::format("BTN{}", r + 1), std::format("TM{:02d}", r + 1)}) s.show(n, on);
            if (!on) continue;
            int st = state[std::size_t(league)][std::size_t(i)];
            const u16 id = teams[std::size_t(league)][std::size_t(i)];
            s.setText(tx, teamName(g, id)); // 0x526252: "%s" of the 0x4ABD90 name (0x526978)
            // 0x52626E: national teams show crest "%04d" (0x488DB8); clubs "0000" with palette entries 2/1/0 = kit
            // colours 0x48D9D0 (palette 0x5863BC).
            const std::string flg = std::format("FLG{}", r + 1);
            auto sw = gameplay::teamSwatch(g.data, g.data.teamIndex(id));
            if (kind == 2) s.setShapeName(flg, std::format("{:04d}", id));
            else {
                s.setShapeName(flg, "0000");
                for (int e = 0; e < 3; ++e) s.setPaletteEntry(flg, e, sw.palette[std::size_t(e)]);
            }
            s.setShapeSet(std::format("BTN{}", r + 1), st); // 0x5262BB: button shape set = state (0x62, 0x50E26B)
        }
        s.setText("NB01", std::to_string(count));
        s.setText("NB02", std::to_string(need));
        if (s.find("LST1") >= 0) {
            std::vector<u16> all, human;
            collect(all, human);
            auto& l = s.list("LST1");
            l.reset();
            for (auto t : all) {
                bool h = std::ranges::find(human, t) != human.end();
                std::string n = teamName(g, t);
                if (n.size() >= 13) n = shortName(g, t); // 0x5270CC: full name under 13 characters, else the short one
                l.add({(h ? "{c2}" : "{c4}") + n});
            }
        }
    }
    // ETEAM 0x526730 + 0x5267C8 for row `row`: rating bars ALL1..SPD1 of the team (0x48D6B4 -> OMBAR value, names
    // 0x593200), crest BRON = Ecrest shape "%04d" of its id and its name on TXT2.
    void showHilite(FrontEnd& fe, int row) {
        const int i = top + row;
        if (i < 0 || i >= size()) return;
        Screen& s = fe.screen();
        const Game& g = fe.game();
        const u16 id = teams[std::size_t(league)][std::size_t(i)];
        auto bars = gameplay::teamRatingBars(g, g.data.teamIndex(id));
        static constexpr const char* kBars[5] = {"ALL1", "DEF1", "SHT1", "PAS1", "SPD1"};
        for (int k = 0; k < 5; ++k) s.setValue(kBars[k], bars[std::size_t(k)]);
        s.setShapeName("BRON", std::format("{:04d}", id));
        s.setText("TXT2", teamName(g, id));
    }
    bool handle(FrontEnd& fe, const ScreenMsg& m) {
        auto btn = [&]() -> int {
            if (m.senderName.size() == 4 && m.senderName.starts_with("BTN") && m.senderName[3] >= '1' && m.senderName[3] <= '9') return m.senderName[3] - '1';
            return -1;
        };
        if (m.id == SM_PROCESS_SELECTION) {
            if (int b = btn(); b >= 0) {
                press(b);
                if (mode == 1 && m.param2 == 2) press(b); // 0x526700: EBX 2 = backwards = two steps of the 3-cycle
            } else if (m.from("BTL1") || m.from("BTR1") || m.from("LI01")) { // 0x526D98
                league = std::clamp(fe.screen().list("LI01").selected, 0, int(leagues.size()) - 1);
                top = 0;
            } else return false;
            paint(fe);
            return true;
        }
        if (m.id == SM_PROCESS_HIGHLIGHT) {
            if (int b = btn(); b >= 0) {
                hilite = top + b;
                if (kind == 0) showHilite(fe, b); // ETEAM only (0x4F2C2D)
            }
            return true;
        }
        if (m.id == SM_PROCESS_SCROLL) { // 0x526E98: BTN1 up, BTN8/BTN9 down
            if (m.from("BTN1") && top > 0) --top;
            else if ((m.from("BTN8") || m.from("BTN9")) && top < size() - kRows) ++top;
            paint(fe);
            return true;
        }
        return false;
    }
} g_picker;

void startCompetition(FrontEnd& fe, gameplay::CompetitionSetup s) {
    Game& g = fe.game();
    for (int i = 0; i < 6; ++i) { // +0x44: six lanes from 0x466FD0
        std::uint32_t v = g.random();
        for (int k = 0; k < 4; ++k) s.raw[std::size_t(0x44 + i * 4 + k)] = std::uint8_t(v >> (8 * k));
    }
    fe.game().competition.create(fe.game(), s); // 0x4A99D8 -> 0x4AA5C0
}
void putTeams(gameplay::CompetitionSetup& s, std::size_t off, const std::vector<u16>& ids) {
    for (std::size_t i = 0; i < ids.size(); ++i) s.raw[off + i * 2] = std::uint8_t(ids[i]), s.raw[off + i * 2 + 1] = std::uint8_t(ids[i] >> 8);
}

// ---- STEAM 0x4F3128: teams for the custom league / cup -----------------------------------------------------
bool customTeams(FrontEnd& fe, const ScreenMsg& m) {
    auto& p = g_picker;
    bool league = mode(fe) == 9;
    auto forward = [&] {
        // 0x4F3840
        if (p.count < p.need) p.fillRandom(fe);
        std::vector<u16> all, human;
        p.collect(all, human);
        if (human.empty() && !all.empty()) human.push_back(all[fe.game().random() % all.size()]); // 0x4F3878
        gameplay::CompetitionSetup s;
        s.raw[1] = league ? 0x15 : 0x14;
        s.raw[2] = std::uint8_t(human.size());
        putTeams(s, 4, human);
        putTeams(s, 0x5C, all);
        s.raw[0x9D] = std::uint8_t(all.size());
        s.raw[0x9E] = std::uint8_t(g_cr.cupGroups), s.raw[0x9F] = std::uint8_t(g_cr.cupQual);
        s.raw[0xA0] = std::uint8_t(g_cr.cupKoLegs), s.raw[0xA1] = std::uint8_t(g_cr.cupFinalLegs);
        s.raw[0xA2] = std::uint8_t(league ? g_cr.leagueMonth : g_cr.cupMonth);
        s.raw[0xA3] = std::uint8_t(league ? g_cr.leagueLegs : g_cr.cupLegs);
        const std::string& name = league ? g_cr.leagueName : g_cr.cupName;
        std::copy_n(name.begin(), std::min<std::size_t>(name.size(), 0x13), s.raw.begin() + 0xA4);
        s.raw[0x9C] = g_cr.leagueNew == 1 ? 0 : g_cr.cupKoOnly == 0 ? 1 : 2;
        startCompetition(fe, s);
        if (league) fe.gotoScreen("SLEASTND");
        else if (g_cr.cupKoOnly) fe.gotoScreen("SCPBRACK");
        else if (g_cr.cupGroups == 1) fe.gotoScreen("SCUPSTND");
        else fe.gotoScreen("SCGROUP");
    };
    switch (m.id) {
    case SM_INIT: // 0x4F3760
        p = Picker{};
        p.mode = 1;
        p.kind = (league ? g_cr.leagueIntl : g_cr.cupIntl) == 0 ? 1 : 2;
        p.need = league ? g_cr.leagueTeams : g_cr.cupTeams;
        p.build(fe);
        p.paint(fe);
        return false;
    case SM_TICK: fe.game().random(), p.paint(fe); return true; // 0x4F3347: STEAM stirs the input RNG every frame
    case SM_FORWARD: forward(); return true;
    case SM_BACKWARD: fe.gotoScreen(league ? "SLECREAT" : "SCPCREAT"); return true;
    case SM_PROCESS_SELECTION:
        if (m.from("CPUS")) { g_dialog = 1; fe.messageBox(fclg(fe, 0x121), 1); return true; } // CPU select
        return p.handle(fe, m);
    case SM_PROCESS_HIGHLIGHT: case SM_PROCESS_SCROLL: return p.handle(fe, m);
    case SM_GOTO_SCREEN:
        if (m.from("IC03")) forward();
        else if (m.from("IC02")) customTeams(fe, {.id = SM_BACKWARD});
        else if (m.from("IC01")) quitDialog(fe);
        return true;
    case SM_DIALOG_RETURN:
        if (quitReturn(fe, m)) return true;
        if (g_dialog == 1 && m.param1 == 0) p.fillRandom(fe), p.paint(fe); // 0x5270A0
        g_dialog = 0;
        return true;
    default: return false;
    }
}

// ---- SPFTEAM 0x4F3B48: predefined league season (mode 11) / European cup (mode 10) --------------------------
bool predefinedTeams(FrontEnd& fe, const ScreenMsg& m) {
    auto& p = g_picker;
    bool leagues = mode(fe) == 11;
    auto forward = [&] { // 0x4F418C
        Game& g = fe.game();
        std::vector<u16> human;
        for (std::size_t t = 0; t < p.teams[std::size_t(p.league)].size(); ++t)
            if (p.state[std::size_t(p.league)][t] == 1) human.push_back(p.teams[std::size_t(p.league)][t]);
        if (human.empty() && p.hilite < p.size()) human.push_back(p.teams[std::size_t(p.league)][std::size_t(p.hilite)]);
        // Types: league seasons table 0x4F3AC0 by 0x48DBD8 (language order index), European 0x4F3AF4 {17,18,19}.
        static constexpr std::uint8_t kLeagueTypes[13] = {15, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
        std::uint8_t type;
        if (leagues) {
            auto order = gameplay::teamSelectLeagues(1);
            u16 id = p.leagues[std::size_t(p.league)];
            std::size_t idx = std::size_t(std::ranges::find(order, id) - order.begin());
            type = kLeagueTypes[std::min<std::size_t>(idx, 12)];
        } else type = std::uint8_t(17 + p.league);
        gameplay::CompetitionSetup s;
        s.raw[1] = type;
        s.raw[2] = std::uint8_t(human.size());
        putTeams(s, 4, human);
        startCompetition(fe, s);
        if (leagues) { fe.gotoScreen("SLEASTND"); return; }
        static constexpr u16 kGroupTeams[8] = {0xCB, 0xC7, 0x62, 0x8C, 0x79, 0x323, 0x9D, 0x4A}; // 0x4F42E4
        bool groups = p.league == 0 && std::ranges::all_of(g.competition.humanTeams(), [](u16 t) { return std::ranges::find(kGroupTeams, t) != std::end(kGroupTeams); });
        if (groups) g.competition.advance(g), fe.gotoScreen("SCUPSTND");
        else fe.gotoScreen("SCPBRACK");
    };
    switch (m.id) {
    case SM_INIT: // 0x4F40DC
        p = Picker{};
        p.mode = 0;
        p.kind = leagues ? 1 : 3;
        p.need = 0x10;
        p.build(fe);
        p.paint(fe);
        return false;
    case SM_FORWARD: forward(); return true;
    case SM_BACKWARD: fe.gotoScreen("SEASMENU"); return true;
    case SM_PROCESS_SELECTION: case SM_PROCESS_HIGHLIGHT: case SM_PROCESS_SCROLL:
        if (m.id == SM_PROCESS_SELECTION && (m.from("BTL1") || m.from("BTR1") || m.from("LI01"))) { // 0x527358 clears all
            for (auto& st : p.state) st.fill(0);
            p.humans = 0;
        }
        return p.handle(fe, m);
    case SM_GOTO_SCREEN:
        if (m.from("IC03")) forward();
        else if (m.from("IC02")) fe.gotoScreen("SEASMENU");
        else if (m.from("IC01")) quitDialog(fe);
        return true;
    case SM_DIALOG_RETURN: return quitReturn(fe, m);
    default: return false;
    }
}

// ---- ETEAM 0x4F2B6C: Dream League teams (league 0xC5) -------------------------------------------------------
bool dreamTeams(FrontEnd& fe, const ScreenMsg& m) {
    auto& p = g_picker;
    auto forward = [&] { // 0x4F2FE8: type 16
        std::vector<u16> human;
        for (std::size_t t = 0; t < p.teams[0].size(); ++t)
            if (p.state[0][t] == 1) human.push_back(p.teams[0][t]);
        if (human.empty() && p.hilite < p.size()) human.push_back(p.teams[0][std::size_t(p.hilite)]);
        gameplay::CompetitionSetup s;
        s.raw[1] = 0x10;
        s.raw[2] = std::uint8_t(human.size());
        putTeams(s, 4, human);
        startCompetition(fe, s);
        fe.gotoScreen("EGROUP");
    };
    switch (m.id) {
    case SM_INIT: // 0x4F2F74; Game_setMode(3)
        fe.game().mode = GameMode::DreamLeague;
        p = Picker{};
        p.mode = 0, p.kind = 0, p.need = 0;
        p.build(fe);
        p.paint(fe);
        p.showHilite(fe, 0); // 0x4F2BB4 / 0x4F2BBD: row 0
        return false;
    case SM_FORWARD: forward(); return true;
    case SM_BACKWARD: fe.gotoScreen("MATCHSEL"); return true;
    case SM_PROCESS_SELECTION: case SM_PROCESS_HIGHLIGHT: case SM_PROCESS_SCROLL: return p.handle(fe, m);
    case SM_GOTO_SCREEN:
        if (m.from("IC03")) forward();
        else if (m.from("IC02")) fe.gotoScreen("MATCHSEL");
        else if (m.from("IC01")) quitDialog(fe);
        return true;
    case SM_DIALOG_RETURN: return quitReturn(fe, m);
    default: return false;
    }
}

// ---- EGROUP 0x4EEF78: the two Dream League groups, RANDOMISE -------------------------------------------------
void paintDreamGroups(FrontEnd& fe) { // 0x4EF198: GA00..GA09 / GB00..GB09
    Screen& s = fe.screen();
    auto ph = fe.game().competition.phases();
    for (int gi = 0; gi < 2; ++gi)
        for (int i = 0; i < 10; ++i) {
            std::string n = std::format("G{}{:02d}", gi ? 'B' : 'A', i);
            const auto* t = gi < int(ph.size()) && i < int(ph[std::size_t(gi)].teams.size()) ? &ph[std::size_t(gi)].teams[std::size_t(i)] : nullptr;
            s.setText(n, t ? teamName(fe.game(), *t) : std::string());
        }
}
bool dreamGroups(FrontEnd& fe, const ScreenMsg& m) {
    Game& g = fe.game();
    switch (m.id) {
    case SM_INIT: paintDreamGroups(fe); return false;
    case SM_PROCESS_SELECTION: // RND1
        if (g.competition.randomiseCount() < 100) g.competition.randomiseGroups(g), paintDreamGroups(fe);
        else g_dialog = 2, fe.messageBox(fclg(fe, 0xA16), 0);
        return true;
    case SM_FORWARD: fe.gotoScreen("ESTAND"); return true;
    case SM_BACKWARD: fe.gotoScreen("ETEAM"); return true;
    case SM_GOTO_SCREEN:
        if (m.from("IC03")) fe.gotoScreen("ESTAND");
        else if (m.from("IC02")) fe.gotoScreen("ETEAM");
        else if (m.from("IC01")) quitDialog(fe);
        return true;
    case SM_DIALOG_RETURN:
        if (quitReturn(fe, m)) return true;
        g_dialog = 0;
        return true;
    default: return false;
    }
}

// ---- standings 0x4F1520: SLEASTND, SCUPSTND, SFLESTND, SCPFSTND, ESTAND, EFINSTND ----------------------------
int g_tableState = 0; // 0x6796B8
int g_group = 0;      // GRUP list selection
std::uint8_t g_fixRound = 0; // 0x5879FC

void paintTable(FrontEnd& fe) { // 0x4F1D28: "{c2}%s;%d;%d;%d;%d;%d;%d;%d" rows of the selected phase
    Screen& s = fe.screen();
    if (s.find("STAT") < 0) return;
    Game& g = fe.game();
    auto ph = g.competition.phases();
    auto& l = s.list("STAT");
    l.reset();
    if (ph.empty()) return;
    std::size_t p = std::size_t(std::clamp(g_group, 0, int(ph.size()) - 1));
    auto humans = g.competition.humanTeams();
    for (const auto& r : ph[p].table) {
        bool h = std::ranges::find(humans, r.team) != humans.end();
        l.add({(h ? "{c2}" : "") + teamName(g, r.team), std::to_string(r.played), std::to_string(r.won), std::to_string(r.drawn),
               std::to_string(r.lost), std::to_string(r.goalsFor), std::to_string(r.goalsAgainst), std::to_string(r.points)});
    }
}

// 0x4AF920: after the competition: the trophy match (0x4AF7C0 / 0x4AAAA8; EFLOAD in the Dream League, else SFLOAD)
// when a human team won it (or lost a cup final), else MATCHSEL.
void leaveCompetition(FrontEnd& fe) {
    Game& g = fe.game();
    if (g.competition.trophyCheck(g)) fe.gotoScreen(g.mode == GameMode::DreamLeague ? "EFLOAD" : "SFLOAD");
    else fe.gotoScreen("MATCHSEL");
}

bool standings(FrontEnd& fe, const ScreenMsg& m) {
    Game& g = fe.game();
    auto& c = g.competition;
    std::uint8_t md = mode(fe);
    switch (m.id) {
    case SM_INIT: { // 0x4F18E4
        g_tableState = 0;
        std::uint8_t kind = c.structureKind();
        if (c.finished()) g_tableState = 1;
        else if (c.waitingForTable()) {
            bool out = c.humansOut();
            if (kind == 2) {
                if (out) g_tableState = 1;
                else if (c.type() == 0x11) g_tableState = 3;
                else if (c.type() == 0x12 || c.type() == 0x13) g_tableState = 2;
            } else g_tableState = out ? 1 : 2;
        }
        if (c.matchDay() == 0) fe.screen().enable("IC05", false); // nothing to save before the first match day
        Screen& s = fe.screen();
        if (s.find("GRUP") >= 0) { // 0x4F1C84: FCLG 0x3FA + g per phase (table 0x58E190)
            auto ph = c.phases();
            std::vector<std::string> names;
            for (std::size_t i = 0; i < ph.size() && i < 8; ++i) names.push_back(fclg(fe, int(0x3FA + i)));
            g_group = std::clamp(int(c.currentPhase()), 0, std::max(0, int(names.size()) - 1));
            fillList(s, "GRUP", names, g_group);
            s.show("AR03", names.size() >= 2), s.show("AR04", names.size() >= 2);
        } else g_group = c.currentPhase();
        paintTable(fe);
        return false;
    }
    case SM_PROCESS_SELECTION: // AR03 / AR04 / GRUP: another group's table
        if (fe.screen().find("GRUP") >= 0) g_group = fe.screen().list("GRUP").selected;
        paintTable(fe);
        return true;
    case SM_FORWARD: {
        if (!seasonMode(md)) return true;
        switch (g_tableState) {
        case 0: c.advance(g), fe.gotoScreen(md == 3 ? "ESTADIUM" : "SSTADIUM"); break; // next human match
        case 1: // 0x4F1897: seasons mark the trophy state first (unless 3); the Dream League goes straight on (0x4F1808)
            if (md != 3 && g.trophyState != 3) g.trophyState = 1;
            leaveCompetition(fe);
            break;
        case 2: c.continueAfterTable(g), fe.gotoScreen(md == 3 ? "ESTDPLAY" : "SCPKNOC"); break;
        case 3: c.continueAfterTable(g), fe.gotoScreen("SCUPSTND"); break;
        }
        return true;
    }
    case SM_GOTO_SCREEN:
        if (m.from("IC10")) fe.gotoScreen(md == 3 ? "EFIXTURE" : "SFIXTURE");
        else if (m.from("IC11")) fe.gotoScreen(md == 3 ? "ERESULTS" : "SRESULTS");
        else if (m.from("IC12")) fe.gotoScreen(md == 3 ? "EPCHART" : "SPCHARTS");
        else if (m.from("IC13")) fe.gotoScreen("FOPTION");
        else if (m.from("IC05")) fe.gotoScreen("SAVEGAME");
        else if (m.from("IC08")) fe.gotoScreen("TMMENU");
        else if (m.from("IC03")) standings(fe, {.id = SM_FORWARD});
        else if (m.from("IC01")) quitDialog(fe);
        return true;
    case SM_DIALOG_RETURN: return quitReturn(fe, m);
    default: return false;
    }
}

// ---- fixtures 0x4AE890: SFIXTURE / EFIXTURE -------------------------------------------------------------
// LIST is a callback list (0x4AEE80: row painter 0x4AEB6C, count = date-ordered matches 0x4AB290); rows 0x4AEB70 by
// language byte 0x633047: 3 "%2d. %s;%2d.%02d;…", 1 "%s %2d;%2d:%02d;…", 0/4 "%2d %s;%2d:%02d;…", else
// "%2d %s;%2d.%02d;…", then "{c%d}%s;{c4}%s-%s;{c%d}%s" (team colour 2 for human teams 0x4AAF6C, else 4; scores
// "%d" once played, else empty). CK01..CK10 (0x587984) are the "Play" checkboxes of the ten visible rows.
constexpr int kFixRows = 10;
int g_fixIndex = 0; // 0x66F914: first unplayed date index (object +0x1144E)
int g_fixTop = -1;  // 0x5879F8
std::string fixDate(FrontEnd& fe, const gameplay::CompetitionMatch& mt, bool row) {
    const int lang = fe.game().options[gameplay::opt::Language];
    std::string mon = fclg(fe, kMonths[mt.month % 12]);
    if (row) {
        if (lang == 3) return std::format("{:2d}. {}", mt.day, mon);
        if (lang == 1) return std::format("{} {:2d}", mon, mt.day);
        return std::format("{:2d} {}", mt.day, mon);
    }
    // 0x4AF3C4 date part: weekday 0x5879AC, then "%d. %s" (3) / "%d %s" (6) / "%s %d" (1) / " %d %s" (else)
    static constexpr int kWeekdays[7] = {0x907, 0x5B0, 0x9A0, 0x9E2, 0x96B, 0x3DE, 0x823};
    std::string wd = fclg(fe, kWeekdays[mt.weekday % 7]);
    if (lang == 3) return std::format("{}, {}. {}", wd, mt.day, mon);
    if (lang == 6) return std::format("{}, {} {}", wd, mt.day, mon);
    if (lang == 1) return std::format("{}, {} {}", wd, mon, mt.day);
    return std::format("{} {} {}", wd, mt.day, mon);
}
void paintFixtures(FrontEnd& fe) {
    Screen& s = fe.screen();
    if (s.find("LIST") < 0) return;
    Game& g = fe.game();
    auto& l = s.list("LIST");
    int top = l.top;
    l.reset();
    auto humans = g.competition.humanTeams();
    auto col = [&](u16 t) { return std::ranges::find(humans, t) != humans.end() ? 2 : 4; };
    const int lang = g.options[gameplay::opt::Language];
    for (const auto& mt : g.competition.matchesInDateOrder()) {
        std::string time = std::format("{:2d}{}{:02d}", mt.kickoff, lang == 0 || lang == 1 || lang == 4 ? ':' : '.', mt.minutes);
        l.add({fixDate(fe, mt, true), time, std::format("{{c{}}}{}", col(mt.home), teamName(g, mt.home)),
               mt.played ? std::format("{{c4}}{}-{}", mt.homeGoals, mt.awayGoals) : std::string("{c4}-"),
               std::format("{{c{}}}{}", col(mt.away), teamName(g, mt.away))});
    }
    l.top = std::clamp(top, 0, std::max(0, l.size() - 1));
}
// 0x4AF0F8: OMLIST make-visible (0x74) of the first unplayed row +/- 5.
void scrollFixtures(FrontEnd& fe) {
    auto& l = fe.screen().list("LIST");
    const int n = l.size(), i = g_fixIndex;
    int t = i - 5 <= 0 ? 0 : i + 5 >= n - 1 ? n - 1 : i < l.top ? i - 5 : i + 5;
    t = std::max(t, 0);
    if (t < l.top) l.top = t;
    else if (t >= l.top + kFixRows) l.top = t - kFixRows + 1;
}
// 0x4AEEC0: CKnn status = human bit of the unplayed match on visible row n (0 otherwise).
void paintPlayChecks(FrontEnd& fe) {
    Screen& s = fe.screen();
    auto ms = fe.game().competition.matchesInDateOrder();
    const int top = s.find("LIST") >= 0 ? s.list("LIST").top : 0;
    for (int r = 0; r < kFixRows; ++r) {
        std::string ck = std::format("CK{:02d}", r + 1);
        if (s.find(ck) < 0) continue;
        std::size_t k = std::size_t(top + r);
        s.setCheck(ck, k < ms.size() && !ms[k].played && ms[k].user);
    }
    g_fixTop = top;
}
// 0x4AF3C4: NEXT = "<round label> <date> home v away" of the current match; label FCLG 0x3A3 (round class 5),
// 0x885 (4), else 0x636.
void paintNextMatch(FrontEnd& fe) {
    Game& g = fe.game();
    const auto* cur = g.competition.currentMatch();
    if (!cur || fe.screen().find("NEXT") < 0) return;
    int rc = g.competition.roundClass();
    std::string label = fclg(fe, rc == 5 ? 0x3A3 : rc == 4 ? 0x885 : 0x636);
    fe.screen().setText("NEXT", std::format("{} {} {} {} {}", label, fixDate(fe, *cur, false), teamName(g, cur->home), fclg(fe, 0xA3F), teamName(g, cur->away)));
}
void fixturesForward(FrontEnd& fe, bool fromForward) { // 0x4AF1C0
    Game& g = fe.game();
    auto& c = g.competition;
    std::uint8_t kind = c.structureKind(), md = mode(fe);
    bool roundChanged = kind == 1 && c.roundClass() != g_fixRound; // 0x4AAFA4 vs 0x5879FC
    bool fin = c.finished(), wait = c.waitingForTable();
    if (!fin && !wait && !roundChanged) {
        if (fromForward) fe.back(); // 0x45B5C8
        return;
    }
    if (md == 8 || md == 10) fe.gotoScreen((kind == 1 || kind == 2) && fin ? "SCPFKNOC" : fin ? "SCPFSTND" : "SCUPSTND");
    else if (md == 9 || md == 11) fe.gotoScreen("SFLESTND");
    else if (md == 3) fe.gotoScreen(kind == 1 && fin ? "EFSTPLAY" : fin ? "EFINSTND" : "ESTAND");
}
bool fixtures(FrontEnd& fe, const ScreenMsg& m) {
    Game& g = fe.game();
    auto& c = g.competition;
    switch (m.id) {
    case SM_INIT: { // 0x4AF65C + advance 0x4AAA00 + painters; 0x5879FC = round class at entry
        g.trophyState = 0; // 0x4AE8BD
        g_fixRound = c.roundClass();
        c.advance(g);
        // 0x4AE8EB: +0x1144E (records played); type 0x11 with stage byte +7 == 1 counts 0x20 fewer
        g_fixIndex = c.object[0x1144E] | c.object[0x1144F] << 8;
        if (c.type() == 0x11 && c.object[4 + 7] == 1) g_fixIndex -= 0x20;
        fe.screen().list("LIST").top = 0;
        paintFixtures(fe);
        scrollFixtures(fe);
        paintNextMatch(fe);
        paintPlayChecks(fe);
        return false;
    }
    case SM_PURGE: g.trophyState = 1; return false; // 0x4AEA37
    case SM_TICK: // 0x4AE9FE: checkboxes follow the list scroll
        if (fe.screen().find("LIST") >= 0 && fe.screen().list("LIST").top != g_fixTop) paintPlayChecks(fe);
        return false;
    case SM_PROCESS_SELECTION: { // 0x4AE997 -> 0x4AEFF0(row, 0): the checkbox state becomes the human bit
        if (m.senderName.size() != 4 || !m.senderName.starts_with("CK")) return false;
        int row = std::atoi(m.senderName.c_str() + 2) - 1;
        if (row < 0 || row >= kFixRows) return false;
        auto ms = c.matchesInDateOrder();
        std::size_t k = std::size_t(fe.screen().list("LIST").top + row);
        if (k < ms.size() && !ms[k].played) c.setUserMatch(g, ms[k].index, fe.screen().check(m.senderName));
        else fe.screen().setCheck(m.senderName, false);
        paintNextMatch(fe);
        return true;
    }
    case SM_FORWARD: c.advance(g), fixturesForward(fe, true); return true;
    case SM_BACKWARD: fe.back(); return true;
    case SM_GOTO_SCREEN:
        if (m.from("SIMU")) { // simulate the human match
            if (!c.finished() && !c.waitingForTable()) g_dialog = 3, fe.messageBox(fclg(fe, 0x11F), 1);
            return true;
        }
        if (m.from("IC03") || m.from("IC02")) return fixtures(fe, {.id = SM_FORWARD});
        if (m.from("IC01")) quitDialog(fe);
        return true;
    case SM_DIALOG_RETURN: {
        if (quitReturn(fe, m)) return true;
        bool sim = g_dialog == 3 && m.param1 == 0;
        g_dialog = 0;
        if (!sim) return true;
        // 0x4AF16C: CPU result for the human match (0x4AB5CC), advance, result message 0x4AF984 ("%s %s %s %d - %d")
        const auto* cur = c.currentMatch();
        {
            u16 idx = cur ? cur->index : 0;
            c.simulateUserMatch(g);
            c.advance(g);
            auto r = c.match(idx);
            paintFixtures(fe);
            g_dialog = 4;
            fe.messageBox(std::format("{} {} {} {} - {}", teamName(g, r.home), fclg(fe, 0xA3F), teamName(g, r.away), r.homeGoals, r.awayGoals), 0);
        }
        return true;
    }
    default: return false;
    }
}

// ---- results cross tables: SRESULTS 0x4FDC04 (builder 0x4FDD38) / ERESULTS 0x4FD534 (builder 0x4FD74C) -----------
// Exe items are ';'-separated column strings (the list's FORMAT columns).
std::vector<std::string> fields(std::string_view s) {
    std::vector<std::string> out;
    for (std::size_t p = 0;;) {
        const auto q = s.find(';', p);
        out.emplace_back(s.substr(p, q == std::string_view::npos ? std::string_view::npos : q - p));
        if (q == std::string_view::npos) return out;
        p = q + 1;
    }
}
// One cell (0x4AB36C played byte, 0x4AB454 goals): "%d-%d;" (0x575A14 / 0x575A44) or "-----;" (0x575A1C / 0x575A4C).
std::string resultCell(const gameplay::Competition::ResultsTable::Cell& c) {
    return c.played ? std::format("{}-{};", c.first, c.second) : std::string("-----;");
}
// Column label of team row r: "T1".."T9" ("T0" 0x575A30 / 0x5759F4 with the digit patched), then "%d" (SRESULTS
// 0x575A3C) or "10" (ERESULTS 0x5759F8, its ten columns TM01..TM10).
std::string resultLabel(int r, bool eresults) {
    if (r < 9) return std::format("T{}", char('1' + r));
    return eresults ? std::string("10") : std::format("{}", r + 1);
}

void buildSResults(FrontEnd& fe) { // 0x4FDD38
    Game& g = fe.game();
    Screen& s = fe.screen();
    if (s.find("TM01") < 0 || s.find("TM02") < 0 || s.find("TM03") < 0) return;
    const auto t = g.competition.resultsTable(g, 0);
    auto& tm1 = s.list("TM01");
    auto& tm2 = s.list("TM02");
    auto& tm3 = s.list("TM03");
    tm3.itemsH = t.count, tm3.reset(); // OMLIST_SETNUMITEMSV count * legs, SETNUMITEMSH count, RESETITEMS
    tm2.reset();                        // SETNUMITEMSV count * legs
    tm1.itemsH = t.count, tm1.reset();  // SETNUMITEMSH count
    for (int r = 0; r < t.count; ++r)
        for (int leg = 0; leg < t.legs; ++leg) {
            if (leg == 0) {
                const std::string colour = t.human[std::size_t(r)] ? "{c2}" : ""; // 0x575A34 for 0x4AAF6C teams
                tm2.add(fields(colour + shortName(g, t.teams[std::size_t(r)])));
                tm1.add(fields(colour + resultLabel(r, false)));
            } else tm2.add(fields(" ")); // 0x575A40
            for (int c = 0; c < t.count; ++c) tm3.add(fields(resultCell(t.cell(leg, r, c))));
        }
}

int g_eresultsGroup = 0; // [0x679914]
void buildEResults(FrontEnd& fe) { // 0x4FD74C(group)
    Game& g = fe.game();
    Screen& s = fe.screen();
    if (s.find("TEAM") < 0) return;
    const auto t = g.competition.resultsTable(g, g_eresultsGroup);
    auto& team = s.list("TEAM");
    team.reset();
    for (int r = 0; r < t.count; ++r)
        for (int leg = 0; leg < t.legs; ++leg) {
            std::string row;
            if (leg == 0) {
                const bool human = t.human[std::size_t(r)];
                if (human) row = "{c2}"; // 0x5759FC
                // 0x4FDB9C: OMTEXT_SETTEXT "T<n>" on TM0<n> ("TM10" / "10" for the tenth), colour 2 for a human team
                const std::string obj = r < 9 ? std::format("TM0{}", char('1' + r)) : std::string("TM10");
                if (s.find(obj) >= 0) {
                    s.setText(obj, resultLabel(r, true));
                    if (human) s.setTextColour(obj, 2);
                }
                row += shortName(g, t.teams[std::size_t(r)]) + ";{c4} ;"; // record +0x26, 0x575A04
            } else row = "; ; "; // 0x575A0C
            for (int c = 0; c < t.count; ++c) row += resultCell(t.cell(leg, r, c));
            team.add(fields(row));
        }
}

bool results(FrontEnd& fe, const ScreenMsg& m) {
    const bool e = fe.currentName() == "ERESULTS";
    switch (m.id) {
    case SM_INIT: {
        Screen& s = fe.screen();
        s.show("IL01", false), s.show("IL03", false); // 0x4FD704 / 0x4FDCF0
        if (!e) {
            buildSResults(fe);
            return false;
        }
        g_eresultsGroup = 0;
        if (s.find("GRUP") >= 0) { // 0x4FD6B4: FCLG 0x3FA / 0x3FB
            auto& l = s.list("GRUP");
            l.reset();
            l.add({fclg(fe, 0x3FA)}), l.add({fclg(fe, 0x3FB)});
        }
        buildEResults(fe);
        return false;
    }
    case SM_FORWARD:
    case SM_BACKWARD: fe.back(); return true; // 0x45B5C8
    case SM_PROCESS_SELECTION: // ERESULTS AR03 / ARO4: the other group (0x4FD5A4)
        if (e && (m.from("AR03") || m.from("ARO4"))) {
            g_eresultsGroup = g_eresultsGroup != 0 ? 0 : 1;
            buildEResults(fe);
        }
        return true;
    case SM_PROCESS_HIGHLIGHT: return true;
    case SM_GOTO_SCREEN:
        if (m.from("IC01")) quitDialog(fe); // 0x487650
        else if (m.from("IC03")) fe.back();
        return true;
    case SM_DIALOG_RETURN: return quitReturn(fe, m);
    default: return false;
    }
}

// ---- charts EPCHART 0x4EF594 / SPCHARTS 0x4F0564: top scorers / bookings of the league or one team ----------------
// LEAG 0 = whole competition (EPCHART: league 0xC5, SPCHARTS: the stage teams), 1 = the TEAM list's team; GLTX 0 =
// goals, 1 = cards. Builders: init 0x4EF954 / 0x4F08D0, team list 0x4EFCEC / 0x4F0C68, visibility 0x4EF7F8 /
// 0x4F0774, labels 0x4EFBA0 / 0x4F0B1C, chart 0x4EFE4C / 0x4F0DC4.
std::vector<u16> g_chartTeams; // the TEAM list's ids (list 0x5875FC as left by the team-list builder)
bool chartsDream(FrontEnd& fe) { return fe.currentName() == "EPCHART"; }
int selected(Screen& s, std::string_view n) { return s.find(n) >= 0 ? s.list(n).selected : 0; } // OMLIST_GETSELECTED 0x75

void chartTeamList(FrontEnd& fe) {
    Game& g = fe.game();
    Screen& s = fe.screen();
    if (s.find("TEAM") < 0) return;
    auto& l = s.list("TEAM");
    // EPCHART 0x4AD05C(0xC5) / SPCHARTS 0x4CA8A4, sorted by name 0x4A8FD4
    g_chartTeams = g.competition.chartTeams(g, chartsDream(fe));
    int human = -1;
    for (std::size_t i = 0; i < g_chartTeams.size(); ++i) {
        const u16 t = g_chartTeams[i];
        // 0x4ABD90 record: +0x26 short name when the language byte 0x633047 is 3, else the full name +0
        l.add({g.options[gameplay::opt::Language] == 3 ? shortName(g, t) : teamName(g, t)});
        if (human < 0 && g.competition.isHuman(g, t)) human = int(i);
    }
    l.selected = std::max(human, 0); // OMLIST_SETSELECTED 0x74
}
void chartVisibility(FrontEnd& fe) { // TEAM / ALG5 / ALG6 / TMBR shown for LEAG 1 (OM_SHOW 0x35 / OM_HIDE 0x36)
    Screen& s = fe.screen();
    const bool team = selected(s, "LEAG") != 0;
    for (const char* n : {"TEAM", "ALG5", "ALG6", "TMBR"}) s.show(n, team);
}
void chartLabels(FrontEnd& fe, bool leag) {
    Screen& s = fe.screen();
    if (leag) {
        if (s.find("TEM2") >= 0) s.setText("TEM2", selected(s, "LEAG") == 0 ? fclg(fe, 0x93D) : std::string());
    } else if (s.find("REDD") >= 0 && s.find("YELO") >= 0) {
        const bool cards = selected(s, "GLTX") != 0;
        s.setText("REDD", fclg(fe, cards ? 0x785 : 0x429));
        s.setText("YELO", cards ? fclg(fe, 0x9FD) : std::string());
    }
}
void chartBuild(FrontEnd& fe) {
    Game& g = fe.game();
    Screen& s = fe.screen();
    const bool cards = selected(s, "GLTX") == 1, leag = selected(s, "LEAG") == 1;
    int team = -1;
    if (leag && s.find("TEAM") >= 0) {
        const int i = s.list("TEAM").selected;
        team = i >= 0 && i < int(g_chartTeams.size()) ? g_chartTeams[std::size_t(i)] : -1;
    }
    const auto players = g.competition.chartPlayers(g, team, chartsDream(fe), cards);
    for (const char* n : {"RCRD", "YCRD", "TEM1", "NMBR", "PLY1"}) // OMLIST_RESETITEMS + SETSELECTED 0
        if (s.find(n) >= 0) s.list(n).reset();
    if (s.find("PLY1") < 0) return;
    auto noStats = [&] { // FCLG 0x646, SCOR hidden
        s.list("PLY1").add({fclg(fe, 0x646)});
        s.show("SCOR", false);
    };
    if (g.competition.stats.empty()) return noStats(); // 0x4A73A4: table 8 count
    const int n = std::min(int(players.size()), 20);
    int k = 0;
    for (; k < n; ++k) {
        const u16 id = players[std::size_t(k)];
        const auto st = g.competition.playerStats(id); // 0x4A7B10
        if (cards ? (st.redCards == 0 && st.yellow == 0) : st.goals == 0) {
            if (k == 0) noStats();
            break;
        }
        const int colour = !leag && g.competition.isHuman(g, st.team) ? 2 : 9;
        const auto pi = g.data.playerIndex(id); // 0x5202B0 record +0x28
        s.list("PLY1").add({std::format("{{c{}}}{}", colour, pi == std::size_t(-1) ? std::string() : g.data.playerName(pi))});
        if (s.find("NMBR") >= 0) s.list("NMBR").add({std::format("{}", k + 1)});
        if (s.find("TEM1") >= 0) s.list("TEM1").add({leag ? std::string(" ") : std::format("{{c{}}}{}", colour, teamName(g, st.team))});
        if (s.find("YCRD") >= 0 && s.find("RCRD") >= 0) {
            if (cards) {
                s.list("RCRD").add({std::format("{{c{}}}{}", colour, st.redCards)});
                s.list("YCRD").add({std::format("{{c{}}}{}", colour, st.yellow)});
            } else {
                s.list("YCRD").add({" "});
                s.list("RCRD").add({std::format("{{c{}}}{}", colour, st.goals)});
            }
        }
    }
    s.show("SCOR", k > 9); // the exe asks for 'SCOR' (the layouts name the scroller SCRO, so this finds nothing)
}

bool charts(FrontEnd& fe, const ScreenMsg& m) {
    Screen& s = fe.screen();
    const bool e = chartsDream(fe);
    auto hideIl = [&] { for (const char* n : {"IL01", "IL04", "IL03"}) s.show(n, false); }; // 0x4EF780 / 0x4F06FC
    switch (m.id) {
    case SM_INIT: // 0x4EF954 / 0x4F08D0
        if (s.find("PLY2") >= 0) s.setText("PLY2", fclg(fe, 0x6E8));
        if (s.find("REDD") >= 0) s.setText("REDD", fclg(fe, 0x429));
        if (s.find("YELO") >= 0) s.setText("YELO", " ");
        if (s.find("TEM2") >= 0) s.setText("TEM2", fclg(fe, 0x93D));
        if (s.find("LEAG") >= 0) {
            auto& l = s.list("LEAG");
            l.reset(), l.add({fclg(fe, 0x68D)}), l.add({fclg(fe, 0x940)});
        }
        if (s.find("GLTX") >= 0) {
            auto& l = s.list("GLTX");
            l.reset(), l.add({fclg(fe, 0x429)}), l.add({fclg(fe, 0x1ED)});
        }
        chartTeamList(fe);
        chartVisibility(fe);
        chartBuild(fe);
        hideIl();
        return false;
    case SM_FORWARD:
    case SM_BACKWARD: fe.back(); return true;
    case SM_PROCESS_SELECTION: {
        const auto& n = m.senderName;
        if (n == "IC01") { quitDialog(fe); return true; } // 0x487650
        if (e && m.param1 != 0) return true; // EPCHART acts on param 0 only
        const bool leagSel = n == "ALG1" || n == "ALG2" || (e && n == "LEAG");
        const bool gltxSel = n == "ALG3" || n == "ALG4" || (e && n == "GLTX");
        const bool teamSel = n == "ALG5" || n == "ALG6" || (e && n == "TEAM");
        if (leagSel) chartVisibility(fe), chartLabels(fe, true), chartBuild(fe);
        else if (gltxSel) chartLabels(fe, false), chartBuild(fe);
        else if (teamSel && e) chartBuild(fe), chartVisibility(fe), chartLabels(fe, true), chartBuild(fe);
        else if (teamSel) chartBuild(fe);
        return true;
    }
    case SM_GOTO_SCREEN:
        if (m.from("IC03")) fe.back();
        else if (m.from("IC04")) mainMenuDialog(fe); // 0x4876A0(1)
        return true;
    case SM_DIALOG_RETURN:
        if (quitReturn(fe, m) && m.param1 != 0) hideIl(); // "No": the help pane lines hidden again
        return true;
    default: return false;
    }
}

// ---- SCGROUP 0x4F9774 / SCPBRACK 0x4F8EE4: group draw and knock-out draw after creation --------------------
bool groupDraw(FrontEnd& fe, const ScreenMsg& m) {
    Game& g = fe.game();
    auto& c = g.competition;
    if (m.id == SM_INIT) {
        Screen& s = fe.screen();
        auto ph = c.phases();
        for (auto [name, from] : {std::pair{"GRA1", 0}, std::pair{"GRE5", 4}}) { // groups A-D left, E-H right
            if (s.find(name) < 0) continue;
            auto& l = s.list(name);
            l.reset();
            for (int gi = from; gi < from + 4 && gi < int(ph.size()); ++gi)
                for (std::size_t t = 0; t < ph[std::size_t(gi)].teams.size(); ++t)
                    l.add({t == 0 ? fclg(fe, 0x3FA + gi) : std::string(), teamName(g, ph[std::size_t(gi)].teams[t])});
        }
        for (const char* name : {"TXT1", "TXT2"}) // SCPBRACK: first-round pairs, left / right half
            if (s.find(name) >= 0) s.list(name).reset();
        if (s.find("TXT1") >= 0 && !ph.empty()) {
            const auto& ms = ph[0].matches;
            for (std::size_t i = 0; i < ms.size(); ++i) {
                auto& l = s.list(i < (ms.size() + 1) / 2 ? "TXT1" : "TXT2");
                l.add({teamName(g, ms[i].home)}), l.add({teamName(g, ms[i].away)});
            }
        }
        return false;
    }
    if (m.id == SM_PROCESS_SELECTION && m.from("RND1")) { // RANDOMISE 0x4ABB24 (refused from 100 on, FCLG 0xA16)
        if (c.randomiseCount() < 100) c.randomiseGroups(g), groupDraw(fe, {.id = SM_INIT});
        else g_dialog = 2, fe.messageBox(fclg(fe, 0xA16), 0);
        return true;
    }
    bool bracket = fe.currentName() == "SCPBRACK";
    if (m.id == SM_FORWARD || (m.id == SM_GOTO_SCREEN && m.from("IC03"))) { // SCGROUP -> scupstnd; SCPBRACK 0x4F970C -> scpknoc
        fe.gotoScreen(bracket ? "SCPKNOC" : "SCUPSTND");
        return true;
    }
    if (m.id == SM_BACKWARD || (m.id == SM_GOTO_SCREEN && m.from("IC02"))) { // 0x4F970C: European types back to spfteam
        std::uint8_t t = c.type();
        fe.gotoScreen(bracket && t >= 0x11 && t <= 0x13 ? "SPFTEAM" : "STEAM");
        return true;
    }
    if (m.id == SM_GOTO_SCREEN && m.from("IC01")) { quitDialog(fe); return true; }
    if (m.id == SM_DIALOG_RETURN) return quitReturn(fe, m);
    return false;
}

// ---- SCPKNOC / SCPFKNOC 0x4F5C54: knock-out rounds; EFSTPLAY / ESTDPLAY 0x4F1F24: Dream League play-offs ----
// SCPKNOC / SCPFKNOC carry the AREA bracket (objecttype 17): its rounds come from Competition::bracket (0x51B85C).
bool knockout(FrontEnd& fe, const ScreenMsg& m) {
    Game& g = fe.game();
    auto& c = g.competition;
    std::uint8_t md = mode(fe);
    if (m.id == SM_INIT) {
        Screen& s = fe.screen();
        if (s.find("AREA") >= 0) {
            auto& bm = s.bracket("AREA");
            const auto b = c.bracket(g);
            bm.rounds.clear();
            for (const auto& round : b.rounds) {
                auto& out = bm.rounds.emplace_back();
                for (const auto& t : round) {
                    Screen::BracketModel::Tie tie{t.home != -1, t.home != -1 ? shortName(g, u16(t.home)) : std::string(),
                                                  t.away != -1 ? shortName(g, u16(t.away)) : std::string(),
                                                  {t.homeScore[0], t.homeScore[1]}, {t.awayScore[0], t.awayScore[1]},
                                                  t.homeHuman, t.awayHuman};
                    out.push_back(std::move(tie));
                }
            }
            bm.winner.reset();
            if (b.winner != -1) bm.winner = shortName(g, u16(b.winner)), bm.winnerHuman = b.winnerHuman;
        }
        auto ph = c.phases();
        std::size_t p = std::min<std::size_t>(c.currentPhase(), ph.empty() ? 0 : ph.size() - 1);
        int row = 1;
        if (!ph.empty())
            for (const auto& mt : ph[p].matches) { // EFSTPLAY/ESTDPLAY: TM01..TM06 teams, SC01..SC10 scores
                if (row > 3) break;
                s.setText(std::format("TM{:02d}", row * 2 - 1), teamName(g, mt.home));
                s.setText(std::format("TM{:02d}", row * 2), teamName(g, mt.away));
                if (mt.played) s.setText(std::format("SC{:02d}", row * 2 - 1), std::to_string(mt.homeGoals)), s.setText(std::format("SC{:02d}", row * 2), std::to_string(mt.awayGoals));
                ++row;
            }
        return false;
    }
    if (m.id == SM_FORWARD || (m.id == SM_GOTO_SCREEN && m.from("IC03"))) {
        // 0x4F5DA4 / 0x4F20FB: the final-stage screens SCPFKNOC / EFSTPLAY leave the competition (0x4AF920)
        if (fe.currentName() == "SCPFKNOC" || fe.currentName() == "EFSTPLAY") { leaveCompetition(fe); return true; }
        if (c.finished()) { fe.gotoScreen("MATCHSEL"); return true; }
        c.advance(g);
        fe.gotoScreen(md == 3 ? "ESTADIUM" : "SSTADIUM");
        return true;
    }
    if (m.id == SM_GOTO_SCREEN) {
        if (m.from("IC10")) fe.gotoScreen(md == 3 ? "EFIXTURE" : "SFIXTURE");
        else if (m.from("IC11")) fe.gotoScreen(md == 3 ? "ERESULTS" : "SRESULTS");
        else if (m.from("IC12")) fe.gotoScreen(md == 3 ? "EPCHART" : "SPCHARTS");
        else if (m.from("IC13")) fe.gotoScreen("FOPTION");
        else if (m.from("IC05")) fe.gotoScreen("SAVEGAME");
        else if (m.from("IC08")) fe.gotoScreen("TMMENU");
        else if (m.from("IC01")) quitDialog(fe);
        return true;
    }
    if (m.id == SM_DIALOG_RETURN) return quitReturn(fe, m);
    return false;
}

} // namespace

// Post-match return (the exe's return screen after a competition match is untraced): the mode's table hub.
void FrontEnd::matchFinished(bool played) {
    (void)played;
    std::uint8_t m = std::uint8_t(game_->mode);
    // after the trophy presentation (type 0x17) the competition is over [INFERENCE: return screen untraced]
    if (!game_->competition.active() || !seasonMode(m) || game_->competition.type() == 0x17) { gotoScreen("MATCHSEL"); return; }
    // the table screen of the mode as after loading a save (0x4FCDF4): structure kind 1 = knock-out stage
    const int kind = game_->competition.structureKind();
    if (m == 3) gotoScreen(kind == 1 ? "ESTDPLAY" : "ESTAND");
    else if (m == 9 || m == 11) gotoScreen("SLEASTND");
    else gotoScreen(kind == 1 || (m == 10 && kind == 2) ? "SCPKNOC" : "SCUPSTND");
}

void registerCompetitionScreens(Registry& r) {
    add(r, "SEASMENU", 0x4F5904, seasonMenu);
    add(r, "SLECREAT", 0x4F81E0, leagueCreator);
    add(r, "SCPCREAT", 0x4F6344, cupCreator);
    add(r, "STEAM", 0x4F3128, customTeams);
    add(r, "SPFTEAM", 0x4F3B48, predefinedTeams);
    add(r, "ETEAM", 0x4F2B6C, dreamTeams);
    add(r, "EGROUP", 0x4EEF78, dreamGroups);
    for (const char* s : {"SLEASTND", "SCUPSTND", "SFLESTND", "SCPFSTND", "ESTAND", "EFINSTND"}) add(r, s, 0x4F1520, standings);
    for (const char* s : {"SFIXTURE", "EFIXTURE"}) add(r, s, 0x4AE890, fixtures);
    add(r, "SRESULTS", 0x4FDC04, results);
    add(r, "ERESULTS", 0x4FD534, results);
    add(r, "SPCHARTS", 0x4F0564, charts);
    add(r, "EPCHART", 0x4EF594, charts);
    add(r, "SCGROUP", 0x4F9774, groupDraw);
    add(r, "SCPBRACK", 0x4F8EE4, groupDraw);
    for (const char* s : {"SCPKNOC", "SCPFKNOC"}) add(r, s, 0x4F5C54, knockout);
    for (const char* s : {"EFSTPLAY", "ESTDPLAY"}) add(r, s, 0x4F1F24, knockout);
}

} // namespace f99::ui
