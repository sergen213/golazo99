// FrontEnd runtime: screen stack + the LAY/INC/VIS message system (EXE object dispatcher 0x488104 grammar,
// screen switch 0x45B618, MESSAGE pop-up 0x487710 / handler 0x487D44). See docs/FRONTEND.md.
#include "f99/ui/frontend.hpp"

#include "f99/file.hpp"
#include "f99/log.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>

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
    std::from_chars(s.data(), s.data() + s.size(), v);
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

// keyMask field (0x488A68): optional '-' prefix, FEMSG symbol or integer. 0 matches any input.
bool keyMatches(std::string_view mask, std::uint32_t key) {
    bool negate = !mask.empty() && mask.front() == '-' && mask.size() > 1 && !std::isdigit(static_cast<unsigned char>(mask[1]));
    if (negate) mask.remove_prefix(1);
    std::uint32_t m = mask.starts_with("FEJ_") ? fejBit(mask) : std::uint32_t(toInt(mask));
    if (m == 0) return !negate;
    bool hit = (m & key) != 0;
    return negate ? !hit : hit;
}

// flag field: 1 -> 1, 0 -> 0, anything else -> 0xFF (any input mode); see LAYOUT.md "Messages".
bool modeMatches(std::string_view flag, int mode) {
    if (flag == "0") return mode == 0;
    if (flag == "1") return mode == 1;
    return true;
}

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
        return reg;
    }();
    return r;
}

