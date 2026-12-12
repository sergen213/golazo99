// FrontEnd runtime: screen stack + the LAY/INC/VIS message system (EXE object dispatcher 0x488104 grammar,
// screen switch 0x45B618, MESSAGE pop-up 0x487710 / handler 0x487D44). See docs/FRONTEND.md.
#include "f99/ui/frontend.hpp"

#include "f99/file.hpp"
#include "f99/log.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cctype>
#include <charconv>
#include <chrono>
#include <thread>

using f99::formats::iequals;
using f99::formats::LayoutMessage;
using f99::formats::LayoutObjectType;

namespace f99::ui {

namespace {

std::string upper(std::string_view s) {
    std::string r(s);
    for (char& c : r) c = char(std::toupper(static_cast<unsigned char>(c)));
    return r;
}

int toInt(std::string_view s, int fallback = 0) {
    int v = fallback;
    while (!s.empty() && s.front() == ' ') s.remove_prefix(1);
    int base = 10;
    if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s.remove_prefix(2), base = 16; // keyMask "0x0d"
    std::from_chars(s.data(), s.data() + s.size(), v, base);
    return v;
}

// FEMSG.BIN, loaded once per front end (DATA/FEART/FEMSG.BIN; 0x4EBA2C).
const formats::FemsgTable* g_femsg = nullptr;

int symbol(std::string_view name, int fallback = -1) {
    if (name.empty()) return fallback;
    if (std::isdigit(static_cast<unsigned char>(name.front())) || name.front() == '-') return toInt(name, fallback);
    if (g_femsg)
        if (auto v = g_femsg->value(name)) return *v;
    return fallback;
}

// keyMask field (0x488A68 parses an optional '-' prefix, a FEMSG symbol or an integer). The dispatcher 0x488B34
// compares it with the input word for equality (`cmp ebp,[msg+0xC]`); mask 0 matches the input 0 only, which is
// what the OM_HILITE / OM_SWITCHMODE / SM_* triggers carry. No retail layout uses the '-' prefix.
bool keyMatches(std::string_view mask, std::uint32_t key) {
    std::uint32_t m = fejBit(mask); // FEJ_* bits; key codes (FEJ_KEYR 0x4D00, FEJ_CR ...) and numbers via FEMSG / toInt
    if (m == 0) m = std::uint32_t(symbol(mask, 0));
    return m == key;
}

// Edit box (objecttype 14, class 0x50F674) key 0x50FE54: 8 deletes the character before the cursor, a printable
// character (0x20..0xFF) overwrites at the cursor and advances it while the cursor is below TEXTLENGTH; anything
// else (key words such as 0x0D / 0x4D00, FEJ bits) is left to the layout messages. The cursor lives in the
// object's value slot (edit +0x11E).
void editKey(Screen& s, int object, std::uint32_t key) {
    const auto& o = s.layout().objects[std::size_t(object)];
    std::string t = s.text(o.name);
    int cur = std::clamp(s.value(o.name), 0, int(t.size()));
    if (key == 8) {
        if (cur == 0) return;
        t.erase(std::size_t(cur - 1), 1), --cur;
    } else {
        unsigned ch = key & 0xFF;
        if (ch < 0x20 || cur >= o.intProp("TEXTLENGTH", 0)) return;
        if (cur < int(t.size())) t[std::size_t(cur)] = char(ch);
        else t.push_back(char(ch));
        ++cur;
    }
    s.setText(o.name, std::move(t));
    s.setValue(o.name, cur);
}

// flag field: 1 -> 1, 0 -> 0, anything else -> 0xFF (any input mode); see LAYOUT.md "Messages".
bool modeMatches(std::string_view flag, int mode) {
    if (flag == "0") return mode == 0;
    if (flag == "1") return mode == 1;
    return true;
}

// Keyboard device pad word of FEJ bits (Input_readKeyboard 0x42E2D0 tables: d-pad nibble << 26, buttons << 12).
std::uint32_t padOf(std::uint32_t fej) { return (fej >> 26 & 0xF) | (fej >> 12 & 0x3FF0); }
std::uint32_t fejOf(std::uint32_t pad) { return (pad & 0xF) << 26 | (pad & 0x3FF0) << 12; }

} // namespace

std::uint32_t fejBit(std::string_view name) {
    static constexpr std::pair<std::string_view, std::uint32_t> kBits[] = {
        {"FEJ_UP", FEJ_UP}, {"FEJ_DOWN", FEJ_DOWN}, {"FEJ_LEFT", FEJ_LEFT}, {"FEJ_RIGHT", FEJ_RIGHT},
        {"FEJ_BUTA", FEJ_BUTA}, {"FEJ_BUTB", FEJ_BUTB}, {"FEJ_BUTC", FEJ_BUTC}, {"FEJ_BUTX", FEJ_BUTX},
        {"FEJ_BUTY", FEJ_BUTY}, {"FEJ_BUTZ", FEJ_BUTZ}, {"FEJ_BUTL", FEJ_BUTL}, {"FEJ_BUTR", FEJ_BUTR},
        {"FEJ_SELECT", FEJ_SELECT}, {"FEJ_START", FEJ_START}, {"FEJ_MOUSEL", FEJ_MOUSEL}, {"FEJ_MOUSER", FEJ_MOUSER},
    };
    for (auto [n, b] : kBits)
        if (iequals(n, name)) return b;
    return 0;
}

void navigateReplay(Screen& screen, std::string_view direction) {
    if (screen.navigate(direction)) return;
    // Port addition: left-to-right order in PMREPLAY.LAY; Up/Down switch rows.
    static constexpr std::array<std::string_view, 9> controls{"BUT7", "BUT6", "BUT5", "BUT4", "BUT3", "BUT2", "BUT1", "LAR1", "RAR1"};
    if (screen.focus() < 0) return;
    const auto current = std::ranges::find(controls, screen.name(screen.focus()));
    if (current == controls.end()) return;
    auto index = std::size_t(current - controls.begin());
    if (direction == "FEJ_UP" && index < 7) index = 7;
    else if (direction == "FEJ_DOWN" && index >= 7) index = 2;
    else if (direction == "FEJ_LEFT" && index != 0 && index != 7) --index;
    else if (direction == "FEJ_RIGHT" && index != 6 && index != 8) ++index;
    screen.setFocus(screen.find(controls[index]));
}

KeyboardInput keyboardInput(int scan, bool shift, bool caps, bool ctrl, bool alt) {
    // 0x57E188 {scan, d-pad bit} and 0x57E130 {scan, button bit}; the device's d-pad nibble (1 up, 2 down, 4 right,
    // 8 left) and buttons (A 1 .. Space 0x100) are FEJ_UP.. << 26 and FEJ_BUTA.. << 16.
    static constexpr std::pair<int, std::uint32_t> kPad[] = {{0x48, 1}, {0x50, 2}, {0x4B, 8}, {0x4D, 4}};
    static constexpr std::pair<int, std::uint32_t> kButton[] = {{0x1E, 1},     {0x1F, 2},     {0x20, 4},     {0x11, 0x10}, {0x10, 8}, {0x12, 0x20},
                                                                {0x1D, 0x40},  {0x2A, 0x40},  {0x38, 0x80},  {0x52, 0x80}, {0x39, 0x100}};
    using Table = std::array<std::uint8_t, 0x5B>;
    static constexpr auto hex = [](std::string_view s) {
        Table t{};
        auto nib = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
        for (std::size_t i = 0; i < t.size(); ++i) t[i] = std::uint8_t(nib(s[2 * i]) << 4 | nib(s[2 * i + 1]));
        return t;
    };
    static constexpr Table kNormal = hex("001b313233343536373839302d3d080971776572747975696f705b5d0d006173646667686a6b6c3b2760005c7a786376626e6d2c2e2f002a002000bbbcbdbebfc0c1c2c3c40000c7c8c92dcbcccd2bcfd0d1d2d300000087880000");
    static constexpr Table kShift = hex("001b21402324255e262a28295f2b088f51574552545955494f507b7d0d004153444647484a4b4c3a227e007c5a584356424e4d3c3e3f0000002000d4d5d6d7d8d9dadbdcdd0000c7c8c92dcbcccd2bcfd0d1d2d3000000898a0000");
    static constexpr Table kCaps = hex("001b313233343536373839302d3d088f51574552545955494f505b5d0d004153444647484a4b4c3b2760005c5a584356424e4d2c2e2f0000002000d4d5d6d7d8d9dadbdcdd0000c7c8c92dcbcccd2bcfd0d1d2d3000000898a0000");
    static constexpr Table kCtrl = hex("001b21002324251e262a28291fb37f0911170512141915090f101b1d0d000113040607080a0b0c3b2c60001c1a180316020eb23c3e3f0000002000dedfe0e1e2e3e4e5e6e70000c7c8c92dcbcccd2bcfd0d1d2d30000008b8c0000");
    static constexpr Table kAlt = hex("001b21402324255e262a28295f2b088f909192939495969798997b7d0d009e9fa0a1a2a3a4a5a63a227e007cacadaeafb0b1b23c3e3f0000002000f8f9fafbfcfdfeff80810000c7c8c92dcbcccd2bcfd0d1d2d30000008d8e0000");
    KeyboardInput k;
    for (auto [s, b] : kPad)
        if (s == scan) k.fej = b << 26;
    for (auto [s, b] : kButton)
        if (s == scan) k.fej = b << 16;
    if (scan > 0 && scan < 0x5B && scan != 0x3A) { // 0x3A (Caps Lock) only toggles 0x57F604
        const Table& t = alt ? kAlt : ctrl ? kCtrl : shift ? kShift : caps ? kCaps : kNormal;
        std::uint32_t v = t[std::size_t(scan)];
        k.word = v < 0x80 ? v : (v < 0x90 ? v : v & 0x7F) << 8;
    }
    return k;
}

void add(Registry& r, std::string_view screen, std::uint32_t exeHandler, ScreenHandler h) {
    std::string key = upper(screen);
    r[key] = ControllerInfo{key, exeHandler, std::move(h)};
}

const std::map<std::string, ControllerInfo>& FrontEnd::controllers() {
    static const Registry r = [] {
        Registry reg;
        registerCoreScreens(reg);
        registerCompetitionScreens(reg);
        registerTeamManagementScreens(reg);
        registerOptionsSaveScreens(reg);
        registerMatchFlowScreens(reg);
        registerMultiplayerScreens(reg);
        registerPauseScreens(reg);
        return reg;
    }();
    return r;
}

FrontEnd::FrontEnd(Resources& res, gameplay::Game& game, AudioSink* audio, bool inGame)
    : res_(&res), game_(&game), audio_(audio), inGame_(inGame) {
    for (auto& ref : listScreens(res.gameRoot()))
        if ((ref.kind == ScreenKind::Pause) == inGame) refs_.emplace(ref.name, ref);
    static formats::FemsgTable femsg;
    if (femsg.symbols.empty()) {
        auto p = findCaseInsensitive(res.gameRoot(), "DATA/FEART/FEMSG.BIN");
        if (p.empty()) throw std::runtime_error("DATA/FEART/FEMSG.BIN not found");
        femsg = formats::FemsgTable::parse(readFile(p));
    }
    g_femsg = &femsg;
}

FrontEnd::~FrontEnd() = default;

Screen& FrontEnd::screen() {
    if (stack_.empty()) throw std::logic_error("front end has no screen");
    return *stack_.back().screen;
}

Screen* FrontEnd::below() {
    return stack_.size() >= 2 && stack_.back().screen->layout().isPopup ? stack_[stack_.size() - 2].screen.get() : nullptr;
}

std::string FrontEnd::currentName() const { return stack_.empty() ? std::string() : stack_.back().screen->ref().name; }

void FrontEnd::gotoScreen(std::string_view name) {
    pending_ = upper(name);
    if (!inGame_) return;
    // 0x48D562: in game (0x586548) the team-management screens go through the pm half of table 0x58654C.
    static constexpr std::pair<std::string_view, std::string_view> kInGame[] = {
        {"TMMENU", "PMTEAM1"}, {"TMFORMA", "PMFORM1"}, {"TMPOSITN", "PMPOSIT"}, {"TMSTRATG", "PMSTRAT"}, {"TMKICKRS", "PMKICKRS"}, {"TMSTART", "PMSUBS"}};
    for (const auto& [fe, pm] : kInGame)
        if (pending_ == fe) pending_ = pm;
}

void FrontEnd::pushPopup(std::string_view name) { switchNow(upper(name), true); }

void FrontEnd::closePopup(int result) {
    if (stack_.size() < 2) return;
    popScreen();
    if (auto cb = std::exchange(messageCallback_, {})) cb(result == 0 ? 1 : result == 1 ? 0 : 2); // 0x487DDB / 0x487E0C / 0x487D9F
    else send(ScreenMsg{.id = SM_DIALOG_RETURN, .param1 = result});
}

int FrontEnd::hotkeyIndex(int scan) {
    static constexpr std::uint8_t kScan[32] = {0, 1, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F, 0x40, 0x41, 0x42, 0x43, 0x44, 0x57, 0x58, 2, 3,
                                               4, 5, 6, 7, 8, 9, 0xA, 0xB, 0x14, 0x15, 0x4E, 0xC, 0xD, 0x4A, 0x46, 0xF}; // 0x57E030
    int idx = 0;
    for (int i = 1; i < 32; ++i)
        if (kScan[i] == scan) idx = i; // 0x42E363: the last held entry wins
    return idx;
}

// SM_HOTKEY default 0x4870B8 (front end only: 0x45C224 FE kind 0). Gates: no queued screen switch (0x65F982), the top
// entry is not a pop-up (+0xF), F1..F10 need 0x4FC8E8 (not lobby && busy). Targets (jump table 0x487088, index - 2):
// F1 matchsel, F2 eteam, F3/F9/F10 none, F4 fteam, F5 gteam, F6 seasmenu, F7 tteam, F8 mltiplyr unless a network game
// runs or MLTIPLYR is up (then the previous target stays, 0x4871F8), F11 network hang-up box FCLG 0x2E8 (0x48721C),
// F12 quit box FCLG 0x11C (0x487650, callback 0x48730C). A target equal to the current screen is dropped (0x460B20);
// from Match Select (mode byte 0) it is entered at once (0x4872EC: 0x48DE2C, back = "matchsel" 0x45B59C, 0x45B618),
// else after the Yes/No box FCLG 0x115 (0x4876A0, callback 0x487334). The key's machine must be the server (0x487105:
// 0x6605EB == net 8), always true off-network. The F11 / F12 boxes make the key's machine the input owner (0x487283 /
// 0x4872C0: 0x6605EA = 0x6605EB) until either answer (0x477DC8 / 0x48730C: 0x460E44(9) -> machine 0).
void FrontEnd::hotkeyDefault(int k) {
    if (inGame_ || pending_ || stack_.empty() || screen().layout().isPopup) return; // FE kind 0 only (0x4870BF)
    if (k != 0xC && k != 0xD && net.lobby && net.lobbyBusy) return;
    switch (k) {
    case 2: hotkeyTarget_ = "MATCHSEL"; break;
    case 3: hotkeyTarget_ = "ETEAM"; break;
    case 4: case 10: case 11: hotkeyTarget_ = nullptr; break;
    case 5: hotkeyTarget_ = "FTEAM"; break;
    case 6: hotkeyTarget_ = "GTEAM"; break;
    case 7: hotkeyTarget_ = "SEASMENU"; break;
    case 8: hotkeyTarget_ = "TTEAM"; break;
    case 9: if (!net.gameRunning && !net.lobby) hotkeyTarget_ = "MLTIPLYR"; break;
    case 0xC:
        hotkeyTarget_ = nullptr;
        if (net.gameRunning) { // callback 0x477DC8: yes -> event 0x477F88(9) + hang-up (net command 6)
            messageBox(game().data.string(0x2E8), 1, 0, [this](int r) {
                if (r == 1) net.gameRunning = false, net.lobby = false;
                inputOwner_ = 0;
            });
            inputOwner_ = hotkeyMachine_;
            return;
        }
        break;
    case 0xD:
        hotkeyTarget_ = nullptr;
        messageBox(game().data.string(0x11C), 1, 0, [this](int r) { inputOwner_ = 0; if (r == 1) quit(); }); // 0x48730C -> 0x45C1C0
        inputOwner_ = hotkeyMachine_;
        return;
    case 1: // port addition: Esc = a click on the back icon IC02 when the screen shows one
        if (const int b = screen().find("IC02"); b >= 0 && screen().interactive(b)) deliver(b, "OM_BUTTON_UP", FEJ_MOUSEL);
        return;
    default: return;
    }
    if (!hotkeyTarget_ || hotkeyMachine_ != 0) return; // 0x487105: machine 0 is the server
    if (iequals(hotkeyTarget_, currentName())) { hotkeyTarget_ = nullptr; return; }
    auto go = [this] { gotoScreen(hotkeyTarget_), previous_ = "MATCHSEL"; };
    if (game().mode == gameplay::GameMode::MatchSelect) go();
    else messageBox(game().data.string(0x115), 1, 0, [this, go](int r) { if (hotkeyTarget_ && r == 1) go(); hotkeyTarget_ = nullptr; });
}

// 0x487710: up to 5 lines of 261 px (0x105) in LIN1..LIN5, word-wrapped at spaces; BTN2 only for two-button sets.
void FrontEnd::messageBox(std::string text, int buttonSet, std::uint32_t delayCs, std::function<void(int)> onClose, std::string_view popup,
                          int code) {
    dialogCode_ = code; // 0x4877A0
    switchNow(upper(popup), true);
    Screen& s = screen();
    int lin = s.find("LIN1");
    auto font = lin >= 0 ? res_->font(inGame_ ? ScreenKind::Pause : ScreenKind::FrontEnd, s.layout().objects[std::size_t(lin)].intProp("FONTID", 0)) : nullptr;
    std::vector<std::string> lines;
    std::string cur;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        std::size_t sp = text.find(' ', pos);
        std::string word = text.substr(pos, sp == std::string::npos ? std::string::npos : sp - pos);
        std::string trial = cur.empty() ? word : cur + " " + word;
        if (!cur.empty() && font && textWidth(*font, trial) >= 0x105) lines.push_back(cur), cur = word;
        else cur = trial;
        if (sp == std::string::npos) break;
        pos = sp + 1;
    }
    if (!cur.empty()) lines.push_back(cur);
    // 0x487710 keeps three lines (0x66C2A8 / 0x66C30D / 0x66C371; the third takes the rest of the text) and 0x487BF8
    // places them: one line on LIN2, two on LIN4 + LIN5, three on LIN1..LIN3.
    while (lines.size() > 3) lines[2] += " " + lines[3], lines.erase(lines.begin() + 3);
    for (int i = 0; i < 5; ++i) s.setText("LIN" + std::to_string(i + 1), std::string());
    static constexpr const char* kPlace[3][3] = {{"LIN2"}, {"LIN4", "LIN5"}, {"LIN1", "LIN2", "LIN3"}};
    for (std::size_t i = 0; i < lines.size(); ++i) s.setText(kPlace[lines.size() - 1][i], lines[i]);
    // 0x487B8C (jump table 0x487B70): BTN1 / BTN2 get OM_SHOW (0x35) or OM_HIDE (0x36); sets above 6 show both.
    static constexpr bool kShow[7][2] = {{true, false}, {true, true}, {false, true}, {true, false}, {false, true}, {true, true}, {false, false}};
    const bool b1 = buttonSet < 0 || buttonSet > 6 || kShow[buttonSet][0], b2 = buttonSet < 0 || buttonSet > 6 || kShow[buttonSet][1];
    s.show("BTN1", b1), s.show("BTN2", b2);
    if (buttonSet == 2 || buttonSet == 4 || buttonSet == 7 || buttonSet == 8) setFocus(s.find("BTN2")); // 0x66C29C -> 0x487E94
    messageDeadline_ = buttonSet == 6 ? clock_ + delayCs : 0; // 0x487CBF: 0x66C290 = 1, deadline 0x66C28C
    messageCallback_ = std::move(onClose);
}

