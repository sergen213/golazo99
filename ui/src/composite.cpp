#include "f99/ui/ui.hpp"
#include <algorithm>

namespace f99::ui {

namespace {

struct Canvas {
    int w, h;
    std::vector<std::uint8_t> px;
    // Source-over blend of (r,g,b) with coverage a (0..255).
    void blend(int x, int y, unsigned r, unsigned g, unsigned b, unsigned a) {
        if (x < 0 || y < 0 || x >= w || y >= h || a == 0) return;
        std::uint8_t* d = &px[(std::size_t(y) * std::size_t(w) + std::size_t(x)) * 4];
        d[0] = std::uint8_t((r * a + d[0] * (255 - a) + 127) / 255);
        d[1] = std::uint8_t((g * a + d[1] * (255 - a) + 127) / 255);
        d[2] = std::uint8_t((b * a + d[2] * (255 - a) + 127) / 255);
        d[3] = std::uint8_t(a + d[3] * (255 - a) / 255);
    }
    void addPremultiplied(int x, int y, const std::uint8_t* s) {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        std::uint8_t* d = &px[(std::size_t(y) * std::size_t(w) + std::size_t(x)) * 4];
        const unsigned k = s[3] >= 0xFC ? 0 : 255u - s[3];
        for (int i = 0; i < 3; ++i) d[i] = std::uint8_t(std::min(255u, (d[i] * k >> 8) + s[i]));
    }
};

void blendArgb(Canvas& c, int x, int y, std::uint32_t argb, unsigned coverage = 255) {
    c.blend(x, y, argb >> 16 & 0xFF, argb >> 8 & 0xFF, argb & 0xFF, (argb >> 24) * coverage / 255);
}

} // namespace

std::vector<std::uint8_t> composite(const std::vector<DrawCommand>& cmds, int width, int height) {
    Canvas c{width, height, std::vector<std::uint8_t>(std::size_t(width) * std::size_t(height) * 4, 0)};
    for (std::size_t i = 3; i < c.px.size(); i += 4) c.px[i] = 255; // opaque black backdrop
    for (const auto& dc : cmds) {
        if (const auto* im = std::get_if<DrawImage>(&dc.cmd)) {
            const auto& b = *im->bitmap;
            // 8-bit shapes with an ARGB palette (0x2A; the FE art stores colour x alpha, e.g. Ehilite.fsh RGB = A):
            // the exe's 8-bit blender 0x4B5580 (ALPHABLEND path 0x4B5610 on a 16-bit surface) adds the palette RGB
            // unscaled (0x45E450 converts it without alpha scaling): dst * (255 - A) >> 8 + RGB, nothing below A
            // 0x10, a plain copy from A 0xFC. Original captures: Ehilite value fields 0.011 median error vs 0.18
            // with straight alpha (FCONTROL Hilites.fsh HLnn fit straight alpha better; open, see FRONTEND.md).
            const bool premul = b.type == 0x7B && b.paletteType == 0x2A;
            // dst larger/smaller than src stretches (0x449A80 draws the shape as a quad over the rect); nearest
            // sample [inferred: the texture filter of the FE quad was not traced].
            for (int y = 0; y < im->dst.h; ++y)
                for (int x = 0; x < im->dst.w; ++x) {
                    int sx = im->src.x + (im->dst.w == im->src.w ? x : x * im->src.w / im->dst.w);
                    int sy = im->src.y + (im->dst.h == im->src.h ? y : y * im->src.h / im->dst.h);
                    if (sx < 0 || sy < 0 || sx >= b.width || sy >= b.height) continue;
                    const std::uint8_t* s = &b.rgba[(std::size_t(sy) * b.width + std::size_t(sx)) * 4];
                    if (!premul) c.blend(im->dst.x + x, im->dst.y + y, s[0], s[1], s[2], s[3]);
                    else if (s[3] >= 0x10) c.addPremultiplied(im->dst.x + x, im->dst.y + y, s);
                }
        } else if (const auto* r = std::get_if<DrawRect>(&dc.cmd)) {
            const Rect& q = r->rect;
            for (int y = q.y; y < q.y + q.h; ++y)
                for (int x = q.x; x < q.x + q.w; ++x)
                    if (!r->outline || y == q.y || y == q.y + q.h - 1 || x == q.x || x == q.x + q.w - 1) blendArgb(c, x, y, r->argb);
        } else if (const auto* t = std::get_if<DrawText>(&dc.cmd)) {
            const auto& atlas = t->font->atlas;
            auto glyphs = [&](int ox, int oy, std::uint32_t argb) {
                layoutText(*t, [&](const formats::FfnGlyph& g, int gx, int gy) {
                    for (int y = 0; y < g.height; ++y)
                        for (int x = 0; x < g.width; ++x) {
                            unsigned cov = atlas.rgba[((std::size_t(g.y) + y) * atlas.width + g.x + x) * 4 + 3];
                            blendArgb(c, gx + x + ox, gy + y + oy, argb, cov);
                        }
                });
            };
            if (t->shadowArgb >> 24) glyphs(1, 1, t->shadowArgb);
            glyphs(0, 0, t->argb);
        }
    }
    return c.px;
}

} // namespace f99::ui
