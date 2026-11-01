#pragma once
// Front-end / pause-menu / pop-up screens: resource resolution, renderer-agnostic draw commands in
// the 640x480 virtual space, interaction model (hit-test, focus navigation, activation) and the
// screen-navigation graph. Formats: docs/formats/LAYOUT.md.
#include "f99/formats/big.hpp"
#include "f99/formats/ffn.hpp"
#include "f99/formats/fsh.hpp"
#include "f99/formats/layout.hpp"
#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace f99::ui {

inline constexpr int kVirtualWidth = 640, kVirtualHeight = 480;

// textID -> FCLG string index (nullopt = no string). Static table extracted from the retail EXE by
// reverse/ui/exe_tables.py (VA 0x5835c4, read by 0x48d4c0); see docs/formats/LAYOUT.md.
[[nodiscard]] std::optional<std::uint16_t> textIndex(int textId);

enum class Language { English, French, German, Italian, Spanish, Swedish, Dutch, Brazilian };
[[nodiscard]] const char* languageCode(Language l);   // FC<code>.BIN: ENG FRE GER ITA SPA SWE DUT BRP
[[nodiscard]] const char* languageShapeTag(Language l); // TITLE=1 image entry: ENGL FRAN GERM ...
std::optional<Language> parseLanguage(std::string_view code);

// Screen families differ in where shared art/fonts live and which font table fontID indexes.
enum class ScreenKind { FrontEnd, Pause, Popup };

struct ScreenRef {
    std::string name;            // upper case directory / file stem, e.g. "MATCHSEL", "PUGOAL"
    ScreenKind kind = ScreenKind::FrontEnd;
    std::filesystem::path dir;   // DATA/FEART/<name>, DATA/BEART/<name>, DATA/POPUPS
};
// Every screen with a <name>.LAY (loose or in <name>.BIG) under DATA/FEART, DATA/BEART, DATA/POPUPS.
std::vector<ScreenRef> listScreens(const std::filesystem::path& gameRoot);

struct ScreenGraphEdge {
    std::string_view screen, object, destination; // object "-" = state dependent (no object compare)
    std::uint32_t handler = 0, site = 0;      // EXE addresses (handler entry, `mov eax,<name>` site)
};
// Edges recovered from FIFA99.EXE screen handlers by reverse/ui/screen_graph.py (static table).
std::span<const ScreenGraphEdge> exeScreenGraph();

class Resources {
public:
    Resources(std::filesystem::path gameRoot, Language lang);
    [[nodiscard]] const std::filesystem::path& gameRoot() const { return root_; }
    [[nodiscard]] Language language() const { return lang_; }
    void setLanguage(Language l);
    // cp1252 string for a layout textID, nullptr when unknown or unmapped.
    [[nodiscard]] const std::string* text(int textId) const;
    // FC<lang>.BIN string by index (the exe's 0x45C374), nullptr when out of range.
    [[nodiscard]] const std::string* string(std::size_t index) const { return index < strings_.size() ? &strings_[index] : nullptr; }
    // Font for a fontID of the given screen family (nullptr when the table slot is empty / file missing).
    std::shared_ptr<const formats::FfnFont> font(ScreenKind kind, int fontId);
    [[nodiscard]] static const char* fontFile(ScreenKind kind, int fontId); // nullptr when out of table
    // Parsed loose FSH file (shared while any screen/draw command holds it). nullptr when it does not parse.
    std::shared_ptr<const formats::FshFile> fshFile(const std::filesystem::path& file);

private:
    std::filesystem::path root_;
    Language lang_;
    std::vector<std::string> strings_;
    std::map<std::string, std::shared_ptr<const formats::FfnFont>> fonts_;
    std::map<std::string, std::weak_ptr<const formats::FshFile>> fsh_;
};

// ---- Draw commands (640x480 virtual space, painter's order = vector order) -------------------

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
    [[nodiscard]] bool contains(int px, int py) const { return px >= x && py >= y && px < x + w && py < y + h; }
};