void FrontEnd::switchNow(const std::string& name, bool popup) {
    auto it = refs_.find(name);
    if (it == refs_.end()) {
        log::warn("front end: no screen '{}'", name);
        return;
    }
    if (!popup) {
        if (!stack_.empty() && currentName() != name) previous_ = stack_.front().screen->ref().name;
        while (!stack_.empty()) popScreen();
    }
    groupFocus_.clear();
    stack_.push_back({std::make_unique<Screen>(Screen::load(*res_, it->second))});
    Screen& s = screen();
    send(ScreenMsg{.id = SM_INIT});
    // HILITEPANE object receives OM_HILITE on entry (fires its OM_HILITE message lines): 0x486EC8 after SM_INIT.
    if (int f = s.focus(); f >= 0) deliver(f, "OM_HILITE", 0);
    // 0x486D74: in pointer mode (0x66C160 == 1, no edit box typing 0x66C198) the object under the pointer gets
    // OM_HILITE; with none under it the hilited object gets OM_UNHILITE and nothing stays hilited (0x486E12).
    if (pointerMode_ && !stack_.empty() && &screen() == &s) pointerHilite(s.hitTest(pointerX_, pointerY_));
    if (!stack_.empty()) pumpVideoAudio(screen());
}

void FrontEnd::popScreen() {
    send(ScreenMsg{.id = SM_PURGE}); // 0x486B30: SM_PURGE then SM_DESTROY on every pop
    send(ScreenMsg{.id = SM_DESTROY});
    Screen& s = screen();
    for (const auto& o : s.layout().objects)
        if (o.type == int(LayoutObjectType::Video)) s.stopVideo(o.name); // object destructor -> player stop
    pumpVideoAudio(s);
    stack_.pop_back();
}

