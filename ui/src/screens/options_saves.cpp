// FOPTION (0x491F28) and the save/load screens. docs/FRONTEND.md.
#include "f99/gameplay/save.hpp"
#include "f99/ui/frontend.hpp"

#include <format>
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

// 0x4925F8: show the selected tab's rows, labels and arrows.
void showTab(Screen& s, int tab) {
    g_tab = tab;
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
            fe.messageBox(fe.game().data.string(0x7A2), 2);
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
            fe.messageBox(fe.game().data.string(0x9B1), 2);
        } else fe.back();
        return true;
    case SM_DIALOG_RETURN:
        if (m.param1 == 0 && g_dialog == 1) fe.back();                     // yes: drop the working copy
        if (m.param1 == 0 && g_dialog == 2) { g_work = gameplay::OptionsBlock::defaults(); showTab(s, g_tab); } // 0x44E200
        if (m.param1 == 0 && g_dialog == 3) fe.quit();
        g_dialog = 0;
        return true;
    case SM_GOTO_SCREEN:
        if (m.from("IC01")) { g_dialog = 3; fe.messageBox(fe.game().data.string(0x11C), 2); }
        return true;
    default: return false;
    }
}

} // namespace

void registerOptionsSaveScreens(Registry& r) { add(r, "FOPTION", 0x491F28, options); }

} // namespace f99::ui
