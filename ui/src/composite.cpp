#include "f99/ui/hires.hpp"
#include "f99/ui/ui.hpp"
#include "f99/bytes.hpp"
#include "f99/file.hpp"
#include "f99/formats/png.hpp"
#include "f99/platform/paths.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <charconv>
#include <cmath>
#include <cstring>
#include <thread>
#include <numbers>
#include <unordered_map>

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
        d[3] = std::uint8_t(255u - k + d[3] * k / 255); // stays 255 over the opaque backdrop
    }
};

// The canvas holds premultiplied colour (source-over above); over the opaque backdrop that is the colour itself, a
// transparent canvas is converted to the straight alpha the renderer blends with.
void unpremultiply(std::vector<std::uint8_t>& px) {
    for (std::size_t i = 0; i < px.size(); i += 4)
        if (const unsigned a = px[i + 3]; a && a < 255)
            for (int c = 0; c < 3; ++c) px[i + std::size_t(c)] = std::uint8_t(std::min(255u, (px[i + std::size_t(c)] * 255u + a / 2) / a));
}

void blendArgb(Canvas& c, int x, int y, std::uint32_t argb, unsigned coverage = 255) {
    c.blend(x, y, argb >> 16 & 0xFF, argb >> 8 & 0xFF, argb & 0xFF, (argb >> 24) * coverage / 255);
}

} // namespace

std::vector<std::uint8_t> composite(const std::vector<DrawCommand>& cmds, int width, int height, bool transparent) {
    Canvas c{width, height, std::vector<std::uint8_t>(std::size_t(width) * std::size_t(height) * 4, 0)};
    if (!transparent)
        for (std::size_t i = 3; i < c.px.size(); i += 4) c.px[i] = 255; // opaque black backdrop
    for (const auto& dc : cmds) {
        if (const auto* im = std::get_if<DrawImage>(&dc.cmd)) {
            const auto& b = *im->bitmap;
            // 8-bit shapes with an ARGB palette (0x2A; the FE art stores colour x alpha, e.g. Ehilite.fsh RGB = A):
            // the exe's 8-bit blender 0x4B5580 (ALPHABLEND path 0x4B5610 on a 16-bit surface) adds the palette RGB
            // unscaled (0x45E450 converts it without alpha scaling): dst * (255 - A) >> 8 + RGB, nothing below A
            // 0x10, a plain copy from A 0xFC. Original captures: Ehilite value fields 0.011 median error vs 0.18
            // with straight alpha (FCONTROL Hilites.fsh fits straight alpha better, but the exe draws HLnn and the
            // Ehilite buttons through the same path 0x461970: capture-side difference, see FRONTEND.md).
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
                            if (!t->clip || t->clip->contains(gx + x + ox, gy + y + oy)) blendArgb(c, gx + x + ox, gy + y + oy, argb, cov);
                        }
                });
            };
            if (t->shadowArgb >> 24) glyphs(1, 1, t->shadowArgb);
            glyphs(0, 0, t->argb);
        }
    }
    if (transparent) unpremultiply(c.px);
    return c.px;
}

// ---- enhanced: high-resolution composite ------------------------------------------------------