void FrontEnd::pumpVideoAudio(Screen& s) {
    if (auto a = s.takeVideoAudio(); a && audio_) audio_->videoAudio(a->file, a->stream ? &*a->stream : nullptr);
}

bool FrontEnd::send(const ScreenMsg& m) {
    if (stack_.empty()) return false;
    std::string name = currentName();
    if (auto it = controllers().find(name); it != controllers().end())
        if (it->second.handler(*this, m)) return true;
    // Default (no controller / unhandled): SM_GOTO_SCREEN follows the exe's recovered edge for the sender.
    if (m.id == SM_GOTO_SCREEN) {
        const ScreenGraphEdge* hit = nullptr;
        int count = 0;
        for (const auto& e : exeScreenGraph())
            if (iequals(e.screen, name) && iequals(e.object, m.senderName)) {
                if (!hit || !iequals(hit->destination, e.destination)) ++count;
                hit = &e;
            }
        if (count == 1) {
            gotoScreen(hit->destination);
            return true;
        }
    }
    return false;
}

namespace {
// Classes whose constructors set object flag 0x2000 (sounds on; OM_ENABLESFX / OM_DISABLESFX are never sent):
// button 0x50D7B8, list 0x511955, scroll bar 0x517E8D, anim button 0x50BF17, slider 0x51971C, check box 0x50E750,
// edit 0x50EF10, chat 0x51D5C7.
bool sfxClass(int type) {
    switch (LayoutObjectType(type)) {
    case LayoutObjectType::Button: case LayoutObjectType::List: case LayoutObjectType::ScrollBar: case LayoutObjectType::AnimButton:
    case LayoutObjectType::Slider: case LayoutObjectType::CheckBox: case LayoutObjectType::Edit: case LayoutObjectType::Chat: return true;
    default: return false;
    }
}
// `Sound = FESFX_a, FESFX_b` (0x48892C): obj +0x85 = 0xFF with the listed bits cleared; FESFX_NONE keeps 0xFF and
// ends the list; no key = 0 (nothing masked).
std::uint32_t sfxMask(const formats::LayoutObject& o) {
    const std::string* v = o.prop("SOUND");
    if (!v) return 0;
    std::uint32_t mask = 0xFF;
    std::string_view rest = *v;
    while (!rest.empty()) {
        auto comma = rest.find(',');
        std::string_view tok = rest.substr(0, comma);
        while (!tok.empty() && (tok.front() == ' ' || tok.front() == '\t')) tok.remove_prefix(1);
        while (!tok.empty() && (tok.back() == ' ' || tok.back() == '\t' || tok.back() == '\r')) tok.remove_suffix(1);
        int id = symbol(tok);
        if (id == FESFX_NONE) return 0xFF;
        if (id >= 0 && id < 8) mask &= ~(1u << id);
        if (comma == std::string_view::npos) break;
        rest.remove_prefix(comma + 1);
    }
    return mask;
}
// Object default sound +0x84, played on OM_BUTTON_DOWN with FEJ_BUTC / FEJ_MOUSEL (0x489568): class default (button,
// anim button, check box, list 2 = FESFX_SELECT; others 0xFF = none), then the `SFX` key (0x4888A2), then for buttons
// the init rule 0x50DE62: IC01..IC99 -> FESFX_SELECTNEXT, except IC01/IC02/IC04/IC14/IC17/IC18 -> FESFX_ABORT.
int defaultSfx(const formats::LayoutObject& o) {
    const auto t = LayoutObjectType(o.type);
    int v = t == LayoutObjectType::Button || t == LayoutObjectType::AnimButton || t == LayoutObjectType::CheckBox || t == LayoutObjectType::List ? 2 : -1;
    if (const std::string* k = o.prop("SFX")) v = symbol(*k, v);
    const std::string& n = o.name;
    if (t == LayoutObjectType::Button && n.size() == 4 && (n[0] == 'I' || n[0] == 'i') && (n[1] == 'C' || n[1] == 'c') &&
        std::isdigit(static_cast<unsigned char>(n[2])) && std::isdigit(static_cast<unsigned char>(n[3])) && n != "IC00") {
        v = 3;
        for (auto a : {"IC01", "IC02", "IC04", "IC14", "IC17", "IC18"})
            if (iequals(n, a)) v = 0;
    }
    return v;
}
} // namespace

void FrontEnd::queueSfx(int object, int fesfx, int priority) {
    if (fesfx < 0 || fesfx > 7) return;
    if (object >= 0) {
        if (stack_.empty()) return;
        Screen& s = screen();
        if (std::size_t(object) >= s.layout().objects.size()) return;
        const auto& o = s.layout().objects[std::size_t(object)];
        if (!s.visible(object) || !s.enabled(object) || !sfxClass(o.type) || (sfxMask(o) >> fesfx & 1)) return; // +0x1C & 0xC, 0x2000, +0x85
    }
    if (priority >= sfxPriority_) sfxQueued_ = fesfx, sfxPriority_ = priority;
}

void FrontEnd::flushSfx() {
    if (audio_ && sfxQueued_ >= 0 && sfxQueued_ < 7) audio_->sfx(sfxQueued_); // 0x4AE0CF: patch table 0x587938
    sfxQueued_ = -1, sfxPriority_ = 0;
}
void FrontEnd::music(std::string_view track) {
    if (audio_) audio_->music(track);
}

// An object receiving `trigger` (OM_*) with input `key` fires every matching Message line.
void FrontEnd::deliver(int object, std::string_view trigger, std::uint32_t key) {
    if (stack_.empty() || object < 0) return;
    Screen& s = screen();
    if (std::size_t(object) >= s.layout().objects.size()) return;
    // Object handlers: OM_HILITE 0x489398 queues FESFX_CURSOR, OM_BUTTON_DOWN 0x4894F8 the default sound (priority 0).
    // List 0x51217C: OM_BUTTON_DOWN/UP with FEJ_BUTC / FEJ_MOUSEL on a cursor item of status 4 plays FESFX_ABORT
    // (priority 2) and is swallowed.
    if ((iequals(trigger, "OM_BUTTON_DOWN") || iequals(trigger, "OM_BUTTON_UP")) && (key == FEJ_BUTC || key == FEJ_MOUSEL) &&
        s.layout().objects[std::size_t(object)].type == int(LayoutObjectType::List)) {
        const auto& l = s.list(s.name(object));
        if (l.selected >= 0 && l.selected < l.size() && (l.status[std::size_t(l.selected)] & 4)) return queueSfx(object, FESFX_ABORT, 2);
    }
    if (iequals(trigger, "OM_HILITE")) queueSfx(object, FESFX_CURSOR, 0);
    else if (iequals(trigger, "OM_BUTTON_DOWN") && (key == FEJ_BUTC || key == FEJ_MOUSEL))
        if (int d = defaultSfx(s.layout().objects[std::size_t(object)]); d >= 0) queueSfx(object, d, 0);
    if (object == s.focus() && (iequals(trigger, "OM_HILITE") || iequals(trigger, "OM_UNHILITE"))) s.setFocusHilited(iequals(trigger, "OM_HILITE"));
    // Checkbox class 0x50EC20: OM_BUTTON_UP with FEJ_BUTC / FEJ_MOUSEL on a visible, enabled box toggles its status
    // (+0x90 ^= 1, 0x50EE44) before the layout messages run.
    if (iequals(trigger, "OM_BUTTON_UP") && (key == FEJ_BUTC || key == FEJ_MOUSEL) &&
        s.layout().objects[std::size_t(object)].type == int(LayoutObjectType::CheckBox) && s.interactive(object))
        s.setCheck(s.name(object), !s.check(s.name(object)));
    // Edit box 0x50FB18: in input mode 1 a non-zero key goes to 0x50FE54 before the layout messages run.
    if (iequals(trigger, "OM_BUTTON_UP") && key != 0 && s.layout().objects[std::size_t(object)].type == int(LayoutObjectType::Edit) &&
        s.inputMode(object) == 1)
        editKey(s, object, key);
    // Copy: dispatch may switch screens or change state.
    std::vector<LayoutMessage> msgs = s.layout().objects[std::size_t(object)].messages;
    Screen* origin = &s;
    for (const auto& m : msgs) {
        if (stack_.empty() || &screen() != origin) return;
        if (!iequals(m.trigger, trigger) || !keyMatches(m.keyMask, key) || !modeMatches(m.flag, s.inputMode(object))) continue;
        dispatch(object, m, key);
    }
}

