// Boot / attract / Match Select controllers (FrontEndModes). Ported from FIFA99.EXE handlers, see
// docs/FRONTEND.md. FE clock = 0x45C22C (1/100 s).
#include "f99/gameplay/match_setup.hpp"
#include "f99/gameplay/team_select.hpp"
#include "f99/ui/frontend.hpp"

#include <string_view>

namespace f99::ui {

using gameplay::GameMode;

namespace {

// Video sequencing state (0x6798F8 = current video id, set by 0x4FA084).
int g_video = 0;
std::uint32_t g_t0 = 0, g_blink = 0;
bool g_blinkOn = false;

// 0x4FA084(al): select video and switch to FEVIDEO. Ids index the file table 0x57EC90 (kVideoFiles):
// 0 ealogo.mad, 1 intropc.mad, 2.. club intros (2 and 18 are ealogo again), 23 credits.mad.
void playVideo(FrontEnd& fe, int id) {
    fe.music(""); // 0x4FA087: music hook 2 (fade out)
    g_video = id;
    fe.gotoScreen("FEVIDEO");
}

// 0x4F9E44: what follows a finished/skipped video.
void videoEnded(FrontEnd& fe) {
    if (g_video == 0 || g_video == 2) return playVideo(fe, 1);
    if (g_video == 1) return fe.music("title"), fe.gotoScreen("TITLE"); // 0x4F9E30: music hook 1 (resume) then title
    switch (fe.game().mode) { // club intro before a match: mode's loading screen
    case GameMode::Friendly: fe.gotoScreen("FLOAD"); break;
    case GameMode::DreamLeague: fe.gotoScreen("ELOAD"); break;
    case GameMode::GoldenGoal: fe.gotoScreen("GLOAD"); break;
    default: break;
    }
}

// LEGALSCR 0x4FA0C0: 5 s (500 ticks) then the EA logo video; button presses are swallowed.
bool legal(FrontEnd& fe, const ScreenMsg& m) {
    switch (m.id) {
    case SM_INIT: g_t0 = fe.clock(); fe.music(""); return true; // 0x4FA108..0x4FA112
    case SM_TICK:
        if (fe.clock() - g_t0 > 500) playVideo(fe, 0);
        return true;
    case SM_BUTTON_DOWN: case SM_DIALOG_RETURN: case SM_PLAYSOUND: return true;
    default: return false;
    }
}

// FEVIDEO 0x4F9EE0 (jump table 0x4F9EAC): SM_INIT plays g_video on VIDE (0xCF, 0x4F9F0C); SM_TICK ends the video
// when OMVIDEO_GETSTATUS (0xD1) reads 0 (0x4F9FEE); SM_BUTTON_DOWN is swallowed; SM_BUTTON_UP stops it (0xD0)
// and ends it (0x4FA046). A video that cannot play reads status 0 on the first tick.
bool video(FrontEnd& fe, const ScreenMsg& m) {
    switch (m.id) {
    case SM_INIT: fe.screen().playVideo("VIDE", g_video); return true;
    case SM_TICK:
        if (!fe.screen().videoStatus("VIDE")) videoEnded(fe);
        return true;
    case SM_BUTTON_DOWN: return true;
    case SM_BUTTON_UP: fe.screen().stopVideo("VIDE"); videoEnded(fe); return true;
    default: return false;
    }
}

// TITLE 0x4FA180: "PRES" (press any button) blinks 1.0 s shown / 0.5 s hidden; any button ->
// matchsel; after 30 s (3000) attract mode: setMode(1), random demo teams (0x4AE548), fload.
bool title(FrontEnd& fe, const ScreenMsg& m) {
    switch (m.id) {
    case SM_INIT:
        g_t0 = g_blink = fe.clock();
        g_blinkOn = false;
        return true;
    case SM_TICK:
        if (fe.clock() > g_blink) {
            g_blinkOn = !g_blinkOn;
            g_blink = fe.clock() + (g_blinkOn ? 100 : 50);
            fe.screen().show("PRES", g_blinkOn);
        }
        if (fe.clock() - g_t0 > 3000) { // 0x4FA285: setMode(1), demo teams 0x4AE548, one-off 0x4AE6C4(0)
            fe.game().mode = GameMode::Demo;
            gameplay::pickDemoTeams(fe.game());
            gameplay::startOneOffMatch(fe.game());
            fe.gotoScreen("FLOAD");
        }
        return true;
    case SM_BUTTON_DOWN: return true;
    case SM_BUTTON_UP: case SM_FORWARD: case SM_BACKWARD: case SM_GOTO_SCREEN:
        fe.gotoScreen("MATCHSEL");
        return true;
    default: return false;
    }
}

// MATCHSEL 0x4EBD74. SM_PROCESS_HIGHLIGHT remembers the hilited icon (0x6794BC); SM_FORWARD acts on it,
// SM_GOTO_SCREEN on the sender. Each mode icon sets the game mode (0x44E8C4) first.
struct Choice {
    const char* object;
    int mode; // -1 = mode unchanged
    const char* screen;
};
constexpr Choice kMatchSel[] = {
    {"FRBN", 2, "FTEAM"},    {"SEBN", -1, "SEASMENU"}, {"GGBN", 4, "GTEAM"},    {"ESBN", 3, "ETEAM"},
    {"QKBN", 2, "FCONTROL"}, {"TRBN", 5, "TTEAM"},     {"OPBN", -1, "FOPTION"}, {"PEBN", -1, "PLYREDIT"},
    {"TEBN", -1, "TEAMEDIT"}, {"IC06", -1, "LOADGAME"}, {"IC07", -1, "CREDITS"}, {"TMBN", -1, "TMMENU"},
    {"HLBN", 6, "LOADHIGH"}, {"MLBN", 7, "MLTIPLYR"},
};
int g_matchSelHilite = 0;

void matchSelGo(FrontEnd& fe, const Choice& c) {
    if (c.mode >= 0) fe.game().mode = GameMode(c.mode);
    if (c.object == std::string_view("QKBN")) { // 0x4EC313: default teams 0x4AE39C + one-off 0x4AE6C4(1)
        auto& g = fe.game();
        // 0x44E8F2 clears the per-match block's validity. Quick Start skips FSTADIUM (0x44E908, 0x43AF23).
        g.useMatchOptions = false;
        g.selection.stadium = g.options[gameplay::opt::Stadium];
        g.selection.timeOfDay = g.options[gameplay::opt::TimeOfDay];
        g.selection.weather = g.options[gameplay::opt::Weather];
        if (g.selection.sides[1].team < 0) {
            auto d = gameplay::defaultFriendlyTeams(0);
            for (int side = 0; side < 2; ++side)
                g.selection.sides[std::size_t(side)].league = int(gameplay::leagueIndex(g.data, d[0])),
                g.selection.sides[std::size_t(side)].team = int(g.data.teamIndex(d[1 + std::size_t(side)]));
        }
        gameplay::startOneOffMatch(g);
    }
    fe.gotoScreen(c.screen);
}

bool matchSel(FrontEnd& fe, const ScreenMsg& m) {
    switch (m.id) {
    case SM_INIT: // 0x4EBDB8..: mode 0, Controller Select table reset (0x4666CC), network: MLBN / HLBN / IC07 disabled
        g_matchSelHilite = 0;
        fe.game().mode = GameMode::MatchSelect;
        fe.game().selection.controllers.reset();
        if (fe.net.gameRunning) // 0x459B84(0xC) -> OM 0x33 (OM_DISABLE) to each, 0x4EC03E..0x4EC0A0
            for (const char* o : {"MLBN", "HLBN", "IC07"})
                if (fe.screen().find(o) >= 0) fe.screen().enable(o, false);
        return false; // default init
    case SM_TICK:
        // 0x4EBF61: 300 s without input -> attract (setMode(1) + EA logo video).
        if (fe.clock() - fe.lastInput() > 30000) {
            fe.game().mode = GameMode::Demo;
            playVideo(fe, 0);
        }
        return true;
    case SM_DIALOG_RETURN: // quit dialog (0x48A2C0 from IC01): button 0 = yes
        if (m.param1 == 0) fe.quit();
        return true;
    case SM_PROCESS_HIGHLIGHT:
        for (int i = 0; i < 12; ++i)
            if (m.from(kMatchSel[i].object)) g_matchSelHilite = i;
        return true;
    case SM_FORWARD:
        matchSelGo(fe, kMatchSel[g_matchSelHilite]);
        return true;
    case SM_GOTO_SCREEN:
        if (m.from("IC01")) {
            fe.messageBox(fe.game().data.string(0x11C), 1); // 0x487650: FCLG 0x11C, yes/no
            return true;
        }
        for (const auto& c : kMatchSel)
            if (m.from(c.object)) {
                matchSelGo(fe, c);
                return true;
            }
        return true;
    default: return false;
    }
}

// MESSAGE 0x487D44: BTN1 / BTN2 close the pop-up and return 0 / 1 to the screen below; a timed box (set 6) returns 2
// once the FE clock passes its deadline (SM_TICK 0x487D6E).
bool message(FrontEnd& fe, const ScreenMsg& m) {
    if (m.id == SM_TICK) {
        if (fe.messageDeadline() && fe.clock() > fe.messageDeadline()) fe.closePopup(2);
        return false;
    }
    if (m.id != SM_GOTO_SCREEN) return false;
    fe.closePopup(m.from("BTN2") ? 1 : 0);
    return true;
}

} // namespace

void registerCoreScreens(Registry& r) {
    add(r, "LEGALSCR", 0x4FA0C0, legal);
    add(r, "FEVIDEO", 0x4F9EE0, video);
    add(r, "TITLE", 0x4FA180, title);
    add(r, "MATCHSEL", 0x4EBD74, matchSel);
    add(r, "MESSAGE", 0x487D44, message);
}

} // namespace f99::ui
