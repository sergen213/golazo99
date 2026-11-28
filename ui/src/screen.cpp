#include "f99/file.hpp"
#include "f99/ui/ui.hpp"
#include "video.hpp"
#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <format>

namespace fs = std::filesystem;
using f99::formats::iequals;
using f99::formats::LayoutObject;
using f99::formats::LayoutObjectType;

namespace f99::ui {

namespace {

std::string lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = char(c + 32);
    return s;
}

// "a, b" -> {a, b}
std::pair<int, int> pairProp(const LayoutObject& o, std::string_view key) {
    const std::string* v = o.prop(key);
    if (!v) return {0, 0};
    int a = 0, b = 0;
    auto comma = v->find(',');
    auto num = [](std::string_view s, int& out) {
        while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
        std::from_chars(s.data(), s.data() + s.size(), out);
    };
    num(*v, a);
    if (comma != std::string::npos) num(std::string_view(*v).substr(comma + 1), b);
    return {a, b};
}

// First present key among aliases (the EXE accepts e.g. both NORMALSHAPEID and NSHAPEID).
const std::string* firstProp(const LayoutObject& o, std::initializer_list<std::string_view> keys) {
    for (auto k : keys)
        if (const std::string* v = o.prop(k); v && !v->empty()) return v;
    return nullptr;
}

bool isNullFsh(const std::string& fname) {
    std::string base = lower(fs::path(fname).filename().string());
    return base.empty() || base.starts_with("null");
}

} // namespace

Screen Screen::load(Resources& res, const ScreenRef& ref) {
    Screen s;
    s.res_ = &res;
    s.ref_ = ref;
    if (ref.kind != ScreenKind::Popup)
        if (fs::path big = findCaseInsensitive(ref.dir, ref.name + ".BIG"); !big.empty()) {
            s.big_ = readFile(big);
            for (auto& e : formats::BigArchive::parse(s.big_).entries) {
                std::string n = e.name;
                std::ranges::replace(n, '\\', '/');
                s.bigMembers_[lower(fs::path(n).filename().string())] = e;
            }
        }
    auto doc = [&](const char* ext) -> const formats::LayoutDocument* {
        std::string file = ref.name + ext;
        if (auto it = s.bigMembers_.find(lower(file)); it != s.bigMembers_.end()) {
            s.sources_.push_back({file, formats::LayoutDocument::parse(formats::BigArchive::payload(s.big_, it->second))});
            return &s.sources_.back().doc;
        }
        if (fs::path p = findCaseInsensitive(ref.dir, file); !p.empty()) {
            s.sources_.push_back({file, formats::LayoutDocument::parse(readFile(p))});
            return &s.sources_.back().doc;
        }
        return nullptr;
    };
    s.sources_.reserve(3);
    const auto* lay = doc(".LAY");
    if (!lay) throw std::runtime_error("screen " + ref.name + ": no LAY");
    const auto* inc = doc(".INC");
    const auto* vis = doc(".VIS");
    s.layout_ = formats::ScreenLayout::build(ref.name, *lay, inc, vis, "PC");
    s.state_.resize(s.layout_.objects.size());
    if (!s.layout_.hilitePane.empty())
        for (std::size_t i = 0; i < s.layout_.objects.size(); ++i)
            if (iequals(s.layout_.objects[i].name, s.layout_.hilitePane)) s.focus_ = int(i);
    return s;
}

std::shared_ptr<const formats::FshFile> Screen::resolveFsh(const std::string& fname) {
    std::string norm = fname;
    std::ranges::replace(norm, '\\', '/');
    std::string key = lower(norm);
    if (auto it = fshCache_.find(key); it != fshCache_.end()) return it->second;
    std::shared_ptr<const formats::FshFile> f;
    std::string base = lower(fs::path(norm).filename().string());
    // 1. the screen's BIG holds every image it uses, stored by base name (also "..\global\" ones)
    if (auto it = bigMembers_.find(base); it != bigMembers_.end()) {
        try {
            f = std::make_shared<const formats::FshFile>(formats::FshFile::parse(formats::BigArchive::payload(big_, it->second)));
        } catch (const std::exception&) {
        }
    }
    // 2. loose file relative to the screen directory, then the family's shared GLOBAL / PAUSE directories
    if (!f) {
        std::vector<fs::path> candidates = {findCaseInsensitive(ref_.dir, norm)};
        fs::path data = findCaseInsensitive(res_->gameRoot(), "DATA");
        const char* globals[] = {ref_.kind == ScreenKind::FrontEnd ? "FEART/GLOBAL" : "BEART/GLOBAL", "PAUSE"};
        for (const char* g : globals) candidates.push_back(findCaseInsensitive(data, fs::path(g) / base));
        for (const auto& c : candidates)
            if (!c.empty() && (f = res_->fshFile(c))) break;
    }
    fshCache_[key] = f;
    return f;
}

const formats::FshBitmap* Screen::shape(const formats::FshFile& f, const std::string& tag, int index) const {
    if (index >= 0 && std::size_t(index) < f.entries.size() && f.entries[std::size_t(index)].bitmap)
        return &*f.entries[std::size_t(index)].bitmap;
    for (const auto& e : f.entries)
        if (e.bitmap && iequals(e.tag, tag)) return &*e.bitmap;
    return nullptr;
}

namespace {

// List FORMAT ("w128 al c4 {%s} x35 {No.%s}"): w = column width, x = column x, a[lcr] = align,
// c = text colour id; each {...} is one column whose %s takes the item's next string.
struct ListColumn {
    int x = 0, w = 0, colour = -1;
    TextAlign align = TextAlign::Left;
    std::string tmpl;
};
std::vector<ListColumn> parseListFormat(std::string_view f) {
    std::vector<ListColumn> cols;
    ListColumn cur;
    for (std::size_t i = 0; i < f.size();) {
        char c = char(std::tolower(static_cast<unsigned char>(f[i])));
        if (c == '{') {
            auto close = f.find('}', i);
            if (close == std::string_view::npos) break;
            cur.tmpl = std::string(f.substr(i + 1, close - i - 1));
            cols.push_back(cur);
            cur.x += cur.w;
            i = close + 1;
        } else if (c == 'a' && i + 1 < f.size()) {
            char a = char(std::tolower(static_cast<unsigned char>(f[i + 1])));
            cur.align = a == 'c' ? TextAlign::Center : a == 'r' ? TextAlign::Right : TextAlign::Left;
            i += 2;
        } else if (c == 'w' || c == 'x' || c == 'c') {
            int v = 0;
            auto [p, ec] = std::from_chars(f.data() + i + 1, f.data() + f.size(), v);
            if (c == 'w') cur.w = v;
            else if (c == 'x') cur.x = v;
            else cur.colour = v;
            i = std::size_t(p - f.data());
            if (ec != std::errc{}) ++i;
        } else ++i;
    }
    return cols;
}

// Item parse 0x513C90: each %s / %o of a column template takes the item's next ';' field ("{}" takes none);
// an object column (%o) names a shape placed by screen code and draws no text.
std::string fillTemplate(const std::string& tmpl, const std::vector<std::string>& fields, std::size_t& next) {
    std::string out;
    bool object = false;
    for (std::size_t k = 0; k < tmpl.size(); ++k) {
        if (tmpl[k] == '%' && k + 1 < tmpl.size() && (tmpl[k + 1] == 's' || tmpl[k + 1] == 'o')) {
            object |= tmpl[k + 1] == 'o';
            if (next < fields.size()) out += fields[next];
            ++next, ++k;
        } else out += tmpl[k];
    }
    return object ? std::string() : out;
}

} // namespace