void FrontEnd::dispatch(int src, const LayoutMessage& m, std::uint32_t key) {
    Screen& s = screen();
    if (!m.sfx.empty()) queueSfx(src, symbol(m.sfx), 1); // 0x488BF6: message record +1, priority 1
    const std::string& srcName = s.name(src);
    if (m.target == "0") { // screen message
        int id = symbol(m.send);
        if (id >= 0) send({id, src, srcName, key, symbol(m.param1, 0), symbol(m.param2, 0)});
        return;
    }
    int t = -1;
    if (iequals(m.target, "this")) t = src;
    else if ((t = s.find(m.target)) < 0) {
        // GROUPID target: the group's last hilited member, else its first interactive one (LAY order).
        if (auto g = groupFocus_.find(upper(m.target)); g != groupFocus_.end()) t = g->second;
        else
            for (std::size_t i = 0; i < s.layout().objects.size() && t < 0; ++i)
                if (const std::string* gid = s.layout().objects[i].prop("GROUPID"); gid && iequals(*gid, m.target) && s.interactive(int(i))) t = int(i);
    }
    if (t < 0) return;
    const std::string& tn = s.name(t);
    std::string_view op = m.send;
    if (iequals(op, "OM_HILITE")) setFocus(t);
    else if (iequals(op, "OM_SHOW")) s.show(tn, true);
    else if (iequals(op, "OM_HIDE")) s.show(tn, false);
    else if (iequals(op, "OM_ENABLE")) s.enable(tn, true);
    else if (iequals(op, "OM_DISABLE")) s.enable(tn, false);
    else if (iequals(op, "OM_SWITCHMODE")) {
        s.setInputMode(t, s.inputMode(t) ^ 1); // 0x488FD0
        if (s.layout().objects[std::size_t(t)].type == int(LayoutObjectType::Edit)) { // edit class 0x3C
            std::string txt = s.text(tn);
            if (s.inputMode(t) == 1) { // cursor to the end, at most TEXTLENGTH - 1
                int len = int(txt.size()), max = s.layout().objects[std::size_t(t)].intProp("TEXTLENGTH", 0);
                s.setValue(tn, len >= max ? max - 1 : len);
            } else { // 0x510054: trailing spaces dropped
                txt.erase(txt.find_last_not_of(' ') + 1);
                s.setText(tn, std::move(txt));
            }
        }
        deliver(t, "OM_SWITCHMODE", 0);
    } else if (iequals(op, "OMEDIT_BACKSPACE")) editKey(s, t, 8); // 0xC5 -> 0x50FE54(8)
    else if (iequals(op, "OMEDIT_CURSORLEFT")) s.setValue(tn, std::max(0, s.value(tn) - 1)); // 0xC6 0x510244
    else if (iequals(op, "OMEDIT_CURSORRIGHT")) { // 0xC7 0x5101DC: up to TEXTLENGTH while a character follows
        int c = s.value(tn);
        if (c < s.layout().objects[std::size_t(t)].intProp("TEXTLENGTH", 0) && c < int(s.text(tn).size())) s.setValue(tn, c + 1);
    } else if (iequals(op, "OMEDIT_CLEAR")) s.setText(tn, {}), s.setValue(tn, 0); // 0xC1 0x51002C
    // OMEDIT_PREVCHAR / NEXTCHAR (0xC2 / 0xC3, 0x510100 / 0x510168) step the edit's pad character (+0x24), which
    // no PC draw path shows and nothing writes into the text: no visible state.
    else if (iequals(op, "OM_BUTTON_UP") || iequals(op, "OM_BUTTON_DOWN")) {
        std::uint32_t k = m.param2.starts_with("FEJ_") ? fejBit(m.param2) : std::uint32_t(symbol(m.param2, 0));
        deliver(t, op, k);
    } else if (op.starts_with("OMLIST_")) listOp(t, op);
    else if (op.starts_with("OMSBAR_") && s.layout().objects[std::size_t(t)].type == int(LayoutObjectType::List)) listOp(t, op);
    else if (op.starts_with("OMSBAR_") && s.layout().objects[std::size_t(t)].type == int(LayoutObjectType::Bracket)) s.bracketScroll(t, op);
    else if (iequals(op, "OMPICT_SETSHAPENO")) s.setShapeNo(tn, symbol(m.param2, 0));
    else if (iequals(op, "OMTEXT_SETTEXTID")) s.setTextId(tn, symbol(m.param2, 0));
    else if (iequals(op, "OMCHECK_SETSTATUS")) s.setCheck(tn, !s.check(tn));
    else if (iequals(op, "OMSLIDE_INCREASE") || iequals(op, "OMSLIDE_DECREASE")) {
        const auto& o = s.layout().objects[std::size_t(t)];
        int v = s.value(tn) + (iequals(op, "OMSLIDE_INCREASE") ? 1 : -1);
        s.setValue(tn, std::clamp(v, o.intProp("MINVALUE", 0), o.intProp("MAXVALUE", 100)));
    }
    // OM_SETREQDRAW, OM_UNHILITE, CLUT/sound ops: no visible state in this renderer.
}

// List scroll / cursor ops (jump table 0x5121C4). Scroll positions are pixels (+0x6FC x, +0x700 y); "whole" steps are
// by ITEMHEIGHT rows while NUMITEMSV > 1 (+0x8C bit 0, ctor default 0x80) and ITEMWIDTH columns while NUMITEMSH > 1
// (bit 1), otherwise the pixel path (2 px vertical, 8 px / ITEMWIDTH / 3 horizontal). A refused step plays FESFX_END
// at priority 2 (0x45B57C is constant 1; 0x45B584 clears the never-read 0x65F9F0); a step FESFX_SCROLL.
void FrontEnd::listOp(int t, std::string_view op) {
    Screen& s = screen();
    const auto& o = s.layout().objects[std::size_t(t)];
    auto& l = s.list(s.name(t));
    const int n = l.size();
    const int cols = std::max(1, o.intProp("NUMCOLUMNS", 1)), lines = std::max(1, o.intProp("NUMLINES", 1));
    const int stride = l.stride(o.intProp("NUMITEMSH", 1)); // +0x6EA
    const int ih = std::max(1, o.intProp("ITEMHEIGHT", o.height)), iw = std::max(1, o.intProp("ITEMWIDTH", o.width));
    const bool wrap = o.intProp("WRAPROUND", 0) != 0;                 // +0x8C bit 2 (0x511E3A)
    const bool bitV = o.intProp("NUMITEMSV", 0x80) > 1, bitH = stride > 1; // 0x51209F / 0x51208E
    const int rows = (n + stride - 1) / stride;
    int x = l.scrollX(stride, iw), y = l.scrollY(stride, ih);
    const auto store = [&] { l.setScroll(stride, iw, ih, x, y); };
    const auto bump = [&] { queueSfx(t, FESFX_END, 2); };
    const auto scrolled = [&](int prio) { queueSfx(t, FESFX_SCROLL, prio); };
    const auto clampX = [&] { store(), s.listClamp(t, false), x = l.scrollX(stride, iw); };
    const auto clampY = [&] { store(), s.listClamp(t, true), y = l.scrollY(stride, ih); };
    // OMLIST_LINEUP 0x6A / SCROLLUP 0xA4 / PIXELSCROLLUP 0x7C -> 0x5140E0 (whole = NUMITEMSV > 1, pixel for 0x7C)
    const auto up = [&](bool whole) {
        if (!whole) {
            if ((y -= 2) < 0) y = 0, bump(); else scrolled(0);
        } else if ((y -= ih) < 0) {
            if (wrap) y = (rows - 1) * ih, scrolled(0); else y = 0, bump();
        } else scrolled(0);
        store();
    };
    // LINEDOWN 0x6B / SCROLLDOWN 0xA5 / PIXELSCROLLDOWN 0x7D -> 0x514254
    const auto down = [&](bool whole) {
        if (!whole) {
            y += 2;
            if (const int lim = rows * ih - o.height; y > lim) y = lim, bump(); else scrolled(2);
        } else if (wrap) {
            y = y + ih < rows * ih ? y + ih : 0, scrolled(0);
        } else if (const int mx = std::max(0, (rows - lines) * ih); y + ih > mx) bump();
        else y += ih, scrolled(0);
        store();
    };
    // SCROLLRIGHT 0xA6 / PIXELSCROLLRIGHT 0x7E -> 0x5144F4; then 0x513F78
    const auto right = [&](bool whole) {
        if (!whole) {
            x += 8;
            if (const int lim = stride * iw - o.width; x >= lim) x = lim, bump(); else scrolled(2);
        } else if (const int lim = std::max(0, std::min(n, stride) - cols) * iw; (x += iw) > lim) {
            if (wrap) x = 0, scrolled(2); else x = lim, bump();
        } else scrolled(2);
        clampX();
    };
    // SCROLLLEFT 0xA7 / PIXELSCROLLLEFT 0x7F -> 0x514738; then 0x513F78
    const auto left = [&](bool whole) {
        if (!whole) {
            if ((x -= 8) < 0) x = 0, bump(); else scrolled(2);
        } else if ((x -= iw) < 0) {
            if (wrap) x = std::max(0, std::min(n, stride) - cols) * iw, scrolled(2); else x = 0, bump();
        } else scrolled(2);
        clampX();
    };
    // Cursor ops: the item's pixel position (0x514DC0) brought into the window by SETPOSV / SETPOSH.
    const auto showRow = [&] {
        const int iy = l.selected / stride * ih;
        if (iy < y) y = iy, clampY();
        else if (lines * ih + y <= iy) y = iy - (lines - 1) * ih, clampY();
        scrolled(2);
    };
    const auto showCol = [&](int vis) {
        const int ix = l.selected % stride * iw;
        if (ix < x) x = ix, clampX();
        else if (vis * iw + x <= ix) x = ix - (vis - 1) * iw, clampX();
        scrolled(2);
    };
    const int repeat = o.intProp("AUTOREPEATRATE", -1); // +0x794 (ctor -1, 0x511A29): 0x45B574 sets the repeat delay
    const auto autoRepeat = [&] { if (repeat >= 0) repeatDelay_ = repeat; };

    if (iequals(op, "OMLIST_LINEUP") || iequals(op, "OMSBAR_SCROLLUP")) return up(bitV), autoRepeat();
    if (iequals(op, "OMLIST_LINEDOWN") || iequals(op, "OMSBAR_SCROLLDOWN")) return down(bitV), autoRepeat();
    if (iequals(op, "OMSBAR_SCROLLRIGHT")) return right(bitH), autoRepeat();
    if (iequals(op, "OMSBAR_SCROLLLEFT")) return left(bitH), autoRepeat();
    if (iequals(op, "OMLIST_PIXELSCROLLUP")) return up(false);
    if (iequals(op, "OMLIST_PIXELSCROLLDOWN")) return down(false);
    if (iequals(op, "OMLIST_PIXELSCROLLRIGHT")) return right(false);
    if (iequals(op, "OMLIST_PIXELSCROLLLEFT")) return left(false);
    const bool pageUp = iequals(op, "OMSBAR_PAGEUP");
    if (pageUp || iequals(op, "OMSBAR_PAGEDOWN")) {
        // 0x5148E0 / 0x514A08: only when the items outnumber NUMLINES; NUMLINES rows back / on, refused at 0 /
        // rows - NUMLINES rows; clamp 0x51403C; the cursor pulled into the window, clamped (0x511A60).
        if (n <= lines) return bump();
        if (pageUp) {
            if ((y -= lines * ih) < 0) y = 0, bump();
        } else if (const int mx = (rows - lines) * ih; y + lines * ih < mx) y += lines * ih;
        else y = mx, bump();
        clampY();
        const int topRow = y / ih; // compared with the cursor item index as the exe does (rows == items when NUMITEMSH is 1)
        if (pageUp && l.selected > topRow + lines - 1) l.selected = topRow + lines - 1;
        if (!pageUp && l.selected < topRow) l.selected = topRow;
        l.clampSelected();
        return scrolled(0);
    }
    const bool pageRight = iequals(op, "OMSBAR_PAGERIGHT");
    if (pageRight || iequals(op, "OMSBAR_PAGELEFT")) {
        // 0x514BA0 / 0x514D08: NUMCOLUMNS columns (ITEMWIDTH / 3 px while NUMITEMSH is 1); then 0x513F78.
        if (pageRight && bitH) {
            const int lim = (std::min(n, stride) - cols) * iw;
            if (iw + x >= lim) x = lim, bump();
            else if (x < lim) x += cols * iw;
        } else if (pageRight) {
            x += iw / 3;
            if (const int lim = iw - o.width; x > lim) x = lim, bump();
        } else if ((x -= bitH ? cols * iw : iw / 3) < 0) x = 0, bump();
        clampX();
        return scrolled(0);
    }
    if (op.starts_with("OMSBAR_")) return; // ADJUSTPOSITION etc.: no list state of its own
    if (n == 0) return;
    const int was = l.selected;
    if (iequals(op, "OMLIST_CURDOWN") || iequals(op, "OMLIST_CURUP")) {
        // 0x51500C / 0x514E2C: NUMITEMSH items on / back; past the end WRAPROUND goes to item 0 / the last item, else
        // refused; NUMITEMSV 1 lists pixel-scroll instead.
        const bool dn = iequals(op, "OMLIST_CURDOWN");
        if (!bitV) return (dn ? down(false) : up(false)), autoRepeat();
        int v = l.selected + (dn ? stride : -stride);
        if (dn ? v >= n : v < 0) {
            if (!wrap) return bump(), autoRepeat();
            queueSfx(t, FESFX_SCROLL, 2), v = dn ? 0 : n - 1;
        }
        if (!(wrap && v == was)) l.selected = v, showRow();
        return autoRepeat();
    }
    if (iequals(op, "OMLIST_CURRIGHT") || iequals(op, "OMLIST_CURLEFT")) {
        // 0x5151EC / 0x515444: within the cursor's row (rowLen = min(count - row start, NUMITEMSH) items; its first
        // item is cursor - cursor % rowLen as the exe computes it); past the row end WRAPROUND goes to its other end.
        const bool rt = iequals(op, "OMLIST_CURRIGHT");
        if (!bitH) return (rt ? right(false) : left(false)), autoRepeat();
        const int rest = n - l.selected / stride * stride, rowLen = std::min(rest, stride);
        const int first = l.selected > 0 ? l.selected - l.selected % rowLen : 0;
        int v = l.selected + (rt ? 1 : -1);
        if (rt ? v >= first + rowLen : v < first) {
            if (!wrap) return bump(), autoRepeat();
            queueSfx(t, FESFX_SCROLL, 2), v = rt ? first : first + rowLen - 1;
        }
        if (!(wrap && v == was)) l.selected = v, showCol(std::min(rest, cols));
        return autoRepeat();
    }
}