struct DrawImage {
    std::shared_ptr<const formats::FshFile> file; // keeps the bitmap alive
    const formats::FshBitmap* bitmap = nullptr;   // RGBA8, top-down
    Rect src, dst;
    // ALPHABLEND/TRANSPARENT_* keys as authored. Informational: the retail D3D driver (D3DA.DLL 0x60004358)
    // enables SRCALPHA/INVSRCALPHA blending and an alpha>0 test once and never toggles them, so every
    // textured draw is alpha-blended; composite() does the same.
    bool alphaBlend = true;
};
struct DrawRect {
    Rect rect;
    std::uint32_t argb = 0;
    bool outline = false; // objecttype 13 draws a 1-pixel frame, 12 a filled (alpha-blended) box
};
enum class TextAlign { Left = 0, Center = 1, Right = 2 };
struct DrawText {
    std::string text; // cp1252
    std::shared_ptr<const formats::FfnFont> font;
    std::uint32_t argb = 0xFFFFFFFF, shadowArgb = 0; // shadow drawn at +1,+1 when alpha != 0
    TextAlign align = TextAlign::Left;
    Rect box; // text starts at box.y; alignment uses box.x / box.w
};
struct DrawCommand {
    int z = 0;
    int object = -1; // index into Screen::layout().objects
    std::variant<DrawImage, DrawRect, DrawText> cmd;
};

// Glyph placement for DrawText (shared by renderers): calls fn(glyph, dstX, dstY) per glyph.
template <class F> void layoutText(const DrawText& t, F&& fn);
[[nodiscard]] int textWidth(const formats::FfnFont& f, std::string_view s);

// Text colour table (EXE 0x57f2b4, 8 bytes per id: ARGB colour, ARGB shadow). textColourID 0..15.
[[nodiscard]] std::pair<std::uint32_t, std::uint32_t> textColour(int id);

enum class ButtonState { Normal, Hilited, Pressed, Disabled };

struct Activation {
    std::string object;              // sender
    formats::LayoutMessage message;  // matching Message line
    std::optional<std::string> gotoScreen; // SM_GOTO_SCREEN resolved through exeScreenGraph()
};

struct UnresolvedRef {
    std::string object, kind, what; // kind: image|font|text
};

class Screen {
public:
    static Screen load(Resources& res, const ScreenRef& ref); // throws on unreadable LAY
    [[nodiscard]] const ScreenRef& ref() const { return ref_; }
    [[nodiscard]] const formats::ScreenLayout& layout() const { return layout_; }
    struct Source {
        std::string file; // "MATCHSEL.LAY" (BIG member or loose file)
        formats::LayoutDocument doc;
    };
    [[nodiscard]] const std::vector<Source>& sources() const { return sources_; } // LAY, then INC / VIS when present

    // Draw list for the current interaction state (focused button drawn hilited).
    [[nodiscard]] std::vector<DrawCommand> draw();
    // References that did not resolve during the last draw().
    [[nodiscard]] const std::vector<UnresolvedRef>& unresolved() const { return unresolved_; }
    [[nodiscard]] int resolvedCount() const { return resolved_; }

    // Interaction.
    [[nodiscard]] int focus() const { return focus_; } // object index or -1
    void setFocus(int object) { focus_ = object; }
    [[nodiscard]] int hitTest(int x, int y) const; // topmost interactive object at the point, -1 if none
    // FEJ_UP/DOWN/LEFT/RIGHT (or any FEJ_* name): follows "OM_BUTTON_UP, 0, <key>, <target>, OM_HILITE".
    bool navigate(std::string_view key);
    // Messages fired by releasing `key` on the focused object (FEJ_BUTC = confirm, FEJ_MOUSEL = click).
    [[nodiscard]] std::vector<Activation> activate(std::string_view key) const;
    [[nodiscard]] bool interactive(int object) const;
    [[nodiscard]] Rect bounds(int object) const;