std::vector<DrawCommand> Screen::draw() {
    unresolved_.clear();
    resolved_ = 0;
    std::vector<DrawCommand> out;
    const auto& objs = layout_.objects;
    state_.resize(objs.size());
    // Help pane: the focused object's HELPTEXTID is shown in the text object named by its HELPPANEID
    // (generic keys parsed by EXE 0x488104); screens name that pane "HELP" without setting HELPPANEID.
    int helpText = 0;
    std::string helpPane = "HELP";
    if (focus_ >= 0) {
        helpText = objs[std::size_t(focus_)].intProp("HELPTEXTID", 0);
        if (const std::string* p = objs[std::size_t(focus_)].prop("HELPPANEID")) helpPane = *p;
    }
    for (std::size_t i = 0; i < objs.size(); ++i) {
        const LayoutObject& o = objs[i];
        const ObjState& s = state_[i];
        if (!visible(int(i))) continue;
        auto miss = [&](const char* kind, std::string what) { unresolved_.push_back({o.name, kind, std::move(what)}); };
        auto image = [&](const std::string& fname, const std::string& tag, int index, int x, int y, bool blend) {
            if (isNullFsh(fname)) return;
            auto f = resolveFsh(fname);
            if (!f) return miss("image", fname);
            const formats::FshBitmap* b = shape(*f, tag, index);
            if (!b) return miss("image", std::format("{}:{}", fname, index >= 0 ? std::to_string(index) : tag));
            ++resolved_;
            DrawImage d{f, b, {0, 0, b->width, b->height}, {x, y, b->width, b->height}, blend};
            if ((!s.palette.empty() || s.tint) && !b->indices.empty()) { // 0x517868: RGB of the replaced palette entries
                auto pal = b->palette;
                for (auto [e, argb] : s.palette)
                    if (e >= 0 && std::size_t(e) < pal.size())
                        pal[std::size_t(e)] = {std::uint8_t(argb >> 16), std::uint8_t(argb >> 8), std::uint8_t(argb), pal[std::size_t(e)][3]};
                if (s.tint) // 0x44A058, strength 0x100: channel * (0x100 - ((0x100 - colour) * 0x100 >> 8)) >> 8
                    for (auto& p : pal)
                        for (int c = 0; c < 3; ++c) {
                            const unsigned col = *s.tint >> (16 - 8 * c) & 0xFF;
                            p[std::size_t(c)] = std::uint8_t(std::min(255u, p[std::size_t(c)] * (0x100 - ((0x100 - col) * 0x100 >> 8)) >> 8));
                        }
                auto copy = std::make_shared<formats::FshBitmap>(*b);
                for (std::size_t p = 0; p < copy->indices.size() && p * 4 + 3 < copy->rgba.size(); ++p)
                    if (copy->indices[p] < pal.size())
                        for (int c = 0; c < 3; ++c) copy->rgba[p * 4 + std::size_t(c)] = pal[copy->indices[p]][std::size_t(c)];
                d.bitmap = copy.get(), d.owned = std::move(copy);
            }
            out.push_back({o.z, int(i), std::move(d)});
        };
        auto drawString = [&](const std::string& in, int fontId, int colourId, TextAlign align, Rect box, std::optional<Rect> clip = std::nullopt) {
            // The exe's text printer takes inline "{c<n>}" colour codes (e.g. fixture rows 0x573624, standings
            // "{c2}%s" 0x575418); a leading code selects the colour id for the rest of the string.
            std::string_view str = in;
            if (str.starts_with("{c")) {
                auto end = str.find('}');
                if (end != std::string_view::npos) {
                    colourId = std::atoi(std::string(str.substr(2, end - 2)).c_str());
                    str.remove_prefix(end + 1);
                }
            }
            if (str.empty()) return;
            auto font = res_->font(ref_.kind, fontId);
            if (!font) return miss("font", std::to_string(fontId));
            ++resolved_;
            auto [argb, shadow] = textColour(colourId);
            out.push_back({o.z, int(i), DrawText{std::string(str), font, argb, shadow, align, box, clip}});
        };
        // Runtime text (OMTEXT_SETTEXT / SETTEXTID) wins over the layout's textID.
        auto text = [&](int textId, int fontId, int colourId, int align, Rect box) {
            if (s.text) return drawString(*s.text, fontId, colourId, TextAlign(std::clamp(align, 0, 2)), box);
            // OMTEXT_SETTEXTID / OMBUT_SETTEXTID carry an FCLG string index (0x45C374), not a layout textID.
            const std::string* str = s.textId >= 0 ? res_->string(std::size_t(s.textId)) : nullptr;
            if (s.textId < 0) {
                if (textId <= 0) return; // filled in by screen code at run time
                str = res_->text(textId);
            }
            if (!str) return miss("text", std::to_string(textId));
            ++resolved_;
            drawString(*str, fontId, colourId, TextAlign(std::clamp(align, 0, 2)), box);
        };
        bool blend = o.intProp("ALPHABLEND", 0) != 0 || o.intProp("TRANSPARENT_50_PLUS_50", 0) != 0;
        ButtonState state = s.disabled ? ButtonState::Disabled : int(i) == pressed_ ? ButtonState::Pressed : int(i) == focus_ && focusHilited_ ? ButtonState::Hilited : ButtonState::Normal;
        if (o.type == int(LayoutObjectType::Edit) && s.mode == 1) state = ButtonState::Hilited; // 0x50F958: +0x50 == 1 -> +0xE8
        switch (LayoutObjectType(o.type)) {
        case LayoutObjectType::Image: {
            std::string tag = o.intProp("TITLE", 0) ? languageShapeTag(res_->language()) : s.shapeTag.value_or(o.sname);
            int idx = s.shapeTag ? -1 : s.shapeNo >= 0 ? s.shapeNo : o.intProp("DEFAULTSHAPENO", o.intProp("SHAPEINDEX", -1));
            image(s.shapeFile.value_or(o.fname), tag, idx, o.x, o.y, blend);
            break;
        }
        case LayoutObjectType::Text:
            text(o.intProp("TEXTID", 0) > 0 || !iequals(o.name, helpPane) ? o.intProp("TEXTID", 0) : helpText, o.intProp("FONTID", 0),
                 s.textColour >= 0 ? s.textColour : o.intProp("TEXTCOLOURID", 0), o.intProp("ALIGN", 0),
                 {o.x, o.y, o.width, o.height});
            break;
        case LayoutObjectType::Button:
        case LayoutObjectType::Edit: {
            static constexpr std::array<std::array<std::string_view, 4>, 4> keys = {{
                {"NORMALSHAPEID", "NSHAPEID", "NORMALTEXTCOLOURID", "NTEXTCOLOURID"},
                {"HILITEDSHAPEID", "HSHAPEID", "HILITEDTEXTCOLOURID", "HTEXTCOLOURID"},
                {"DEPRESSEDSHAPEID", "PSHAPEID", "DEPRESSEDTEXTCOLOURID", "PTEXTCOLOURID"},
                {"DISABLEDSHAPEID", "DSHAPEID", "DISABLEDTEXTCOLOURID", "DTEXTCOLOURID"},
            }};
            const auto& k = keys[std::size_t(state)];
            const std::string* tag = firstProp(o, {k[0], k[1]});
            if (!tag) tag = firstProp(o, {"NORMALSHAPEID", "NSHAPEID"});
            // 0x50D930: each FNAME line is one shape set; the current set (+0xAD) picks the file. The NEXTSET
            // handler 0x50E1D1 wraps to set 0 at the count (+0xAC), so a value n shows set n % count.
            const std::string& file = o.fnames.size() > 1 ? o.fnames[std::size_t(s.shapeSet) % o.fnames.size()] : o.fname;
            image(file, tag ? *tag : o.sname, -1, o.x, o.y, blend);
            auto [dx, dy] = pairProp(o, "TEXTOFFSET");
            const std::string* c = firstProp(o, {k[2], k[3]});
            if (!c) c = firstProp(o, {"NORMALTEXTCOLOURID", "NTEXTCOLOURID"});
            int colour = c ? std::atoi(c->c_str()) : o.intProp("TEXTCOLOURID", 0);
            text(o.intProp("TEXTID", 0), o.intProp("FONTID", 0), colour, o.intProp("ALIGN", 0), {o.x + dx, o.y + dy, o.width - dx, o.height - dy});
            break;
        }
        case LayoutObjectType::CheckBox: {
            const std::string* base = firstProp(o, {"NBASESHAPEID"});
            if (base) image(o.fname, *base, -1, o.x, o.y, blend);
            bool on = s.checked.value_or(o.intProp("DEFAULT", 0) != 0);
            const std::string* mark = firstProp(o, {on ? "ONSHAPEID" : "OFFSHAPEID"});
            if (mark) image(o.fname, *mark, -1, o.x, o.y, blend);
            if (!base && !mark) image(o.fname, o.sname, -1, o.x, o.y, blend);
            break;
        }
        case LayoutObjectType::Slider:
        case LayoutObjectType::ScrollBar: {
            auto [bx, by] = pairProp(o, "POSBAR");
            auto [tx, ty] = pairProp(o, "POSTHUMB");
            // Slider thumb: value in MINVALUE..MAXVALUE mapped linearly onto POSMIN..POSMAX (DIRECTION 0 = x).
            if (LayoutObjectType(o.type) == LayoutObjectType::Slider && o.prop("POSMAX")) {
                auto [minX, minY] = pairProp(o, "POSMIN");
                auto [maxX, maxY] = pairProp(o, "POSMAX");
                int lo = o.intProp("MINVALUE", 0), hi = o.intProp("MAXVALUE", 100);
                if (hi != lo) {
                    tx = minX + (maxX - minX) * (s.value - lo) / (hi - lo);
                    ty = minY + (maxY - minY) * (s.value - lo) / (hi - lo);
                }
            }
            if (const std::string* bar = firstProp(o, {"NBARSHAPEID", "BARSHAPEID"})) image(o.fname, *bar, -1, o.x + bx, o.y + by, blend);
            if (LayoutObjectType(o.type) == LayoutObjectType::ScrollBar) { // thumb at (+0x114, +0x118) set by the tick
                const ScrollBarGeom g = scrollBar(int(i));
                tx = int(g.vertical ? g.cross : g.thumb), ty = int(g.vertical ? g.thumb : g.cross);
            }
            if (const std::string* th = firstProp(o, {"THUMBSHAPEID"})) image(o.fname, *th, -1, o.x + tx, o.y + ty, blend);
            break;
        }
        case LayoutObjectType::Animation: {
            int first = o.intProp("SHAPEINDEX", -1);
            if (const std::string* a = o.prop("ANIM")) first = std::atoi(a->c_str()); // "first, last, seconds/frame, loop"
            if (s.shapeNo >= 0) first = s.shapeNo;
            image(o.fname, o.sname, first < 0 ? 0 : first, o.x, o.y, blend);
            break;
        }
        case LayoutObjectType::FilledRect:
        case LayoutObjectType::FrameRect: {
            const std::string* c = o.prop("COLOUR");
            std::uint32_t argb = c ? std::uint32_t(std::stoul(*c, nullptr, 16)) : 0;
            out.push_back({o.z, int(i), DrawRect{{o.x, o.y, o.width, o.height}, argb, o.type == int(LayoutObjectType::FrameRect)}});
            break;
        }
        case LayoutObjectType::Bar: {
            // 0x50D468: entry e = v*count/max - 1 (v = 0 -> 0; clamped to the entries; MAXVALUE default 100,
            // 0x50CFEC); OMBAR_SETSHAPENO overrides. DIRECTION (jump table 0x50D458) picks the rect, with
            // SCALABLE=1 (+0x4C bit 0x40) sized by v/max of the object, else by the entry's size:
            // 0 x,y,W,H / 1 right-anchored W / 2 bottom-anchored H (width = object width) / 3 top H (width = object
            // width). Entries are stretched into the rect (0x449A80); unscaled bars with 10+ entries draw the entry
            // at the rect origin instead (0x4499E4).
            if (isNullFsh(o.fname)) break;
            auto f = resolveFsh(o.fname);
            if (!f || f->entries.empty()) { image(o.fname, o.sname, s.shapeNo >= 0 ? s.shapeNo : o.intProp("SHAPEINDEX", -1), o.x, o.y, blend); break; }
            int n = int(f->entries.size()), mx = std::max(1, o.intProp("MAXVALUE", 100));
            int v = std::clamp(s.value, 0, mx);
            int e = s.shapeNo >= 0 ? s.shapeNo : std::clamp(v ? v * n / mx - 1 : 0, 0, n - 1);
            const auto& be = f->entries[std::size_t(std::clamp(e, 0, n - 1))].bitmap;
            const formats::FshBitmap* bm = be ? &*be : nullptr;
            if (!bm) break;
            bool scal = o.intProp("SCALABLE", 0) == 1;
            int x = o.x, y = o.y, w = bm->width, h = bm->height;
            switch (o.intProp("DIRECTION", 0)) {
            case 0: if (scal) w = o.width * v / mx; h = scal ? o.height : bm->height; break;
            case 1: w = scal ? o.width * v / mx : bm->width; h = scal ? o.height : bm->height; x += o.width - w; break;
            case 2: w = o.width; h = scal ? o.height * v / mx : bm->height; y += o.height - h; break;
            case 3: w = o.width; h = scal ? o.height * v / mx : bm->height; break;
            default: break;
            }
            image(o.fname, o.sname, e, x, y, blend);
            if (!scal && n >= 10) break;
            if (auto* d = out.empty() ? nullptr : std::get_if<DrawImage>(&out.back().cmd); d && d->file == f) d->dst.w = w, d->dst.h = h;
            break;
        }
        case LayoutObjectType::List: {
            // Visible window (0x512FE0): NUMCOLUMNS (+1 while NUMITEMSH > 1) x NUMLINES (+1 while NUMITEMSV > 1) items of
            // ITEMWIDTH x ITEMHEIGHT, shifted up / left by the scroll remainders (+0x6FC % ITEMWIDTH, +0x700 % ITEMHEIGHT);
            // item (row r, column c) = top + r * NUMITEMSH + c; the first index past the item count ends the drawing, or
            // with WRAPROUND draws item 0. Each item is clipped to the clip rect (0x489974: CLIPRECT x0,y0,x1,y1 from
            // the object origin, generic key 0x4885D9; default 0,0,WIDTH,HEIGHT from 0x4884FE / 0x48852D).
            const ListModel& l = s.list;
            if (l.items.empty()) break;
            const int stride = l.stride(o.intProp("NUMITEMSH", 1));
            const int cols = std::max(1, o.intProp("NUMCOLUMNS", 1)) + (stride > 1);
            const int lines = std::max(1, o.intProp("NUMLINES", 1)) + (o.intProp("NUMITEMSV", 0x80) > 1);
            int iw = o.intProp("ITEMWIDTH", o.width), ih = o.intProp("ITEMHEIGHT", o.height);
            const std::string* fmt = l.format ? &*l.format : o.prop("FORMAT");
            auto columns = parseListFormat(fmt ? *fmt : "{%s}");
            int font = o.intProp("FONTID", 0);
            Rect clip{o.x, o.y, o.width, o.height};
            if (const std::string* cr = o.prop("CLIPRECT")) {
                int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
                if (std::sscanf(cr->c_str(), "%d , %d , %d , %d", &x0, &y0, &x1, &y1) == 4) clip = {o.x + x0, o.y + y0, x1 - x0, y1 - y0};
            }
            // Text colours (keys 0x511BD5..0x511C53, ctor defaults 0x511981: 0 / 1 / 2 / 3). Item colour (0x51320B): the
            // focused list's cursor item HILITED, item status 2 DEPRESSED, status 4 DISABLED, else NORMAL.
            int normal = o.intProp("NORMALTEXTCOLOURID", o.intProp("TEXTCOLOURID", 0));
            int hilited = o.intProp("HILITEDTEXTCOLOURID", 1), depressed = o.intProp("DEPRESSEDTEXTCOLOURID", 2), disabled = o.intProp("DISABLEDTEXTCOLOURID", 3);
            bool showHilite = o.intProp("SHOWHILITE", 0) != 0;
            const bool wrap = o.intProp("WRAPROUND", 0) != 0;
            for (int v = 0; v < cols * lines; ++v) {
                int item = l.top + (v / cols) * stride + v % cols;
                if (item < 0) continue;
                if (item >= l.size()) {
                    if (!wrap) break;
                    item = 0;
                }
                int ix = o.x + (v % cols) * iw - l.subX, iy = o.y + (v / cols) * ih - l.subY;
                bool hi = showHilite && item == l.selected && int(i) == focus_;
                if (item == l.selected && showHilite && (int(i) == focus_ || l.lockHilite))
                    if (const std::string* cur = firstProp(o, {"CURSORSHAPEID"})) image(o.fname, *cur, -1, ix, iy, true);
                const auto& strs = l.items[std::size_t(item)];
                std::size_t next = 0;
                for (std::size_t c = 0; c < columns.size() && next < strs.size(); ++c) {
                    const ListColumn& col = columns[c];
                    const std::uint32_t st = l.status[std::size_t(item)];
                    int colour = hi ? hilited : (st & 2) ? depressed : (st & 4) ? disabled : col.colour >= 0 ? col.colour : normal;
                    int w = col.w ? col.w : iw - col.x;
                    drawString(fillTemplate(col.tmpl, strs, next), font, colour, col.align, {ix + col.x, iy, w, ih}, clip);
                }
            }
            break;
        }
        case LayoutObjectType::Formation: {
            const FieldModel& fm = s.field;
            auto tag = [&](const char* k, const char* fb) { const std::string* t = o.prop(k); return t ? *t : std::string(fb); };
            image(o.fname, tag("FID", o.sname.c_str()), -1, o.x, o.y, blend);
            if (fm.arrow >= 0) {
                auto [ax, ay] = pairProp(o, std::format("AXY{}", fm.arrow));
                image(o.fname, tag(std::format("AID{}", fm.arrow).c_str(), ""), -1, o.x + ax, o.y + ay, blend);
            }
            auto f = resolveFsh(o.fname);
            auto [fx, fy] = pairProp(o, "FONTXY");
            for (std::size_t p = 0; p < fm.players.size(); ++p) {
                const auto& pl = fm.players[p];
                bool hl = int(p) == fm.hilite;
                std::string t = pl.keeper ? tag(hl ? "GHLID" : "GID", "") : tag(hl ? "PHLID" : "PID", "");
                const formats::FshBitmap* b = f ? shape(*f, t, -1) : nullptr;
                int w = b ? b->width : 0, h = b ? b->height : 0;
                image(o.fname, t, -1, pl.x - w / 2, pl.y - h / 2, blend);
                if (o.intProp("NUMBERS", 0) && !pl.number.empty())
                    drawString(pl.number, o.intProp("FONTID", 0), o.intProp(hl ? "COLORHL" : "COLOR", 0), TextAlign::Center,
                               {pl.x + fx - w / 2, pl.y + fy - h / 2, w, h});
            }
            break;
        }
        case LayoutObjectType::Bracket: { // draw 0x51C190 (clip to the object 0x449278) -> painter 0x51C24C
            const BracketModel& bm = s.bracket;
            const std::string* bf = o.prop("BUBBLEFILE");
            auto f = bf ? resolveFsh(*bf) : nullptr;
            const std::string* bs = o.prop("BUBBLESHAPE");
            const formats::FshBitmap* bub = f ? shape(*f, bs ? *bs : std::string(), -1) : nullptr; // init 0x51B7E4
            if (!bub) { // 0x51C1D1 "no bubble texture": nothing drawn
                if (bf) miss("image", *bf);
                break;
            }
            ++resolved_;
            bracketMetrics(i);
            // ctor 0x51ACE4 defaults, keys parsed by 0x51AE64
            const int teamY = o.intProp("TEAMYSPACING", -5), bracketY = o.intProp("BRACKETYSPACING", 2);
            const int roundX = o.intProp("ROUNDXSPACING", 0x26), textX = o.intProp("TEXTXOFFSET", 10), textY = o.intProp("TEXTYOFFSET", 8);
            const int hline = o.intProp("HLINELENGTH", 0x22), vline = o.intProp("VLINELENGTH", 0x1E);
            const int hlineX = o.intProp("HLINEXOFFSET", 0xA0), hlineY = o.intProp("HLINEYOFFSET", 0xF);
            const int scoreX = o.intProp("SCOREXSPACING", 3), between = o.intProp("BETWEENSCOREOFFSET", 0x14);
            const int homeScoreY = o.intProp("HOMESCOREYOFFSET", -12), awayScoreY = o.intProp("AWAYSCOREYOFFSET", 3);
            const int bw = bub->width, bh = bub->height;
            const Rect clip{o.x, o.y, o.width, o.height};
            auto bubble = [&](int x, int y) { // 0x4499E4, cut to the clip rect
                Rect d{std::max(x, clip.x), std::max(y, clip.y), 0, 0};
                d.w = std::min(x + bw, clip.x + clip.w) - d.x, d.h = std::min(y + bh, clip.y + clip.h) - d.y;
                if (d.w > 0 && d.h > 0) out.push_back({o.z, int(i), DrawImage{f, bub, {d.x - x, d.y - y, d.w, d.h}, d, blend}});
            };
            int colour = 4; // 0x449418 colour id; font id 1 (0x4493D0)
            auto print = [&](const std::string& t, int x, int y) { // 0x44968C
                // shortcut: no glyph clipping in DrawText; strings starting outside the clip rect are dropped
                if (clip.contains(x, y)) drawString(t, 1, colour, TextAlign::Left, {x, y, clip.x + clip.w - x, clip.y + clip.h - y});
            };
            auto line = [&](int x0, int y0, int x1, int y1) { // drawline 0x485390, colour 0, end points included
                Rect r{std::min(x0, x1), std::min(y0, y1), std::abs(x1 - x0) + 1, std::abs(y1 - y0) + 1};
                const int rx = std::max(r.x, clip.x), ry = std::max(r.y, clip.y);
                r.w = std::min(r.x + r.w, clip.x + clip.w) - rx, r.h = std::min(r.y + r.h, clip.y + clip.h) - ry, r.x = rx, r.y = ry;
                if (r.w > 0 && r.h > 0) out.push_back({o.z, int(i), DrawRect{r, 0xFF000000u, false}});
            };
            auto score = [&](int v, int x, int y) { if (v != -1) print(std::format("{:2d}", v), x, y); }; // "%2d" 0x576C2C
            // round start offsets (builder 0x51B85C): each column centred on the first one (or on the object)
            std::vector<int> top(bm.rounds.size());
            for (std::size_t r = 0, ref = 0; r < bm.rounds.size(); ++r) {
                int h = 0;
                for (std::size_t k = 0; k < bm.rounds[r].size(); ++k) h += bh * 2 + teamY + bracketY;
                h -= bracketY;
                if (r == 0) {
                    if (o.height > h) top[0] = (o.height - h) / 2, ref = std::size_t(o.height);
                    else top[0] = int(bh * 0.5 - 3.0), ref = std::size_t(h);
                } else top[r] = (int(ref) - h) / 2;
            }
            const int pairH = bh * 2 + teamY; // +0x118
            int x = o.x - bm.scrollX, y = 0;
            for (std::size_t r = 0; r < bm.rounds.size() && bm.rounds[r][0].drawn; ++r) {
                y = o.y - bm.scrollY + top[r];
                if (x + hlineX + hline < o.x) { x += roundX + bw; continue; } // column left of the area
                if (o.x + o.width < x) break;
                for (const auto& t : bm.rounds[r]) {
                    const int y0 = y;
                    if (y + pairH < o.y) { y += (teamY + bh) * 2; continue; } // tie above the area
                    if (o.y + o.height < y) break;
                    bubble(x, y), colour = t.homeHuman ? 2 : 4, print(t.home, x + textX, y + textY);
                    y += teamY + bh;
                    bubble(x, y), colour = t.awayHuman ? 2 : 4, print(t.away, x + textX, y + textY);
                    const int lx = x + hlineX, ly = y0 + hlineY;
                    line(lx - 2, ly, lx + hline, ly), line(lx + hline, ly, lx + hline, ly + vline), line(lx + hline, ly + vline, lx - 2, ly + vline);
                    y += bracketY + bh;
                    // first leg score in colour 4 (home) / 2 (away), the second leg the other way round
                    const int sx = lx + scoreX, hy = ly + homeScoreY - 2, ay = ly + vline + awayScoreY + 1;
                    colour = 4, score(t.homeScore[0], sx, hy);
                    if (t.homeScore[0] != -1 && t.homeScore[1] != -1) colour = 2, score(t.homeScore[1], sx + between, hy);
                    colour = 2, score(t.awayScore[0], sx, ay);
                    if (t.awayScore[0] != -1 && t.awayScore[1] != -1) colour = 4, score(t.awayScore[1], sx + between, ay);
                }
                colour = 4, x += roundX + bw;
            }
            if (bm.winner) { // champion bubble next to the last column
                y -= bh / 2 + bracketY + bh;
                bubble(x, y);
                if (bm.winnerHuman) colour = 2;
                print(*bm.winner, x + textX, y + textY);
            }
            break;
        }
        case LayoutObjectType::FadeText: {
            const FadeModel& fm = s.fade;
            int frames = std::max(1, o.intProp("FADESPEED", 1)), lh = o.intProp("LINEHEIGHT", 0);
            auto alpha = [a = std::uint32_t((fm.step + 1) * 255 / frames)](std::uint32_t c) { return (c & 0xFFFFFF) | ((c >> 24) * a / 255) << 24; };
            int font = fm.font >= 0 ? fm.font : o.intProp("FONTID", 0);
            for (std::size_t l = 0; l < fm.lines.size(); ++l) {
                std::size_t before = out.size();
                drawString(fm.lines[l], font, o.intProp("TEXTCOLOURID", 0), TextAlign(std::clamp(o.intProp("ALIGN", 1), 0, 2)),
                           {o.x, o.y + lh * int(l), o.width, lh});
                for (std::size_t k = before; k < out.size(); ++k)
                    if (auto* t = std::get_if<DrawText>(&out[k].cmd)) t->argb = alpha(t->argb), t->shadowArgb = alpha(t->shadowArgb);
            }
            break;
        }
        case LayoutObjectType::Video: // 0x43DE64 draws the frame (2x, mode 3) at the player's position
            if (s.video && s.video->playing() && s.video->hasFrame()) {
                const auto& b = s.video->frame();
                out.push_back({o.z, int(i), DrawImage{nullptr, b.get(), {0, 0, b->width, b->height},
                                                      {s.video->x(), s.video->y(), b->width, b->height}, true, b}});
            }
            break;
        case LayoutObjectType::Chat: { // 0x51E1A8
            if (!isNullFsh(o.fname) && !o.sname.empty()) image(o.fname, o.sname, -1, o.x, o.y, blend);
            const int font = o.intProp("FONTID", 0), colour = o.intProp("NTEXTCOLOURID", 0), disp = o.intProp("NUMDISPBOXLINES", 3);
            const int dispW = o.intProp("DISPBOXWIDTH", 320), editW = o.intProp("EDITBOXWIDTH", 320), edits = o.intProp("NUMEDITBOXLINES", 1);
            constexpr int kLine = 16; // +0x110 = 16.0
            auto f = res_->font(ref_.kind, font);
            auto wrap = [&](const std::string& t, int w) { // split at the box width (by glyph advance)
                std::vector<std::string> out;
                std::string cur;
                for (char c : t) {
                    if (f && !cur.empty() && textWidth(*f, cur + c) > w) out.push_back(std::exchange(cur, {}));
                    cur += c;
                }
                if (!cur.empty() || out.empty()) out.push_back(cur);
                return out;
            };
            std::vector<std::string> rows;
            for (const auto& l : s.chat.lines)
                for (auto& r : wrap(l, dispW)) rows.push_back(std::move(r));
            const std::size_t first = rows.size() > std::size_t(disp) ? rows.size() - std::size_t(disp) : 0; // scroll (count - lines) * 16
            for (std::size_t r = first; r < rows.size(); ++r)
                drawString(rows[r], font, colour, TextAlign::Left, {o.x, o.y + kLine * int(r - first), dispW, kLine});
            auto er = wrap(s.chat.edit, editW);
            for (std::size_t r = 0; r < er.size() && r < std::size_t(edits); ++r)
                drawString(er[r], font, colour, TextAlign::Left, {o.x, o.y + disp * kLine + kLine * int(r), editW, kLine});
            break;
        }
        default:
            if (!isNullFsh(o.fname) && !o.sname.empty()) image(o.fname, o.sname, -1, o.x, o.y, blend);
            break;
        }
    }
    std::ranges::stable_sort(out, {}, &DrawCommand::z);
    return out;
}