void FrontEnd::setFocus(int t) {
    Screen& s = screen();
    int prev = s.focus();
    if (prev == t) return;
    s.setFocus(t);
    if (const std::string* g = s.layout().objects[std::size_t(t)].prop("GROUPID")) groupFocus_[upper(*g)] = t;
    if (prev == sbRegionObj_) sbRegion_ = 0; // scroll bar OM_UNHILITE 0x519430: region bits &= 0xE0
    deliver(prev, "OM_UNHILITE", 0);
    if (!stack_.empty() && &screen() == &s) deliver(t, "OM_HILITE", 0);
}

// List class OM_TICK 0x5124A1 -> 0x5138F0: the pointer over a visible item of the hilited, interactive list moves its
// cursor there (column (x - X) / ITEMWIDTH, row (y - Y) / ITEMHEIGHT from the scroll position); FESFX_CURSOR at
// priority 2 (0x513B0B) when the item's row start differs from the last one (static 0x67C798).
void FrontEnd::listPointer(int t, int x, int y) {
    Screen& s = screen();
    if (t < 0 || t != s.focus() || !s.interactive(t)) return;
    const auto& o = s.layout().objects[std::size_t(t)];
    if (o.type != int(LayoutObjectType::List)) return;
    auto& l = s.list(s.name(t));
    int cols = std::max(1, o.intProp("NUMCOLUMNS", 1)), lines = std::max(1, o.intProp("NUMLINES", 1));
    const int stride = l.stride(o.intProp("NUMITEMSH", 1));
    int iw = std::max(1, o.intProp("ITEMWIDTH", o.width)), ih = std::max(1, o.intProp("ITEMHEIGHT", o.height));
    if (x < o.x || y < o.y) return;
    int col = (x - o.x) / iw, row = (y - o.y) / ih;
    if (col >= cols || row >= lines) return;
    int rowStart = l.top + row * stride, item = rowStart + col;
    if (item >= l.size() || item == l.selected) return;
    l.selected = item;
    if (rowStart != listPointerRow_) queueSfx(t, FESFX_CURSOR, 2);
    listPointerRow_ = rowStart;
}

void FrontEnd::scrollTargets(const Screen::ScrollBarGeom& g, std::string_view op) {
    Screen& s = screen();
    for (int t : g.targets) {
        const int type = s.layout().objects[std::size_t(t)].type;
        if (type == int(LayoutObjectType::List)) listOp(t, op);
        else if (type == int(LayoutObjectType::Bracket)) s.bracketScroll(t, op);
    }
}

// 0x518DFC (tick 0x5189D8, pointer over the bar): +0x166 region bits = the first region under the pointer of arrow 0
// (POSARROW0 / DIMARROW0) 1, arrow 1 2, the thumb (DIMTHUMB at +0x114 / +0x118) 4, the track before the thumb 8 and
// after it 16 (both +0x11C across, inclusive extents).
int FrontEnd::scrollBarHit(int t, int x, int y) {
    Screen& s = screen();
    const auto& o = s.layout().objects[std::size_t(t)];
    const Screen::ScrollBarGeom g = s.scrollBar(t);
    const float along = float(g.vertical ? y - o.y : x - o.x), across = float(g.vertical ? x - o.x : y - o.y);
    auto pair = [&](std::string_view key, bool alongAxis) { // "a, b" -> the component along / across the bar
        const std::string* v = o.prop(key);
        int a = 0, b = 0;
        if (v && std::sscanf(v->c_str(), "%d , %d", &a, &b) < 1) a = b = 0;
        return float(g.vertical == alongAxis ? b : a);
    };
    auto in = [](float v, float p, float d) { return v >= p && v <= p + d - 1; };
    auto region = [&](float pa, float pc, float da, float dc) { return in(along, pa, da) && in(across, pc, dc); };
    if (region(pair("POSARROW0", true), pair("POSARROW0", false), pair("DIMARROW0", true), pair("DIMARROW0", false))) return 1;
    if (region(pair("POSARROW1", true), pair("POSARROW1", false), pair("DIMARROW1", true), pair("DIMARROW1", false))) return 2;
    if (region(g.thumb, g.cross, pair("DIMTHUMB", true), pair("DIMTHUMB", false))) return 4;
    if (region(g.start, g.cross, g.thumb - g.start, g.barCross)) return 8;
    if (region(g.thumb + g.thumbLen, g.cross, g.track - g.thumbLen, g.barCross)) return 16;
    return 0;
}

// OM_BUTTON_DOWN 0x51946C (only while the target's window is smaller than its content): FESFX_SCROLL when an arrow or
// track region is set; keys add region bits (vertical FEJ_UP 1 / FEJ_DOWN 2, horizontal FEJ_LEFT 1 / FEJ_RIGHT 2);
// the thumb region starts the drag 0x518FF7 (+0x170 -> +0x178).
void FrontEnd::scrollBarPress(int t, std::uint32_t fej, int x, int y) {
    Screen& s = screen();
    const Screen::ScrollBarGeom g = s.scrollBar(t);
    if (sbRegionObj_ != t) sbRegionObj_ = t, sbRegion_ = 0;
    if (fej == FEJ_MOUSEL) sbRegion_ = scrollBarHit(t, x, y); // the tick's region of the pointer
    if (g.ext.window >= g.ext.content) return;
    if (sbRegion_ & 0x1B) queueSfx(t, FESFX_SCROLL, 0);
    if (fej & (g.vertical ? FEJ_UP : FEJ_LEFT)) sbRegion_ |= 1;
    if (fej & (g.vertical ? FEJ_DOWN : FEJ_RIGHT)) sbRegion_ |= 2;
    if (sbRegion_ & 4) sbDrag_ = t, sbLast_ = g.vertical ? y : x;
}

