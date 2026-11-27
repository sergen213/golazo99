// FOPTION (0x491F28) and the save/load screens. docs/FRONTEND.md.
#include "f99/file.hpp"
#include "f99/gameplay/save.hpp"
#include "f99/gameplay/team_select.hpp"
#include "f99/ui/frontend.hpp"

#include <algorithm>
#include <format>
#include <fstream>
#include <filesystem>
#include <span>
#include <vector>

namespace f99::ui {

namespace {

namespace o = gameplay::opt;

// Row table 0x66C788 (3 tabs x 12 rows x 0x18) as built by 0x493428 for the front end (not in game, not a
// network client): option byte, row label FCLG string index, value count, value painter, flags (+0x15: 1 = step 10,
// 4 = skip language 4 unless installed). Value objects MHnn/GHnn/AHnn (prefix table 0x5866D0), labels
// TX(r+1), arrows AR(2r+1) = previous (0x493130), AR(2r+2) = next (0x493088).
enum class Paint { OnOff, HalfLength, Language, Clock, Weather, Camera, Difficulty, Referee, Subs, Speed, Volume, Slider };
struct Row {
    std::size_t off;
    int label, count;
    Paint paint;
    int flags = 0;
    const char* slider = nullptr; // rows drawn by a slider object instead of a value button
};
const std::vector<Row> kRows[3] = {
    {{o::HalfLength, 0x479, 6, Paint::HalfLength}, {o::Language, 0x515, 8, Paint::Language, 4}, {o::AutoReplay, 0x145, 2, Paint::OnOff},
     {o::Clock, 0x20A, 2, Paint::Clock}, {o::TimeDisplay, 0x96D, 2, Paint::OnOff}, {o::ScoreDisplay, 0x841, 2, Paint::OnOff},
     {o::Indicators, 0x9C9, 2, Paint::OnOff}, {o::Radar, 0x775, 2, Paint::OnOff}, {o::PlayerNumbers, 0x6F0, 2, Paint::OnOff},
     {o::Weather, 0x9E1, 6, Paint::Weather}, {o::Camera, 0x1E3, 8, Paint::Camera}, {o::Cinemas, 0x68A, 2, Paint::OnOff}},
    {{o::Difficulty, 0x2E1, 3, Paint::Difficulty}, {o::Offside, 0x67B, 2, Paint::OnOff}, {o::Injuries, 0x4B9, 2, Paint::OnOff},
     {o::RefereeRandom, 0x787, 2, Paint::Referee}, {o::RefereeStrictness, 0, 0x65, Paint::Slider, 0, "SLI2"},
     {o::Bookings, 0x196, 2, Paint::OnOff}, {o::Substitutions, 0x905, 3, Paint::Subs}, {o::Fatigue, 0x38A, 2, Paint::OnOff},
     {o::GameSpeed, 0x415, 4, Paint::Speed}, {o::KitClash, 0x4F3, 2, Paint::OnOff}},
    {{o::FieldDetail, 0x38D, 2, Paint::OnOff}, {o::StadiumDetail, 0x8E4, 2, Paint::OnOff}, {o::ScreenSize, 0x84C, 0xB, Paint::Slider, 0, "SLI1"},
     {o::MusicVolume, 0x615, 0x65, Paint::Volume, 1}, {o::CommentaryVolume, 0x20E, 0x65, Paint::Volume, 1},
     {o::GameSfxVolume, 0x411, 0x65, Paint::Volume, 1}, {o::MenuSfxVolume, 0x598, 0x65, Paint::Volume, 1}},
};
constexpr const char* kPrefix[3] = {"MH", "GH", "AH"};
constexpr const char* kTabs[3] = {"MACH", "GAME", "ADVD"};

// Value painters 0x49294C..0x49305C (OMTEXT_SETTEXTID with these FCLG string indices).
constexpr int kHalf[] = {0xB1, 0xBA, 0xBF, 0x78, 0x97, 0xB3, 0xD3};
constexpr int kLang[] = {0x2F4, 0x327, 0x3DB, 0x420, 0x4CD, 0x19C, 0x8CE, 0x912};
constexpr int kWeather[] = {0x207, 0x496, 0x776, 0x8BD, 0x8C1, 0x77A};
constexpr int kCamera[] = {0x955, 0x991, 0x8B2, 0xEA, 0x426, 0x8E2, 0x8AE, 0x17A};
constexpr int kDifficulty[] = {0x10A, 0x71D, 0x9E8};
constexpr int kSubs[] = {0xA8, 0xB5, 0x9AE};
constexpr int kSpeed[] = {0x651, 0x385, 0x386, 0x387};

gameplay::OptionsBlock g_work; // working copy 0x66CAF4
int g_tab = 0;                 // 0x66CAF0
int g_dialog = 0;              // which dialog is open: 1 = discard changes (IC02), 2 = defaults (IC18)

std::string objName(const char* prefix, int n) { return std::format("{}{:02d}", prefix, n); }

void paint(Screen& s, int tab, int r) {
    const Row& row = kRows[tab][std::size_t(r)];
    std::uint8_t v = g_work[row.off];
    std::string obj = objName(kPrefix[tab], r);
    auto pick = [&](std::span<const int> t) { s.setTextId(obj, t[std::min<std::size_t>(v, t.size() - 1)]); };
    switch (row.paint) {
    case Paint::OnOff: s.setTextId(obj, v == 1 ? 0x67E : 0x679); break;
    case Paint::HalfLength: pick(kHalf); break;
    case Paint::Language: pick(kLang); break;
    case Paint::Clock: s.setTextId(obj, v == 0 ? 0x22E : 0x689); break;
    case Paint::Weather: pick(kWeather); break;
    case Paint::Camera: pick(kCamera); break;
    case Paint::Difficulty: pick(kDifficulty); break;
    case Paint::Subs: pick(kSubs); break;
    case Paint::Speed: pick(kSpeed); break;
    case Paint::Referee: // 0x492E18: Random disables the strictness slider
        s.setTextId(obj, v ? 0x77A : 0x2D4);
        s.enable("SLI2", v == 0);
        s.setValue("SLI2", g_work[o::RefereeStrictness]);
        break;
    case Paint::Volume: // 0x492F9C
        if (v >= 100) s.setText(obj, "100%");
        else if (v == 0) s.setTextId(obj, 0x679);
        else s.setText(obj, std::format("{}{}%", char('0' + v / 10), char('0' + v % 10)));
        break;
    case Paint::Slider: s.setValue(row.slider, v); break; // 0x49305C OMSLIDE_SETVALUE
    }
}

// 0x4925F8: show the selected tab's rows, labels and arrows. 0x49285C then sends msg 0x62 (set shape set) to
// MACH/GAME/ADVD (table 0x5866DC): set 0 (front, e.g. Matchfr.fsh) for the selected tab, set 1 (back) otherwise.
void showTab(Screen& s, int tab) {
    g_tab = tab;
    for (int t = 0; t < 3; ++t) s.setShapeSet(kTabs[t], t == tab ? 0 : 1);
    for (int t = 0; t < 3; ++t)
        for (int r = 0; r < 12; ++r) s.show(objName(kPrefix[t], r), t == tab && r < int(kRows[t].size()));
    s.show("SLI1", tab == 2);
    s.show("SLI2", tab == 1);
    for (int r = 0; r < 12; ++r) {
        bool on = r < int(kRows[tab].size());
        s.show(objName("TX", r + 1), on);
        s.show(objName("AR", 2 * r + 1), on);
        s.show(objName("AR", 2 * r + 2), on);
        if (on) {
            const Row& row = kRows[tab][std::size_t(r)];
            if (row.label) s.setTextId(objName("TX", r + 1), row.label);
            else s.setText(objName("TX", r + 1), {}); // slider rows have no label
            paint(s, tab, r);
        }
    }
}

// 0x493088 (dir +1) / 0x493130 (dir -1).
void step(Screen& s, int r, int dir) {
    if (r >= int(kRows[g_tab].size())) return;
    const Row& row = kRows[g_tab][std::size_t(r)];
    if (row.count <= 0) return;
    int inc = row.flags & 1 ? 10 : 1;
    std::uint8_t& v = g_work[row.off];
    do {
        if (dir > 0) v = std::uint8_t(int(v) < row.count - 1 ? v + inc : 0);
        else v = std::uint8_t(int(std::int8_t(v)) < 1 ? row.count - 1 : v - inc);
    } while ((row.flags & 4) && v == 4); // 0x493088: value 4 (Italian) only when the installed language (0x66F8AC) is 4; the native build installs English
    paint(s, g_tab, r);
}

// 0x4931E4: sliders read back, working copy committed.
void commit(FrontEnd& fe) {
    Screen& s = fe.screen();
    g_work[o::RefereeStrictness] = std::uint8_t(s.value("SLI2"));
    g_work[o::ScreenSize] = std::uint8_t(s.value("SLI1"));
    fe.game().options = g_work;
}

bool changed(FrontEnd& fe) {
    Screen& s = fe.screen();
    auto w = g_work;
    w[o::RefereeStrictness] = std::uint8_t(s.value("SLI2"));
    w[o::ScreenSize] = std::uint8_t(s.value("SLI1"));
    return w.raw != fe.game().options.raw; // 0x493258
}

bool options(FrontEnd& fe, const ScreenMsg& m) {
    Screen& s = fe.screen();
    switch (m.id) {
    case SM_INIT: // 0x492588
        g_work = fe.game().options;
        s.setValue("SLI2", g_work[o::RefereeStrictness]);
        s.setValue("SLI1", g_work[o::ScreenSize]);
        showTab(s, 0);
        return false;
    case SM_PROCESS_SELECTION: {
        for (int t = 0; t < 3; ++t)
            if (m.from(kTabs[t])) { showTab(s, t); return true; }
        if (m.from("IC05")) { // commit + save options (0x521344 case 3: Options_save, "Options Saved")
            commit(fe);
            gameplay::saveOptions(fe.game().options);
            fe.back();
            return true;
        }
        if (m.from("IC18")) { // 0x7A2 "reset to defaults?"
            g_dialog = 2;
            fe.messageBox(fe.game().data.string(0x7A2), 1);
            return true;
        }
        if (m.senderName.size() == 4 && m.senderName.starts_with("AR")) {
            int n = std::atoi(m.senderName.c_str() + 2);
            if (n >= 1) step(s, (n - 1) / 2, n % 2 ? -1 : 1);
        }
        return true;
    }
    case SM_FORWARD:
        commit(fe);
        fe.back();
        return true;
    case SM_BACKWARD: // 0x491F28: changes -> FCLG 0x9B1 "discard changes?"
        if (changed(fe)) {
            g_dialog = 1;
            fe.messageBox(fe.game().data.string(0x9B1), 1);
        } else fe.back();
        return true;
    case SM_DIALOG_RETURN:
        if (m.param1 == 0 && g_dialog == 1) fe.back();                     // yes: drop the working copy
        if (m.param1 == 0 && g_dialog == 2) { g_work = gameplay::OptionsBlock::defaults(); showTab(s, g_tab); } // 0x44E200
        if (m.param1 == 0 && g_dialog == 3) fe.quit();
        g_dialog = 0;
        return true;
    case SM_GOTO_SCREEN:
        if (m.from("IC01")) { g_dialog = 3; fe.messageBox(fe.game().data.string(0x11C), 1); }
        return true;
    default: return false;
    }
}

// ---- LOADGAME 0x4FC964 / SAVEGAME 0x4FD0A4: 100 slots in list TEAM ("w230 al {%s} w241 ar {%s}") -----------
// Slots are native saves (gameplay/save.hpp). Painter 0x4FCC4C: RESETITEMS, GETMAXITEMS rows "%s;%s" = "Empty"
// (FCLG 0x321) | "" for a missing slot (probe 0x43B6E4 = -7; item status 4 on LOADGAME, painter EDX 0), else
// "%s %s %s" (home, FCLG 0xA3F, away; header +0 / +0x21) | competition title (header +0x42).
std::string g_saveReturn;
int g_chosen = -1; // 0x679910: the chosen row (-1 none), set to -1 by both inits (0x4FCBF8 / 0x4FD3D0)
void paintSlots(FrontEnd& fe, bool load) {
    auto& l = fe.screen().list("TEAM");
    l.reset();
    std::vector<std::array<std::string, 2>> rows(gameplay::kSaveSlots, {fe.game().data.string(0x321), std::string()});
    std::vector<bool> used(gameplay::kSaveSlots);
    // In a network game the server's list ("gamelist" transfer 0x43B67A)
    const auto list = gameplay::decodeSaveList(fe.sharedFile("gamelist", [] { return gameplay::encodeSaveList(gameplay::listSaves()); }));
    for (const auto& s : list)
        rows[std::size_t(s.slot)] = {std::format("{} {} {}", s.home, fe.game().data.string(0xA3F), s.away), s.name}, used[std::size_t(s.slot)] = true;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        l.add({rows[i][0], rows[i][1]});
        if (load && !used[i]) l.status.back() = 4;
    }
}
// TEAM SM_PROCESS_SELECTION (0x4FCB24 / 0x4FD270): the old choice loses status 2; a locked hilite unlocks and
// clears the choice; else the cursor item is chosen (status 2, OMLIST_LOCKHILITE) unless LOADGAME finds it empty.
void chooseRow(FrontEnd& fe, bool load) {
    auto& l = fe.screen().list("TEAM");
    if (g_chosen >= 0 && g_chosen < l.size()) l.status[std::size_t(g_chosen)] &= ~2u;
    if (l.lockHilite) { l.lockHilite = false, g_chosen = -1; return; }
    const int item = l.clampSelected();
    if (l.items.empty() || (load && (l.status[std::size_t(item)] & 4))) { g_chosen = -1; return; }
    g_chosen = item, l.status[std::size_t(item)] |= 2, l.lockHilite = true;
}
// SM_HOTKEY 1 (Esc, 0x4FC9C4 / 0x4FD144): drop the choice. Every hotkey is consumed.
void unchoose(FrontEnd& fe) {
    auto& l = fe.screen().list("TEAM");
    if (g_chosen >= 0 && g_chosen < l.size()) l.status[std::size_t(g_chosen)] &= ~2u;
    l.lockHilite = false, g_chosen = -1;
}
// IC06 / IC05 with a choice: OMLIST_UNLOCKHILITE, SETCURITEM to it, OM_HIDE IL06 / IL05.
void takeChoice(FrontEnd& fe, const char* label) {
    auto& l = fe.screen().list("TEAM");
    l.lockHilite = false, l.selected = g_chosen, l.clampSelected();
    if (label && fe.screen().find(label) >= 0) fe.screen().show(label, false);
}

// 0x4FCDF4: after a successful load, the table screen of the saved mode.
void enterLoaded(FrontEnd& fe) {
    auto& c = fe.game().competition;
    int kind = c.structureKind();
    switch (int(fe.game().mode)) {
    case 3: fe.gotoScreen(kind == 1 ? "ESTDPLAY" : "ESTAND"); break;
    case 8: fe.gotoScreen(kind == 1 ? "SCPKNOC" : "SCUPSTND"); break;
    case 10: fe.gotoScreen(kind == 1 || kind == 2 ? "SCPKNOC" : "SCUPSTND"); break;
    default: fe.gotoScreen("SLEASTND"); // modes 9 and 11
    }
}

bool loadGame(FrontEnd& fe, const ScreenMsg& m) {
    switch (m.id) {
    case SM_INIT: g_chosen = -1, paintSlots(fe, true); return false;
    case SM_HOTKEY:
        if (m.param1 == 1 && g_chosen >= 0) unchoose(fe);
        return true;
    case SM_PROCESS_SELECTION:
        if (m.from("TEAM")) chooseRow(fe, true);
        else if (m.from("IC06") && g_chosen >= 0) { // load the chosen slot (0x4FCDF4); failure -> FCLG 0x32E
            takeChoice(fe, "IL06");
            try {
                const int slot = g_chosen; // in a network game the server's file (0x43A279: 0x1F / 0x21)
                gameplay::readSave(fe.sharedFile("game", [slot] {
                    std::error_code ec;
                    return std::filesystem::exists(gameplay::slotPath(slot), ec) ? readFile(gameplay::slotPath(slot)) : std::vector<std::uint8_t>{};
                }), fe.game());
                if (!fe.game().competition.active()) throw std::runtime_error("no competition");
                enterLoaded(fe);
            } catch (const std::exception&) {
                g_dialog = 0, fe.messageBox(fe.game().data.string(0x32E), 0);
            }
        }
        return true;
    case SM_BACKWARD: fe.back(); return true; // 0x45B5C8
    case SM_DIALOG_RETURN: g_dialog = 0; return true;
    default: return false;
    }
}

bool saveGame(FrontEnd& fe, const ScreenMsg& m) {
    auto write = [&](int slot) { // 0x4FD428: write, then "Game Saved" (0x414) or "Error - Game cannot be saved" (0x32F)
        try {
            std::filesystem::create_directories(gameplay::savesDir());
            gameplay::writeSave(gameplay::slotPath(slot), fe.game(), gameplay::competitionTitle(fe.game()));
            paintSlots(fe, false);
            g_dialog = 0, fe.messageBox(fe.game().data.string(0x414), 0);
        } catch (const std::exception&) {
            g_dialog = 0, fe.messageBox(fe.game().data.string(0x32F), 0);
        }
    };
    switch (m.id) {
    case SM_INIT:
        if (fe.previousName() != "SAVEGAME" && fe.previousName() != "MESSAGE") g_saveReturn = fe.previousName();
        g_chosen = -1, paintSlots(fe, false);
        return false;
    case SM_HOTKEY:
        if (m.param1 == 1 && g_chosen >= 0) unchoose(fe);
        return true;
    case SM_PROCESS_SELECTION:
        if (m.from("TEAM")) chooseRow(fe, false);
        else if (m.from("IC05")) {
            if (g_chosen >= 0) { // 0x4FD1C0: missing slot -> write; occupied -> OM_HIDE IL05 and "OK to overwrite data?" (0x66F)
                takeChoice(fe, nullptr);
                if (!std::filesystem::exists(gameplay::slotPath(g_chosen))) write(g_chosen);
                else {
                    if (fe.screen().find("IL05") >= 0) fe.screen().show("IL05", false);
                    g_dialog = 4, fe.messageBox(fe.game().data.string(0x66F), 1);
                }
            } else { // 0x4FD4C0: the first missing slot, else FCLG 0x32F
                int free = -1;
                for (int s = 0; s < gameplay::kSaveSlots && free < 0; ++s)
                    if (!std::filesystem::exists(gameplay::slotPath(s))) free = s;
                if ((g_chosen = free) >= 0) write(free);
                else g_dialog = 0, fe.messageBox(fe.game().data.string(0x32F), 0);
            }
        }
        return true;
    case SM_BACKWARD: fe.gotoScreen(g_saveReturn); return true; // 0x45B5C8 (the screen before SAVEGAME)
    case SM_DIALOG_RETURN:
        if (g_dialog == 4 && m.param1 == 0) { g_dialog = 0; write(g_chosen); return true; }
        g_dialog = 0;
        return true;
    default: return false;
    }
}

// ---- LOADHIGH 0x4FE2D4: saved replay highlights. 0x4FE574 fills HIGH with OMLIST_GETMAXITEMS rows (list default
// NUMITEMSH*NUMITEMSV = 1*128, 0x511924/0x51192D/0x511FF0): rows 0..99 with a reel (0x43B9B8 -> 0x43B8E4: file
// user\replay%02d.sav with 'FIFA' at +0x1C) show its name (header +4, "%s" 0x575A60), the rest "Empty" (FCLG 0x321)
// with item status 4. IC06 / selection (0x4FE648): the reel must load (0x436788, CRC); else FCLG 0x33C. Then
// side league ids +0x14/+0x16 (0x48D690 -> 0x66C64E[side]), teams +0x18/+0x1A (0x48D630), one-off competition 0x4AE6C4,
// mode byte +0x10 -> 0x63302B, and the mode's loading screen (3 eload 0x575A64, 8..11 sload 0x575A6C, else fload
// 0x575A74), whose match request carries the slot (0x679920).
bool loadHigh(FrontEnd& fe, const ScreenMsg& m) {
    auto& g = fe.game();
    if (m.id == SM_INIT) {
        auto& l = fe.screen().list("HIGH");
        l.reset();
        for (int i = 0; i < 128; ++i) {
            auto h = i < gameplay::kHighlightSlots ? gameplay::highlightHeader(i, false) : std::nullopt;
            if (h) {
                const char* name = reinterpret_cast<const char*>(h->data() + 1);
                l.add({std::string(name, std::find(name, name + 12, '\0') - name)});
            } else l.add({g.data.string(0x321)}), l.status.back() = 4;
        }
        return false;
    }
    if ((m.id == SM_GOTO_SCREEN && m.from("IC06")) || (m.id == SM_PROCESS_SELECTION && m.from("HIGH"))) {
        int slot = fe.screen().list("HIGH").selected;
        auto h = slot < gameplay::kHighlightSlots ? gameplay::highlightHeader(slot, true) : std::nullopt;
        auto home = h ? g.data.teamIndex(std::uint16_t((*h)[6])) : std::size_t(-1), away = h ? g.data.teamIndex(std::uint16_t((*h)[6] >> 16)) : std::size_t(-1);
        if (home == std::size_t(-1) || away == std::size_t(-1)) { fe.messageBox(g.data.string(0x33C), 1); return true; }
        g.selection.sides[0].matchTeam = int(home), g.selection.sides[1].matchTeam = int(away); // 0x4FE6B5 / 0x4FE6C8: 0x48D630
        for (int s = 0; s < 2; ++s) // 0x4FE681 / 0x4FE694: 0x48D690 -> 0x66C64E[side], the raw id
            g.selection.sides[std::size_t(s)].matchLeague = int(std::uint16_t((*h)[5] >> (16 * s)));
        gameplay::startOneOffMatch(g);
        std::uint8_t mode = std::uint8_t((*h)[4]);
        g.mode = gameplay::GameMode(mode), g.highlightSlot = slot;
        fe.gotoScreen(mode == 3 ? "ELOAD" : mode >= 8 && mode <= 11 ? "SLOAD" : "FLOAD");
        return true;
    }
    if (m.id == SM_BACKWARD || ((m.id == SM_GOTO_SCREEN || m.id == SM_PROCESS_SELECTION) && m.from("IC03"))) { fe.gotoScreen("MATCHSEL"); return true; }
    return false;
}

// ---- CREDITS 0x4FE7D8: credits.txt (0x4FEDF8) shown one block at a time on the fade texts FAD1 (block title)
// and FAD2 (up to 10 names), paced by 0x4FEABC; VIDE plays video 23 behind it (0xCF/0xD1/0xD0).
struct CreditBlock {
    int id = 0;                     // layout textID of the title (0x48D4C0 -> FCLG)
    std::vector<std::string> lines; // +4.. ([+0x194] = count)
};
std::vector<CreditBlock> g_credits;
int g_crBlock = -1, g_crLeft = 0, g_crCounter = 0, g_crState = 2; // 0x679B5C, 0x679B40, 0x679928, 0x679B65
bool g_crEnded = false, g_crNewBlock = false;                     // 0x679B44, 0x679B64
std::uint32_t g_crEnd = 0;                                         // 0x679B3C

// 0x4FEDF8: fields split on '\t' / '\n' (0x4FF048, separators 0x575A94); per line field 0 = title id (non-zero
// starts a block), field 1 = English title (unused), field 2 = one name of the current block.
void loadCredits(FrontEnd& fe) {
    g_credits.clear();
    std::ifstream in(fe.resources().gameRoot() / "DATA/FEART/CREDITS.TXT", std::ios::binary);
    std::string all((std::istreambuf_iterator<char>(in)), {}), tok;
    int field = 0;
    auto flush = [&] {
        if (field == 0 && std::atoi(tok.c_str()) != 0) g_credits.push_back({std::atoi(tok.c_str()), {}});
        if (field == 2 && !g_credits.empty()) {
            if (!tok.empty() && tok.back() == '\r') tok.pop_back(); // CR is not a separator; the line ends at '\n'
            g_credits.back().lines.push_back(tok.substr(0, 0xB4));
        }
        tok.clear(), field = (field + 1) % 3;
    };
    for (char c : all) {
        if (c == '\t' || c == '\n') flush();
        else tok += c;
    }
    if (!tok.empty()) flush();
}

void creditsPage(FrontEnd& fe) { // 0x4FEBF0
    auto& title = fe.screen().fade("FAD1");
    auto& names = fe.screen().fade("FAD2");
    g_crNewBlock = false;
    if (g_crLeft < 1) {
        if (++g_crBlock >= int(g_credits.size())) { g_crEnded = true, g_crEnd = fe.clock() + 100; return; }
        g_crLeft = int(g_credits[std::size_t(g_crBlock)].lines.size());
        title.clear();
        const std::string* t = fe.resources().text(g_credits[std::size_t(g_crBlock)].id);
        title.add(t ? *t : std::string());
        g_crNewBlock = true;
    }
    const auto& lines = g_credits[std::size_t(g_crBlock)].lines;
    int first = int(lines.size()) - g_crLeft;
    names.clear();
    names.font = g_crBlock >= 0x43 && g_crBlock <= 0x46 ? 8 : 5;
    int last = std::min(first + 10, int(lines.size()));
    for (int i = first; i < last; ++i) names.add(lines[std::size_t(i)]);
    g_crLeft -= last - first;
}

bool credits(FrontEnd& fe, const ScreenMsg& m) {
    auto leave = [&] { fe.screen().stopVideo("VIDE"); fe.gotoScreen("MATCHSEL"); return true; }; // 0xD0, 0x575A84
    switch (m.id) {
    case SM_INIT:
        g_crEnded = false, g_crEnd = 0, g_crLeft = 0;
        loadCredits(fe);
        g_crCounter = 0, g_crState = 2, g_crBlock = -1;
        fe.screen().playVideo("VIDE", 0x17); // 0x4FE809 / 0x4FE86B: credits.mad, looped (REPEAT=1, id 23)
        return false;
    case SM_TICK:
        if (g_crEnded) return fe.clock() > g_crEnd ? leave() : true;
        if (++g_crCounter, g_crState == 1 && g_crCounter > 0x25) { // 0x4FEABC
            fe.screen().fade("FAD2").fadeOut(fe.screen().fadeFrames("FAD2"));
            g_crCounter = 0, g_crState = 2;
            if (g_crLeft < 1) fe.screen().fade("FAD1").fadeOut(fe.screen().fadeFrames("FAD1"));
        } else if (g_crState == 2 && g_crCounter > 0xB) {
            creditsPage(fe);
            if (!g_crEnded) {
                fe.screen().fade("FAD2").fadeIn();
                g_crCounter = 0, g_crState = 1;
                if (g_crNewBlock) fe.screen().fade("FAD1").fadeIn();
            }
        }
        return true;
    case SM_BUTTON_UP: return m.key == 0x1B || m.key == FEJ_MOUSEL ? leave() : true; // FEJ_ESC / mouse
    case SM_GOTO_SCREEN: return m.from("IC02") ? leave() : true;
    case SM_HOTKEY: case SM_HOTKEY_DOWN: case SM_HOTKEY_UP: return true;
    default: return false;
    }
}

} // namespace

void registerOptionsSaveScreens(Registry& r) {
    add(r, "CREDITS", 0x4FE7D8, credits);
    add(r, "FOPTION", 0x491F28, options);
    add(r, "LOADGAME", 0x4FC964, loadGame);
    add(r, "SAVEGAME", 0x4FD0A4, saveGame);
    add(r, "LOADHIGH", 0x4FE2D4, loadHigh);
}

} // namespace f99::ui
