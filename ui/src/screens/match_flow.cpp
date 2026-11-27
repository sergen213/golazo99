// Team select, stadium, controller select, loading and multiplayer screens (docs/FRONTEND.md).
#include "f99/gameplay/save.hpp"
#include "f99/gameplay/tactics.hpp"
#include "f99/gameplay/team_management.hpp"
#include "f99/gameplay/team_select.hpp"
#include "f99/ui/frontend.hpp"

#include <algorithm>
#include <format>
#include <charconv>

namespace f99::ui {

using gameplay::GameMode;

namespace {

// ---- x TEAM: FTEAM 0x4ED9C8, GTEAM 0x4EDC88, TTEAM 0x4EDF34 --------------------------------------
// Per side a league list and a team list (0x51EFB0 model; leagues 0x48DC58 / teams 0x4AD05C). FTEAM/GTEAM:
// left LI02 league + LI01 team, right LI00 league + LI03 team; TTEAM has only the left pair.
struct SideObjects {
    const char *league, *team;
};
constexpr SideObjects kSides[2] = {{"LI02", "LI01"}, {"LI00", "LI03"}};

int formatWidth(const formats::LayoutObject& o) {
    const std::string* f = o.prop("FORMAT");
    if (!f) return o.width;
    auto w = f->find_first_of("wW");
    int v = o.width;
    if (w != std::string::npos) std::from_chars(f->data() + w + 1, f->data() + f->size(), v);
    return v;
}

// 0x51F564: the full name when it fits the column, else the short name, else the abbreviation.
std::string fitTeamName(FrontEnd& fe, const formats::LayoutObject& list, std::size_t team) {
    const auto& n = fe.game().data.teamNames.teams.at(team);
    auto font = fe.resources().font(ScreenKind::FrontEnd, list.intProp("FONTID", 0));
    int w = formatWidth(list);
    if (!font || textWidth(*font, n.fullName) <= w) return n.fullName;
    if (textWidth(*font, n.shortName) <= w) return n.shortName;
    return n.abbreviation;
}

void fillTeams(FrontEnd& fe, int side) {
    Screen& s = fe.screen();
    auto& sel = fe.game().selection.sides[std::size_t(side)];
    int lo = s.find(kSides[side].team);
    if (lo < 0) return;
    auto leagues = gameplay::teamSelectLeagues(fe.game().options[gameplay::opt::Language]);
    auto& ll = s.list(kSides[side].league);
    auto teams = gameplay::teamSelectTeams(fe.game().data, leagues[std::size_t(std::clamp(ll.selected, 0, int(leagues.size()) - 1))]);
    auto& tl = s.list(kSides[side].team);
    tl.reset();
    for (auto t : teams) tl.add({fitTeamName(fe, s.layout().objects[std::size_t(lo)], t)});
    // keep the previous team when it is in this league (0x51F564 reselects the stored team id)
    for (std::size_t i = 0; i < teams.size(); ++i)
        if (int(teams[i]) == sel.team) tl.selected = int(i), tl.top = int(i);
}

void readSide(FrontEnd& fe, int side) {
    Screen& s = fe.screen();
    if (s.find(kSides[side].team) < 0) return;
    auto leagues = gameplay::teamSelectLeagues(fe.game().options[gameplay::opt::Language]);
    auto& sel = fe.game().selection.sides[std::size_t(side)];
    std::uint16_t id = leagues[std::size_t(std::clamp(s.list(kSides[side].league).selected, 0, int(leagues.size()) - 1))];
    sel.league = int(gameplay::leagueIndex(fe.game().data, id));
    auto teams = gameplay::teamSelectTeams(fe.game().data, id);
    int t = s.list(kSides[side].team).selected;
    if (t >= 0 && t < int(teams.size())) sel.team = int(teams[std::size_t(t)]);
    // team name labels TM01 / TM02 (0x4AE660)
    s.setText(side == 0 ? "TM01" : "TM02", sel.team >= 0 ? fe.game().data.teamName(std::size_t(sel.team)) : std::string());
    // 0x4AE660: big league flag LEG1 (left list LI02) / LEG2 (right list LI00) via 0x48DD34.
    s.setShapeNo(side == 0 ? "LEG1" : "LEG2", gameplay::teamSelectLeagueFlag(fe.game().options[gameplay::opt::Language], s.list(kSides[side].league).selected));
    if (sel.team < 0) return;
    // 0x51F8B5: team swatch FLG1 / FLG2.
    const char* flg = side == 0 ? "FLG1" : "FLG2";
    auto sw = gameplay::teamSwatch(fe.game().data, std::size_t(sel.team));
    if (sw.club) {
        s.setShapeName(flg, "0000");
        for (int e = 0; e < 3; ++e) s.setPaletteEntry(flg, e, sw.palette[std::size_t(e)]);
    } else s.setShapeName(flg, std::format("{:04d}", sw.teamId));
    // 0x4AE240: rating bars (object table 0x587948: ALL, DEF, SHT, PAS, SPD; side 1 = *2), OMBAR_SETVALUE 0x9A.
    static constexpr const char* kBars[2][5] = {{"ALL1", "DEF1", "SHT1", "PAS1", "SPD1"}, {"ALL2", "DEF2", "SHT2", "PAS2", "SPD2"}};
    auto bars = gameplay::teamRatingBars(fe.game(), std::size_t(sel.team));
    for (int i = 0; i < 5; ++i) s.setValue(kBars[side][i], bars[std::size_t(i)]);
}

void initSide(FrontEnd& fe, int side) {
    Screen& s = fe.screen();
    if (s.find(kSides[side].league) < 0) return;
    auto& g = fe.game();
    auto leagues = gameplay::teamSelectLeagues(g.options[gameplay::opt::Language]);
    auto& sel = g.selection.sides[std::size_t(side)];
    if (sel.team < 0) { // 0x4AE39C defaults (registry language; English build = 0)
        auto d = gameplay::defaultFriendlyTeams(0);
        sel.league = int(gameplay::leagueIndex(g.data, d[0]));
        sel.team = int(g.data.teamIndex(d[1 + side]));
    }
    auto& ll = s.list(kSides[side].league);
    ll.reset();
    for (std::size_t i = 0; i < leagues.size(); ++i) {
        std::size_t li = gameplay::leagueIndex(g.data, leagues[i]);
        ll.add({li < g.data.teamNames.leagues.size() ? g.data.teamNames.leagues[li] : std::string()});
        if (int(li) == sel.league) ll.selected = int(i), ll.top = int(i);
    }
    fillTeams(fe, side);
    readSide(fe, side);
}

const char* stadiumScreen(GameMode m) {
    switch (m) {
    case GameMode::GoldenGoal: return "GSTADIUM";
    default: return "FSTADIUM";
    }
}

int g_teamDialog = 0; // 5 IC05 default teams, 100 quit
// TTEAM edits its widgets only (0x4AE150 reads the 0x66C642 / 0x66C646 picks); the port's widget state is the
// pick itself, so TTEAM restores the picks when it is left and commits side 0 to 0x66C64A / 0x66C64E (0x4AE330).
std::array<gameplay::SideSelection, 2> g_tteamPicks;
bool teamSelect(FrontEnd& fe, const ScreenMsg& m) {
    switch (m.id) {
    case SM_INIT: // 0x44E8C4: FTEAM 2, GTEAM 4 (0x4EDCA6), TTEAM 5 (0x4EDF52); then 0x4AE39C, 0x4AE150, 0x4AE1E0 / 0x4AE210
        fe.game().mode = fe.currentName() == "GTEAM" ? GameMode::GoldenGoal : fe.currentName() == "TTEAM" ? GameMode::Training : GameMode::Friendly;
        initSide(fe, 0);
        initSide(fe, 1);
        if (fe.game().mode == GameMode::Training) g_tteamPicks = fe.game().selection.sides;
        return false;
    case SM_PROCESS_SELECTION: {
        // Only the arrow buttons act (0x4EDA67..0x4EDBBB): BTL1/BTR1 left league -> refill left teams (0x4AE1E0) and
        // rating bars (0x4AE210); BTL3/BTR3 the right league; BTL2/BTR2, BTL4/BTR4 a team (0x4AE210). The lists'
        // own SM_PROCESS_SELECTION (OM_SWITCHMODE) is ignored.
        for (int side = 0; side < 2; ++side) {
            const std::string l = side == 0 ? "1" : "3", t = side == 0 ? "2" : "4";
            if (m.from("BTL" + l) || m.from("BTR" + l)) fillTeams(fe, side), readSide(fe, side);
            else if (m.from("BTL" + t) || m.from("BTR" + t)) readSide(fe, side);
        }
        return true;
    }
    case SM_FORWARD: // 0x4EDBF6: commit both sides (0x4AE2E4) and continue; TTEAM 0x4EE0CD commits side 0 by 0x4AE330
        readSide(fe, 0), readSide(fe, 1);
        if (auto& g = fe.game(); g.mode == GameMode::Training && g.selection.sides[0].league >= 0 && std::size_t(g.selection.sides[0].league) < g.data.db.leagues.size())
            g.selection.sides[0].matchLeague = g.data.db.leagues[std::size_t(g.selection.sides[0].league)].id, // -> 0x66C64E[0]
            g.selection.sides[0].matchTeam = g.selection.sides[0].team;                                          // -> 0x66C64A[0]
        fe.gotoScreen(fe.game().mode == GameMode::Training ? "TCONTROL" : stadiumScreen(fe.game().mode));
        return true;
    case SM_BACKWARD:
        fe.gotoScreen("MATCHSEL");
        return true;
    case SM_PURGE: // 0x4EDB33 / 0x4EDDF3 / 0x4EE06B: leaving the screen (either way) runs 0x4AE6C4(1)
        if (auto& g = fe.game(); g.mode == GameMode::Training)
            for (int s = 0; s < 2; ++s) g.selection.sides[std::size_t(s)].league = g_tteamPicks[std::size_t(s)].league, g.selection.sides[std::size_t(s)].team = g_tteamPicks[std::size_t(s)].team;
        gameplay::startOneOffMatch(fe.game());
        return true;
    case SM_GOTO_SCREEN:
        if (m.from("IC03")) return teamSelect(fe, {.id = SM_FORWARD});
        if (m.from("IC02")) return teamSelect(fe, {.id = SM_BACKWARD});
        if (m.from("IC01")) { g_teamDialog = 100, fe.messageBox(fe.game().data.string(0x11C), 1); return true; } // 0x48A2C0 quit
        if (m.from("IC05") && fe.currentName() != "TTEAM") { // 0x4EDBC8 / 0x4EDE8C: "Set Teams as Default" (TTEAM has none)
            g_teamDialog = 5, fe.messageBox(fe.game().data.string(0x890), 1);
            return true;
        }
        return true;
    case SM_DIALOG_RETURN: {
        const int d = std::exchange(g_teamDialog, 0);
        if (d == 5) {
            if (m.param1 == 0) { // 0x4EDC25: commit both sides (0x4AE2E4), 0x521344(4) -> Options_saveDefaults 0x43B4C8
                readSide(fe, 0), readSide(fe, 1);
                int msg = 0x1F9;
                try {
                    gameplay::saveDefaultTeams(fe.game());
                    fe.send(ScreenMsg{.id = SM_IORESULT, .param1 = 0});
                } catch (const std::filesystem::filesystem_error& e) {
                    msg = e.code() == std::errc::no_space_on_device ? 0x1A : 0x32D;
                } catch (const std::exception&) {
                    msg = 0x32D;
                }
                g_teamDialog = 6; // result box: OK returns here with nothing to do
                fe.messageBox(fe.game().data.string(std::size_t(msg)), 0);
            }
        } else if (d == 100 && m.param1 == 0) fe.quit();
        if (d == 5 || d == 100) // 0x4AE824 after both dialogs: OM_HIDE IL01, IL02, IL03, IL05 (the icon labels)
            for (const char* il : {"IL01", "IL02", "IL03", "IL05"})
                if (fe.screen().find(il) >= 0) fe.screen().show(il, false);
        return true;
    }
    default: return false;
    }
}

// ---- x STADIUM 0x4EC580: per-match options in the block 0x632FB1 (Game::matchOptions) ------------
// Rows (sender, ECX 0 = next / 1 = previous): HF04 half length +0x23 (0..5, golden goal fixed 6), HOT1 weather
// +0x2D (0..5), SPD1 game speed +0x12 (0..3), STA1 stadium (19 rows, +0x21 = code), DIF1 difficulty +0x0A
// (0..2), DAY1 day/night +0x22 (1/2). Values are drawn by the buttons' shape sets (OMBUT_NEXTSET, 0x4ECF58,
// see stadiumSets); the stadium name is set as text.
int g_stadiumRow = 0;

// 0x4ECFA0: PICT shape P001 stepped row times (0x59); 0x4ED010: STAD name, NEXT "<home> v <away>" (FCLG 0xA3F).
void stadiumLabels(FrontEnd& fe) {
    auto rows = gameplay::stadiumRows();
    fe.screen().setTextId("STAD", rows[std::size_t(g_stadiumRow)].stringIndex);
    fe.screen().setShapeName("PICT", std::format("P{:03d}", g_stadiumRow + 1));
}
// The match's sides: the competition fixture in Dream League / seasons (0x4EC623 stores it in 0x66C64A), else
// Game::matchTeam (the picks in modes 2 / 4, 0x66C64A otherwise).
std::array<int, 2> stadiumTeams(const gameplay::Game& g) {
    std::array<int, 2> t = {g.matchTeam(0), g.matchTeam(1)};
    if (g.mode == GameMode::DreamLeague || std::uint8_t(g.mode) >= 8)
        if (const auto* m = g.competition.currentMatch()) t = {int(g.data.teamIndex(m->home)), int(g.data.teamIndex(m->away))};
    return t;
}

// 0x48DA50 per side: league 0x2D (national teams) -> crest "%04d" (0x488DB8), else "0000" with palette entries
// 2/1/0 = kit colours 0x48D9D0 (= the 0x51F8B5 swatch, gameplay::teamSwatch). The league is the team-select one
// (0x66C646) in modes 2 / 4 without a highlight, else 0x66C64E (0x48DAEE, SideSelection::matchLeague).
void paintTeamFlag(Screen& s, const gameplay::Game& g, const char* flg, int t, int side) {
    if (t < 0 || std::size_t(t) >= g.data.db.teams.size()) return;
    const auto& sel = g.selection.sides[std::size_t(side)];
    const bool picks = (g.mode == GameMode::Friendly || g.mode == GameMode::GoldenGoal) && g.highlightSlot < 0;
    const int league = !picks ? sel.matchLeague
                       : sel.league >= 0 && std::size_t(sel.league) < g.data.db.leagues.size() ? int(g.data.db.leagues[std::size_t(sel.league)].id) : -1;
    auto sw = gameplay::teamSwatch(g.data, std::size_t(t));
    if (league != 0x2D) {
        s.setShapeName(flg, "0000");
        for (int e = 0; e < 3; ++e) s.setPaletteEntry(flg, e, sw.palette[std::size_t(e)]);
    } else s.setShapeName(flg, std::format("{:04d}", sw.teamId));
}

bool cycle(std::uint8_t& v, int n, int dir) {
    v = std::uint8_t(dir == 0 ? (v + 1) % n : (v == 0 ? n - 1 : v - 1));
    return true;
}

// 0x4EC723..0x4EC77E / 0x4EC967: 0x4ECF58 steps each value button's shape set (OMBUT_NEXTSET) value times from
// set 0 (HOT1 weather, DAY1 night flag, STA1 stadium row, DIF1, SPD1; HF04 only outside golden goal, 0x4EC93C);
// the buttons' own Message lines step it again on every click, so the set always tracks the value.
void stadiumSets(FrontEnd& fe) {
    const auto& b = fe.game().matchOptions;
    namespace o = gameplay::opt;
    Screen& s = fe.screen();
    if (fe.game().mode != GameMode::GoldenGoal) s.setShapeSet("HF04", b[o::HalfLength]);
    s.setShapeSet("HOT1", b[o::Weather]);
    s.setShapeSet("SPD1", b[o::GameSpeed]);
    s.setShapeSet("DIF1", b[o::Difficulty]);
    s.setShapeSet("DAY1", b[o::TimeOfDay] - 1); // 1 day (Day.fsh, set 0), 2 night (nite.fsh, set 1)
    s.setShapeSet("STA1", g_stadiumRow);
}

// 0x4ECE34 (init 0x4EC667, after a dialog 0x4EC7DB): OM_HIDE IL01..IL04 and OM_UNHILITE IC01..IC04 when present; a
// focused icon loses its hilite and keeps the focus (Screen::setFocusHilited).
void stadiumIcons(FrontEnd& fe) {
    for (int n = 1; n <= 4; ++n) {
        const std::string il = std::format("IL0{}", n), ic = std::format("IC0{}", n);
        if (fe.screen().find(il) >= 0) fe.screen().show(il, false);
        if (const int o = fe.screen().find(ic); o >= 0) fe.fire(o, "OM_UNHILITE", 0);
    }
}

bool stadium(FrontEnd& fe, const ScreenMsg& m) {
    auto& g = fe.game();
    auto& b = g.matchOptions;
    namespace o = gameplay::opt;
    switch (m.id) {
    case SM_INIT: {
        b = g.options; // 0x44E654 / 0x44E61C
        g.useMatchOptions = true;
        auto rows = gameplay::stadiumRows();
        auto teams = stadiumTeams(g);
        auto valid = [&](int t) { return t >= 0 && std::size_t(t) < g.data.db.teams.size(); };
        // 0x4EC5DE (modes 3, 8..11): 0x66C64E both sides = 0x2D when the fixture's home team is a national side (record
        // +0x6E = t4 bit 30 clear, 0x4ABD90) else 0 (0x4EC912); the fixture's teams -> 0x66C64A (0x4EC623 / 0x4EC632).
        if ((g.mode == GameMode::DreamLeague || (std::uint8_t(g.mode) >= 8 && std::uint8_t(g.mode) <= 11)) && valid(teams[0])) {
            for (auto& side : g.selection.sides) side.matchLeague = g.data.db.teams[std::size_t(teams[0])].isClub ? 0 : 0x2D;
            g.selection.sides[0].matchTeam = teams[0], g.selection.sides[1].matchTeam = teams[1];
        }
        // 0x4EC637: the row whose code is the home team's stadium (0x48D628 = team +0x71); none -> keep options.
        int want = valid(teams[0]) ? gameplay::homeStadiumCode(g.data, std::size_t(teams[0])) : b[o::Stadium];
        g_stadiumRow = 0;
        for (std::size_t i = 0; i < rows.size(); ++i)
            if (rows[i].code == b[o::Stadium]) g_stadiumRow = int(i);
        for (std::size_t i = 0; i < rows.size(); ++i)
            if (rows[i].code == want) g_stadiumRow = int(i);
        b[o::Stadium] = std::uint8_t(rows[std::size_t(g_stadiumRow)].code);
        if (valid(teams[0]) && valid(teams[1]))
            fe.screen().setText("NEXT", g.data.teamName(std::size_t(teams[0])) + " " + g.data.string(0xA3F) + " " + g.data.teamName(std::size_t(teams[1])));
        if (g.mode == GameMode::GoldenGoal) b[o::HalfLength] = 6;
        else b[o::HalfLength] %= 6;
        b[o::Weather] %= 6;
        // 0x4EC6A7..0x4EC6ED: modes 3 / 8..11 take night from the current fixture (+0xB & 0xC0 == 0x80, 0x4AAD78),
        // other modes keep a night setting; +0x22 = 2 night, else 1.
        const auto* fixture = g.mode == GameMode::DreamLeague || (std::uint8_t(g.mode) >= 8 && std::uint8_t(g.mode) <= 11) ? g.competition.currentMatch() : nullptr;
        b[o::TimeOfDay] = (fixture ? fixture->light == 2 : b[o::TimeOfDay] == 2) ? 2 : 1;
        b[o::Difficulty] %= 3;
        b[o::GameSpeed] %= 4;
        stadiumIcons(fe);
        stadiumLabels(fe);
        stadiumSets(fe);
        return false;
    }
    case SM_PROCESS_SELECTION: {
        int dir = m.param2;
        if (m.from("HF04")) { if (g.mode != GameMode::GoldenGoal) cycle(b[o::HalfLength], 6, dir); }
        else if (m.from("HOT1")) cycle(b[o::Weather], 6, dir);
        else if (m.from("SPD1")) cycle(b[o::GameSpeed], 4, dir);
        else if (m.from("DIF1")) cycle(b[o::Difficulty], 3, dir);
        else if (m.from("DAY1")) b[o::TimeOfDay] = b[o::TimeOfDay] == 1 ? 2 : 1;
        else if (m.from("STA1")) {
            int n = int(gameplay::stadiumRows().size());
            g_stadiumRow = dir == 0 ? (g_stadiumRow + 1) % n : (g_stadiumRow + n - 1) % n;
            b[o::Stadium] = std::uint8_t(gameplay::stadiumRows()[std::size_t(g_stadiumRow)].code);
            stadiumLabels(fe);
        }
        stadiumSets(fe);
        g.selection.stadium = b[o::Stadium];
        g.selection.timeOfDay = b[o::TimeOfDay];
        g.selection.weather = b[o::Weather];
        return true;
    }
    case SM_FORWARD: { // 0x4ECDBC
        g.selection.stadium = b[o::Stadium], g.selection.timeOfDay = b[o::TimeOfDay], g.selection.weather = b[o::Weather];
        switch (g.mode) {
        case GameMode::Friendly: fe.gotoScreen("FCONTROL"); break;
        case GameMode::DreamLeague: fe.gotoScreen("ECONTROL"); break;
        case GameMode::GoldenGoal: fe.gotoScreen("GCONTROL"); break;
        case GameMode::Training: fe.gotoScreen("TCONTROL"); break;
        default: if (std::uint8_t(g.mode) >= 8 && std::uint8_t(g.mode) <= 11) fe.gotoScreen("SCONTROL"); break;
        }
        return true;
    }
    case SM_BACKWARD: // 0x4ECCD4
        switch (std::uint8_t(g.mode)) {
        case 2: fe.gotoScreen("FTEAM"); break;
        case 3: fe.gotoScreen(g.competition.structureKind() == 1 ? "ESTDPLAY" : "ESTAND"); break;
        case 4: fe.gotoScreen("GTEAM"); break;
        default:
            if (const auto k = g.competition.structureKind(); k == 1 || k == 2) fe.gotoScreen("SCPKNOC");
            else if (g.mode == GameMode(8) || g.mode == GameMode(10)) fe.gotoScreen("SCUPSTND");
            else if (g.mode == GameMode(9) || g.mode == GameMode(11)) fe.gotoScreen("SLEASTND");
            break;
        }
        return true;
    case SM_GOTO_SCREEN: // IC jump table 0x4EC570
        if (m.from("IC03")) return stadium(fe, {.id = SM_FORWARD});
        if (m.from("IC02")) return stadium(fe, {.id = SM_BACKWARD});
        if (m.from("IC01")) { fe.messageBox(g.data.string(0x11C), 1); return true; }
        return true; // IC04 = help (0x4876A0)
    case SM_DIALOG_RETURN:
        if (m.param1 == 0) fe.quit();
        stadiumIcons(fe);
        return true;
    default: return false;
    }
}

// ---- x CONTROL 0x465E48: which side each input device controls ---------------------------------
// The Controller Select table (gameplay::ControllerTable, 0x6648CC) is driven by SM_CONTROLLER_SELECT (0x465EDA) from
// every machine's slot words; IC03 / the host's start button (0x465C08) go on to the loading screen.
namespace {
constexpr const char* kHl[2][4] = {{"HL00", "HL01", "HL02", "HL03"}, {"HL05", "HL06", "HL07", "HL08"}}; // 0x580D40[side*16 + row*4]
constexpr std::uint32_t kRowTint[4] = {0xFFFFFF00, 0xFF00FF00, 0xFF0000FF, 0xFFFF0000};              // 0x465780

// 0x4659BC: CN<side><row> gets the device shape (msg 0x57: 1 KEYB, 6 GPAD, else GRAV; in game 0x45C224 KEYL / GPDL /
// GRVL with R for the away side) and is shown / hidden; out of game its HL too (shown: 0x50 + 0x53 row tint).
void controllerIcon(FrontEnd& fe, int side, int row, bool show, int devType) {
    Screen& s = fe.screen();
    const std::string cn = std::format("CN{}{}", side, row);
    std::string shape = devType == 1 ? "KEYB" : devType == 6 ? "GPAD" : "GRAV";
    if (fe.inGame()) shape = devType == 1 ? "KEYL" : devType == 6 ? "GPDL" : "GRVL", shape[3] = side ? 'R' : 'L';
    s.setShapeName(cn, shape);
    s.show(cn, show);
    if (fe.inGame()) return;
    if (show) s.setPaletteTint(kHl[side][row], kRowTint[row]);
    s.show(kHl[side][row], show);
}

// 0x465C94: per side TMM1 / TMM3 shown and TMM2 / TMM4 = "%d" (0x570038) of the side's count (0x4663F4 -> 0x6648C2)
// in a network game (0x459B84(0xC)), else all hidden.
void teamMates(FrontEnd& fe) {
    Screen& s = fe.screen();
    static constexpr const char* kLabel[2] = {"TMM1", "TMM3"};
    static constexpr const char* kCount[2] = {"TMM2", "TMM4"};
    for (int side = 0; side < 2; ++side) {
        if (s.find(kLabel[side]) < 0 || s.find(kCount[side]) < 0) return;
        if (fe.net.gameRunning) {
            s.show(kLabel[side], true);
            s.setText(kCount[side], std::to_string(fe.game().selection.controllers.sideCount[std::size_t(side)]));
        } else s.show(kLabel[side], false), s.show(kCount[side], false);
    }
}

// 0x465D7C: this machine's entries (0x459B84(9)): row r / side c shows HL (0x46596C 0x35) and the icon when entry r is
// on side c, else hides both; then 0x465C94.
void paintControllers(FrontEnd& fe) {
    const auto& es = fe.game().selection.controllers.entries[std::size_t(std::clamp(fe.ownMachine(), 0, 7))];
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 2; ++c) {
            const bool on = es[std::size_t(r)].side == c;
            fe.screen().show(kHl[c][r], on);
            controllerIcon(fe, c, r, on, on ? es[std::size_t(r)].devType : -1);
        }
    teamMates(fe);
}

void controlForward(FrontEnd& fe) { // 0x465C08: the mode's loading screen
    switch (fe.game().mode) {
    case GameMode::DreamLeague: fe.gotoScreen("ELOAD"); break;
    case GameMode::GoldenGoal: fe.gotoScreen("GLOAD"); break;
    case GameMode::Training: fe.gotoScreen("TLOAD"); break;
    default: fe.gotoScreen(std::uint8_t(fe.game().mode) >= 8 ? "SLOAD" : "FLOAD"); break;
    }
}
} // namespace

bool control(FrontEnd& fe, const ScreenMsg& m) {
    auto& g = fe.game();
    auto& table = g.selection.controllers;
    auto names = [&] { // 0x465AE8: TM01/TM02 = the side's team full name (fixture in competitions); Training FCLG 0x132 / 0x2CD
        const auto teams = stadiumTeams(g);
        for (int s = 0; s < 2; ++s) {
            int t = g.mode == GameMode::Training ? g.matchTeam(0) : teams[std::size_t(s)]; // 0x465B77: 0x48D69C(0)
            if (t < 0) continue;
            fe.screen().setText(s == 0 ? "TM01" : "TM02", g.mode == GameMode::Training ? g.data.string(s == 0 ? 0x132 : 0x2CD) : g.data.teamName(std::size_t(t)));
        }
    };
    switch (m.id) {
    case SM_INIT: { // 0x4660E5
        fe.setInputMode(1); // 0x460E44(7, 1)
        paintControllers(fe);
        // FLG1/FLG2 (0x46611F): Training hides both; else 0x48DA50 per side, teams = the selection or the fixture.
        Screen& s = fe.screen();
        const auto teams = stadiumTeams(g);
        for (int side = 0; side < 2; ++side) {
            const char* flg = side == 0 ? "FLG1" : "FLG2";
            if (g.mode == GameMode::Training) s.show(flg, false);
            else paintTeamFlag(s, g, flg, teams[std::size_t(side)], side);
        }
        names();
        teamMates(fe);
        return false;
    }
    case SM_PURGE: // 0x465E75: input mode 0, repaint flag 0x6648C1 cleared
        fe.setInputMode(0);
        table.repaint = false;
        return false;
    case SM_CONTROLLER_SELECT: { // 0x465EDA: every machine's 4 slot words
        const net::Frame& f = fe.inputFrame();
        for (int mc = 0; mc < int(std::min<std::size_t>(f.size(), 8)); ++mc)
            for (int d = 0; d < 4; ++d) {
                const std::size_t i = std::size_t(net::kPadWord + d);
                const auto w = std::uint16_t(i < f[std::size_t(mc)].size() ? f[std::size_t(mc)][i] : 0);
                // 0x465F51: start released on a device of the host machine (0x459B84(8)) that is in the table, out of game
                if (w & 0x4000 && !fe.inGame() && mc == 0 && table.find(mc, w >> 5 & 0x1F) >= 0) {
                    controlForward(fe);
                    return true;
                }
                const auto c = table.apply(mc, w);
                if (c.kind == gameplay::ControllerTable::Change::None) continue;
                fe.sfx(FESFX_SELECT); // 0x4AE054(2)
                teamMates(fe);
                if (mc == fe.ownMachine()) // 0x480F20 / 0x480FB8 bind the device to the slot; the icon follows
                    controllerIcon(fe, c.side, c.slot, c.kind == gameplay::ControllerTable::Change::Assigned, c.devType);
            }
        if (std::exchange(table.repaint, false)) paintControllers(fe); // 0x6648C1
        return true;
    }
    case SM_GOTO_SCREEN: // jump table 0x465E38
        if (m.from("IC03")) { controlForward(fe); return true; }
        if (m.from("IC02")) { fe.gotoScreen(g.mode == GameMode::Training ? "TTEAM" : stadiumScreen(g.mode)); return true; } // 0x45B5C8 back
        if (m.from("IC01")) { fe.messageBox(g.data.string(0x11C), 1); return true; }
        return true;
    case SM_DIALOG_RETURN:
        if (m.param1 == 0) fe.quit();
        return true;
    default: return false;
    }
}

// 0x4ED560: the loading screen's teams — reel (0x679920) or demo: 0x48D69C, friendly / golden goal: the team widgets
// 0x48D604, training: home only, trophy (0x66F916 == 2, which this sets to 3 via 0x4AF7AC): the trophy team only
// (0x4AF7B4), else the current fixture (0x4AAD78). Per side: T<n>TX = team name (0x4ABD90 +0), and for the 17 slots
// of formation record 0 in order 0x58E128 {0,1,6,5,4,3,2,11,10,9,8,7,16,15,14,13,12} that are used (+0x12) with a
// player record (0x5202B0): TMT<n> += name (+0x28), P<n>TX += FCLG 0x58E0E4[slot]. FLG1/FLG2 by 0x48DA50; in a
// trophy match FLG2 is hidden (0x48DB83) and FLG1 shows the trophy team.
void paintLoad(FrontEnd& fe) {
    auto& g = fe.game();
    Screen& s = fe.screen();
    std::array<int, 2> teams = {g.matchTeam(0), g.matchTeam(1)}; // 0x4ED592 picks (2 / 4), 0x4ED784 reel / demo
    const bool trophy = g.trophyState == 2 && g.highlightSlot < 0 && g.mode != GameMode::Friendly && g.mode != GameMode::GoldenGoal &&
                        g.mode != GameMode::Demo && g.mode != GameMode::Training;
    if (g.highlightSlot >= 0 || g.mode == GameMode::Friendly || g.mode == GameMode::GoldenGoal || g.mode == GameMode::Demo) {
    } else if (g.mode == GameMode::Training) teams[1] = -1;
    else if (trophy) teams = {int(g.data.teamIndex(g.trophyTeam)), -1}, g.trophyState = 3;
    else if (const auto* cm = g.competition.currentMatch()) teams = {int(g.data.teamIndex(cm->home)), int(g.data.teamIndex(cm->away))};
    for (int side = 0; side < 2; ++side) {
        const char* flg = side == 0 ? "FLG1" : "FLG2";
        if (s.find(flg) < 0) continue;
        if (side == 1 && trophy) s.show(flg, false);
        else paintTeamFlag(s, g, flg, teams[std::size_t(side)], side);
    }
    static constexpr int kSlotOrder[17] = {0, 1, 6, 5, 4, 3, 2, 11, 10, 9, 8, 7, 16, 15, 14, 13, 12}; // 0x58E128
    static constexpr std::uint16_t kSlotLabel[17] = {0x3EF, 0x81A, 0x760, 0x761, 0x1B1, 0x501, 0x500, 0x772, 0x763,
                                                     0x1BE, 0x503, 0x50C, 0x771, 0x762, 0x1B2, 0x502, 0x509}; // 0x58E0E4
    for (int side = 0; side < 2; ++side) {
        const int t = teams[std::size_t(side)];
        if (t < 0 || std::size_t(t) >= g.data.db.teams.size()) continue;
        const std::string n = std::to_string(side + 1);
        if (s.find("T" + n + "TX") < 0 || s.find("P" + n + "TX") < 0 || s.find("TMT" + n) < 0) continue;
        const auto block = gameplay::buildTacticsBlock(g, std::size_t(t));
        s.setText("T" + n + "TX", g.data.teamName(std::size_t(t)));
        auto& names = s.list("TMT" + n);
        auto& pos = s.list("P" + n + "TX");
        names.reset(), pos.reset();
        for (int slot : kSlotOrder) {
            const std::size_t o = gameplay::kFormationRecord + gameplay::kSlotsOffset + std::size_t(slot) * 6;
            if (!block[o]) continue;
            const auto id = std::uint16_t(block[o + 4] | block[o + 5] << 8);
            if (!gameplay::playerRecord(g, id)) continue;
            names.add({g.data.playerName(g.data.playerIndex(id))});
            pos.add({g.data.string(kSlotLabel[slot])});
        }
    }
}

// ---- x LOAD 0x4ED4BC: loading screen; SM_TICK hands over to the match (0x45C1C0 sets the run flag) ----
bool load(FrontEnd& fe, const ScreenMsg& m) {
    switch (m.id) {
    case SM_INIT: fe.music(""), paintLoad(fe); return false; // 0x4ED4CD: music hook 2 (fade out), painter 0x4ED560
    case SM_HOTKEY: return false;             // 0x4ED51B -> default 0x486370
    case SM_TICK: {
        auto& g = fe.game();
        if (g.matchTeam(0) < 0 || (g.mode != GameMode::Training && g.matchTeam(1) < 0)) { // demo (title timeout) without teams
            auto d = gameplay::defaultFriendlyTeams(0);
            g.matchTeam(0) = int(g.data.teamIndex(d[1]));
            if (g.mode != GameMode::Training) g.matchTeam(1) = int(g.data.teamIndex(d[2]));
        }
        std::uint8_t md = std::uint8_t(g.mode);
        const bool trophy = g.competition.active() && g.competition.type() == 0x17;
        if (trophy) { // 0x52DC2F: the trophy team (+0x114E6, 0x4AAAA8) on both sides; no fixture is played
            const auto t = int(g.data.teamIndex(std::uint16_t(g.competition.object[0x114E6] | g.competition.object[0x114E7] << 8)));
            g.matchTeam(0) = g.matchTeam(1) = t;
        }
        const auto* cm = !trophy && g.competition.active() && (md == 3 || (md >= 8 && md <= 11)) ? g.competition.currentMatch() : nullptr;
        if (cm) { // competition: the current human fixture (0x4AAD78), synced first (0x4A9DA4 + 0x52D530 part)
            g.matchTeam(0) = int(g.data.teamIndex(cm->home)); // 0x4EC623 / 0x4EC632: 0x48D630
            g.matchTeam(1) = int(g.data.teamIndex(cm->away));
            g.competition.beforeUserMatch(g);
        }
        auto setup = gameplay::makeMatchSetup(g);
        if (cm) setup.competitionFixture = cm->index;
        setup.highlightSlot = std::exchange(g.highlightSlot, -1);
        if (setup.highlightSlot >= 0) setup.competitionFixture = -1; // a reel is watched, not played
        fe.requestMatch(std::move(setup));
        fe.matchFinished(false); // screen to resume on; the app calls matchFinished again after the match
        return true;
    }
    default: return true;
    }
}

} // namespace

void registerMatchFlowScreens(Registry& r) {
    for (const char* s : {"FTEAM", "GTEAM"}) add(r, s, s[0] == 'F' ? 0x4ED9C8 : 0x4EDC88, teamSelect);
    add(r, "TTEAM", 0x4EDF34, teamSelect);
    for (const char* s : {"FSTADIUM", "ESTADIUM", "GSTADIUM", "SSTADIUM"}) add(r, s, 0x4EC580, stadium);
    for (const char* s : {"FCONTROL", "ECONTROL", "GCONTROL", "SCONTROL", "TCONTROL"}) add(r, s, 0x465E48, control);
    for (const char* s : {"FLOAD", "ELOAD", "GLOAD", "HLOAD", "SLOAD", "SFLOAD", "TLOAD", "EFLOAD"}) add(r, s, 0x4ED4BC, load);
}

} // namespace f99::ui