// OM_BUTTON_UP 0x519554 (only while window < content): the highest set region bit by priority 8, 16, 1, 2, 4 sends
// PAGEUP / PAGEDOWN / SCROLLUP / SCROLLDOWN / ADJUSTPOSITION (horizontal PAGELEFT / PAGERIGHT / SCROLLLEFT /
// SCROLLRIGHT / ADJUSTPOSITION) to every target. The bits stay until OM_UNHILITE 0x519430 (or the pointer's tick).
void FrontEnd::scrollBarRelease(int t) {
    Screen& s = screen();
    const Screen::ScrollBarGeom g = s.scrollBar(t);
    if (sbRegionObj_ != t || g.targets.empty() || g.ext.window >= g.ext.content) return;
    static constexpr int kBits[5] = {8, 16, 1, 2, 4};
    static constexpr const char* kOps[2][5] = {{"OMSBAR_PAGELEFT", "OMSBAR_PAGERIGHT", "OMSBAR_SCROLLLEFT", "OMSBAR_SCROLLRIGHT", "OMSBAR_ADJUSTPOSITION"},
                                               {"OMSBAR_PAGEUP", "OMSBAR_PAGEDOWN", "OMSBAR_SCROLLUP", "OMSBAR_SCROLLDOWN", "OMSBAR_ADJUSTPOSITION"}};
    for (int i = 0; i < 5; ++i)
        if (sbRegion_ & kBits[i]) return scrollTargets(g, kOps[g.vertical][i]);
}

void FrontEnd::pointerMove(int x, int y) {
    if (capturing()) { cap_.x = x, cap_.y = y, cap_.ptrDirty = true; return; }
    if (stack_.empty()) return;
    Screen& s = screen();
    if (sbDrag_ >= 0 && sbDrag_ < int(s.layout().objects.size()) && s.layout().objects[std::size_t(sbDrag_)].type == int(LayoutObjectType::ScrollBar)) {
        // 0x518FF7: the thumb follows the pointer within start..start + track - thumb; the targets get SETPOSV / SETPOSH
        // = (thumb - start) / (track - thumb) * (content - window), content at least the window (0x519250 / 0x5193F3).
        Screen::ScrollBarGeom g = s.scrollBar(sbDrag_);
        const int p = g.vertical ? y : x;
        const float thumb = std::clamp(g.thumb + float(p - std::exchange(sbLast_, p)), g.start, g.start + g.track - g.thumbLen);
        s.setScrollThumb(sbDrag_, thumb);
        const int range = std::max(g.ext.content, g.ext.window) - g.ext.window;
        const float span = g.track - g.thumbLen;
        const int value = span > 0 ? int(std::lround((thumb - g.start) / span * float(range))) : 0;
        for (int t : g.targets) s.scrollSet(t, g.vertical, value);
        return;
    }
    if (x == pointerX_ && y == pointerY_ && pointerMode_) return listPointer(s.hitTest(x, y), x, y);
    pointerMode_ = true, pointerX_ = x, pointerY_ = y; // 0x486C94: a moved pointer
    const int t = s.hitTest(x, y);
    if (pressed_ >= 0 && pressed_ < int(s.layout().objects.size())) { // button held (0x66C140): only the pressed look follows (+0x1C 0x12), not for a scroll bar / slider (0x486CE4)
        const int pt = s.layout().objects[std::size_t(pressed_)].type;
        if (pt != int(LayoutObjectType::ScrollBar) && pt != int(LayoutObjectType::Slider)) s.setPressed(t == pressed_ ? pressed_ : -1);
    } else pointerHilite(t); // 0x486D50 -> 0x486D74
    if (!stack_.empty()) listPointer(t, x, y);
}

// 0x486D74: the object under the pointer gets OM_HILITE; with none, the hilited object gets OM_UNHILITE and nothing
// stays hilited (0x486E12).
void FrontEnd::pointerHilite(int t) {
    Screen& s = screen();
    if (t >= 0) return setFocus(t);
    const int f = s.focus();
    if (f < 0) return;
    if (f == sbRegionObj_) sbRegion_ = 0;
    deliver(f, "OM_UNHILITE", 0);
    if (!stack_.empty() && &screen() == &s) s.setFocus(-1);
}

void FrontEnd::pointerDown(int x, int y) {
    if (capturing()) { cap_.x = x, cap_.y = y, cap_.btn = cap_.btnPressed = cap_.ptrDirty = true; return; }
    lastInput_ = clock_;
    if (stack_.empty()) return;
    pressed_ = screen().hitTest(x, y);
    screen().setPressed(pressed_);
    Screen* origin = &screen();
    if (pressed_ >= 0) {
        setFocus(pressed_);
        if (&screen() != origin) return;
        listPointer(pressed_, x, y); // the list's tick picks the item before the press reaches it
        if (screen().layout().objects[std::size_t(pressed_)].type == int(LayoutObjectType::ScrollBar)) scrollBarPress(pressed_, FEJ_MOUSEL, x, y);
        deliver(pressed_, "OM_BUTTON_DOWN", FEJ_MOUSEL);
    }
    // Every input also reaches the screen handler as SM_BUTTON_DOWN/UP (title / legal / video use it).
    if (!stack_.empty() && &screen() == origin) send(ScreenMsg{.id = SM_BUTTON_DOWN, .sender = pressed_, .key = FEJ_MOUSEL, .param1 = x, .param2 = y});
}

void FrontEnd::pointerUp(int x, int y) {
    if (capturing()) { cap_.x = x, cap_.y = y, cap_.btn = false, cap_.ptrDirty = true; return; }
    if (stack_.empty()) return;
    if (sbDrag_ >= 0 && sbDrag_ < int(screen().layout().objects.size())) screen().setScrollThumb(sbDrag_, std::nullopt); // 0x519430
    sbDrag_ = -1;
    int t = screen().hitTest(x, y);
    screen().setPressed(-1);
    int p = std::exchange(pressed_, -1);
    Screen* origin = &screen();
    if (t >= 0 && t == p && screen().layout().objects[std::size_t(t)].type == int(LayoutObjectType::ScrollBar))
        sbRegion_ = scrollBarHit(t, x, y), scrollBarRelease(t); // the tick's region where the button comes up
    if (t >= 0 && t == p) deliver(t, "OM_BUTTON_UP", FEJ_MOUSEL);
    if (!stack_.empty() && &screen() == origin && !pending_) send(ScreenMsg{.id = SM_BUTTON_UP, .sender = t, .key = FEJ_MOUSEL, .param1 = x, .param2 = y});
}

void FrontEnd::key(std::uint32_t fej) {
    kbTap_ |= padOf(fej);
    if (capturing()) { cap_.fejPressed |= fej; return; }
    keyDown(fej), keyUp(fej);
}

void FrontEnd::keyDown(std::uint32_t fej) {
    lastInput_ = clock_;
    pointerMode_ = false; // 0x48739C(2): keyboard
    if (stack_.empty()) return;
    Screen& s = screen();
    if (s.focus() < 0) s.navigate("FEJ_DOWN"); // first interactive object
    if (const int f = s.focus(); f >= 0 && s.layout().objects[std::size_t(f)].type == int(LayoutObjectType::ScrollBar)) scrollBarPress(f, fej, 0, 0);
    deliver(s.focus(), "OM_BUTTON_DOWN", fej);
    if (!stack_.empty() && &screen() == &s) send(ScreenMsg{.id = SM_BUTTON_DOWN, .sender = s.focus(), .key = fej});
}

void FrontEnd::keyUp(std::uint32_t fej) {
    if (stack_.empty()) return;
    Screen& s = screen();
    if (const int f = s.focus(); f >= 0 && s.layout().objects[std::size_t(f)].type == int(LayoutObjectType::ScrollBar)) scrollBarRelease(f);
    if (!stack_.empty() && &screen() == &s) deliver(s.focus(), "OM_BUTTON_UP", fej);
    if (!stack_.empty() && &screen() == &s && !pending_) send(ScreenMsg{.id = SM_BUTTON_UP, .sender = s.focus(), .key = fej});
}

// FE input repeat 0x45B860..0x45C182 (timer 0x65F9BC, delay 0x65F9D4 = 6 at 0x45B3DC, list AUTOREPEATRATE via
// 0x45B574): a new press sends DOWN with the next event due at clock + delay + 10; the UP follows on release or once
// due, the next due then clock + delay (+ 0x14 the first time); a held direction (FEJ_UP/DOWN/LEFT/RIGHT) repeats DOWN
// when due (UP the frame after) and resets the delay to 6. Other buttons send one DOWN / UP pair. Only a press made
// while nothing is held starts (0x65F9E8 / 0x65F9EC clear).
void FrontEnd::holdPress(std::uint32_t fej) {
    if (held_.fej) return;
    keyDown(fej);
    held_ = Held{.fej = fej, .down = true, .waitUp = true, .first = true,
                 .dir = (fej & (FEJ_UP | FEJ_DOWN | FEJ_LEFT | FEJ_RIGHT)) != 0, .next = clock_ + std::uint32_t(repeatDelay_) + 10};
}

void FrontEnd::holdRelease(std::uint32_t fej) {
    if (held_.fej && (held_.fej & fej)) held_.down = false;
}

void FrontEnd::holdTick() {
    if (!held_.fej) return;
    const auto due = [&] { held_.next = clock_ + std::uint32_t(repeatDelay_) + (std::exchange(held_.first, false) ? 0x14u : 0u); };
    if (held_.upNext) return held_.upNext = false, keyUp(held_.fej), due();
    if (held_.waitUp) {
        if (held_.down && clock_ <= held_.next) return;
        held_.waitUp = false, keyUp(held_.fej), due();
        if (!held_.down) held_ = {};
        return;
    }
    if (!held_.down) { held_ = {}; return; }
    if (held_.dir && clock_ > held_.next) keyDown(held_.fej), held_.upNext = true, repeatDelay_ = 6;
}

// Port addition (the exe's PC keyboard confirms with D = FEJ_BUTC only): Enter confirms too, unless the focused object
// reads Enter itself (layout key mask 0x0d / FEJ_CR, the Edit boxes) or the screen has a chat line (Enter sends it).
bool FrontEnd::enterConfirms() {
    if (stack_.empty()) return false;
    const Screen& s = screen();
    for (std::size_t i = 0; i < s.layout().objects.size(); ++i)
        if (s.layout().objects[i].type == int(formats::LayoutObjectType::Chat) && s.visible(int(i))) return false;
    if (const int f = s.focus(); f >= 0)
        for (const auto& m : s.layout().objects[std::size_t(f)].messages)
            if (keyMatches(m.keyMask, 0x0D)) return false;
    return true;
}