std::vector<std::uint8_t> lanczosUpscale(const std::uint8_t* src, int w, int h, int s) {
    // Separable Lanczos-3 for an integer factor: output pixel i samples source position (i + 0.5) / s - 0.5,
    // so there are only s distinct weight sets (one per phase), 6 taps each.
    struct Phase {
        int first;
        float w[6];
    };
    std::vector<Phase> phases(static_cast<std::size_t>(s));
    for (int p = 0; p < s; ++p) {
        const float c = (float(p) + 0.5f) / float(s) - 0.5f;
        const int f = int(std::floor(c)) - 2;
        float sum = 0;
        for (int k = 0; k < 6; ++k) {
            const float x = float(f + k) - c;
            auto sinc = [](float v) { return v == 0 ? 1.0f : std::sin(std::numbers::pi_v<float> * v) / (std::numbers::pi_v<float> * v); };
            phases[std::size_t(p)].w[k] = std::abs(x) < 3 ? sinc(x) * sinc(x / 3) : 0.0f;
            sum += phases[std::size_t(p)].w[k];
        }
        for (float& v : phases[std::size_t(p)].w) v /= sum;
        phases[std::size_t(p)].first = f;
    }
    const int W = w * s, H = h * s;
    std::vector<float> tmp(std::size_t(W) * std::size_t(h) * 4); // horizontal pass
    // Clamped source column of each tap, computed once per output column instead of per row and tap.
    std::vector<std::array<int, 6>> cols(static_cast<std::size_t>(W));
    for (int X = 0; X < W; ++X)
        for (int k = 0; k < 6; ++k) cols[std::size_t(X)][std::size_t(k)] = std::clamp(X / s + phases[std::size_t(X % s)].first + k, 0, w - 1);
    // Rows are independent: split both passes over a few threads (the per-pixel arithmetic is unchanged).
    auto rowsParallel = [](int n, const auto& fn) {
        const int t = std::clamp(int(std::thread::hardware_concurrency()), 1, 8);
        if (t == 1 || n < 64) return fn(0, n);
        std::vector<std::jthread> pool;
        for (int i = 1; i < t; ++i) pool.emplace_back([&, i] { fn(n * i / t, n * (i + 1) / t); });
        fn(0, n / t);
    };
    rowsParallel(h, [&](int y0, int y1) {
    for (int y = y0; y < y1; ++y) {
        const std::uint8_t* row = &src[std::size_t(y) * std::size_t(w) * 4];
        float* trow = &tmp[std::size_t(y) * std::size_t(W) * 4];
        for (int X = 0; X < W; ++X) {
            const Phase& ph = phases[std::size_t(X % s)];
            const auto& cx = cols[std::size_t(X)];
            float acc[4] = {};
            for (int k = 0; k < 6; ++k) {
                const std::uint8_t* q = &row[std::size_t(cx[std::size_t(k)]) * 4];
                for (int c = 0; c < 4; ++c) acc[c] += ph.w[k] * float(q[c]);
            }
            std::memcpy(&trow[std::size_t(X) * 4], acc, sizeof acc);
        }
    }
    });
    std::vector<std::uint8_t> out(std::size_t(W) * std::size_t(H) * 4);
    rowsParallel(H, [&](int Y0, int Y1) {
    for (int Y = Y0; Y < Y1; ++Y) {
        const Phase& ph = phases[std::size_t(Y % s)];
        const int base = Y / s + ph.first;
        const float* rows[6];
        for (int k = 0; k < 6; ++k) rows[k] = &tmp[std::size_t(std::clamp(base + k, 0, h - 1)) * std::size_t(W) * 4];
        std::uint8_t* orow = &out[std::size_t(Y) * std::size_t(W) * 4];
        for (int X = 0; X < W; ++X) {
            float acc[4] = {};
            for (int k = 0; k < 6; ++k) {
                const float* q = rows[k] + std::size_t(X) * 4;
                for (int c = 0; c < 4; ++c) acc[c] += ph.w[k] * q[c];
            }
            std::uint8_t* d = orow + std::size_t(X) * 4;
            const float a = std::clamp(acc[3], 0.0f, 255.0f);
            d[3] = std::uint8_t(a + 0.5f);
            for (int c = 0; c < 3; ++c) d[c] = std::uint8_t(std::clamp(acc[c], 0.0f, a) + 0.5f); // premultiplied: rgb <= a (ringing clamp)
        }
    }
    });
    return out;
}

namespace {

std::uint64_t mix(std::uint64_t h, std::uint64_t v) {
    h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    return h * 0xFF51AFD7ED558CCDull;
}
std::uint64_t hashBytes(const std::uint8_t* p, std::size_t n, std::uint64_t h = 0xCBF29CE484222325ull) {
    std::size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        std::uint64_t v;
        std::memcpy(&v, p + i, 8);
        h = (h ^ v) * 0x100000001B3ull;
        h ^= h >> 29;
    }
    for (; i < n; ++i) h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}

