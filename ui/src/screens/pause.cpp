// In-match screens (DATA/BEART pm*): handlers registered by the exe block 0x43ABCD (0x426510 pause family, 0x427100
// pmscore/pmboksum, 0x427970 pmfull/pmhalf/pmmatch, 0x4280A0 pmgold, 0x428430 pmobjec1/2, 0x428AC0 pmscene,
// 0x428EF0 pmsave, 0x429730 pmcamera, 0x429E84 pmreplay, 0x42A938 pmnumber, 0x42ADF0 pmover1/2, 0x42BBE4 TM /
// options / controls wrappers, 0x42AF4C/0x42AF60 chat, 0x42C73C pmtie). The handler 0x4299F4 (a second pmmatch
// statistics screen) is never registered (its registration stub 0x4299CF has no caller). Docs: docs/MATCH_PLAY.md.
#include "f99/gameplay/team_select.hpp"
#include "f99/ui/frontend.hpp"
#include "f99/ui/pause.hpp"

#include <algorithm>
#include <format>
#include <map>

namespace f99::ui {

namespace {

MatchHost& host(FrontEnd& fe) { return *fe.match; }
sim::World& world(FrontEnd& fe) { return fe.match->world(); }
int gameMode(FrontEnd& fe) { return world(fe).opt.gameMode; } // 0x65EEC8
const std::string& fclg(FrontEnd& fe, int id) { return fe.game().data.string(std::size_t(id)); }

std::string g_pauseScreen = "PMPAUSG"; // 0x62D4DC: the screen the stats / camera screens return to

// 0x426A0C / 0x41D4E8: the side's name from the match team record (+8 full, +0x26 short, +0x20 abbreviation); in
// training the sides are FCLG 0x132 "Attack" / 0x2CD "Defence". `maxChars` < 0: always the full name. 0x41D4E8 falls
// back by strlen; 0x426A0C by pixel width, but its caller sets the font with 0x4493D0, which leaves the pointer
// 0x57F33C in EDX, so the "width" is that pointer and the full name always fits.
std::string sideName(FrontEnd& fe, int side, int maxChars = -1) {
    if (gameMode(fe) == 1) return fclg(fe, side == 0 ? 0x132 : 0x2CD);
    const int team = host(fe).teams()[std::size_t(side)];
    const auto& names = fe.game().data.teamNames.teams;
    if (team < 0 || std::size_t(team) >= names.size()) return {};
    const auto& n = names[std::size_t(team)];
    if (maxChars < 0 || int(n.fullName.size()) <= maxChars) return n.fullName;
    return int(n.shortName.size()) <= maxChars ? n.shortName : n.abbreviation;
}

// 0x426ABC: the common header of every pause screen.
void header(FrontEnd& fe) {
    Screen& s = fe.screen();
    const int mode = gameMode(fe);
    // BACK (0x57D740): the frozen 3D frame (0x403F84 capture, disabled in menu mode 3); the app draws the paused
    // match frame under the overlay instead.
    if (s.find("TITL") >= 0) s.setTextId("TITL", mode == 5 ? 0x858 : mode == 4 ? 0x344 : mode == 6 ? 0x430 : mode == 1 ? 0xA2C : 0x37A);
    for (int side = 0; side < 2; ++side) {
        const char* tm = side == 0 ? "TMHM" : "TMAW";
        if (s.find(tm) >= 0) s.setText(tm, sideName(fe, side));
        const char* sc = side == 0 ? "HMSC" : "AWSC";
        if (s.find(sc) >= 0) s.setText(sc, std::to_string(std::uint32_t(world(fe).match.score[side]) % 100));
        // FLGH / FLGA: the side's in-match flag shape (0x42EF40 -> 0x57E218 / 0x57E21C, loaded by 0x42EF7C: national
        // teams crest "%.4d", clubs entry "0000" recoloured with three kit colours), drawn without blending.
        const char* fl = side == 0 ? "FLGH" : "FLGA";
        const int team = host(fe).teams()[std::size_t(side)];
        if (s.find(fl) >= 0 && team >= 0) {
            auto sw = gameplay::teamSwatch(fe.game().data, std::size_t(team));
            s.setShapeFile(fl, "SMALFLAG.FSH", sw.club ? std::string("0000") : std::format("{:04d}", sw.teamId));
            if (sw.club)
                for (int e = 0; e < 3; ++e) s.setPaletteEntry(fl, e, sw.palette[std::size_t(e)]);
        }
    }
    if (s.find("LOGO") >= 0) s.setShapeName("LOGO", mode == 5 ? "SEAS" : mode == 4 ? "ESL " : mode == 6 ? "GOLD" : mode == 1 ? "TRAN" : "FRND");
    if (!host(fe).hasReplay()) s.enable("INST", false); // 0x436538() <= 0
    if (mode == 1 && host(fe).training.type == 3) s.enable("CAMS", false);
}

// 0x4270C4: leave a sub-screen — close the menu when it was opened directly onto it, else back to 0x62D4DC.
void back(FrontEnd& fe) {
    if (host(fe).direct) host(fe).closeMenu();
    else fe.gotoScreen(g_pauseScreen);
}

// 0x427004: the pmover2 Yes/No boxes (code -> FCLG): 0 exit to Windows 0x11C, 1 quit match 0x111 (0x113 when the
// language byte 0x63302B == 5), 3 restart 0x116, 4 restart drill 0x118, 5 restart training 0x119; 2 shows nothing.
// SM_DIALOG_RETURN: the exe's dialog value 1 (BTN1, "Yes") arrives as the port's closePopup result 0.
bool yes(const ScreenMsg& m) { return m.param1 == 0; }

void confirm(FrontEnd& fe, int code) {
    static constexpr int kText[6] = {0x11C, 0x111, 0, 0x116, 0x118, 0x119};
    if (code == 2) return;
    int id = kText[code];
    if (code == 1 && fe.game().options[gameplay::opt::Language] == 5) id = 0x113;
    fe.messageBox(fclg(fe, id), 1, 0, {}, "PMOVER2", code);
}

// 0x426588: pmpausg / pmpostg / pmquit / pmexit / pmpaust / pmpostt.
bool pause(FrontEnd& fe, const ScreenMsg& m) {
    MatchHost& h = host(fe);
    switch (m.id) {
    case SM_INIT: {
        const std::string name = fe.currentName();
        if (name == "PMQUIT") header(fe), confirm(fe, 1);
        else if (name == "PMEXIT") header(fe), confirm(fe, 0);
        else { // 0x426984: a client of a network game may not restart
            header(fe);
            if (h.network() && !h.server()) {
                if (gameMode(fe) == 1) fe.screen().enable("RSTT", false), fe.screen().enable("RSTS", false);
                else fe.screen().enable("REST", false);
            }
        }
        return true;
    }
    case SM_DIALOG_RETURN:
        if (yes(m)) { // jump table 0x426570 on the dialog code
            switch (fe.dialogCode()) {
            case 0: h.request(4), h.closeMenu(); break; // 0x41B688 (network: 0x42B1EC(1) hang-up)
            case 1: h.request(3), h.closeMenu(); break; // 0x41B694 (network: 0x42B1EC(0))
            case 3: case 4: h.drillStarted = 0, h.request(7), h.closeMenu(); break; // 0x62D4D8 = 0, 0x41B6C8
            case 5: // 0x4268CC: 0x62D4D8 = 1, restart the drill with the same block
                h.drillStarted = 1;
                if (!h.startTrainingDrill(h.training)) return true;
                h.closeMenu();
                break;
            default: break;
            }
        } else if ((fe.dialogCode() == 0 && fe.currentName() == "PMEXIT") || (fe.dialogCode() == 1 && fe.currentName() == "PMQUIT"))
            h.closeMenu(); // the box was the whole screen: No resumes play
        return true;
    case SM_FORWARD: h.closeMenu(); return true;
    case SM_HOTKEY: if (m.param1 == 1) h.closeMenu(); return true;
    case SM_PROCESS_SELECTION:
        if (m.from("CONT") || m.from("RESM")) h.closeMenu();
        return true;
    case SM_GOTO_SCREEN:
        if (m.from("CONT")) h.request(2);
        else if (m.from("MATC")) fe.gotoScreen("PMMATCH");
        else if (m.from("CTRL")) fe.gotoScreen("PMCNTRL");
        else if (m.from("CAMS")) fe.gotoScreen("PMCAMERA");
        else if (m.from("OPTN")) fe.gotoScreen("PMOPTION");
        else if (m.from("TMAN")) fe.gotoScreen("PMTEAM1");
        else if (m.from("INST")) h.startReplay(); // 0x43D5F8(3) + pmreplay (the app's replay screen)
        else if (m.from("EXIT")) confirm(fe, 0);
        else if (m.from("QUIT")) confirm(fe, 1);
        else if (m.from("REST")) confirm(fe, 3);
        else if (m.from("RSTT")) confirm(fe, 4);
        else if (m.from("RSTS")) confirm(fe, 5);
        else return false;
        return true;
    default: return false;
    }
}

// 0x427B4C: back from a statistics screen to the pause menu (pmpostg once the match is over; by phase 0x65F22C
// 0xC..0x12: 0xC / 0xE pmpausg, 0xF..0x12 pmpostg, 0xD and other phases pmpausg through 0x4270C4).
void toPauseMenu(FrontEnd& fe) {
    const auto& ms = world(fe).match;
    host(fe).menuMode = 2;
    const int ph = ms.phase - 0xC;
    if ((ms.status & 0x10) || (ph >= 3 && ph <= 6)) g_pauseScreen = "PMPOSTG", fe.gotoScreen(g_pauseScreen);
    else if (ph == 0 || ph == 2) g_pauseScreen = "PMPAUSG", fe.gotoScreen(g_pauseScreen);
    else g_pauseScreen = "PMPAUSG", back(fe);
}

// 0x427BF4: pmfull / pmhalf / pmmatch statistics: TX01..TX05 home, TX06..TX10 away (shots = goals + wide, goals,
// corners, offsides, cards: team block 0x65E1F0 + t*0x60C), PER1..PER3 possession by third (0x65E21C.. + team 1
// mirrored) in percent, PER2 taking the rounding rest. pmmatch disables BUT4.
std::uint32_t g_halfDeadline = 0; // 0x57D748
void matchStats(FrontEnd& fe) {
    Screen& s = fe.screen();
    header(fe);
    if (fe.currentName() == "PMMATCH") s.enable("BUT4", false);
    const auto& st = world(fe).match.stats;
    auto put = [&](const char* o, int v) { if (s.find(o) >= 0) s.setText(o, std::to_string(v)); };
    for (int t = 0; t < 2; ++t) {
        const int b = t * 5;
        put(std::format("TX{:02d}", b + 1).c_str(), st[t].goals + st[t].shotsWide);
        put(std::format("TX{:02d}", b + 2).c_str(), st[t].goals);
        put(std::format("TX{:02d}", b + 3).c_str(), st[t].corners);
        put(std::format("TX{:02d}", b + 4).c_str(), st[t].offsides);
        put(std::format("TX{:02d}", b + 5).c_str(), st[t].cards);
    }
    const auto& tm = world(fe).teams;
    int a = tm[0].possessionThird[2] + tm[1].possessionThird[0], mid = tm[0].possessionThird[1] + tm[1].possessionThird[1],
        c = tm[0].possessionThird[0] + tm[1].possessionThird[2];
    const int total = a + mid + c;
    if (total == 0) mid = 100;
    else {
        a = a * 100 / total, mid = mid * 100 / total, c = c * 100 / total;
        mid += 100 - (a + mid + c);
    }
    auto pct = [&](const char* o, int v) { if (s.find(o) >= 0) s.setText(o, std::format("{}%", v)); };
    pct("PER1", a), pct("PER2", mid), pct("PER3", c);
}

// 0x4279B0: pmfull / pmhalf / pmmatch.
bool matchScreen(FrontEnd& fe, const ScreenMsg& m) {
    switch (m.id) {
    case SM_INIT: matchStats(fe), g_halfDeadline = fe.clock() + 0x2710; return true; // 100 s
    case SM_TICK: // pmfull / pmhalf go back to the pause menu after 100 s
        if (fe.currentName() != "PMMATCH" && fe.clock() > g_halfDeadline) toPauseMenu(fe);
        return false;
    case SM_FORWARD: toPauseMenu(fe); return true;
    case SM_HOTKEY: if (m.param1 == 1) toPauseMenu(fe); return true;
    case SM_PROCESS_SELECTION: return true;
    case SM_GOTO_SCREEN: // jump table 0x4279A0
        if (m.from("BUT1")) back(fe);
        else if (m.from("BUT2")) fe.gotoScreen("PMBOKSUM");
        else if (m.from("BUT3")) fe.gotoScreen("PMSCORE");
        else if (m.from("BUT4")) fe.gotoScreen("PMMATCH");
        return true;
    default: return false;
    }
}

// 0x42784C: event seconds -> match clock seconds (45-minute halves, 15-minute extra-time periods over the period
// lengths 0x4278CC: the current period 0x65F1C0, earlier ones 0x65DFBC + i*16).
int clockSeconds(const sim::World& w, int t) {
    auto dur = [&](int i) { return i == w.match.periodIndex ? w.match.durationSec : w.match.periods[i].durationSec; };
    int c = 0, b = dur(0);
    if (t > b) {
        int e = 0;
        do {
            if (b == 0) return 0;
            e = dur(c), b = e, t -= e, ++c;
        } while (t > e && c < 6);
    }
    int r = (c < 2 ? t * 2700 : t * 900) / std::max(b, 1);
    static constexpr int kAdd[4] = {0, 2700, 5400, 6300};
    return r + (c < 4 ? kAdd[c] : 0);
}

int g_bookTop = 0; // 0x57D744
// 0x4278E4: card icons CRD1..CRD9 next to the visible booking rows: shown with 'RCRD' / 'YCRD' (cardLog bit 1).
void cardIcons(FrontEnd& fe) {
    Screen& s = fe.screen();
    const auto& ms = world(fe).match;
    for (int i = 0; i < 9; ++i) {
        const std::string o = std::format("CRD{}", i + 1);
        const int e = g_bookTop + i;
        if (e < ms.cardCount && e < 0x14) {
            s.show(o, true);
            s.setShapeName(o, (ms.cardLog[e] & 2) ? "RCRD" : "YCRD");
        } else s.show(o, false);
    }
}

// 0x42723C: pmscore (goal log 0x65E06C) / pmboksum (card log 0x65E1AC) lists TAB1 time, TAB2 player, TAB3 team,
// TAB4 goal note.
void eventLists(FrontEnd& fe) {
    Screen& s = fe.screen();
    g_bookTop = 0;
    header(fe);
    const bool book = fe.currentName() == "PMBOKSUM";
    s.enable(book ? "BUT2" : "BUT3", false);
    for (const char* t : {"TAB1", "TAB2", "TAB3", "TAB4"})
        if (s.find(t) >= 0) s.list(t).reset();
    if (s.find("TAB2") >= 0) s.list("TAB2").format = "w80 al c7 {%s}";
    const auto& w = world(fe);
    const auto& ms = w.match;
    auto add = [&](const char* t, std::string v) { if (s.find(t) >= 0) s.list(t).add({std::move(v)}); };
    auto clock = [&](int sec) { const int g = clockSeconds(w, sec); return std::format("{:02d}:{:02d}", g / 60, g % 60); };
    if (book) {
        cardIcons(fe);
        const int n = std::min({ms.cardCount, 0x63, 0x14});
        for (int i = 0; i < n; ++i) {
            const std::uint32_t e = ms.cardLog[i];
            const int side = int(e & 1);
            add("TAB1", clock(int(e >> 16)));
            add("TAB2", host(fe).playerName(side, int(e >> 8 & 0xFF)));
            add("TAB3", sideName(fe, side, 0x14));
        }
        return;
    }
    const int n = std::min({ms.goalCount, 0x63, 0x50});
    for (int i = 0; i < n; ++i) {
        const std::uint32_t e = ms.goalLog[i];
        const std::uint8_t f = std::uint8_t(e);
        if ((f & 8) && (f & 2)) continue; // shoot-out miss
        add("TAB1", (f & 8) ? std::string(" ") : clock(int(e >> 16)));
        int side = f & 1;
        add("TAB2", host(fe).playerName(side, int(e >> 8 & 0xFF)));
        std::string note;
        if (!(f & 8) && (f & 2)) note = fclg(fe, 0xA3C), side ^= 1; // own goal: credited to the other side
        else if (!(f & 8) && (f & 4)) note = fclg(fe, 0x63);       // penalty
        add("TAB4", note);
        add("TAB3", sideName(fe, side, 0x14));
    }
}

// 0x427124: pmscore / pmboksum.
bool eventScreen(FrontEnd& fe, const ScreenMsg& m) {
    switch (m.id) {
    case SM_INIT: eventLists(fe); return true;
    case SM_HOTKEY: if (m.param1 == 1) g_pauseScreen = "PMPAUSG", fe.gotoScreen("PMPAUSG"); return true;
    case SM_PROCESS_SELECTION:
        if (m.from("UAR1") || m.from("DAR1")) g_bookTop = fe.screen().list("TAB1").top, cardIcons(fe); // OMLIST_GETTOPLINE 0x81
        return true;
    case SM_GOTO_SCREEN:
        if (m.from("BUT1")) back(fe);
        else if (m.from("BUT2")) fe.gotoScreen("PMBOKSUM");
        else if (m.from("BUT3")) fe.gotoScreen("PMSCORE");
        else if (m.from("BUT4")) fe.gotoScreen("PMMATCH");
        return true;
    default: return false;
    }
}

// 0x42C650: pmtie (drawn friendly at the end of normal time): GOLD extra time (pmhalf), PENT straight to the shoot-out
// (0x40A648: next period 0x5AAB98 = 4), TIEG end as a draw (phase 0x65F22C = 0xF, status |= 0x10, pmfull).
bool tie(FrontEnd& fe, const ScreenMsg& m) {
    if (m.id == SM_INIT) return header(fe), true;
    if (m.id != SM_GOTO_SCREEN) return false;
    auto& w = world(fe);
    if (m.from("GOLD")) g_pauseScreen = "PMHALF";
    else if (m.from("PENT")) w.match.nextPeriod = 4, g_pauseScreen = "PMHALF";
    else if (m.from("TIEG")) w.match.phase = 0xF, w.match.status |= 0x10, g_pauseScreen = "PMFULL";
    else return false;
    fe.gotoScreen(g_pauseScreen);
    return true;
}

// 0x4280C4: pmgold (golden goal target before kick-off): LIN2 = "1".."10", cursor on 0x57D74C - 1.
int g_goldTarget = 1; // 0x57D74C
void goldRead(FrontEnd& fe) { // 0x4283E4: OMLIST_GETSELECTED + OMLIST_GETITEM -> atoi
    auto& l = fe.screen().list("LIN2");
    if (l.selected >= 0 && l.selected < l.size()) g_goldTarget = std::atoi(l.items[std::size_t(l.selected)][0].c_str());
}
void goldCommit(FrontEnd& fe) { // 0x4281CF: 0x65EEF0 = target, 0x4379AC, close the menu, 0x46B0BC, 0x46B7F4
    goldRead(fe);
    host(fe).setGoldenGoalTarget(g_goldTarget);
    host(fe).closeMenu();
}
bool gold(FrontEnd& fe, const ScreenMsg& m) {
    switch (m.id) {
    case SM_INIT: { // 0x4281FC
        g_goldTarget = 1;
        auto& l = fe.screen().list("LIN2");
        l.reset();
        for (int i = 0; i < 10; ++i) l.add({std::to_string(i + 1)});
        l.selected = g_goldTarget - 1; // OMLIST_SETITEMVISIBLE 0x74
        header(fe);
        return true;
    }
    case SM_DIALOG_RETURN:
        if (yes(m) && fe.dialogCode() == 1) host(fe).request(2); // 0x41B6F8
        return true;
    case SM_HOTKEY: if (m.param1 == 1) goldCommit(fe); return true;
    case SM_GOTO_SCREEN: // jump table 0x4280B4
        if (m.from("BUT1")) confirm(fe, 1);
        else if (m.from("BUT2")) goldCommit(fe);
        else if (m.from("BUT3")) host(fe).request(2), host(fe).closeMenu();
        else if (m.from("BUT4")) goldRead(fe), fe.gotoScreen("PMOPTION");
        return true;
    default: return false;
    }
}

// 0x428A1C: SUBT = the drill name by type 0x62BA78 (table 0x428A0C: 0x27B, 0x3DA, 0x994, 0x6D8).
void drillTitle(FrontEnd& fe) {
    static constexpr int kName[4] = {0x27B, 0x3DA, 0x994, 0x6D8};
    const int t = host(fe).training.type;
    if (fe.screen().find("SUBT") >= 0 && t >= 0 && t < 4) fe.screen().setTextId("SUBT", kName[t]);
}

// 0x42880C: split an objective into at most four lines of up to 32 characters, breaking at the last `brk` character
// at or before column 32 (the first 32 characters when there is none); lines 2..3 end at the last space before 33
// more characters, the fourth takes the rest.
std::array<std::string, 4> wrapObjective(std::string_view t, char brk) {
    std::array<std::string, 4> out;
    if (t.size() < 0x21) return out[0] = std::string(t), out;
    int cut = 0x20;
    while (cut > 0 && t[std::size_t(cut)] != brk) --cut;
    const int len0 = cut == 0 ? 0x20 : cut; // ebp: line length; the break character itself is skipped
    out[0] = std::string(t.substr(0, std::size_t(len0)));
    std::size_t pos = std::size_t(cut + 1), rest = t.size() - pos;
    for (int line = 1; line < 4; ++line) {
        if (line == 3 || rest < 0x21) {
            out[std::size_t(line)] = std::string(t.substr(std::min(pos, t.size())));
            break;
        }
        std::size_t end = pos + 0x21;
        while (end > pos && t[end] != ' ') --end;
        if (end == pos) end = pos + 0x21;
        out[std::size_t(line)] = std::string(t.substr(pos, end - pos));
        rest -= end - pos, pos = end;
    }
    return out;
}

// 0x4285A4: objective texts. pmobjec1: ATK1..4 = FCLG 0x136 wrapped at ':', DEF1..4 = FCLG 0x2D1 wrapped at ':';
// pmobjec2: ATK1..3 = drill 2 FCLG 0x40C / drill 3 0x68B wrapped at ' '.
void objectives(FrontEnd& fe) {
    Screen& s = fe.screen();
    auto fill = [&](const char* prefix, int count, const std::array<std::string, 4>& l) {
        for (int i = 0; i < count; ++i)
            if (const std::string o = std::format("{}{}", prefix, i + 1); s.find(o) >= 0) s.setText(o, l[std::size_t(i)]);
    };
    if (fe.currentName() == "PMOBJEC1") {
        fill("ATK", 4, wrapObjective(fclg(fe, 0x136), ':'));
        fill("DEF", 4, wrapObjective(fclg(fe, 0x2D1), ':'));
    } else {
        const int t = host(fe).training.type;
        // types 0 / 1 keep whatever ECX held (0x42874A) — never reached: drills 0 and 1 go to pmobjec1.
        fill("ATK", 3, wrapObjective(t == 3 ? fclg(fe, 0x68B) : t == 2 ? fclg(fe, 0x40C) : std::string(), ' '));
    }
    header(fe);
    drillTitle(fe);
}

// 0x428464: pmobjec1 / pmobjec2.
bool objective(FrontEnd& fe, const ScreenMsg& m) {
    MatchHost& h = host(fe);
    switch (m.id) {
    case SM_INIT: objectives(fe); return true;
    case SM_DIALOG_RETURN:
        if (yes(m) && fe.dialogCode() == 1) h.request(2), h.closeMenu();
        return true;
    case SM_HOTKEY: if (m.param1 == 1) h.closeMenu(); return true;
    case SM_GOTO_SCREEN: // jump table 0x428454
        if (m.from("BUT1")) { // 0x4284F0: close, 0x62D4D8 = 1, 0x46D420 + 0x46D570, 0x4114E0(0)
            h.drillStarted = 1;
            if (h.startTrainingDrill(h.training)) h.closeMenu();
        } else if (m.from("BUT2")) fe.gotoScreen(h.training.type == 3 ? "PMSCENE" : "PMNUMBER");
        else if (m.from("BUT3")) confirm(fe, 1);
        else if (m.from("BUT4")) fe.gotoScreen("PMOPTION");
        return true;
    default: return false;
    }
}

// 0x428CA4: default player counts for the chosen drill from the humans per side (0x4663F4).
void drillDefaults(FrontEnd& fe) {
    MatchHost& h = host(fe);
    TrainingBlock& b = h.training;
    const int a = h.humans(0), d = h.humans(1);
    switch (b.type) {
    case 0: case 1: b.minAttackers = std::max(a, 2), b.minDefenders = std::max(d, 1); break;
    case 2:
        if (a != 0 && d == 0) b.minAttackers = a, b.minDefenders = 1;
        else if (a == 0 && d != 0) b.minAttackers = 1, b.minDefenders = d;
        else if (d >= 1) b.minAttackers = d, b.minDefenders = d;
        else b.minAttackers = 1, b.minDefenders = d;
        break;
    case 3: b.defenders = 1, b.keeper = 0, b.keeper2 = 1, b.attackers = 1; break; // 0x428D07 (EBX ^= EAX: 0)
    default: break;
    }
}

// 0x428AE8: pmscene (drill select).
bool scene(FrontEnd& fe, const ScreenMsg& m) {
    MatchHost& h = host(fe);
    switch (m.id) {
    case SM_INIT: header(fe); return true;
    case SM_DIALOG_RETURN:
        if (yes(m) && (fe.dialogCode() == 1 || fe.dialogCode() == 2)) h.request(2), h.closeMenu();
        return true;
    case SM_HOTKEY: if (m.param1 == 1) confirm(fe, 2); return true;
    case SM_GOTO_SCREEN: { // 0x428B6C: LIN1 penalties (3), LIN2 free kicks (1), LIN3 corners (0), LIN4 training match (2)
        int t = m.from("LIN1") ? 3 : m.from("LIN2") ? 1 : m.from("LIN3") ? 0 : m.from("LIN4") ? 2 : -1;
        if (t >= 0) {
            h.training.type = t;
            drillDefaults(fe);
            fe.gotoScreen(t == 3 ? "PMOBJEC2" : "PMNUMBER");
        } else if (m.from("BUT1")) confirm(fe, 1);
        else if (m.from("BUT2")) fe.gotoScreen("PMOPTION");
        return true;
    }
    default: return false;
    }
}

// 0x42AB04 / 0x42AD20: pmnumber lists SWI1 attackers ("%d" min..10), SWI2 defenders, SWI3 keeper (FCLG 0x67E / 0x679).
int g_numA = 0, g_numD = 0, g_numK = 0; // 0x57D884 / 0x57D888 / 0x57D88C
void numberRead(FrontEnd& fe) {
    Screen& s = fe.screen();
    auto num = [&](const char* o) { auto& l = s.list(o); return l.selected >= 0 && l.selected < l.size() ? std::atoi(l.items[std::size_t(l.selected)][0].c_str()) : 0; };
    g_numA = num("SWI1"), g_numD = num("SWI2"), g_numK = s.list("SWI3").selected == 0 ? 1 : 0;
}
bool number(FrontEnd& fe, const ScreenMsg& m) {
    MatchHost& h = host(fe);
    switch (m.id) {
    case SM_INIT: {
        Screen& s = fe.screen();
        for (const char* o : {"SWI1", "SWI2", "SWI3"}) s.list(o).reset();
        for (int i = 0; i < 11; ++i) {
            if (i >= h.training.minAttackers) s.list("SWI1").add({std::to_string(i)});
            if (i >= h.training.minDefenders) s.list("SWI2").add({std::to_string(i)});
        }
        s.list("SWI3").add({fclg(fe, 0x67E)}), s.list("SWI3").add({fclg(fe, 0x679)});
        header(fe), drillTitle(fe), numberRead(fe);
        return true;
    }
    case SM_DIALOG_RETURN:
        if (yes(m) && fe.dialogCode() == 1) h.request(2), h.closeMenu();
        return true;
    case SM_HOTKEY: if (m.param1 == 1) fe.gotoScreen("PMSCENE"); return true;
    case SM_PROCESS_SELECTION:
        for (const char* o : {"LAR1", "LAR2", "LAR3", "RAR1", "RAR2", "RAR3"})
            if (m.from(o)) numberRead(fe);
        return true;
    case SM_GOTO_SCREEN: // jump table 0x42A94C
        if (m.from("BUT1")) confirm(fe, 1);
        else if (m.from("BUT2")) { // 0x42AA9E
            numberRead(fe);
            h.training.attackers = g_numA, h.training.defenders = g_numD, h.training.keeper = h.training.keeper2 = g_numK;
            fe.gotoScreen(h.training.type < 2 ? "PMOBJEC1" : "PMOBJEC2"); // table 0x42A95C
        } else if (m.from("BUT3")) fe.gotoScreen("PMSCENE");
        else if (m.from("BUT4")) fe.gotoScreen("PMOPTION");
        return true;
    default: return false;
    }
}

// 0x429924: CAM1..CAM8 enabled except the current camera 0x57B8E8; 0x42997C also disables them all on a network
// client (0x460E44(0xB) != 0x459B84(9)).
void cameraButtons(FrontEnd& fe) {
    for (int i = 0; i < 8; ++i) fe.screen().enable(std::format("CAM{}", i + 1), i != host(fe).camera());
}
bool camera(FrontEnd& fe, const ScreenMsg& m) {
    switch (m.id) {
    case SM_INIT:
        cameraButtons(fe), header(fe);
        if (host(fe).network() && !host(fe).server())
            for (int i = 0; i < 8; ++i) fe.screen().enable(std::format("CAM{}", i + 1), false);
        return true;
    case SM_HOTKEY: if (m.param1 == 1) back(fe); return true;
    case SM_GOTO_SCREEN:
        if (m.from("BUT1")) back(fe);
        for (int i = 0; i < 8; ++i)
            if (m.from(std::format("CAM{}", i + 1))) host(fe).setCamera(i);
        if (fe.hasScreen() && fe.currentName() == "PMCAMERA") cameraButtons(fe); // 0x4039A4, 0x45A64C(0), 0x429924
        return true;
    default: return false;
    }
}

// pmover2 0x42AE14 / pmover1 0x42AE90: the MESSAGE pop-up with BTN1 / BTN2 texts FCLG 0x9FE / 0x63A (pmover1 BTN1 0x66E).
bool over(FrontEnd& fe, const ScreenMsg& m) {
    if (m.id == SM_INIT) {
        if (fe.currentName() == "PMOVER2") fe.screen().setTextId("BTN1", 0x9FE), fe.screen().setTextId("BTN2", 0x63A);
        else fe.screen().setTextId("BTN1", 0x66E);
    }
    return FrontEnd::controllers().at("MESSAGE").handler(fe, m);
}

// 0x428F04: pmsave (highlight slots 0..99, ten rows from 0x57D750 in TAB1 "%d.;%s", "Empty" FCLG 0x321).
int g_saveTop = 0, g_saveEdit = -1; // 0x57D750 / 0x57D758 (edited row)
bool g_saved = false;               // 0x57D754
std::string g_saveName;             // 0x57D75C (edited item text)
void saveRows(FrontEnd& fe) { // 0x4294BC
    auto& l = fe.screen().list("TAB1");
    const int sel = l.selected;
    l.reset();
    for (int i = 0; i < 10; ++i) {
        std::string n = host(fe).highlightName(g_saveTop + i);
        l.add({std::format("{}.", g_saveTop + i + 1), n.empty() ? fclg(fe, 0x321) : n});
    }
    l.selected = std::clamp(sel, 0, 9);
}
void saveCommit(FrontEnd& fe) { // 0x429350
    if (g_saveEdit < 0) return;
    const int slot = g_saveTop + g_saveEdit;
    g_saveEdit = -1;
    const std::string name = g_saveName.substr(0, 0x10); // 0x484ED8(.., 0x10)
    if (host(fe).saveHighlight(slot, name)) g_saved = true, fe.messageBox(fclg(fe, 0x78C), 3, 0, {}, "PMOVER1", 0);
    else fe.messageBox(fclg(fe, 0xCE), 2, 0, {}, "PMOVER1", 0);
    saveRows(fe);
}
void saveBack(FrontEnd& fe) { // 0x429490
    g_saveTop = 0, g_saveEdit = -1;
    host(fe).menuMode = 3; // 0x43D5F8(3) + pmreplay
    host(fe).replayMenu();
}
bool save(FrontEnd& fe, const ScreenMsg& m) {
    switch (m.id) {
    case SM_INIT: g_saveEdit = -1, g_saved = false, saveRows(fe), header(fe); return true; // 0x43B820, 0x42953C
    case SM_DIALOG_RETURN:
        if (yes(m)) {
            if (fe.dialogCode() == 0) saveCommit(fe);
            else if (fe.dialogCode() == 1) saveBack(fe);
        }
        return true;
    case SM_HOTKEY: // Esc ends a running edit (0x89 stop / restore), else nothing
        if (m.param1 == 1 && g_saveEdit >= 0) g_saveEdit = -1, saveRows(fe);
        return true;
    case SM_PROCESS_SELECTION:
        if (m.from("DAR1") && g_saveEdit < 0 && g_saveTop + 10 < 100) ++g_saveTop, saveRows(fe);
        else if (m.from("UAR1") && g_saveEdit < 0 && g_saveTop > 0) --g_saveTop, saveRows(fe);
        else if (m.from("TAB1") && g_saveEdit < 0) { // column 1: OMLIST_EDITITEM 0x88 on the cursor row
            auto& l = fe.screen().list("TAB1");
            g_saveEdit = l.selected;
            g_saveName = host(fe).highlightName(g_saveTop + g_saveEdit);
            l.items[std::size_t(g_saveEdit)][1] = g_saveName + "_";
        }
        return true;
    case SM_BUTTON_UP: // typing into the edited item (list edit 0x88 .. 0x89; Enter commits)
        if (g_saveEdit >= 0 && m.key && m.key < 0x100) {
            if (m.key == 0x0D) return saveCommit(fe), true;
            if (m.key == 8) { if (!g_saveName.empty()) g_saveName.pop_back(); }
            else if (m.key >= 0x20 && g_saveName.size() < 0x10) g_saveName.push_back(char(m.key));
            fe.screen().list("TAB1").items[std::size_t(g_saveEdit)][1] = g_saveName + "_";
            return true;
        }
        return false;
    case SM_GOTO_SCREEN:
        if (m.from("BUT1")) { // 0x429061
            if (g_saved) saveBack(fe);
            else fe.messageBox(fclg(fe, 0x541), 1, 0, {}, "PMOVER2", 1);
        } else if (m.from("BUT2")) { // overwrite check 0x43B9B8, else save
            if (g_saveEdit < 0) return true;
            if (!host(fe).highlightName(g_saveTop + g_saveEdit).empty()) fe.messageBox(fclg(fe, 0x66F), 1, 0, {}, "PMOVER2", 0);
            else saveCommit(fe);
        }
        return true;
    default: return false;
    }
}

// 0x42BBE4 wrappers: the in-game screens run the front-end handlers (0x45C224 = 1 inside them).
ScreenHandler feHandler(const char* screen) { return FrontEnd::controllers().at(screen).handler; }

// 0x42B928: pmcntrl -> FCONTROL 0x465E48; TM01 / TM02 = 0x437EB8(side, 0x56); IC03 closes a direct menu; SM_PURGE
// rebuilds the controller map (0x41AC2C(0), 0x4039A4, 0x466600(0x4554C0)).
bool controls(FrontEnd& fe, const ScreenMsg& m) {
    static const ScreenHandler fc = feHandler("FCONTROL");
    if (m.id == SM_PURGE) host(fe).controllersChanged();
    const bool r = fc(fe, m);
    if (m.id == SM_INIT) fe.screen().setText("TM01", sideName(fe, 0, 0x56)), fe.screen().setText("TM02", sideName(fe, 1, 0x56));
    if (m.id == SM_GOTO_SCREEN && m.from("IC03")) {
        if (host(fe).direct) host(fe).closeMenu();
        else back(fe);
        return true;
    }
    return r;
}

// 0x42BA7C: pmoption -> FOPTION 0x491F28; SM_PURGE applies (0x43AE68, handicap 0x45564C(0x65EEF8)); IC02 / IC03
// leave (0x4270C4 path through SM_FORWARD / SM_BACKWARD 0x45B590).
bool options(FrontEnd& fe, const ScreenMsg& m) {
    static const ScreenHandler fo = feHandler("FOPTION");
    if (m.id == SM_PURGE) host(fe).optionsChanged();
    // Port addition: on a graphics page IC02 only returns to the A/V rows (FOPTION's SM_BACKWARD does it).
    if (m.id == SM_GOTO_SCREEN && m.from("IC02") && optionsGraphicsPage()) return true;
    if (m.id == SM_GOTO_SCREEN && (m.from("IC02") || m.from("IC03"))) {
        fo(fe, m);
        if (fe.hasScreen() && fe.currentName() == "PMOPTION") back(fe);
        return true;
    }
    return fo(fe, m);
}

// 0x42B5F0 .. 0x42B8C0: pmteam1 / pmkickrs / pmposit / pmform1 / pmstrat / pmsubs -> TMMENU / TMKICKRS / TMPOSITN /
// TMFORMA / TMSTRATG / TMSTART (screen names through the in-game half of table 0x58654C: 0x586568..0x58657C).
bool teamScreen(FrontEnd& fe, const ScreenMsg& m, const char* feScreen) {
    static std::map<std::string, ScreenHandler> cache;
    auto& h = cache[feScreen];
    if (!h) h = feHandler(feScreen);
    const bool menu = std::string_view(feScreen) == "TMMENU";
    const bool escape = m.id == SM_HOTKEY && m.param1 == 1;
    if (menu && (escape || m.id == SM_FORWARD || m.id == SM_BACKWARD ||
                 (m.id == SM_GOTO_SCREEN && (m.from("IC03") || m.from("IC02"))))) {
        back(fe);
        return true;
    }
    if (escape) return h(fe, {.id = SM_BACKWARD});
    const bool handled = h(fe, m);
    // 0x48EC00, table 0x48DEA8: remove the loading cover once the team widgets are ready.
    if (m.id == SM_INIT)
        for (const char* layer : {"WPIC", "WAIT", "WREC"}) fe.screen().show(layer, false);
    return handled;
}

} // namespace

void registerPauseScreens(Registry& r) {
    for (const char* s : {"PMPAUSG", "PMPOSTG", "PMQUIT", "PMEXIT", "PMPAUST", "PMPOSTT"}) add(r, s, 0x426588, pause);
    for (const char* s : {"PMSCORE", "PMBOKSUM"}) add(r, s, 0x427124, eventScreen);
    for (const char* s : {"PMFULL", "PMHALF", "PMMATCH"}) add(r, s, 0x4279B0, matchScreen);
    add(r, "PMGOLD", 0x4280C4, gold);
    for (const char* s : {"PMOBJEC1", "PMOBJEC2"}) add(r, s, 0x428464, objective);
    add(r, "PMSCENE", 0x428AE8, scene);
    add(r, "PMSAVE", 0x428F04, save);
    add(r, "PMCAMERA", 0x42975C, camera);
    add(r, "PMNUMBER", 0x42A96C, number);
    for (const char* s : {"PMOVER2", "PMOVER1"}) add(r, s, s[6] == '2' ? 0x42AE14 : 0x42AE90, over);
    add(r, "PMTIE", 0x42C650, tie);
    add(r, "PMCNTRL", 0x42B928, controls);
    add(r, "PMOPTION", 0x42BA7C, options);
    static constexpr std::pair<const char*, const char*> kTeam[] = {{"PMTEAM1", "TMMENU"}, {"PMKICKRS", "TMKICKRS"}, {"PMPOSIT", "TMPOSITN"},
                                                                    {"PMFORM1", "TMFORMA"}, {"PMSTRAT", "TMSTRATG"},  {"PMSUBS", "TMSTART"}};
    static constexpr std::uint32_t kTeamHandler[] = {0x42B5F0, 0x42B720, 0x42B788, 0x42B7F0, 0x42B858, 0x42B8C0};
    for (std::size_t i = 0; i < std::size(kTeam); ++i)
        add(r, kTeam[i].first, kTeamHandler[i], [fe = kTeam[i].second](FrontEnd& f, const ScreenMsg& m) { return teamScreen(f, m, fe); });
    for (const char* s : {"PMFORMES", "PMPOSMES", "PMSTRMES", "PMKICMES", "PMSUBMES", "PMOPMESS"})
        add(r, s, 0x42BBB8, [](FrontEnd& f, const ScreenMsg& m) { return FrontEnd::controllers().at("MESSAGE").handler(f, m); });
}

// 0x43CC24 (menu reason 0x57EC84 -> screen): 1 pause (pmpaust in training), 2 / 3 half / full time (pmtie for a level
// friendly after the second half, else pmfull when the match is over, pmhalf after a period), 0x18 pmscene, 0x1C pmgold.
std::string pauseMenuScreen(const sim::World& w, int reason, MatchHost& h) {
    const int mode = w.opt.gameMode;
    switch (reason) {
    case 1: h.menuMode = 2; return g_pauseScreen = mode == 1 ? "PMPAUST" : "PMPAUSG";
    case 2: case 3:
        h.menuMode = 3;
        if (w.match.periodIndex == 1 && mode == 0 && std::uint32_t(w.match.score[0]) % 100 == std::uint32_t(w.match.score[1]) % 100)
            return g_pauseScreen = "PMTIE";
        return g_pauseScreen = (w.match.status & 0x10) ? "PMFULL" : (w.match.status & 8) ? "PMHALF" : "PMFULL";
    case 0x18: h.menuMode = 2; return "PMSCENE";
    case 0x1C: h.menuMode = 2; return "PMGOLD";
    default: return {};
    }
}

} // namespace f99::ui
