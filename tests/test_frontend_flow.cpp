// Scripted front-end navigation on the original data: Match Select -> Friendly -> team select ->
// stadium -> controllers -> loading screen -> kick-off request (MatchSetup), plus the options screen.
#include "check.hpp"
#include "f99/gameplay/team_select.hpp"
#include "f99/formats/mad.hpp"
#include "f99/ui/frontend.hpp"

#include <cstdio>
#include <cstring>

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

std::vector<std::string> texts(ui::FrontEnd& fe) {
    std::vector<std::string> out;
    for (auto& c : fe.draw())
        if (auto* t = std::get_if<ui::DrawText>(&c.cmd)) out.push_back(t->text);
    return out;
}

bool hasText(ui::FrontEnd& fe, std::string_view s) {
    for (auto& t : texts(fe))
        if (t == s) return true;
    return false;
}

// Counts the sounds reaching the app per frame and the video audio events.
struct Sink : ui::AudioSink {
    std::vector<int> sounds;
    int videoStarts = 0, videoStops = 0;
    void sfx(int n) override { sounds.push_back(n); }
    void videoAudio(std::shared_ptr<const std::vector<std::uint8_t>>, const formats::SchlStream* s) override { ++(s ? videoStarts : videoStops); }
};

} // namespace

int main() {
    auto root = gameDirOrSkip();
    setenv("XDG_DATA_HOME", "/tmp/f99_test_frontend_flow", 1);
    auto game = gameplay::Game::load(root);
    ui::Resources res(root, ui::Language::English);
    Sink sink;
    ui::FrontEnd fe(res, game, &sink);
    fe.gotoScreen("MATCHSEL");
    fe.tick(20);
    CHECK(fe.currentName() == "MATCHSEL");
    {
        // Held-button repeat (0x45B860): a held FEJ_DOWN (scan 0x50) sends DOWN, its UP once clock > press + 6 + 10,
        // then (next due UP + 6 + 0x14) a repeated DOWN with its UP the frame after. MATCHSEL moves the focus on
        // OM_BUTTON_UP FEJ_DOWN: SEBN -> ESBN -> GGBN (the bottom).
        std::vector<std::uint32_t> at;
        int f = fe.screen().focus();
        const std::uint32_t c0 = fe.clock();
        fe.keyboardKey(0x50, false, false, false, false, true);
        for (int k = 0; k < 50; ++k) { // 1 s
            fe.tick(20);
            if (fe.screen().focus() != f) at.push_back(fe.clock()), f = fe.screen().focus();
        }
        fe.keyboardKeyUp(0x50);
        for (int k = 0; k < 10; ++k) fe.tick(20);
        std::printf("held FEJ_DOWN from %u: moves at", c0);
        for (auto t : at) std::printf(" %u", t);
        std::printf("\n");
        CHECK(at.size() == 2 && at[0] == c0 + 18 && at[1] == at[0] + 26 + 4);
        fe.gotoScreen("MATCHSEL");
        fe.tick(20);
    }

    // Menu sounds (0x4AE054 / 0x4AE0A8): at most one per frame; a click on FRBN (button, message FESFX on the press)
    // yields exactly one sound for that frame.
    sink.sounds.clear();
    {
        int o = fe.screen().find("FRBN");
        auto b = fe.screen().bounds(o);
        fe.pointerMove(b.x + b.w / 2, b.y + b.h / 2);
        fe.pointerDown(b.x + b.w / 2, b.y + b.h / 2);
        fe.tick(20);
        CHECK(sink.sounds.size() == 1);
        fe.pointerUp(b.x + b.w / 2, b.y + b.h / 2);
        fe.tick(20);
        CHECK(sink.sounds.size() <= 2);
        fe.gotoScreen("MATCHSEL");
        fe.tick(20);
    }

    // SM_HOTKEY default 0x4870B8: F4 jumps from the main menu straight to FTEAM; F12 asks to quit (FCLG 0x11C), No stays.
    fe.keyboardKey(0x3E, false, false, false, false);
    fe.tick(20);
    CHECK(fe.currentName() == "FTEAM");
    fe.gotoScreen("MATCHSEL");
    fe.tick(20);
    fe.keyboardKey(0x58, false, false, false, false);
    fe.tick(20);
    CHECK(fe.currentName() == "MESSAGE");
    click(fe, "BTN2");
    CHECK(fe.currentName() == "MATCHSEL" && !fe.quitRequested());

    // Keyboard (port additions): Enter confirms the hilited icon like D (FEJ_BUTC), Esc clicks the back icon IC02.
    fe.screen().setFocus(fe.screen().find("FRBN"));
    fe.keyboardKey(0x1C, false, false, false, false);
    fe.tick(20);
    CHECK(fe.currentName() == "FTEAM");
    fe.keyboardKey(0x01, false, false, false, false);
    fe.tick(20);
    CHECK(fe.currentName() == "MATCHSEL");
    // A held Enter on TITLE: the release leaves TITLE once; the held confirm's UP does not reach MATCHSEL's hilite.
    fe.gotoScreen("TITLE");
    fe.tick(20);
    fe.keyboardKey(0x1C, false, false, false, false, true);
    for (int k = 0; k < 5; ++k) fe.tick(20);
    fe.keyboardKeyUp(0x1C);
    for (int k = 0; k < 20; ++k) fe.tick(20);
    CHECK(fe.currentName() == "MATCHSEL");

    // Friendly: mode 2, team select with the English defaults (0x4AE39C: league 37, teams 215 v 203).
    click(fe, "FRBN");
    CHECK(fe.currentName() == "FTEAM");
    CHECK(game.mode == gameplay::GameMode::Friendly);
    auto d = gameplay::defaultFriendlyTeams(0);
    CHECK(game.selection.sides[0].team == int(game.data.teamIndex(d[1])));
    CHECK(game.selection.sides[1].team == int(game.data.teamIndex(d[2])));
    const std::string homeName = game.data.teamName(std::size_t(game.selection.sides[0].team));
    if (getenv("F99_DUMP")) {
        for (auto& c : fe.draw())
            if (auto* t = std::get_if<ui::DrawText>(&c.cmd)) std::printf("text: %s z=%d box=%d,%d,%d,%d argb=%08x\n", t->text.c_str(), c.z, t->box.x, t->box.y, t->box.w, t->box.h, t->argb);
    }
    CHECK(fe.screen().list("LI01").size() > 0);
    {
        // FTEAM LI01 (NUMITEMSH 50, NUMITEMSV 1, FTEAM.VIS {PC}cliprect 0,0,153,19): the window draws a second column
        // (0x512FE0), clipped to the clip rect; CURRIGHT scrolls by ITEMWIDTH so the cursor item is the visible one (0x5151EC).
        const int li = fe.screen().find("LI01");
        auto& l = fe.screen().list("LI01");
        const int sel = l.selected;
        fe.listOp(li, "OMLIST_CURRIGHT");
        const int now = fe.screen().list("LI01").selected;
        const auto b = fe.screen().bounds(li);
        int drawn = 0, clipped = 0;
        for (auto& c : fe.draw())
            if (auto* t = std::get_if<ui::DrawText>(&c.cmd); t && c.object == li) {
                ++drawn;
                clipped += t->clip && t->clip->w == 153 && t->clip->h == 19 && t->clip->x == fe.screen().layout().objects[std::size_t(li)].x;
            }
        std::printf("LI01: cursor %d -> %d, top %d sub %d stride %d, %d texts, %d clipped\n", sel, now, l.top, l.subX, l.stride(50), drawn, clipped);
        CHECK(now != sel && l.subX == 0 && l.top % l.stride(50) == now % l.stride(50) && drawn == 2 && clipped == 2);
        fe.listOp(li, "OMLIST_CURLEFT");
    }
    // Away side: next team in its league (BTR4 = right team list, next).
    int awayBefore = game.selection.sides[1].team;
    click(fe, "BTR4");
    CHECK(game.selection.sides[1].team != awayBefore && game.selection.sides[1].team >= 0);
    // Continue: stadium, next stadium row, controllers, loading -> kick-off.
    click(fe, "IC03");
    CHECK(fe.currentName() == "FSTADIUM");
    click(fe, "STA1");
    int stadium = game.selection.stadium;
    // 0x4EC637: init selects the row whose code is the home team's stadium (team +0x71); a click = next row.
    auto rows = gameplay::stadiumRows();
    int home = gameplay::homeStadiumCode(game.data, std::size_t(game.selection.sides[0].team));
    std::size_t start = 0;
    while (start < rows.size() && rows[start].code != home) ++start;
    CHECK(start < rows.size());
    CHECK(stadium == rows[(start + 1) % rows.size()].code);
    click(fe, "IC03");
    CHECK(fe.currentName() == "FCONTROL");
    fe.key(ui::FEJ_LEFT); // keyboard device: the press is latched (0x480AD4), the release reported on the next read
    fe.tick(20), fe.tick(20); // ... and SM 0x20 puts the device on the home side (0x465FA9)
    CHECK(game.selection.controllers.find(0, 0) == 0 && game.selection.controllers.entries[0][0].side == 0);
    click(fe, "IC03"); // -> FLOAD, whose first SM_TICK hands over to the match (0x4ED4BC -> 0x45C1C0)
    auto m = fe.takeMatchRequest();
    CHECK(m.has_value());
    CHECK(m->mode == 2);
    CHECK(m->teams[0] == game.selection.sides[0].team && m->teams[1] == game.selection.sides[1].team);
    CHECK(m->stadium == stadium);
    CHECK(m->sheets[0].team.id == d[1] && m->sheets[0].squad.size() >= 11);
    // 0x52D530 copies only 0x524454 players: at most the 22 match records, holding every formation-slot id.
    for (const auto& sh : m->sheets) {
        CHECK(sh.squad.size() <= 22 && sh.tactics.has_value());
        for (int s = 0; s < 17; ++s) {
            const auto* sl = sh.tactics->data() + 0xA + 8 + s * 6;
            if (!sl[0]) continue;
            auto id = std::uint16_t(sl[4] | sl[5] << 8);
            bool found = false;
            for (const auto& p : sh.squad) found = found || p.id == id;
            CHECK(found);
        }
    }
    CHECK(m->controllers.size() == 1 && m->controllers[0].side == 0 && m->controllers[0].key == 0 && m->controllers[0].devType == 1);
    CHECK(m->options.halfLengthMinutes == 4); // default options: half length index 0 (0x44E294)
    fe.tick(20);
    CHECK(fe.currentName() == "MATCHSEL");
    { // Quick Start keeps the teams but skips FSTADIUM and uses global conditions.
        game.options[gameplay::opt::Stadium] = 15;
        game.options[gameplay::opt::TimeOfDay] = 2;
        game.options[gameplay::opt::Weather] = 1;
        click(fe, "QKBN");
        CHECK(fe.currentName() == "FCONTROL");
        click(fe, "IC03");
        auto quick = fe.takeMatchRequest();
        CHECK(quick && quick->teams == m->teams);
        CHECK(quick->stadium == 15 && quick->timeOfDay == 2 && quick->weather == 1);
        CHECK(quick->options.surfaceColumn == 1);
        fe.tick(20);
        CHECK(fe.currentName() == "MATCHSEL");
    }
    { // Controller Select table (0x465F9B): same side stays, other side removes, 11 per side and 20 in total
        using C = gameplay::ControllerTable::Change;
        gameplay::ControllerTable t;
        auto w = [](int key, int dir) { return std::uint16_t(6 | key << 5 | dir << 10); };
        CHECK(t.apply(0, w(3, 8)).kind == C::Assigned && t.entries[0][0].key == 3 && t.entries[0][0].side == 0);
        CHECK(t.apply(0, w(3, 8)).kind == C::None && t.apply(0, w(3, 0)).kind == C::None);
        CHECK(t.apply(0, w(3, 4)).kind == C::Removed && t.entries[0][0].side == 2 && t.total == 0 && t.sideCount[0] == 0);
        int home = 0, away = 0;
        for (int i = 0; i < 12; ++i) home += t.apply(i / 4, w(i % 4, 8)).kind == C::Assigned;
        for (int i = 11; i < 21; ++i) away += t.apply(i / 4, w(i % 4, 4)).kind == C::Assigned;
        CHECK(home == 11 && away == 9 && t.total == 20 && t.bindings().size() == 20 && t.bindings()[11].machine == 2);
    }

    // Options: GAME tab, change offside (row 1 -> AR04 = next), forward commits into game.options.
    click(fe, "OPBN");
    CHECK(fe.currentName() == "FOPTION");
    click(fe, "GAME");
    std::uint8_t before = game.options[gameplay::opt::Offside];
    click(fe, "AR04");
    fe.send({.id = ui::SM_FORWARD});
    fe.tick(20);
    CHECK(game.options[gameplay::opt::Offside] == (before ? 0 : 1));
    CHECK(fe.currentName() == "MATCHSEL");

    // CREDITS (0x4FE7D8): first page after 12 ticks (0x4FEABC), title 4767 on FAD1, fading in over FADESPEED frames;
    // after 38 more ticks the page fades out and the next block (4705, one name) comes in.
    click(fe, "IC07");
    CHECK(fe.currentName() == "CREDITS");
    const bool video = formats::madVideoSupported();
    if (video) { // credits.mad (id 23): 160x240 drawn 2x at the VIDE position (0, 0), looped
        CHECK(fe.screen().videoStatus("VIDE") == 1);
        bool frame = false;
        for (auto& c : fe.draw())
            if (auto* im = std::get_if<ui::DrawImage>(&c.cmd); im && im->dst.w == 320 && im->dst.h == 480 && im->dst.x == 0 && im->dst.y == 0) frame = true;
        CHECK(frame);
    }
    for (int i = 0; i < 12; ++i) fe.tick(20);
    auto& fad1 = fe.screen().fade("FAD1");
    CHECK(fad1.lines.size() == 1 && fad1.lines[0] == *res.text(4767) && fad1.state == 1);
    for (int i = 0; i < 38 + 12; ++i) fe.tick(20);
    CHECK(fad1.lines[0] == *res.text(4705) && fe.screen().fade("FAD2").lines == std::vector<std::string>{"Bruce McMILLAN"});
    if (video) {
        for (int i = 0; i < 1400; ++i) fe.tick(20); // past the 26.6 s clip: REPEAT keeps it playing
        CHECK(fe.currentName() == "MATCHSEL" || fe.screen().videoStatus("VIDE") == 1);
    }
    if (fe.currentName() == "CREDITS") fe.pointerDown(100, 100), fe.pointerUp(100, 100);
    fe.tick(20);
    CHECK(fe.currentName() == "MATCHSEL");

    // Boot: LEGALSCR 5 s -> FEVIDEO ealogo (video 0, 3.1 s with its sound) -> intropc (video 1); a click ends it -> TITLE.
    fe.gotoScreen("LEGALSCR");
    for (int i = 0; i < 252; ++i) fe.tick(20);
    CHECK(fe.currentName() == "FEVIDEO");
    if (video) {
        CHECK(fe.screen().videoStatus("VIDE") == 1 && sink.videoStarts >= 1);
        bool full = false;
        for (auto& c : fe.draw())
            if (auto* im = std::get_if<ui::DrawImage>(&c.cmd); im && im->dst.w == 640 && im->dst.h == 480 && im->dst.x == 0) full = true;
        CHECK(full); // 320x240 doubled and centred (0x43DAB3)
        int starts = sink.videoStarts;
        for (int i = 0; i < 170; ++i) fe.tick(20);
        CHECK(fe.currentName() == "FEVIDEO" && sink.videoStarts == starts + 1); // intropc started with its sound
    }
    fe.pointerDown(100, 100), fe.tick(20), fe.pointerUp(100, 100), fe.tick(20);
    CHECK(fe.currentName() == "TITLE" && (!video || sink.videoStops >= 1));
    { // MESSAGE button sets 0x487B8C: 2 = BTN2 only with the default hilite; 6 = no buttons, closes itself (result 2)
        fe.messageBox("set two", 2);
        const ui::Screen& ms = fe.screen();
        CHECK(fe.currentName() == "MESSAGE" && !ms.visible(ms.find("BTN1")) && ms.visible(ms.find("BTN2")) && ms.focus() == ms.find("BTN2"));
        fe.closePopup(1);
        fe.messageBox("timed", 6, 50);
        CHECK(fe.currentName() == "MESSAGE" && !fe.screen().visible(fe.screen().find("BTN1")) && !fe.screen().visible(fe.screen().find("BTN2")));
        for (int i = 0; i < 30 && fe.currentName() == "MESSAGE"; ++i) fe.tick(20);
        CHECK(fe.currentName() == "TITLE");
    }
    std::printf("video %d, friendly %s v %s at stadium %d: ok\n", int(video), homeName.c_str(), game.data.teamName(std::size_t(m->teams[1])).c_str(), stadium);
    return 0;
}
