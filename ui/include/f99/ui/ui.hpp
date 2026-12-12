#pragma once
// Front-end / pause-menu / pop-up screens: resource resolution, renderer-agnostic draw commands in
// the 640x480 virtual space, interaction model (hit-test, focus navigation, activation) and the
// screen-navigation graph. Formats: docs/formats/LAYOUT.md.
#include "f99/formats/big.hpp"
#include "f99/formats/ffn.hpp"
#include "f99/formats/fsh.hpp"
#include "f99/formats/layout.hpp"
#include "f99/formats/schl.hpp"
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
    // textured draw is alpha-blended; composite() does the same (8-bit 0x2A palettes premultiplied, 0x4B5580).
    bool alphaBlend = true;
    std::shared_ptr<const formats::FshBitmap> owned; // recoloured copy (OMPICT palette entries); `bitmap` points here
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
    std::optional<Rect> clip; // glyph pixels outside are not drawn (the object's clip rect, 0x489974)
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

class VideoPlayer; // ui/src/video.cpp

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
    void setFocus(int object) { focus_ = object, focusHilited_ = true; }
    // OM_UNHILITE to the focused object clears its own hilite while 0x66C278 keeps it (0x4ECE34 after a dialog);
    // OM_HILITE / a focus move sets it again.
    void setFocusHilited(bool on) { focusHilited_ = on; }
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
        std::vector<std::uint32_t> status;           // OMLIST_SETITEMSTATUS 0x84 per item: 2 depressed, 4 disabled colour
        int selected = 0, top = 0;                    // top = first visible item (0x512F88: scroll row * stride + column)
        int subX = 0, subY = 0;                       // pixels past top's column / row: scroll +0x6FC / +0x700 mod the item size
        bool lockHilite = false;                      // OMLIST_LOCKHILITE 0x90 / UNLOCK 0x91 (+0x8C bit 4): cursor shape drawn unfocused (0x5133D6)
        int itemsH = 0;                               // OMLIST_SETNUMITEMSH 0x82 (0 = layout NUMITEMSH, ctor default 1)
        // Items per logical row (+0x6EA): item (row r, column c) of the visible window = top + r * stride + c (0x512FE0).
        [[nodiscard]] int stride(int layoutItemsH) const { return std::max(1, itemsH > 0 ? itemsH : layoutItemsH); }
        // Scroll position in pixels (+0x6FC / +0x700) and back (0x512F88: top = y / ITEMHEIGHT * stride + x / ITEMWIDTH).
        [[nodiscard]] int scrollX(int stride, int iw) const { return top % stride * iw + subX; }
        [[nodiscard]] int scrollY(int stride, int ih) const { return top / stride * ih + subY; }
        void setScroll(int stride, int iw, int ih, int x, int y) { top = y / ih * stride + x / iw, subX = x % iw, subY = y % ih; }
        std::optional<std::string> format;            // OMLIST_SETFORMAT 0x6C (overrides the layout FORMAT)
        // OMLIST_RESETITEMS 0x513EB4: drops the items only; scroll and cursor stay (GETSELECTED clamps, 0x511A60).
        void reset() { items.clear(), status.clear(); }
        void add(std::vector<std::string> cols) { items.push_back(std::move(cols)), status.push_back(0); } // OMLIST_ADDITEM
        [[nodiscard]] int size() const { return int(items.size()); }
        // 0x511A60 (GETSELECTED 0x512C2F / SETCURITEM 0x512C44): the cursor clamped to 0..count - 1.
        int clampSelected() { return selected = selected < 0 || items.empty() ? 0 : std::min(selected, size() - 1); }
    };
    // Formation pitch (objecttype 15, class 0x5103AC..0x511F20): players at screen positions computed by screen code
    // (team management 0x525918/0x525804), drawn by 0x511240 with the GID/GHLID (keeper) or PID/PHLID shapes
    // centred on the position, the shirt number (NUMBERS=1) at FONTXY, and arrow AID<n> at AXY<n> (n = arrow).
    struct FieldModel {
        struct Player {
            int x = 0, y = 0;
            bool keeper = false;
            std::string number;
        };
        std::vector<Player> players;
        int hilite = -1, arrow = -1;
    };
    FieldModel& field(std::string_view name); // throws std::out_of_range when absent
    // Knock-out bracket (objecttype 17, class 0x51B254): round entries filled by screen code (builder 0x51B85C), laid
    // out and drawn by 0x51C24C with the BUBBLEFILE / BUBBLESHAPE shape, clipped to the object, scrolled by +0xDC/+0xE0.
    struct BracketModel {
        struct Tie {
            bool drawn = false;                                  // home team != -1
            std::string home, away;                              // 0x4ABD90 buffer +0x26 (11-char name)
            int homeScore[2] = {-1, -1}, awayScore[2] = {-1, -1}; // per leg, -1 = blank
            bool homeHuman = false, awayHuman = false;           // colour 2, else 4
        };
        std::vector<std::vector<Tie>> rounds;
        std::optional<std::string> winner; // 0x67C7A4 != -1
        bool winnerHuman = false;
        int scrollX = 0, scrollY = 0; // +0xDC / +0xE0
        // Builder 0x51B85C geometry: content size +0x12C / +0x130 (OMSBAR_TELLWIDTH / TELLHEIGHT) and the scroll limits
        // 0x67C7AC / 0x67C7A8; set by Screen::draw (and before a scroll message) from the bubble shape.
        int contentW = 0, contentH = 0, maxX = 0, maxY = 0;
    };
    BracketModel& bracket(std::string_view name); // throws std::out_of_range when absent
    // OMSBAR_* on a scroll target: the TELL answers {content, window, position} along one axis of a list (0x5129BC /
    // 0x512A00 / 0x512A2F / 0x512A65 / 0x512A9F / 0x512AB1) or bracket (0x51B4F9..0x51B63E); nullopt for other objects.
    struct ScrollExtent { int content = 0, window = 0, pos = 0; };
    [[nodiscard]] std::optional<ScrollExtent> scrollExtent(int object, bool vertical);
    void scrollSet(int object, bool vertical, int pos);    // OMSBAR_SETPOSV 0xA3 / SETPOSH 0xA2 (pixels)
    void listClamp(int object, bool vertical);            // list scroll clamps 0x51403C / 0x513F78
    void bracketScroll(int object, std::string_view op);  // OMSBAR_SCROLL* / PAGE* on a bracket (0x51B2A1..)
    // Scroll bar (objecttype 6, ctor 0x51831C, tick 0x5189D8): track along DIRECTION (default 1 = vertical) from
    // 6 px (+0xF8) over DIMBAR - 12 px (+0x120), thumb DIMTHUMB long (+0x140) at +0x118; targets = TARGETID objects.
    struct ScrollBarGeom {
        bool vertical = true;
        float start = 6, track = 0, thumbLen = 0, thumb = 6, cross = 0, barCross = 0; // cross = +0xF4, barCross = +0x11C
        ScrollExtent ext;                                                          // first target's TELL answers
        std::vector<int> targets;
    };
    [[nodiscard]] ScrollBarGeom scrollBar(int object);
    void setScrollThumb(int object, std::optional<float> thumb); // held thumb (the tick leaves it while dragged)
    // Fade text (objecttype 22, class 0x51D004): lines drawn LINEHEIGHT apart with FONTID / ALIGN / TEXTCOLOURID,
    // alpha (step+1)*255/FADESPEED (0x51D140); the step moves one per frame (0x51D220).
    struct FadeModel {
        std::vector<std::string> lines;
        int font = -1;            // +0x110 set by screen code (-1 = layout FONTID)
        int state = 4, step = 0;  // +0x13A (1 fading in, 2 fading out, 4 idle), +0x138
        void clear() { lines.clear(); }                                            // 0xD9 (0x51D3F8)
        void add(std::string t) { if (lines.size() < 0x20) lines.push_back(std::move(t)); } // 0xDA (0x51D28C)
        void fadeIn() { state = 1, step = 0; }                                     // 0xD7
        void fadeOut(int frames) { state = 2, step = frames; }                     // 0xD8 (0x51D46C)
    };
    FadeModel& fade(std::string_view name); // throws std::out_of_range when absent
    [[nodiscard]] int fadeFrames(std::string_view name) const; // FADESPEED (default 1, ctor 0x51CD64)
    void tickObjects(std::uint32_t ms = 20); // per-frame object update (fade text 0x51D220, video 0x43DBD0)
    // Video (objecttype 18, class 0x4AFA44; player callbacks 0x43D944 play / 0x43DB68 stop / 0x43DBD0 update).
    void playVideo(std::string_view name, int id);         // OMVIDEO_PLAY 0xCF (stops first, then plays id)
    void stopVideo(std::string_view name);                 // OMVIDEO_STOP 0xD0
    // Chat box (objecttype 21, class OCHAT 0x51D594, proc 0x51DDE0): the shared history (0x67C9B4, 100 lines; cleared
    // by MLTIPLYR's SM_INIT, 0x51D4E4) drawn "%s: %s" by 0x51E1A8 in the display box (NUMDISPBOXLINES x 16 px,
    // DISPBOXWIDTH, FONTID, NTEXTCOLOURID; the last lines in view, 0x51DD28) and the typed line in the edit box under
    // it (+0x134 = NUMDISPBOXLINES x 16, EDITBOXWIDTH, NUMEDITBOXLINES).
    struct ChatModel {
        std::vector<std::string> lines; // "name: text"
        std::string edit;               // 0x67C7F0 (NUMCOLUMNS chars max, default 0x50)
    };
    ChatModel& chat(std::string_view name); // throws std::out_of_range when absent
    [[nodiscard]] int videoStatus(std::string_view name) const; // OMVIDEO_GETSTATUS 0xD1 (obj +0xA4: 1 playing)
    // Audio of the playing video: start (stream set) / stop (stream empty) events since the last call.
    struct VideoAudio {
        std::shared_ptr<const std::vector<std::uint8_t>> file;
        std::optional<formats::SchlStream> stream;
    };
    std::optional<VideoAudio> takeVideoAudio();
    // Size of shape `tag` of an object's FSH ({0, 0} when it does not resolve).
    [[nodiscard]] std::pair<int, int> shapeSize(std::string_view object, const std::string& tag);
    [[nodiscard]] int find(std::string_view name) const;   // 0x488D60 (object by OBJECTNAME), -1 when absent
    [[nodiscard]] const std::string& name(int object) const { return layout_.objects.at(std::size_t(object)).name; }
    // Port addition: screen code giving an original object other layout keys / messages (MLTIPLYR's Internet type
    // reuses the modem directory's edit boxes). Throws std::out_of_range when absent.
    formats::LayoutObject& object(std::string_view name);
    void show(std::string_view name, bool on = true);      // OM_SHOW / OM_HIDE (no-op for unknown names)
    void enable(std::string_view name, bool on = true);    // OM_ENABLE / OM_DISABLE (disabled shape, no hit)
    void setText(std::string_view name, std::string text); // OMTEXT_SETTEXT / OMBUT_SETTEXT (cp1252)
    [[nodiscard]] std::string text(std::string_view name) const; // last setText ("" when none)
    void setTextId(std::string_view name, int stringIndex); // OMTEXT_SETTEXTID / OMBUT_SETTEXTID (FCLG string index)
    void setTextColour(std::string_view name, int colourId); // a text object's colour byte +0x96
    void setShapeNo(std::string_view name, int index);     // OMPICT_SETSHAPENO / OMBAR_SETSHAPENO (FSH entry index)
    void setShapeName(std::string_view name, std::string tag); // image msg 0x57 (0x51753C): entry by 4-char tag
    // OMPICT_SETSHAPE 0x5B (screen code hands the picture another loaded shape): draw `tag` of FSH `file` instead.
    void setShapeFile(std::string_view name, std::string file, std::string tag);
    void setPaletteEntry(std::string_view name, int entry, std::uint32_t argb); // image msg 0x4F (0x517868)
    // Image msg 0x50 (0x5179A4: palette back to the shape's) then 0x53 (0x517A30 -> 0x44A058) with strength 0x100: every
    // palette channel times 0x100 - ((0x100 - colour channel) * 0x100 >> 8), >> 8. nullopt = only the 0x50 restore.
    void setPaletteTint(std::string_view name, std::optional<std::uint32_t> argb);
    void setShapeSet(std::string_view name, int set); // button shape set (OMBUT_NEXTSET 0x50E1D1 steps, wraps at count)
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
        int textId = -1, shapeNo = -1, value = 0, mode = 0, shapeSet = 0;
        int textColour = -1; // text object colour id written at +0x96 (e.g. 0x4FDB9C); -1 = layout TEXTCOLOURID
        std::optional<std::string> shapeTag, shapeFile;
        std::vector<std::pair<int, std::uint32_t>> palette; // replaced palette entries of a paletted shape
        std::optional<std::uint32_t> tint;                   // 0x53 palette tint colour (strength 0x100)
        std::optional<bool> checked;
        ListModel list;
        FieldModel field;
        BracketModel bracket;
        FadeModel fade;
        ChatModel chat;
        std::shared_ptr<VideoPlayer> video; // shared: Screen stays copyable
        std::optional<float> thumb;         // scroll bar thumb held by the pointer
    };
    std::optional<VideoAudio> videoAudio_;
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
    bool focusHilited_ = true;
    int pressed_ = -1;
    std::shared_ptr<const formats::FshFile> resolveFsh(const std::string& fname);
    const formats::FshBitmap* shape(const formats::FshFile& f, const std::string& tag, int index) const;
    int findObjectOrGroup(std::string_view name) const;
    void bracketMetrics(std::size_t object); // builder 0x51B85C geometry into BracketModel (needs the bubble shape)
};

// Bundled UI art identifies the decoded source by its RGBA bytes alone, independent of layout and scale.
[[nodiscard]] std::uint64_t bitmapHash(const formats::FshBitmap& bitmap);

// RGBA8 640x480 software composite (alpha blending), used by f99-ui-render and the tests. Over an opaque black
// backdrop, or with `transparent` over nothing (straight-alpha result for drawing over the match: in-game screens).
std::vector<std::uint8_t> composite(const std::vector<DrawCommand>& cmds, int width = kVirtualWidth, int height = kVirtualHeight,
                                    bool transparent = false);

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