// Index the immutable bundle once. Frame-by-frame video and palette changes must never probe the disk.
auto spriteFiles() {
    std::unordered_map<std::uint64_t, std::filesystem::path> files;
    const auto root = platform::bundledDir("ui");
    if (root.empty()) return files;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(root / "SPRITES", ec), end; it != end; it.increment(ec)) {
        const auto name = it->path().filename().string();
        if (name.size() != 20 || !name.ends_with(".png") || name.find_first_not_of("0123456789ABCDEF") != 16) continue;
        std::uint64_t hash;
        if (std::from_chars(name.data(), name.data() + 16, hash, 16).ec == std::errc{}) files.emplace(hash, it->path());
    }
    return files;
}

void premultiply(std::vector<std::uint8_t>& rgba) {
    for (std::size_t i = 0; i < rgba.size(); i += 4)
        for (std::size_t c = i; c < i + 3; ++c) rgba[c] = std::uint8_t((rgba[c] * rgba[i + 3] + 127) / 255);
}

std::vector<std::uint8_t> scaledSprite(std::uint64_t hash, const formats::FshBitmap& b, int s) {
    if (b.width == kVirtualWidth && b.height == kVirtualHeight) return {};
    static const auto files = spriteFiles();
    const auto it = files.find(hash);
    if (it == files.end()) return {};

    formats::PngImage png;
    try {
        const auto& path = it->second;
        if (!std::filesystem::is_regular_file(path) || std::filesystem::file_size(path) > (40u << 20)) return {};
        const auto bytes = readFile(path);
        // Bound both the input and IHDR dimensions before decodePng allocates the output.
        ByteReader header(bytes, 12);
        const unsigned w = b.width * 4u, h = b.height * 4u;
        if (std::uint64_t(w) * h > 4096u * 4096u || header.fixedString(4) != "IHDR" ||
            header.u32be() != w || header.u32be() != h) return {};
        png = formats::decodePng(bytes);
    } catch (const std::runtime_error&) {
        return {};
    }
    if (s == 4) {
        premultiply(png.rgba);
        return std::move(png.rgba);
    }

    // On a common 4*s grid each output pixel covers 4x4 units, each input pixel s*s.
    // Weight by exact overlap (including 4:3), premultiplying before averaging to avoid colour fringes.
    const int width = b.width * s, height = b.height * s;
    std::vector<std::uint8_t> out(std::size_t(width) * std::size_t(height) * 4);
    auto* dst = out.data();
    for (int y = 0; y < height * 4; y += 4)
        for (int x = 0; x < width * 4; x += 4) {
            unsigned sum[4]{};
            for (int iy = y / s; iy * s < y + 4; ++iy) {
                const int wy = std::min(y + 4, (iy + 1) * s) - std::max(y, iy * s);
                for (int ix = x / s; ix * s < x + 4; ++ix) {
                    const int wx = std::min(x + 4, (ix + 1) * s) - std::max(x, ix * s);
                    const auto* src = png.rgba.data() + (std::size_t(iy) * png.width + std::size_t(ix)) * 4;
                    const unsigned a = src[3] * unsigned(wx * wy);
                    for (int c = 0; c < 3; ++c) sum[c] += src[c] * a;
                    sum[3] += a;
                }
            }
            for (int c = 0; c < 3; ++c) dst[c] = std::uint8_t((sum[c] + 8 * 255) / (16 * 255));
            dst[3] = std::uint8_t((sum[3] + 8) / 16);
            dst += 4;
        }
    return out;
}

struct Scaled {
    std::vector<std::uint8_t> px; // premultiplied RGBA8 (w * s) x (h * s)
    int w = 0, h = 0;             // scaled size
    std::uint64_t used = 0;
};

} // namespace

std::uint64_t bitmapHash(const formats::FshBitmap& bitmap) {
    return hashBytes(bitmap.rgba.data(), bitmap.rgba.size());
}