int Screen::find(std::string_view name) const {
    for (std::size_t i = 0; i < layout_.objects.size(); ++i)
        if (iequals(layout_.objects[i].name, name)) return int(i);
    return -1;
}

Screen::ObjState* Screen::st(std::string_view name) {
    int i = find(name);
    if (i < 0) return nullptr;
    state_.resize(layout_.objects.size());
    return &state_[std::size_t(i)];
}

void Screen::show(std::string_view name, bool on) { if (auto* s = st(name)) s->shown = on; }
void Screen::enable(std::string_view name, bool on) { if (auto* s = st(name)) s->disabled = !on; }
formats::LayoutObject& Screen::object(std::string_view name) {
    const int i = find(name);
    if (i < 0) throw std::out_of_range("no object " + std::string(name));
    return layout_.objects[std::size_t(i)];
}
void Screen::setText(std::string_view name, std::string text) { if (auto* s = st(name)) s->text = std::move(text); }
void Screen::setTextId(std::string_view name, int textId) {
    if (auto* s = st(name)) s->text.reset(), s->textId = textId;
}
void Screen::setTextColour(std::string_view name, int colourId) { if (auto* s = st(name)) s->textColour = colourId; }
void Screen::setShapeNo(std::string_view name, int index) { if (auto* s = st(name)) s->shapeNo = index, s->shapeTag.reset(); }
void Screen::setShapeName(std::string_view name, std::string tag) { if (auto* s = st(name)) s->shapeTag = std::move(tag); }
void Screen::setShapeFile(std::string_view name, std::string file, std::string tag) {
    if (auto* s = st(name)) s->shapeFile = std::move(file), s->shapeTag = std::move(tag);
}
void Screen::setPaletteEntry(std::string_view name, int entry, std::uint32_t argb) {
    if (auto* s = st(name)) {
        std::erase_if(s->palette, [&](const auto& e) { return e.first == entry; });
        s->palette.emplace_back(entry, argb);
    }
}
void Screen::setPaletteTint(std::string_view name, std::optional<std::uint32_t> argb) {
    if (auto* s = st(name)) s->palette.clear(), s->tint = argb; // 0x50 restores the shape's palette first
}
void Screen::setShapeSet(std::string_view name, int set) {
    if (auto* s = st(name)) s->shapeSet = std::max(0, set);
}
void Screen::setCheck(std::string_view name, bool on) { if (auto* s = st(name)) s->checked = on; }
bool Screen::check(std::string_view name) const {
    int i = find(name);
    if (i < 0) return false;
    if (std::size_t(i) < state_.size() && state_[std::size_t(i)].checked) return *state_[std::size_t(i)].checked;
    return layout_.objects[std::size_t(i)].intProp("DEFAULT", 0) != 0;
}
std::string Screen::text(std::string_view name) const {
    int i = find(name);
    return i >= 0 && std::size_t(i) < state_.size() && state_[std::size_t(i)].text ? *state_[std::size_t(i)].text : std::string();
}
void Screen::setValue(std::string_view name, int v) { if (auto* s = st(name)) s->value = v; }
int Screen::value(std::string_view name) const {
    int i = find(name);
    return i >= 0 && std::size_t(i) < state_.size() ? state_[std::size_t(i)].value : 0;
}
std::pair<int, int> Screen::shapeSize(std::string_view object, const std::string& tag) {
    int i = find(object);
    if (i < 0) return {0, 0};
    auto f = resolveFsh(layout_.objects[std::size_t(i)].fname);
    const formats::FshBitmap* b = f ? shape(*f, tag, -1) : nullptr;
    return b ? std::pair<int, int>{b->width, b->height} : std::pair<int, int>{0, 0};
}
Screen::FieldModel& Screen::field(std::string_view name) {
    auto* s = st(name);
    if (!s) throw std::out_of_range("screen " + ref_.name + ": no object " + std::string(name));
    return s->field;
}
void Screen::bracketMetrics(std::size_t i) {
    const LayoutObject& o = layout_.objects.at(i);
    state_.resize(layout_.objects.size());
    BracketModel& bm = state_[i].bracket;
    const std::string* bf = o.prop("BUBBLEFILE");
    auto f = bf ? resolveFsh(*bf) : nullptr;
    const std::string* bs = o.prop("BUBBLESHAPE");
    const formats::FshBitmap* bub = f ? shape(*f, bs ? *bs : std::string(), -1) : nullptr;
    if (!bub) return;
    const int teamY = o.intProp("TEAMYSPACING", -5), bracketY = o.intProp("BRACKETYSPACING", 2), roundX = o.intProp("ROUNDXSPACING", 0x26);
    const int bw = bub->width, bh = bub->height;
    // 0x51BA0A: column 0 fits -> content = its height, no vertical scroll; else content = height + bubble / 2
    // (0x51BC3D), limit 0x67C7A8 = content - object height, then TELLHEIGHT loses 100 (round 0 > 8 brackets, i.e.
    // the 32- and 64-team draws) or 20 (8 brackets) after the limit was taken (0x51BCB7, table 0x592B96).
    int h = 0;
    if (!bm.rounds.empty()) {
        for (std::size_t k = 0; k < bm.rounds[0].size(); ++k) h += bh * 2 + teamY + bracketY;
        h -= bracketY;
    }
    if (o.height > h) bm.contentH = h, bm.maxY = 0;
    else {
        bm.contentH = int(h + bh * 0.5), bm.maxY = bm.contentH - o.height;
        const std::size_t first = bm.rounds.empty() ? 0 : bm.rounds[0].size();
        if (first > 8) bm.contentH -= 100;
        else if (first == 8) bm.contentH -= 20;
    }
    // 0x51C06A: width = columns * (bubble width + ROUNDXSPACING) + ROUNDXSPACING over the drawn rounds and the
    // champion bubble; limit 0x67C7AC = width - object width, 0 when negative (0x51C17E).
    int n = 0;
    while (n < int(bm.rounds.size()) && !bm.rounds[std::size_t(n)].empty() && bm.rounds[std::size_t(n)][0].drawn) ++n;
    if (bm.winner) ++n;
    bm.contentW = n * (bw + roundX) + roundX;
    bm.maxX = std::max(0, bm.contentW - o.width);
}