// Hotkeys: Input_readKeyboard 0x42E344 puts the table-0x57E030 index of a held key into the device record +2, which
// the FE loop 0x45B88E sends as SM_HOTKEY (ECX = index) to the screen handler before the buttons. [INFERENCE] the key
// word still reaches the screen (CREDITS 0x4FE7D8 and FOPTION react to Esc 0x1B, which is also hotkey 1).
void FrontEnd::keyboardKey(int scan, bool shift, bool caps, bool ctrl, bool alt, bool hold) {
    KeyboardInput k = keyboardInput(scan, shift, caps, ctrl, alt);
    bool typing = false;
    if (!stack_.empty()) {
        const Screen& s = screen();
        const int f = s.focus();
        typing = f >= 0 && s.layout().objects[std::size_t(f)].type == int(formats::LayoutObjectType::Edit) && s.inputMode(f) == 1;
    }
    if (scan == 0x1C && !typing && enterConfirms()) k.fej = FEJ_BUTC;
    hold ? kbPad_ |= padOf(k.fej) : kbTap_ |= padOf(k.fej); // the keyboard device (Controller Select)
    const int hk = hotkeyIndex(scan);
    if (capturing()) { // network game: into this machine's next record
        if (hk && !typing) cap_.hotkeys.push_back(hk);
        if (k.fej && !typing) cap_.fejPressed |= k.fej, cap_.fej |= hold ? k.fej : 0u;
        if (k.word) (hold ? cap_.word : cap_.wordTap) = k.word;
        return;
    }
    if (hk && !typing && !stack_.empty()) {
        lastInput_ = clock_;
        if (!send(ScreenMsg{.id = SM_HOTKEY, .param1 = hk})) hotkeyDefault(hk);
    }
    if (k.fej && !typing) hold ? holdPress(k.fej) : key(k.fej);
    // 0x45BDAD: a character word goes DOWN on the press and UP when the key comes up (0x65FA00 held word, 0x65FA0A
    // released); `hold == false` (scripts, tests) sends both at once.
    if (k.word && !hold) key(k.word);
    else if (k.word && !heldWord_) keyDown(k.word), heldWord_ = k.word;
}

void FrontEnd::keyboardKeyUp(int scan) {
    KeyboardInput k = keyboardInput(scan, false, false, false, false);
    if (scan == 0x1C) k.fej = FEJ_BUTC; // Enter as confirm (keyboardKey); releasing an unheld bit does nothing
    const std::uint32_t shifted = keyboardInput(scan, true, false, false, false).word;
    kbPad_ &= ~padOf(k.fej);
    if (capturing()) {
        cap_.fej &= ~k.fej;
        if (cap_.word && (cap_.word == k.word || cap_.word == shifted)) cap_.word = 0;
        return;
    }
    if (k.fej) holdRelease(k.fej & ~gamepadFej_);
    if (heldWord_ && (k.word || shifted)) keyUp(std::exchange(heldWord_, 0u));
}

void FrontEnd::resetInput() {
    cap_ = {}, held_ = {}, heldWord_ = 0, pressed_ = -1;
    mergedFej_ = mergedWord_ = 0, mergedBtn_ = false, mergedX_ = mergedY_ = -1;
    kbPad_ = kbTap_ = gamepadFej_ = passButton_ = backButton_ = 0;
    padLevels_.clear();
    dirLatch_ = {}, btnLatch_ = {};
}

void FrontEnd::menuButtons(std::uint32_t up, std::uint32_t down) {
    if (up) holdRelease(up);
    if (!down) return;
    if (held_.fej && !held_.down) holdTick(); // direction released and next button pressed in one frame
    if (down & FEJ_START) {
        // PMCNTRL's only exit is its IC03 button; the other menus use Esc.
        if (inGame_ && inputMode_ == 1 && !stack_.empty()) deliver(screen().find("IC03"), "OM_BUTTON_UP", FEJ_BUTA);
        else keyboardKey(0x01, false, false, false, false);
        return;
    }
    if (inGame_ && !stack_.empty() && screen().focus() < 0) {
        // PMPAUSG/PMPAUST name a missing LN01; the first interactive object in file order is Exit.
        if (const int resume = screen().find("RESM"); screen().interactive(resume)) setFocus(resume);
    }
    const auto button = down & (~down + 1); // one held button at a time (lowest new bit)
    if ((button & (FEJ_BUTA | FEJ_BUTB | FEJ_BUTC)) && !stack_.empty() && screen().focus() >= 0 &&
        !screen().enabled(screen().focus())) return;
    holdPress(button);
}

void FrontEnd::setGamepadPads(const std::vector<std::optional<std::uint32_t>>& pads) {
    std::uint32_t levels = 0, removed = 0;
    for (std::size_t i = 0; i < pads.size(); ++i) {
        if (pads[i]) levels |= *pads[i];
        else if (i < padLevels_.size()) removed |= padLevels_[i].value_or(0);
        if (inputMode_ != 1 || i + 2 >= dirLatch_.size()) continue;
        // A complete tap can fall between session records. Unplug is cancellation, not a Start release.
        if (pads[i]) {
            dirLatch_[i + 2] |= std::uint8_t(*pads[i] & 0xC);
            btnLatch_[i + 2] |= std::uint16_t(*pads[i] & 0x3000);
        } else dirLatch_[i + 2] = 0, btnLatch_[i + 2] = 0;
    }
    padLevels_ = pads;
    // Controller Select already handles side changes and the host Start release through deviceWords.
    if (inputMode_ == 1) levels &= ~(inGame_ ? 0xCu : 0x200Cu);
    auto accepts = [&](std::uint32_t button) {
        if (stack_.empty() || screen().focus() < 0) return false;
        const int focus = screen().focus();
        for (const auto& m : screen().layout().objects[std::size_t(focus)].messages)
            if (keyMatches(m.keyMask, button) && modeMatches(m.flag, screen().inputMode(focus))) return true;
        return false;
    };
    // Port shortcuts: keep explicit layout actions, otherwise South confirms and Back acts as Esc.
    // Keep the chosen mapping until release even when the press changes the screen.
    const auto raw = fejOf(levels);
    if ((raw & FEJ_BUTB) && !passButton_) {
        if (accepts(FEJ_BUTB)) passButton_ = FEJ_BUTB;
        else if (accepts(FEJ_BUTC)) passButton_ = FEJ_BUTC;
        else passButton_ = inGame_ || accepts(FEJ_BUTA) ? FEJ_BUTA : FEJ_BUTC;
    }
    if ((raw & FEJ_SELECT) && !backButton_) backButton_ = accepts(FEJ_SELECT) ? FEJ_SELECT : FEJ_START;
    auto mapped = [&](std::uint32_t bits) {
        return (bits & ~(FEJ_BUTB | FEJ_SELECT)) | (bits & FEJ_BUTB ? passButton_ : 0u) | (bits & FEJ_SELECT ? backButton_ : 0u);
    };
    const auto next = mapped(raw), cancelled = mapped(fejOf(removed));
    if (!(raw & FEJ_BUTB)) passButton_ = 0;
    if (!(raw & FEJ_SELECT)) backButton_ = 0;
    const auto previous = std::exchange(gamepadFej_, next);
    const auto down = next & ~previous;
    if (capturing()) {
        cap_.fejPressed |= down;
        return;
    }
    const auto keyboard = fejOf(kbPad_);
    const auto up = previous & ~next & ~keyboard;
    if (held_.fej & up & cancelled) held_ = {};
    menuButtons(up, down & ~keyboard);
}

void FrontEnd::setInputMode(int mode) {
    inputMode_ = mode;
    kbTap_ = 0, dirLatch_ = {}, btnLatch_ = {};
}

// 0x481264 -> 0x480D24 per local device; key = registry index (0x4813D0 at start-up 0x42E192: the keyboard, class 1
// type 1, reader 0x42E2D0 = key 0; the mouse, class 2 type 2 = key 1, never written (0x480D43); joysticks, class 3,
// type 6 = keys 2.. — only keys 0..3 fit the record). The device word after the 0x480B40 latches (mode 1: 0x480AD4 on
// left 8 / right 4; always 0x480A40 on 0x2000 / 0x1000), class 1 masked to 0xC00F (0x480D7D, so the keyboard never
// reports start), gives the slot word type | key << 5 | direction nibble << 10 | 0x4000 when 0x2000 comes up.
void FrontEnd::deviceWords(net::Record& r) {
    const std::size_t n = std::min<std::size_t>(net::kRecordWords - net::kPadWord, 2 + padLevels_.size());
    for (std::size_t k = 0; k < n; ++k) {
        if (k == 1) continue; // the mouse
        if (k && !padLevels_[k - 2]) continue;
        std::uint32_t w = k == 0 ? (kbPad_ | std::exchange(kbTap_, 0u)) : *padLevels_[k - 2];
        for (const std::uint32_t b : {8u, 4u}) {
            if (w & b) dirLatch_[k] = std::uint8_t(dirLatch_[k] | b), w &= ~b;
            else if (dirLatch_[k] & b) dirLatch_[k] = std::uint8_t(dirLatch_[k] & ~b), w |= b;
        }
        for (const std::uint32_t b : {0x2000u, 0x1000u}) {
            if (w & b) btnLatch_[k] = std::uint16_t(btnLatch_[k] | b), w &= ~b;
            else if (btnLatch_[k] & b) btnLatch_[k] = std::uint16_t(btnLatch_[k] & ~b), w |= b;
        }
        if (k == 0) w &= 0xC00F;
        r[std::size_t(net::kPadWord) + k] = (k ? 6u : 1u) | std::uint32_t(k) << 5 | (w & 0xF) << 10 | (w & 0x2000 ? 0x4000u : 0u);
    }
}

net::Record FrontEnd::buildRecord() {
    net::Record r(net::kRecordWords);
    r[0] = cap_.fej | gamepadFej_ | std::exchange(cap_.fejPressed, 0u);
    if (cap_.ptrDirty || cap_.btnPressed) {
        const bool btn = cap_.btn || cap_.btnPressed;
        r[1] = std::uint32_t(cap_.x & 0x3FF) | std::uint32_t(cap_.y & 0x3FF) << 10 | std::uint32_t(btn) << 20 | 1u << 21;
        cap_.ptrDirty = cap_.btnPressed && !cap_.btn; // clicked within one record: the release goes in the next
        cap_.btnPressed = false;
    }
    r[2] = cap_.word ? cap_.word : std::exchange(cap_.wordTap, 0u);
    if (!cap_.hotkeys.empty()) r[3] = std::uint32_t(cap_.hotkeys.front()), cap_.hotkeys.pop_front();
    if (inputMode_ == 1) {
        deviceWords(r);
        if (frameDriven_) r[1] |= net::kControllerSelectRecord;
    } else kbTap_ = 0;
    return r;
}