FrontEnd::FrontEnd(Resources& res, gameplay::Game& game, AudioSink* audio) : res_(&res), game_(&game), audio_(audio) {
    for (auto& ref : listScreens(res.gameRoot()))
        if (ref.kind != ScreenKind::Pause) refs_.emplace(ref.name, ref);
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

void FrontEnd::gotoScreen(std::string_view name) { pending_ = upper(name); }

void FrontEnd::pushPopup(std::string_view name) { switchNow(upper(name), true); }

void FrontEnd::closePopup(int result) {
    if (stack_.size() < 2) return;
    send(ScreenMsg{.id = SM_PURGE}); // 0x486B30: SM_PURGE then SM_DESTROY on every pop
    send(ScreenMsg{.id = SM_DESTROY});
    stack_.pop_back();
    send(ScreenMsg{.id = SM_DIALOG_RETURN, .param1 = result});
}

// 0x487710: up to 5 lines of 261 px (0x105) in LIN1..LIN5, word-wrapped at spaces; BTN2 only for two-button sets.
void FrontEnd::messageBox(std::string text, int buttons) {
    switchNow("MESSAGE", true);
    Screen& s = screen();
    int lin = s.find("LIN1");
    auto font = lin >= 0 ? res_->font(ScreenKind::FrontEnd, s.layout().objects[std::size_t(lin)].intProp("FONTID", 0)) : nullptr;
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
    for (int i = 0; i < 5; ++i) s.setText("LIN" + std::to_string(i + 1), i < int(lines.size()) ? lines[std::size_t(i)] : std::string());
    if (buttons < 2) s.show("BTN2", false);
}

void FrontEnd::switchNow(const std::string& name, bool popup) {
    auto it = refs_.find(name);
    if (it == refs_.end()) {
        log::warn("front end: no screen '{}'", name);
        return;
    }
    if (!popup) {
        if (!stack_.empty() && currentName() != name) previous_ = stack_.front().screen->ref().name;
        while (!stack_.empty()) {
            send(ScreenMsg{.id = SM_PURGE});
            send(ScreenMsg{.id = SM_DESTROY});
            stack_.pop_back();
        }
    }
    groupFocus_.clear();
    stack_.push_back({std::make_unique<Screen>(Screen::load(*res_, it->second))});
    Screen& s = screen();
    send(ScreenMsg{.id = SM_INIT});
    // HILITEPANE object receives OM_HILITE on entry (fires its OM_HILITE message lines).
    if (int f = s.focus(); f >= 0) deliver(f, "OM_HILITE", 0);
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

void FrontEnd::sfx(int fesfx) {
    if (audio_ && fesfx >= 0 && fesfx != FESFX_NONE) audio_->sfx(fesfx);
}
void FrontEnd::music(std::string_view track) {
    if (audio_) audio_->music(track);
}

// An object receiving `trigger` (OM_*) with input `key` fires every matching Message line.
void FrontEnd::deliver(int object, std::string_view trigger, std::uint32_t key) {
    if (stack_.empty() || object < 0) return;
    Screen& s = screen();
    if (std::size_t(object) >= s.layout().objects.size()) return;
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
    if (!m.sfx.empty()) sfx(symbol(m.sfx));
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
        s.setInputMode(t, s.inputMode(t) ^ 1);
        deliver(t, "OM_SWITCHMODE", 0);
    } else if (iequals(op, "OM_BUTTON_UP") || iequals(op, "OM_BUTTON_DOWN")) {
        std::uint32_t k = m.param2.starts_with("FEJ_") ? fejBit(m.param2) : std::uint32_t(symbol(m.param2, 0));
        deliver(t, op, k);
    } else if (op.starts_with("OMLIST_")) listOp(t, op);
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

void FrontEnd::listOp(int t, std::string_view op) {
    Screen& s = screen();
    const auto& o = s.layout().objects[std::size_t(t)];
    auto& l = s.list(s.name(t));
    int n = l.size();
    if (n == 0) return;
    int cols = std::max(1, o.intProp("NUMCOLUMNS", 1)), lines = std::max(1, o.intProp("NUMLINES", 1));
    bool wrap = o.intProp("WRAPROUND", 0) != 0;
    int step = 0;
    if (iequals(op, "OMLIST_CURRIGHT")) step = 1;
    else if (iequals(op, "OMLIST_CURLEFT")) step = -1;
    else if (iequals(op, "OMLIST_CURDOWN")) step = cols;
    else if (iequals(op, "OMLIST_CURUP")) step = -cols;
    else if (iequals(op, "OMLIST_LINEDOWN")) l.top = std::clamp(l.top + cols, 0, std::max(0, n - cols * lines));
    else if (iequals(op, "OMLIST_LINEUP")) l.top = std::max(0, l.top - cols);
    if (step) {
        int v = l.selected + step;
        l.selected = wrap ? ((v % n) + n) % n : std::clamp(v, 0, n - 1);
    }
    if (l.selected < l.top) l.top = l.selected - l.selected % cols;
    if (l.selected >= l.top + cols * lines) l.top = l.selected - l.selected % cols - cols * (lines - 1);
}

void FrontEnd::setFocus(int t) {
    Screen& s = screen();
    int prev = s.focus();
    if (prev == t) return;
    s.setFocus(t);
    if (const std::string* g = s.layout().objects[std::size_t(t)].prop("GROUPID")) groupFocus_[upper(*g)] = t;
    deliver(prev, "OM_UNHILITE", 0);
    if (!stack_.empty() && &screen() == &s) deliver(t, "OM_HILITE", 0);
}

void FrontEnd::pointerMove(int x, int y) {
    if (stack_.empty()) return;
    int t = screen().hitTest(x, y);
    if (t >= 0) setFocus(t);
}

void FrontEnd::pointerDown(int x, int y) {
    lastInput_ = clock_;
    if (stack_.empty()) return;
    pressed_ = screen().hitTest(x, y);
    screen().setPressed(pressed_);
    Screen* origin = &screen();
    if (pressed_ >= 0) {
        setFocus(pressed_);
        deliver(pressed_, "OM_BUTTON_DOWN", FEJ_MOUSEL);
    }
    // Every input also reaches the screen handler as SM_BUTTON_DOWN/UP (title / legal / video use it).
    if (!stack_.empty() && &screen() == origin) send(ScreenMsg{.id = SM_BUTTON_DOWN, .sender = pressed_, .key = FEJ_MOUSEL, .param1 = x, .param2 = y});
}

void FrontEnd::pointerUp(int x, int y) {
    if (stack_.empty()) return;
    int t = screen().hitTest(x, y);
    screen().setPressed(-1);
    int p = std::exchange(pressed_, -1);
    Screen* origin = &screen();
    if (t >= 0 && t == p) deliver(t, "OM_BUTTON_UP", FEJ_MOUSEL);
    if (!stack_.empty() && &screen() == origin && !pending_) send(ScreenMsg{.id = SM_BUTTON_UP, .sender = t, .key = FEJ_MOUSEL, .param1 = x, .param2 = y});
}

void FrontEnd::key(std::uint32_t fej) {
    lastInput_ = clock_;
    if (stack_.empty()) return;
    Screen& s = screen();
    if (s.focus() < 0) s.navigate("FEJ_DOWN"); // first interactive object
    deliver(s.focus(), "OM_BUTTON_DOWN", fej);
    if (!stack_.empty() && &screen() == &s) send(ScreenMsg{.id = SM_BUTTON_DOWN, .sender = s.focus(), .key = fej});
    if (!stack_.empty() && &screen() == &s) deliver(s.focus(), "OM_BUTTON_UP", fej);
    if (!stack_.empty() && &screen() == &s && !pending_) send(ScreenMsg{.id = SM_BUTTON_UP, .sender = s.focus(), .key = fej});
}

void FrontEnd::tick(std::uint32_t ms) {
    clockMs_ += ms;
    clock_ += clockMs_ / 10;
    clockMs_ %= 10;
    if (pending_) {
        std::string n = *std::exchange(pending_, std::nullopt);
        switchNow(n, false);
    }
    if (!stack_.empty()) screen().tickObjects(), send(ScreenMsg{.id = SM_TICK});
    if (pending_) {
        std::string n = *std::exchange(pending_, std::nullopt);
        switchNow(n, false);
    }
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