std::optional<Screen::ScrollExtent> Screen::scrollExtent(int object, bool vertical) {
    if (object < 0 || object >= int(layout_.objects.size())) return std::nullopt;
    const LayoutObject& o = layout_.objects[std::size_t(object)];
    state_.resize(layout_.objects.size());
    ObjState& s = state_[std::size_t(object)];
    if (o.type == int(LayoutObjectType::List)) { // TELL 0x9C..0xA1 (0x5129BC..0x512AB1)
        const ListModel& l = s.list;
        const int stride = l.stride(o.intProp("NUMITEMSH", 1)), n = l.size();
        const int ih = std::max(1, o.intProp("ITEMHEIGHT", o.height)), iw = std::max(1, o.intProp("ITEMWIDTH", o.width));
        if (vertical) // rows * ITEMHEIGHT; window NUMLINES rows while NUMITEMSV > 1 (+0x8C bit 0, ctor default 0x80), else the height
            return ScrollExtent{(n + stride - 1) / stride * ih,
                                o.intProp("NUMITEMSV", 0x80) > 1 ? std::max(1, o.intProp("NUMLINES", 1)) * ih : o.height, l.scrollY(stride, ih)};
        return ScrollExtent{std::min(n, stride) * iw, stride > 1 ? std::max(1, o.intProp("NUMCOLUMNS", 1)) * iw : o.width,
                            l.scrollX(stride, iw)};
    }
    if (o.type == int(LayoutObjectType::Bracket)) {
        bracketMetrics(std::size_t(object));
        const BracketModel& b = s.bracket;
        return vertical ? ScrollExtent{b.contentH, o.height, b.scrollY} : ScrollExtent{b.contentW, o.width, b.scrollX};
    }
    return std::nullopt;
}