struct HiResCompositor::Impl {
    std::unordered_map<std::uint64_t, Scaled> images; // key: content hash (+ premul flag, scale)
    std::unordered_map<std::uint64_t, Scaled> glyphs; // key: font atlas hash + glyph + scale; coverage in px[3]
    std::uint64_t frame = 0, lastSignature = 0;
    int lastScale = 0;
    std::vector<std::uint8_t> out;
    std::size_t bytes = 0;

    const Scaled& image(const formats::FshBitmap& b, bool premul, int s, std::uint64_t hash, std::uint64_t key) {
        auto [it, fresh] = images.try_emplace(key);
        Scaled& e = it->second;
        e.used = frame;
        if (!fresh) return e;
        e.px = scaledSprite(hash, b, s);
        if (e.px.empty()) {
            // 0x2A shapes already store colour x alpha; straight-alpha art needs premultiplication.
            std::vector<std::uint8_t> pm;
            if (!premul) {
                pm = b.rgba;
                premultiply(pm);
            }
            e.px = lanczosUpscale(premul ? b.rgba.data() : pm.data(), b.width, b.height, s);
        }
        e.w = b.width * s, e.h = b.height * s;
        assert(e.px.size() == std::size_t(e.w) * std::size_t(e.h) * 4);
        bytes += e.px.size();
        return e;
    }
    const Scaled& glyph(const formats::FfnFont& f, std::uint64_t fontHash, const formats::FfnGlyph& g, int s) {
        const std::uint64_t key = mix(mix(fontHash, g.code), std::uint64_t(s));
        auto [it, fresh] = glyphs.try_emplace(key);
        Scaled& e = it->second;
        e.used = frame;
        if (!fresh) return e;
        // One source pixel of transparent padding around the glyph so the filtered edge can spread.
        const int pw = g.width + 2, ph = g.height + 2;
        std::vector<std::uint8_t> cov(std::size_t(pw) * std::size_t(ph) * 4, 0);
        for (int y = 0; y < g.height; ++y)
            for (int x = 0; x < g.width; ++x) {
                const std::uint8_t a = f.atlas.rgba[((std::size_t(g.y) + std::size_t(y)) * f.atlas.width + std::size_t(g.x + x)) * 4 + 3];
                std::uint8_t* d = &cov[((std::size_t(y) + 1) * std::size_t(pw) + std::size_t(x) + 1) * 4];
                d[0] = d[1] = d[2] = d[3] = a;
            }
        e.px = lanczosUpscale(cov.data(), pw, ph, s);
        // Re-sharpen: the resampled ramp is s pixels wide; a contrast curve narrows it to ~1 output pixel,
        // like a vector font rasterised at this size.
        for (std::size_t i = 3; i < e.px.size(); i += 4) {
            const float v = std::clamp((float(e.px[i]) / 255.0f - 0.5f) * 1.8f + 0.5f, 0.0f, 1.0f);
            e.px[i] = std::uint8_t(v * 255.0f + 0.5f);
        }
        e.w = pw * s, e.h = ph * s;
        bytes += e.px.size();
        return e;
    }
    void evict() {
        // Over 256 MB: drop entries unused for 300 frames, then (screens that make a new bitmap every few frames,
        // e.g. CREDITS, grew it past 1.2 GB at 4K) everything the current frame did not use. A dropped entry is
        // rebuilt identically if it comes back.
        for (const std::uint64_t age : {std::uint64_t(300), std::uint64_t(0)}) {
            if (bytes < (256u << 20)) return;
            for (auto* m : {&images, &glyphs})
                for (auto it = m->begin(); it != m->end();)
                    if (frame - it->second.used > age) bytes -= it->second.px.size(), it = m->erase(it);
                    else ++it;
        }
    }
};

HiResCompositor::HiResCompositor() : impl_(std::make_unique<Impl>()) {}
HiResCompositor::~HiResCompositor() = default;

