#include "f99/presentation/kits.hpp"

#include "exe_tables.inc"

#include <algorithm>
#include <format>
#include <stdexcept>

namespace f99::presentation {

using formats::FshBitmap;
using formats::FshFile;

namespace {

std::uint32_t bits(std::uint32_t w, int lo, int n) { return (w >> lo) & ((1u << n) - 1); }

const FshBitmap* shape(const FshFile& f, std::string_view tag) {
    for (const auto& e : f.entries) {
        std::string_view t = e.tag;
        while (!t.empty() && (t.back() == ' ' || t.back() == '\0')) t.remove_suffix(1);
        if (e.bitmap && t == tag) return &*e.bitmap;
    }
    return nullptr;
}
const FshBitmap& need(const FshFile& f, std::string_view tag, std::string_view file) {
    if (const FshBitmap* b = shape(f, tag)) return *b;
    throw std::runtime_error(std::format("{}: shape '{}' missing", file, tag));
}

// 8-bit working image (index space) with the 0xFF transparent key of Shape_blitTransparent 0x4618A0.
struct Indexed {
    int w = 0, h = 0;
    std::vector<std::uint8_t> px;
};
Indexed indexed(const FshBitmap& b) {
    if (b.indices.empty()) throw std::runtime_error("player texture is not paletted");
    return {b.width, b.height, b.indices};
}
void blitKeyed(Indexed& dst, const FshBitmap& src, int x0, int y0) {
    for (int y = 0; y < src.height; ++y)
        for (int x = 0; x < src.width; ++x) {
            std::uint8_t v = src.indices[std::size_t(y) * src.width + x];
            int dx = x0 + x, dy = y0 + y;
            if (v != 0xFF && dx >= 0 && dy >= 0 && dx < dst.w && dy < dst.h) dst.px[std::size_t(dy) * dst.w + dx] = v;
        }
}

using Palette = std::array<std::array<std::uint8_t, 4>, 256>;
render::Image toRgba(const Indexed& i, const Palette& pal) {
    render::Image img{std::uint32_t(i.w), std::uint32_t(i.h), std::vector<std::uint8_t>(std::size_t(i.w) * i.h * 4)};
    for (std::size_t k = 0; k < i.px.size(); ++k) {
        const auto& c = pal[i.px[k]];
        std::copy(c.begin(), c.end(), img.rgba.begin() + std::ptrdiff_t(k * 4));
        img.rgba[k * 4 + 3] = 255; // final player textures have no transparency
    }
    return img;
}

} // namespace

Look lookOf(const formats::FcdbPlayer& p) {
    std::uint32_t w1 = p.raw[1];
    return {int(bits(w1, 16, 2)), int(bits(w1, 18, 2)), int(bits(w1, 20, 4)), int(bits(w1, 24, 3)), int(bits(w1, 27, 4)), p.shirtNumber};
}

int hairGroup(int style) {
    static constexpr int kGroup[14] = {3, 0, 2, 0, 0, 1, 0, 2, 0, 2, 0, 3, 0, 0}; // 0x4159D8
    return kGroup[std::clamp(style, 0, 13)];
}

bool coloursClash(int a, int b) {
    auto in = [](int list, int v) {
        if (list < 0 || list >= 23) return false;
        for (int x : exe::kKitClash[list]) {
            if (x < 0) return false;
            if (x == v) return true;
        }
        return false;
    };
    return a == b || in(a, b) || in(b, a);
}

Kit kitFromTeam(const formats::FcdbTeam& t, bool away) {
    const auto& w = t.raw;
    std::uint32_t a = away ? w[3] : w[1], b = away ? w[4] : w[2];
    Kit k;
    k.file = int(bits(a, 10, 6));
    int c1 = int(bits(a, 0, 5));
    k.col.fill(c1);
    k.col[2] = c1;
    k.col[3] = int(bits(a, 5, 5));
    k.col[4] = int(bits(a, 16, 5));
    k.col[5] = int(bits(a, 21, 5));
    k.col[6] = int(bits(b, 0, 5));
    k.col[7] = int(bits(b, 5, 5));
    k.col[8] = int(bits(b, 16, 5));
    k.col[12] = 0x1F;
    k.col[13] = exe::kKitContrast[std::min(c1, 22)][0];
    k.col[14] = exe::kKitContrast[std::min(c1, 22)][1];
    k.shortsPattern = int(away ? bits(w[6], 3, 3) : bits(w[6], 0, 3));
    k.sockPattern = int(away ? bits(w[4], 28, 2) : bits(w[2], 30, 2));
    int ncol = exe::kKitTemplateColours[std::min(k.file, 49)];
    if (ncol < 2) k.col[3] = k.col[2];
    if (ncol < 3) k.col[4] = k.col[2];
    return k;
}

std::array<Kit, 2> selectMatchKits(const formats::FcdbTeam& t0, const formats::FcdbTeam& t1) {
    // Kit_selectHomeAway 0x4744B8, called by Kit_selectAll 0x410D08 with EAX = [0x57BA68] = 1 (DGROUP
    // initialiser; its only reference is that read at 0x410D2E, so the flag-0 two-try path never runs):
    // try (home, home), (home, away), (away, home), (away, away) (team 0 kit = try / 2, team 1 = try % 2)
    // and keep the first pair that does not clash; when all four clash, the last pair stays with team 1's
    // colours +0xC/+0x18 replaced from table 0x5814E8 by team 0's (0x4745C2). Special pairs by team id
    // (+0x32) override afterwards. The front end's kit choice is not an input (no other reader).
    auto ids = [&](int a, int b) { return (t0.id == a && t1.id == b); };
    if (ids(98, 176)) return {kitFromTeam(t0, false), kitFromTeam(t1, true)};
    if (ids(944, 10)) return {kitFromTeam(t0, true), kitFromTeam(t1, false)};
    auto alt = [](const Kit& k0, Kit& k1) {
        k1.col[2] = exe::kKitAltColour[std::min(k0.col[2], 22)];
        k1.col[5] = exe::kKitAltColour[std::min(k0.col[5], 22)];
    };
    if (ids(518, 998) || ids(998, 518)) {
        Kit k0 = kitFromTeam(t0, false), k1 = kitFromTeam(t1, true);
        alt(k0, k1);
        return {k0, k1};
    }
    auto cls = [](const Kit& k) { return exe::kKitTemplateClass[std::min(k.file, 49)]; };
    Kit k0, k1;
    for (int i = 0; i < 4; ++i) {
        k0 = kitFromTeam(t0, i / 2 != 0), k1 = kitFromTeam(t1, i % 2 != 0);
        const bool clash = coloursClash(k0.col[2], k1.col[2]) || (cls(k0) == 2 && coloursClash(k0.col[3], k1.col[2])) ||
                           (cls(k1) == 2 && coloursClash(k0.col[2], k1.col[3])) || (cls(k0) == 2 && cls(k1) == 2 && coloursClash(k0.col[3], k1.col[3]));
        if (!clash) return {k0, k1};
    }
    alt(k0, k1);
    return {k0, k1};
}

Kit goalkeeperKit(int file, const Kit& outfield) {
    Kit k;
    k.file = file;
    for (std::size_t r = 0; r < 15; ++r) k.col[r] = exe::kGoalkeeperColours[file][r];
    k.col[13] = exe::kKitContrast[std::min(k.col[2], 22)][0];
    k.col[14] = exe::kKitContrast[std::min(k.col[2], 22)][1];
    for (std::size_t r = 5; r <= 8; ++r) k.col[r] = outfield.col[r]; // Kit_selectAll 0x410D08
    k.shortsPattern = outfield.shortsPattern;
    k.sockPattern = outfield.sockPattern;
    return k;
}

Kit refereeKit(int which) {
    Kit k;
    k.file = which;
    for (std::size_t r = 0; r < 15; ++r) k.col[r] = exe::kRefereeColours[which][r];
    for (std::size_t r = 5; r <= 8; ++r) k.col[r] = 0x16; // black shorts and socks
    return k;
}

KitTextures::KitTextures(const GameData& d) : data_(d) {
    constexpr std::string_view common = "DATA/PLAYER/TEXTURES/COMMON.BIG";
    auto load = [&](std::string_view m) { return FshFile::parse(d.member(common, m)); };
    paljer_ = load("paljer.fsh");
    shorts_ = load("shorts.fsh");
    socks_ = load("socks.fsh");
    cleat_ = load("cleat.fsh");
    hfaces_ = load("hfaces.fsh");
    mfaces_ = load("mfaces.fsh");
    lfaces_ = load("lfaces.fsh");
    numbers_ = {load("ljnum.fsh"), load("mjnum.fsh"), load("hjnum.fsh")};
    skin_ = FshFile::parse(d.file("DATA/PLAYER/TEXTURES/SKIN.FSH")); // 3D-card path (0x416184)
}

const FshFile& KitTextures::kitFile(KitKind kind, int file) const {
    std::string name = kind == KitKind::Outfield ? std::format("PK{:03}.FSH", file + 1)
                       : kind == KitKind::Goalkeeper ? std::format("GK{:02}.FSH", file + 1)
                                                     : std::format("RK{:02}.FSH", file + 1);
    auto it = kits_.find(name);
    if (it == kits_.end()) it = kits_.emplace(name, FshFile::parse(data_.file("DATA/PLAYER/TEXTURES/" + name))).first;
    return it->second;
}

std::array<std::uint8_t, 4> KitTextures::rampColour(int c, int step) const {
    // Kit_buildColourRamp 0x413724: 3D path uses shapes 1600..1602, 16 ramps of 16 entries each.
    const FshBitmap& b = need(paljer_, std::format("{}", 1600 + c / 16), "paljer.fsh");
    auto col = b.palette.at(std::size_t((c % 16) * 16 + step));
    col[3] = 255;
    return col;
}

Palette KitTextures::palette(const FshBitmap& kitShape0, const Kit& kit, const Look& look) const {
    auto col = kit.col; // Kit_applyPlayerPalette 0x413A9C
    col[0] = 0x17 + look.skin;
    col[1] = 0x1B + look.hairColour;
    if (look.hairStyle == 12 || look.hairStyle == 13) col[1] = col[0];
    col[9] = col[0] + 9;
    col[10] = 0x24;
    col[11] = col[13] == 0x16 ? 0x25 : 0x26;
    Palette p{};
    for (int r = 0; r < 15; ++r)
        for (int i = 0; i < 16; ++i) p[std::size_t(r * 16 + i)] = rampColour(col[std::size_t(r)], i);
    for (std::size_t i = 240; i < 256 && i < kitShape0.palette.size(); ++i) p[i] = kitShape0.palette[i];
    return p;
}

std::map<std::string, render::Image> KitTextures::build(KitKind kind, const Kit& kit, const Look& look) const {
    const FshFile& kf = kitFile(kind, kit.file);
    const FshBitmap* first = nullptr;
    for (const auto& e : kf.entries)
        if (e.bitmap) { first = &*e.bitmap; break; }
    if (!first) throw std::runtime_error("kit FSH without shapes");
    const Palette pal = palette(*first, kit, look);
    std::map<std::string, render::Image> out;
    auto addAll = [&](const FshFile& f) {
        for (const auto& e : f.entries)
            if (e.bitmap && !e.bitmap->indices.empty()) {
                std::string t = e.tag;
                while (!t.empty() && (t.back() == ' ' || t.back() == '\0')) t.pop_back();
                out[t] = toRgba(indexed(*e.bitmap), pal);
            }
    };
    addAll(kf);
    addAll(skin_);
    // Kit_buildKitPages 0x415BDC aliases.
    for (char l : {'h', 'm', 'l'}) {
        out[std::format("{}llg", l)] = toRgba(indexed(need(socks_, std::format("{}sk{}", l, kit.sockPattern), "socks.fsh")), pal);
        out[std::format("{}ulg", l)] = toRgba(indexed(need(shorts_, std::format("{}sh{}", l, kit.shortsPattern), "shorts.fsh")), pal);
        out[std::format("{}clt", l)] = toRgba(indexed(need(cleat_, std::format("{}clt", l), "cleat.fsh")), pal);
    }
    // Face_composite 0x413F0C: face, hair, facial hair, hair again for styles 0 and 11.
    for (int lod = 0; lod < 2; ++lod) {
        const FshFile& f = lod ? mfaces_ : hfaces_;
        Indexed dst = indexed(need(f, std::format("fa{:02}", look.face), "faces"));
        auto hair = [&] { blitKeyed(dst, need(f, std::format("hr{:02}", look.hairStyle), "faces"), 0, 0); };
        if (look.hairStyle != 13) hair();
        if (look.facialHair != 6) blitKeyed(dst, need(f, std::format("fh{:02}", look.facialHair), "faces"), 0, 0);
        if (look.hairStyle == 0 || look.hairStyle == 11) hair();
        out[lod ? "mdfa" : "hifa"] = toRgba(dst, pal);
    }
    out["hair"] = toRgba(indexed(need(lfaces_, "hair", "lfaces.fsh")), pal);
    // R3DJBACK_updateJerseyBacksAI 0x407C50: jersey back + shirt number (none for the referee).
    static constexpr std::array<std::pair<const char*, const char*>, 3> kBacks = {{{"ljer", "ljer"}, {"mjbk", "mjbx"}, {"hjbk", "hjbx"}}};
    for (int l = 0; l < 3; ++l) {
        Indexed dst = indexed(need(kf, kBacks[std::size_t(l)].first, "kit"));
        if (kind != KitKind::Referee) {
            const FshFile& digits = numbers_[std::size_t(l)];
            auto glyph = [&](int d) -> const FshBitmap& { return need(digits, std::format("{:04}", d), "jnum"); };
            int n = std::min(look.number, 99);
            int w = l == 0 ? dst.w / 2 : dst.w;
            int y = glyph(0).posY ? glyph(0).posY : 4 << l;
            if (n >= 10) {
                const FshBitmap &a = glyph(n / 10), &b = glyph(n % 10);
                int x = (w - a.width - b.width) >> 1;
                blitKeyed(dst, a, x, y);
                blitKeyed(dst, b, x + a.width, y);
            } else {
                const FshBitmap& a = glyph(n);
                blitKeyed(dst, a, (w - a.width) >> 1, y);
            }
            if (l != 0) // Shape_mirrorX 0x407F7C
                for (int row = 0; row < dst.h; ++row) std::reverse(dst.px.begin() + row * dst.w, dst.px.begin() + (row + 1) * dst.w);
        }
        out[kBacks[std::size_t(l)].second] = toRgba(dst, pal);
    }
    return out;
}

} // namespace f99::presentation