void Screen::scrollSet(int object, bool vertical, int pos) {
    if (object < 0 || object >= int(layout_.objects.size())) return;
    const LayoutObject& o = layout_.objects[std::size_t(object)];
    state_.resize(layout_.objects.size());
    ObjState& s = state_[std::size_t(object)];
    if (o.type == int(LayoutObjectType::Bracket)) { // 0x51B424 / 0x51B7CC: stored as given
        (vertical ? s.bracket.scrollY : s.bracket.scrollX) = pos;
        return;
    }
    if (o.type != int(LayoutObjectType::List)) return;
    // SETPOSV / SETPOSH 0x513EF8 / 0x513F38: the pixel position, then the clamps 0x51403C / 0x513F78.
    ListModel& l = s.list;
    const int stride = l.stride(o.intProp("NUMITEMSH", 1));
    const int ih = std::max(1, o.intProp("ITEMHEIGHT", o.height)), iw = std::max(1, o.intProp("ITEMWIDTH", o.width));
    int x = l.scrollX(stride, iw), y = l.scrollY(stride, ih);
    (vertical ? y : x) = pos;
    l.setScroll(stride, iw, ih, x, y);
    listClamp(object, vertical);
}

// 0x51403C (vertical, NUMITEMSV > 1): y below 0 -> 0, then y + NUMLINES rows past the rows -> rows - NUMLINES rows (may
// go negative); 0x513F78 (horizontal, NUMITEMSH > 1): x below 0 -> 0, x + NUMCOLUMNS past min(count, NUMITEMSH)
// columns -> that minus NUMCOLUMNS, not below 0.
void Screen::listClamp(int object, bool vertical) {
    const LayoutObject& o = layout_.objects[std::size_t(object)];
    ListModel& l = state_[std::size_t(object)].list;
    const int stride = l.stride(o.intProp("NUMITEMSH", 1)), n = l.size();
    const int ih = std::max(1, o.intProp("ITEMHEIGHT", o.height)), iw = std::max(1, o.intProp("ITEMWIDTH", o.width));
    int x = l.scrollX(stride, iw), y = l.scrollY(stride, ih);
    if (vertical) {
        if (o.intProp("NUMITEMSV", 0x80) <= 1) return;
        y = std::max(y, 0);
        const int full = (n + stride - 1) / stride * ih, win = std::max(1, o.intProp("NUMLINES", 1)) * ih;
        if (y + win >= full) y = full - win;
    } else {
        if (stride <= 1) return;
        x = std::max(x, 0);
        const int full = std::min(n, stride) * iw, win = std::max(1, o.intProp("NUMCOLUMNS", 1)) * iw;
        if (x + win >= full) x = std::max(0, full - win);
    }
    l.setScroll(stride, iw, ih, x, y);
}