const std::vector<std::uint8_t>* HiResCompositor::compose(const std::vector<DrawCommand>& cmds, int s, bool transparent,
                                                         int width, int height) {
    Impl& m = *impl_;
    s = std::clamp(s, 1, 4);
    ++m.frame;
    // Signature of the whole draw list (bitmap contents included: screens rebuild recoloured copies every
    // frame and video frames change in place, so pointers say nothing).
    struct Key { std::uint64_t hash, cache; };
    std::vector<Key> keys(cmds.size());
    std::uint64_t sig = mix(std::uint64_t(transparent), std::uint64_t(s));
    sig = mix(sig, std::uint64_t(width) << 32 | std::uint32_t(height));
    for (std::size_t i = 0; i < cmds.size(); ++i) {
        std::uint64_t h = cmds[i].cmd.index();
        if (const auto* im = std::get_if<DrawImage>(&cmds[i].cmd)) {
            const auto& b = *im->bitmap;
            const bool premul = b.type == 0x7B && b.paletteType == 0x2A;
            keys[i].hash = bitmapHash(b);
            keys[i].cache = mix(mix(keys[i].hash, std::uint64_t(b.width) << 32 | std::uint32_t(b.height)), premul * 2 + std::uint64_t(s) * 4);
            h = mix(mix(mix(h, keys[i].cache), std::uint64_t(std::uint32_t(im->src.x)) << 32 | std::uint32_t(im->src.y)),
                    std::uint64_t(std::uint32_t(im->src.w)) << 32 | std::uint32_t(im->src.h));
            h = mix(mix(h, std::uint64_t(std::uint32_t(im->dst.x)) << 32 | std::uint32_t(im->dst.y)), std::uint64_t(std::uint32_t(im->dst.w)) << 32 | std::uint32_t(im->dst.h));
        } else if (const auto* r = std::get_if<DrawRect>(&cmds[i].cmd)) {
            h = mix(mix(mix(h, std::uint64_t(std::uint32_t(r->rect.x)) << 32 | std::uint32_t(r->rect.y)), std::uint64_t(std::uint32_t(r->rect.w)) << 32 | std::uint32_t(r->rect.h)),
                    std::uint64_t(r->argb) << 1 | r->outline);
        } else if (const auto* t = std::get_if<DrawText>(&cmds[i].cmd)) {
            // Fonts are loaded once and shared by the Resources cache, so the object identifies the atlas.
            keys[i].cache = std::uint64_t(reinterpret_cast<std::uintptr_t>(t->font.get()));
            h = mix(mix(mix(h, hashBytes(reinterpret_cast<const std::uint8_t*>(t->text.data()), t->text.size())), keys[i].cache),
                    std::uint64_t(t->argb) << 32 | t->shadowArgb);
            h = mix(mix(mix(h, std::uint64_t(t->align)), std::uint64_t(std::uint32_t(t->box.x)) << 32 | std::uint32_t(t->box.y)), std::uint64_t(std::uint32_t(t->box.w)));
            if (t->clip) h = mix(mix(h, std::uint64_t(std::uint32_t(t->clip->x)) << 32 | std::uint32_t(t->clip->y)), std::uint64_t(std::uint32_t(t->clip->w)) << 32 | std::uint32_t(t->clip->h));
        }
        sig = mix(sig, h);
    }
    if (sig == m.lastSignature && s == m.lastScale && !m.out.empty()) return nullptr;
    m.lastSignature = sig, m.lastScale = s;

    const int W = width * s, H = height * s;
    Canvas c{W, H, std::move(m.out)};
    c.px.assign(std::size_t(W) * std::size_t(H) * 4, 0);
    if (!transparent)
        for (std::size_t i = 3; i < c.px.size(); i += 4) c.px[i] = 255; // opaque black backdrop
    for (std::size_t i = 0; i < cmds.size(); ++i) {
        const auto& dc = cmds[i];
        if (const auto* im = std::get_if<DrawImage>(&dc.cmd)) {
            const auto& b = *im->bitmap;
            const bool premul = b.type == 0x7B && b.paletteType == 0x2A;
            const Scaled& up = m.image(b, premul, s, keys[i].hash, keys[i].cache);
            const int dw = im->dst.w * s, dh = im->dst.h * s, sw = im->src.w * s, sh = im->src.h * s;
            const int sx0 = im->src.x * s, sy0 = im->src.y * s, ox0 = im->dst.x * s, oy0 = im->dst.y * s;
            // Row/bounds work hoisted out of the pixel loop; per pixel the same arithmetic as before
            // (an opaque straight-alpha pixel blends to exactly itself, so it is copied).
            for (int y = 0; y < dh; ++y) {
                const int sy = sy0 + (dh == sh ? y : y * sh / dh), oy = oy0 + y;
                if (sy < 0 || sy >= up.h || oy < 0 || oy >= H) continue; // every pixel of the row would be skipped
                const std::uint8_t* srow = &up.px[std::size_t(sy) * std::size_t(up.w) * 4];
                std::uint8_t* drow = &c.px[std::size_t(oy) * std::size_t(W) * 4];
                for (int x = 0; x < dw; ++x) {
                    const int sx = sx0 + (dw == sw ? x : x * sw / dw), ox = ox0 + x;
                    if (sx < 0 || sx >= up.w || ox < 0 || ox >= W) continue;
                    const std::uint8_t* p = srow + std::size_t(sx) * 4;
                    std::uint8_t* d = drow + std::size_t(ox) * 4;
                    if (premul) { // the exe's 0x4B5580 rule, as in composite() (Canvas::addPremultiplied)
                        if (p[3] < 0x10) continue;
                        const unsigned k = p[3] >= 0xFC ? 0 : 255u - p[3];
                        for (int ch = 0; ch < 3; ++ch) d[ch] = std::uint8_t(std::min(255u, (d[ch] * k >> 8) + p[ch]));
                        d[3] = std::uint8_t(255u - k + d[3] * k / 255);
                    } else if (p[3] == 255) { // premultiplied source-over with k = 0
                        std::memcpy(d, p, 4);
                    } else if (p[3]) { // premultiplied source-over
                        const unsigned k = 255u - p[3];
                        for (int ch = 0; ch < 3; ++ch) d[ch] = std::uint8_t(std::min(255u, p[ch] + (d[ch] * k + 127) / 255));
                        d[3] = std::uint8_t(p[3] + d[3] * k / 255);
                    }
                }
            }
        } else if (const auto* r = std::get_if<DrawRect>(&dc.cmd)) {
            const Rect q{r->rect.x * s, r->rect.y * s, r->rect.w * s, r->rect.h * s};
            for (int y = q.y; y < q.y + q.h; ++y)
                for (int x = q.x; x < q.x + q.w; ++x)
                    if (!r->outline || y < q.y + s || y >= q.y + q.h - s || x < q.x + s || x >= q.x + q.w - s) blendArgb(c, x, y, r->argb);
        } else if (const auto* t = std::get_if<DrawText>(&dc.cmd)) {
            const std::optional<Rect> clip = t->clip ? std::optional<Rect>(Rect{t->clip->x * s, t->clip->y * s, t->clip->w * s, t->clip->h * s}) : std::nullopt;
            auto glyphs = [&](int ox, int oy, std::uint32_t argb) {
                layoutText(*t, [&](const formats::FfnGlyph& g, int gx, int gy) {
                    const Scaled& up = m.glyph(*t->font, keys[i].cache, g, s);
                    const int x0 = (gx + ox - 1) * s, y0 = (gy + oy - 1) * s; // the padding pixel
                    for (int y = 0; y < up.h; ++y)
                        for (int x = 0; x < up.w; ++x)
                            if (unsigned cov = up.px[(std::size_t(y) * std::size_t(up.w) + std::size_t(x)) * 4 + 3]; cov && (!clip || clip->contains(x0 + x, y0 + y)))
                                blendArgb(c, x0 + x, y0 + y, argb, cov);
                });
            };
            if (t->shadowArgb >> 24) glyphs(1, 1, t->shadowArgb);
            glyphs(0, 0, t->argb);
        }
    }
    if (transparent) unpremultiply(c.px);
    m.out = std::move(c.px);
    m.evict();
    return &m.out;
}

} // namespace f99::ui