// One session frame (0x460E44(4)): the record of the input owner machine 0x6605EA (0 = the host; the machine whose
// F11 / F12 box is up, 0x487283 / 0x4872C0, reset by the box callbacks 0x477DC8 / 0x48730C) gives buttons, pointer
// and key word; only the hotkey word is merged across machines (0x460D58: the first non-zero, its machine 0x6605EB).
// Controller Select first (0x45B88E), then the hotkey, buttons (held repeat 0x45B860), pointer, key word.
void FrontEnd::applyFrame() {
    std::uint32_t fej = 0, ptr = 0, word = 0, hk = 0;
    for (std::size_t m = 0; m < frame_.size(); ++m)
        if (!hk && frame_[m].size() >= std::size_t(net::kRecordWords) && frame_[m][3]) hk = frame_[m][3], hotkeyMachine_ = int(m);
    if (std::size_t(inputOwner_) < frame_.size() && frame_[std::size_t(inputOwner_)].size() >= std::size_t(net::kRecordWords)) {
        const net::Record& r = frame_[std::size_t(inputOwner_)];
        fej = r[0], ptr = r[1], word = r[2];
    }
    applying_ = true;
    if (inputMode_ == 1 && !stack_.empty()) send(ScreenMsg{.id = SM_CONTROLLER_SELECT});
    if (hk && !stack_.empty()) {
        lastInput_ = clock_;
        if (!send(ScreenMsg{.id = SM_HOTKEY, .param1 = int(hk)})) hotkeyDefault(int(hk));
    }
    const std::uint32_t up = mergedFej_ & ~fej, down = fej & ~mergedFej_;
    mergedFej_ = fej;
    menuButtons(up, down);
    if (ptr >> 21 & 1) {
        const int x = int(ptr & 0x3FF), y = int(ptr >> 10 & 0x3FF);
        const bool b = ptr >> 20 & 1;
        if (x != mergedX_ || y != mergedY_) mergedX_ = x, mergedY_ = y, pointerMove(x, y);
        if (b != mergedBtn_) b ? pointerDown(x, y) : pointerUp(x, y);
        mergedBtn_ = b;
    }
    if (word != mergedWord_) {
        if (mergedWord_) keyUp(mergedWord_);
        if (word) keyDown(word);
        mergedWord_ = word;
    }
    applying_ = false;
}

// Session running (host after the lobby start, client on the Start): every machine starts from the same state — the
// host's 0x477D00 sync (the Start setup: seed, selection block, options fields, user tables; gameplay::applyNetStart),
// an empty Controller Select table (0x4666CC on connect), input owner machine 0 (0x6605EA), FE clock 0, Match Select
// entered afresh from MLTIPLYR.
void FrontEnd::beginLockstep() {
    net::Session& s = *netGame->session;
    try {
        std::string reason;
        const auto r = gameplay::decodeNetRecipe(s.setup(), &reason);
        if (!r) throw std::runtime_error(reason);
        if (r->options.empty() || r->userTables.empty()) throw std::runtime_error("Missing front-end options or team tables.");
        if (!s.isHost()) gameplay::applyNetStart(*game_, *r);
        netGame->ballPhysics = r->ballPhysics;
        game_->useMatchOptions = false;
        game_->seed = r->seed, game_->inputRng_.seed(game_->inputSeed_ = r->seed); // 0x477988 -> 0x466FA0
    } catch (const std::exception& e) {
        log::error("net: {}", e.what());
        netNotice_ = e.what();
        s.rejectSetup();
        endNetGame();
        gotoScreen("MLTIPLYR");
        return;
    }
    netGame->lockstep = netGame->started = true, net.gameRunning = true, netGame->frames = 0;
    game_->selection.controllers.reset();
    clock_ = clockMs_ = lastInput_ = 0;
    resetInput();
    sample3_ = 0, pointerMode_ = false, inputOwner_ = hotkeyMachine_ = 0;
    setInputMode(0);
    pending_.reset();
    switchNow("MATCHSEL", false);
    previous_ = "MLTIPLYR";
}

void FrontEnd::lockstepTick(std::uint32_t ms) {
    net::Session& s = *netGame->session;
    s.poll(NetGame::now());
    sample3_ += ms * 3; // one record per 1/30 s (tick callback 0x41B704 -> command 0x18), none banked while stalled
    while (sample3_ >= 100 && s.canSubmit()) s.submit(buildRecord()), sample3_ -= 100;
    sample3_ = std::min(sample3_, 100u);
    s.poll(NetGame::now());
    while (!match_ && netGame) {
        auto f = s.nextFrame();
        if (!f) break;
        frame_ = std::move(*f), ownMachine_ = s.machine();
        const std::uint32_t k = netGame->frames++;
        applyFrame();
        logicTick((k + 1) * 100 / 3 - k * 100 / 3);
    }
}

void FrontEnd::setFrameDriven(bool on, int machine) {
    frameDriven_ = on, drivenFrames_ = 0, inputOwner_ = hotkeyMachine_ = 0, ownMachine_ = machine;
    resetInput();
}

void FrontEnd::runFrame(net::Frame f, int owner) {
    for (auto& record : f)
        if (net::controllerSelectRecord(record) != (inputMode_ == 1)) record.clear();
    frame_ = std::move(f), inputOwner_ = owner;
    const std::uint32_t k = drivenFrames_++;
    applyFrame();
    logicTick((k + 1) * 100 / 3 - k * 100 / 3);
}

void FrontEnd::tick(std::uint32_t ms) {
    if (netGame && netGame->session) {
        net::Session& s = *netGame->session;
        if (netGame->started || netGame->lockstep) s.poll(NetGame::now());
        if (!netGame->lockstep && s.state() == net::State::Running) {
            beginLockstep();
            if (!netGame) return;
        }
        if (s.state() == net::State::Ended && (netGame->started || netGame->lockstep) && !netGame->matchRequested) {
            log::info("net: {}", s.endReason());
            endNetGame();
            gotoScreen("MATCHSEL");
        } else if (netGame->lockstep) return lockstepTick(ms);
    }
    if (!netNotice_.empty() && !pending_ && !match_ && !stack_.empty() && !inGame_) messageBox(std::exchange(netNotice_, {}), 0);
    if (inputMode_ == 1 && !stack_.empty()) { // this machine alone: its record is the frame
        net::Record r(net::kRecordWords);
        deviceWords(r);
        frame_ = {std::move(r)}, ownMachine_ = 0;
        send(ScreenMsg{.id = SM_CONTROLLER_SELECT});
    } else kbTap_ = 0;
    logicTick(ms);
}

void FrontEnd::logicTick(std::uint32_t ms) {
    clockMs_ += ms;
    clock_ += clockMs_ / 10;
    clockMs_ %= 10;
    holdTick();
    if (pending_) {
        std::string n = *std::exchange(pending_, std::nullopt);
        switchNow(n, false);
    }
    if (!stack_.empty()) screen().tickObjects(ms), send(ScreenMsg{.id = SM_TICK});
    if (!stack_.empty()) pumpVideoAudio(screen());
    if (pending_) {
        std::string n = *std::exchange(pending_, std::nullopt);
        switchNow(n, false);
    }
    flushSfx();
}

std::uint64_t FrontEnd::NetGame::now() { return net::nowMs(); }

void FrontEnd::requestMatch(gameplay::MatchSetup s) {
    if (lockstep()) {
        netGame->matchRequested = true; // the app continues the session's frames into the match
        s.options.ballPhysics = netGame->ballPhysics;
    }
    match_ = std::move(s);
}

std::vector<std::uint8_t> FrontEnd::sharedFile(const std::string& tag, const std::function<std::vector<std::uint8_t>()>& read) {
    if (!lockstep() || !netGame->session) return read();
    net::Session& s = *netGame->session;
    if (s.isHost()) { // 0x1F: size then data to every client, delivered before the front end goes on
        auto b = read();
        s.shareFile(tag, b);
        do {
            s.poll(NetGame::now());
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        } while (!s.settled() && s.state() != net::State::Ended);
        return b;
    }
    for (;;) { // 0x21: blocks until the server's copy has arrived (like the exe's receive loop)
        s.poll(NetGame::now());
        if (auto b = s.takeFile(tag)) return std::move(*b);
        if (s.state() == net::State::Ended) throw std::runtime_error("network game ended while receiving " + tag);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

// Event-queue boxes of a running game (0x4783DC): a machine left (event 4, posted by the net callback code 2 via
// 0x477E0C) -> FCLG 0x54 "%s has left the game"; out of sync (event 5, code 3 via 0x477E78: hang-up, table reset)
// -> FCLG 0x418 "Game out of sync.", here on the session's state-hash desync. Shown at the next front-end tick.
void FrontEnd::endNetGame() {
    if (netGame && netGame->session && netGame->lockstep) {
        const net::Session& s = *netGame->session;
        if (s.state() == net::State::Desynced) netNotice_ = game().data.string(0x418);
        else if (s.state() == net::State::Ended && s.lostMachine() < 0 && s.endReason() != "hung up") netNotice_ = s.endReason();
        else if (s.state() == net::State::Ended && s.lostMachine() >= 0 && std::size_t(s.lostMachine()) < s.roster().size()) {
            netNotice_ = game().data.string(0x54);
            if (const auto p = netNotice_.find("%s"); p != std::string::npos) netNotice_.replace(p, 2, s.roster()[std::size_t(s.lostMachine())].name);
        }
    }
    if (netGame && netGame->session && netGame->session->state() != net::State::Ended) netGame->session->hangUp(NetGame::now());
    netGame.reset();
    game_->selection.controllers.reset(); // 0x4666CC on leaving the network game (0x4782B6)
    ownMachine_ = inputOwner_ = hotkeyMachine_ = 0;
    net = {};
}

std::vector<DrawCommand> FrontEnd::draw() {
    std::vector<DrawCommand> out;
    std::size_t base = stack_.size();
    while (base > 0 && stack_[base - 1].screen->layout().isPopup) --base;
    if (base > 0) --base;
    for (std::size_t i = base; i < stack_.size(); ++i) {
        auto d = stack_[i].screen->draw();
        out.insert(out.end(), std::make_move_iterator(d.begin()), std::make_move_iterator(d.end()));
    }
    return out;
}

} // namespace f99::ui