void Screen::bracketScroll(int object, std::string_view op) {
    if (object < 0 || object >= int(layout_.objects.size()) || layout_.objects[std::size_t(object)].type != int(LayoutObjectType::Bracket)) return;
    const LayoutObject& o = layout_.objects[std::size_t(object)];
    bracketMetrics(std::size_t(object));
    BracketModel& b = state_[std::size_t(object)].bracket;
    // Steps 0x67C7B0 / 0x67C7B4 = 0x14 (init 0x51B7E4 overrides X/YSCROLLAMOUNT), pages +0x124 / +0x128 = 100 (ctor 0x51ACE4).
    constexpr int kStep = 0x14, kPage = 100;
    if (iequals(op, "OMSBAR_SCROLLUP")) b.scrollY = std::max(0, b.scrollY - kStep);                    // 0xA4 0x51B481
    else if (iequals(op, "OMSBAR_SCROLLDOWN")) b.scrollY = std::min(b.scrollY + kStep, b.maxY);      // 0xA5 0x51B684
    else if (iequals(op, "OMSBAR_SCROLLRIGHT")) b.scrollX = std::min(b.scrollX + kStep, b.maxX);     // 0xA6 0x51B2D3
    else if (iequals(op, "OMSBAR_SCROLLLEFT")) b.scrollX = std::max(0, b.scrollX - kStep);           // 0xA7 0x51B33D
    else if (iequals(op, "OMSBAR_PAGEUP")) b.scrollY = std::max(0, b.scrollY - kPage);               // 0xA8 0x51B440
    else if (iequals(op, "OMSBAR_PAGEDOWN")) b.scrollY = std::min(b.scrollY + kPage, b.contentH - o.height); // 0xA9 0x51B775
    else if (iequals(op, "OMSBAR_PAGERIGHT")) b.scrollX = std::min(b.scrollX + kPage, b.contentW - o.width); // 0xAA 0x51B37E
    else if (iequals(op, "OMSBAR_PAGELEFT")) b.scrollX = std::max(0, b.scrollX - kPage);             // 0xAB 0x51B3E5
}