    // ---- Runtime object state: what screen code changes through OM_* messages -------------------
    // Lists (objecttype 4) start empty; screen code fills them (OMLIST_*). One string per "{%s}" column
    // of the object's FORMAT; drawn NUMLINES rows of ITEMHEIGHT from `top`, `selected` hilited.
    struct ListModel {
        std::vector<std::vector<std::string>> items; // cp1252
        std::vector<std::uint32_t> status;           // OMLIST_SETITEMSTATUS per item (bit 0 = greyed)
        int selected = 0, top = 0;
        void reset() { items.clear(), status.clear(), selected = 0, top = 0; } // OMLIST_RESETITEMS
        void add(std::vector<std::string> cols) { items.push_back(std::move(cols)), status.push_back(0); } // OMLIST_ADDITEM
        [[nodiscard]] int size() const { return int(items.size()); }
    };
    [[nodiscard]] int find(std::string_view name) const;   // 0x488D60 (object by OBJECTNAME), -1 when absent
    [[nodiscard]] const std::string& name(int object) const { return layout_.objects.at(std::size_t(object)).name; }
    void show(std::string_view name, bool on = true);      // OM_SHOW / OM_HIDE (no-op for unknown names)
    void enable(std::string_view name, bool on = true);    // OM_ENABLE / OM_DISABLE (disabled shape, no hit)
    void setText(std::string_view name, std::string text); // OMTEXT_SETTEXT / OMBUT_SETTEXT (cp1252)
    void setTextId(std::string_view name, int stringIndex); // OMTEXT_SETTEXTID / OMBUT_SETTEXTID (FCLG string index)
    void setShapeNo(std::string_view name, int index);     // OMPICT_SETSHAPENO / OMBAR_SETSHAPENO (FSH entry index)
    void setCheck(std::string_view name, bool on);         // OMCHECK_SETSTATUS
    [[nodiscard]] bool check(std::string_view name) const; // OMCHECK_GETSTATUS
    void setValue(std::string_view name, int v);           // OMSLIDE_SETVALUE / OMBAR_SETVALUE
    [[nodiscard]] int value(std::string_view name) const;  // OMSLIDE_GETVALUE
    ListModel& list(std::string_view name);                // OMLIST_* (throws std::out_of_range when absent)
    [[nodiscard]] bool visible(int object) const;
    [[nodiscard]] bool enabled(int object) const;
    void setPressed(int object) { pressed_ = object; } // drawn with the depressed shape (mouse held)
    [[nodiscard]] int inputMode(int object) const;      // OM_SWITCHMODE toggles 0/1; Message flag selects lines
    void setInputMode(int object, int mode);

private:
    struct ObjState {
        std::optional<bool> shown;     // overrides the layout's SHOW
        bool disabled = false;
        std::optional<std::string> text;
        int textId = -1, shapeNo = -1, value = 0, mode = 0;
        std::optional<bool> checked;
        ListModel list;
    };
    std::vector<ObjState> state_;
    ObjState* st(std::string_view name);
    Resources* res_ = nullptr;
    ScreenRef ref_;
    std::vector<Source> sources_;
    formats::ScreenLayout layout_;
    std::vector<std::uint8_t> big_;                       // <name>.BIG bytes (empty when absent)
    std::map<std::string, formats::BigEntry> bigMembers_; // lower-case member name
    std::map<std::string, std::shared_ptr<const formats::FshFile>> fshCache_; // resolved fname -> file (may be null)
    std::vector<UnresolvedRef> unresolved_;
    int resolved_ = 0;
    int focus_ = -1;
    int pressed_ = -1;
    std::shared_ptr<const formats::FshFile> resolveFsh(const std::string& fname);
    const formats::FshBitmap* shape(const formats::FshFile& f, const std::string& tag, int index) const;
    int findObjectOrGroup(std::string_view name) const;
};

// RGBA8 640x480 software composite (alpha blending), used by f99-ui-render and the tests.
std::vector<std::uint8_t> composite(const std::vector<DrawCommand>& cmds, int width = kVirtualWidth, int height = kVirtualHeight);

template <class F> void layoutText(const DrawText& t, F&& fn) {
    if (!t.font) return;
    const auto& f = *t.font;
    int pen = t.box.x;
    if (t.align != TextAlign::Left) {
        int w = textWidth(f, t.text);
        pen += t.align == TextAlign::Center ? (t.box.w - w) / 2 : t.box.w - w;
    }
    for (unsigned char c : t.text)
        for (const auto& g : f.glyphs)
            if (g.code == c) {
                fn(g, pen + g.xOffset, t.box.y + g.yOffset);
                pen += g.advance;
                break;
            }
}

} // namespace f99::ui