Screen::ScrollBarGeom Screen::scrollBar(int object) {
    ScrollBarGeom g;
    const LayoutObject& o = layout_.objects.at(std::size_t(object));
    state_.resize(layout_.objects.size());
    g.vertical = o.intProp("DIRECTION", 1) != 0; // +0xF0 (default 1, 0x517F4C)
    auto [bw, bh] = pairProp(o, "DIMBAR");
    auto [tw, th] = pairProp(o, "DIMTHUMB");
    if (g.vertical) g.cross = 0, g.start = 6, g.barCross = float(bw), g.track = float(bh - 12), g.thumbLen = float(th);
    else g.cross = 0, g.start = 6, g.barCross = float(bh), g.track = float(bw - 12), g.thumbLen = float(tw);
    // TARGETID lines (0x5182C2, one target each) from every source section of this object
    for (const Source& src : sources_)
        for (const auto& sec : src.doc.sections) {
            if (!(sec.platform.empty() || iequals(sec.platform, "PC"))) continue;
            if (!iequals(sec.name, o.name) && !iequals(sec.name, std::format("object {}", o.index))) continue;
            for (const auto& p : sec.props)
                if (iequals(p.key, "TARGETID") && (p.platform.empty() || iequals(p.platform, "PC")))
                    if (int t = find(p.value); t >= 0) g.targets.push_back(t);
        }
    if (!g.targets.empty())
        if (auto e = scrollExtent(g.targets[0], g.vertical)) g.ext = *e;
    if (state_[std::size_t(object)].thumb) { // dragged: 0x518B5A leaves the thumb where the pointer put it
        g.thumb = *state_[std::size_t(object)].thumb;
        return g;
    }
    // 0x518A33 / 0x518BC1: content below the window counts as the window; thumb = start + pos * (track - thumb) /
    // (content - window) (0x518DAA). [INFERENCE] nothing to scroll (the exe divides 0 by 0) leaves it at the start.
    const int content = std::max(g.ext.content, g.ext.window);
    if (content > g.ext.window) g.thumb = g.start + float(g.ext.pos) * (g.track - g.thumbLen) / float(content - g.ext.window);
    else g.thumb = g.start;
    return g;
}

void Screen::setScrollThumb(int object, std::optional<float> thumb) {
    if (object < 0 || object >= int(layout_.objects.size())) return;
    state_.resize(layout_.objects.size());
    state_[std::size_t(object)].thumb = thumb;
}

Screen::BracketModel& Screen::bracket(std::string_view name) {
    auto* s = st(name);
    if (!s) throw std::out_of_range("screen " + ref_.name + ": no object " + std::string(name));
    return s->bracket;
}
Screen::ChatModel& Screen::chat(std::string_view name) {
    auto* s = st(name);
    if (!s) throw std::out_of_range("screen " + ref_.name + ": no object " + std::string(name));
    return s->chat;
}
Screen::FadeModel& Screen::fade(std::string_view name) {
    auto* s = st(name);
    if (!s) throw std::out_of_range("screen " + ref_.name + ": no object " + std::string(name));
    return s->fade;
}
int Screen::fadeFrames(std::string_view name) const {
    int i = find(name);
    return i < 0 ? 1 : layout_.objects[std::size_t(i)].intProp("FADESPEED", 1);
}
void Screen::tickObjects(std::uint32_t ms) {
    state_.resize(layout_.objects.size());
    for (std::size_t i = 0; i < state_.size(); ++i) {
        if (auto& v = state_[i].video; v && v->playing()) {
            v->tick(ms);
            if (v->restarted()) videoAudio_ = VideoAudio{v->file(), v->mad().audio};
        }
        if (layout_.objects[i].type != int(LayoutObjectType::FadeText)) continue;
        auto& f = state_[i].fade;
        int frames = layout_.objects[i].intProp("FADESPEED", 1);
        if (f.state == 1 && ++f.step >= frames) f.state = 4, f.step = frames - 1;
        else if (f.state == 2 && --f.step == 0) f.state = 4;
    }
}
void Screen::playVideo(std::string_view name, int id) { // 0x4AFC9C: 0xD0 first, +0x9C = id, play(obj + 0x8C)
    stopVideo(name);
    auto* s = st(name);
    if (!s) return;
    const auto& o = layout_.objects[std::size_t(find(name))];
    auto v = std::make_shared<VideoPlayer>(res_->gameRoot(), id, o.x, o.y, o.intProp("REPEAT", 0) != 0); // +0xA0 REPEAT
    if (!v->ok()) return;
    (void)v->restarted();
    videoAudio_ = VideoAudio{v->file(), v->mad().audio};
    s->video = std::move(v);
}
void Screen::stopVideo(std::string_view name) { // 0x43DB68
    auto* s = st(name);
    if (!s || !s->video) return;
    if (s->video->playing()) videoAudio_ = VideoAudio{};
    s->video.reset();
}
int Screen::videoStatus(std::string_view name) const {
    int i = find(name);
    if (i < 0 || std::size_t(i) >= state_.size()) return 0;
    const auto& v = state_[std::size_t(i)].video;
    return v && v->playing() ? 1 : 0;
}
std::optional<Screen::VideoAudio> Screen::takeVideoAudio() { return std::exchange(videoAudio_, std::nullopt); }
Screen::ListModel& Screen::list(std::string_view name) {
    auto* s = st(name);
    if (!s) throw std::out_of_range("screen " + ref_.name + ": no object " + std::string(name));
    if (!s->list.items.empty()) s->list.clampSelected(); // screen code reads the cursor as GETSELECTED (0x511A60 clamp)
    return s->list;
}
bool Screen::visible(int i) const {
    if (i < 0 || std::size_t(i) >= layout_.objects.size()) return false;
    if (std::size_t(i) < state_.size() && state_[std::size_t(i)].shown) return *state_[std::size_t(i)].shown;
    return layout_.objects[std::size_t(i)].shown();
}
int Screen::inputMode(int i) const { return i >= 0 && std::size_t(i) < state_.size() ? state_[std::size_t(i)].mode : 0; }
void Screen::setInputMode(int i, int mode) {
    state_.resize(layout_.objects.size());
    if (i >= 0 && std::size_t(i) < state_.size()) state_[std::size_t(i)].mode = mode;
}
bool Screen::enabled(int i) const { return i >= 0 && (std::size_t(i) >= state_.size() || !state_[std::size_t(i)].disabled); }

bool Screen::interactive(int i) const {
    if (i < 0 || std::size_t(i) >= layout_.objects.size()) return false;
    const LayoutObject& o = layout_.objects[std::size_t(i)];
    if (!visible(i) || !enabled(i)) return false;
    if (const std::string* h = o.prop("HITTEST")) return std::atoi(h->c_str()) != 0;
    switch (LayoutObjectType(o.type)) {
    case LayoutObjectType::Button: case LayoutObjectType::List: case LayoutObjectType::ScrollBar: case LayoutObjectType::AnimButton:
    case LayoutObjectType::Slider: case LayoutObjectType::CheckBox: case LayoutObjectType::Edit: case LayoutObjectType::Formation:
        return true;
    default:
        return false;
    }
}

Rect Screen::bounds(int i) const {
    const LayoutObject& o = layout_.objects.at(std::size_t(i));
    return {o.x, o.y, o.width, o.height};
}

int Screen::hitTest(int x, int y) const {
    int best = -1, bestZ = 0;
    for (std::size_t i = 0; i < layout_.objects.size(); ++i)
        if (interactive(int(i)) && bounds(int(i)).contains(x, y) && (best < 0 || layout_.objects[i].z >= bestZ))
            best = int(i), bestZ = layout_.objects[i].z;
    return best;
}

int Screen::findObjectOrGroup(std::string_view name) const {
    for (std::size_t i = 0; i < layout_.objects.size(); ++i)
        if (iequals(layout_.objects[i].name, name)) return int(i);
    // GROUPID target: the group's first interactive member in LAY order (the EXE keeps the
    // group's last highlight; with no history that is the default member).
    for (std::size_t i = 0; i < layout_.objects.size(); ++i)
        if (const std::string* g = layout_.objects[i].prop("GROUPID"); g && iequals(*g, name) && interactive(int(i))) return int(i);
    return -1;
}

bool Screen::navigate(std::string_view key) {
    if (focus_ < 0) {
        for (std::size_t i = 0; i < layout_.objects.size() && focus_ < 0; ++i)
            if (interactive(int(i))) focus_ = int(i);
        return focus_ >= 0;
    }
    for (const auto& m : layout_.objects[std::size_t(focus_)].messages)
        if (iequals(m.trigger, "OM_BUTTON_UP") && iequals(m.keyMask, key) && iequals(m.send, "OM_HILITE")) {
            int t = findObjectOrGroup(m.target);
            if (t >= 0) {
                focus_ = t;
                return true;
            }
        }
    return false;
}

std::vector<Activation> Screen::activate(std::string_view key) const {
    std::vector<Activation> out;
    if (focus_ < 0) return out;
    const LayoutObject& o = layout_.objects[std::size_t(focus_)];
    for (const auto& m : o.messages) {
        if (!iequals(m.trigger, "OM_BUTTON_UP") || !iequals(m.keyMask, key) || iequals(m.send, "OM_HILITE")) continue;
        Activation a{o.name, m, std::nullopt};
        if (iequals(m.send, "SM_GOTO_SCREEN"))
            for (const auto& e : exeScreenGraph())
                if (iequals(e.screen, ref_.name) && iequals(e.object, o.name)) a.gotoScreen = std::string(e.destination);
        out.push_back(std::move(a));
    }
    return out;
}

} // namespace f99::ui
