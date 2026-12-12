#include "f99/formats/fsh.hpp"
#include "f99/bytes.hpp"
#include "f99/formats/refpack.hpp"
#include <algorithm>
#include <array>
#include <format>

namespace f99::formats {

namespace {

struct Palette {
    std::uint8_t type = 0;
    std::vector<std::array<std::uint8_t, 4>> rgba;
};

std::size_t bitsPerPixel(std::uint8_t t) {
    switch (t) {
    case 0x7A: return 4;
    case 0x7B: return 8;
    case 0x6D: case 0x78: case 0x7E: return 16;
    case 0x7F: return 24;
    case 0x7D: return 32;
    default: return 0;
    }
}

bool isPaletteType(std::uint8_t t) { return t == 0x22 || t == 0x24 || t == 0x2A || t == 0x2E; }

// FE menu palettes declare 255 entries in a 768-byte record and their bitmaps use index 255; the
// 256th stored entry is read and decoded as fully transparent (hypothesis: colour key, see FSH.md).
Palette readPalette(std::uint8_t type, std::uint16_t count, std::span<const std::uint8_t> body) {
    std::size_t stride = (type == 0x22 || type == 0x24) ? 3 : 4;
    if (std::size_t(count) * stride > body.size())
        throw FormatError(std::format("FSH palette 0x{:02X}: {} entries exceed record", type, count));
    std::size_t stored = count == 255 && body.size() >= 256 * stride ? 256 : count;
    Palette p{type, {}};
    p.rgba.reserve(stored);
    for (std::size_t i = 0; i < stored; ++i) {
        const std::uint8_t* c = body.data() + i * stride;
        switch (type) {
        case 0x24: p.rgba.push_back({c[0], c[1], c[2], 255}); break; // stored R,G,B (verified with flag textures)
        case 0x22: { // VGA 6-bit R,G,B (order assumed like 0x24; only grey samples exist)
            auto s = [](std::uint8_t v) { return std::uint8_t((v & 63) << 2 | (v & 63) >> 4); };
            p.rgba.push_back({s(c[0]), s(c[1]), s(c[2]), 255});
            break;
        }
        default: p.rgba.push_back({c[2], c[1], c[0], c[3]}); break; // 0x2A/0x2E: B,G,R,A
        }
        if (i >= count) p.rgba.back()[3] = 0;
    }
    return p;
}

std::uint8_t expand(unsigned v, unsigned bits) { return std::uint8_t(v * 255 / ((1u << bits) - 1)); }

std::vector<std::uint8_t> toRgba(std::uint8_t type, std::uint16_t w, std::uint16_t h, std::span<const std::uint8_t> px,
                                 const Palette* pal) {
    std::size_t n = std::size_t(w) * h;
    std::vector<std::uint8_t> out(n * 4);
    auto put = [&](std::size_t i, std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a) {
        out[i * 4] = r; out[i * 4 + 1] = g; out[i * 4 + 2] = b; out[i * 4 + 3] = a;
    };
    auto idx = [&](std::size_t i, unsigned v) {
        if (!pal) throw FormatError("FSH paletted bitmap without palette");
        if (v >= pal->rgba.size()) throw FormatError(std::format("FSH palette index {} >= {}", v, pal->rgba.size()));
        const auto& c = pal->rgba[v];
        put(i, c[0], c[1], c[2], c[3]);
    };
    for (std::size_t i = 0; i < n; ++i) {
        switch (type) {
        case 0x7A: idx(i, (i & 1) ? px[i / 2] & 15 : px[i / 2] >> 4); break; // high nibble = left pixel
        case 0x7B: idx(i, px[i]); break;
        case 0x7D: put(i, px[i * 4 + 2], px[i * 4 + 1], px[i * 4], px[i * 4 + 3]); break;
        case 0x7F: put(i, px[i * 3 + 2], px[i * 3 + 1], px[i * 3], 255); break;
        default: {
            unsigned v = px[i * 2] | px[i * 2 + 1] << 8;
            if (type == 0x78) put(i, expand(v >> 11, 5), expand(v >> 5 & 63, 6), expand(v & 31, 5), 255);
            else if (type == 0x6D) put(i, expand(v >> 8 & 15, 4), expand(v >> 4 & 15, 4), expand(v & 15, 4), expand(v >> 12, 4));
            else put(i, expand(v >> 10 & 31, 5), expand(v >> 5 & 31, 5), expand(v & 31, 5), (v & 0x8000) ? 255 : 0); // 0x7E
        }
        }
    }
    return out;
}

struct Chain {
    FshBitmap bitmap;
    bool hasBitmap = false;
    std::uint8_t firstType = 0;
    std::vector<std::string> comments;
};

Chain walk(std::span<const std::uint8_t> data, std::size_t offset, std::size_t end, bool button = false) {
    if (end > data.size() || offset >= end) throw FormatError(std::format("FSH record at {} out of range", offset));
    Chain c;
    std::optional<Palette> pal;
    std::span<const std::uint8_t> pixels;
    std::vector<std::uint8_t> unpacked;
    std::size_t o = offset;
    for (int guard = 0;; ++guard) {
        if (guard > 64) throw FormatError("FSH record chain too long");
        ByteReader r(data, o);
        std::uint8_t type = r.u8();
        std::uint32_t next = r.u24le();
        // A chain may continue into another directory entry (e.g. MOUSE.FSH "ptr1" -> "!tr1" palette);
        // only the first record is bounded by the entry end, later ones by the data size.
        std::size_t limit = next ? o + next : (o == offset ? end : data.size());
        if (limit > data.size() || limit < o + 8) throw FormatError(std::format("FSH record at {} has bad length", o));
        if (o == offset) c.firstType = type;
        if (type == 0x6F || type == 0x70) { // text attachment: u32 length + text
            std::uint32_t len = r.u32le();
            if (o + 8 + len > limit) throw FormatError("FSH comment exceeds record");
            auto t = r.bytes(len);
            std::string s(t.begin(), t.end());
            if (auto z = s.find('\0'); z != std::string::npos) s.resize(z);
            c.comments.push_back(std::move(s));
        } else {
            if (limit < o + 16) throw FormatError(std::format("FSH record at {} shorter than header", o));
            std::uint16_t w = r.u16le(), h = r.u16le();
            std::uint16_t misc[4] = {r.u16le(), r.u16le(), r.u16le(), r.u16le()};
            std::span<const std::uint8_t> body = data.subspan(o + 16, limit - o - 16);
            std::uint8_t base = type & 0x7F;
            if (o == offset && bitsPerPixel(base)) {
                FshBitmap& b = c.bitmap;
                b.type = base;
                b.compressed = type & 0x80;
                b.width = w; b.height = h;
                b.centerX = std::int16_t(misc[0]); b.centerY = std::int16_t(misc[1]);
                b.posX = std::int16_t(misc[2]); b.posY = std::int16_t(misc[3]);
                std::size_t need = (std::size_t(w) * h * bitsPerPixel(base) + 7) / 8;
                if (b.compressed) {
                    unpacked = refpack::decompress(body);
                    if (unpacked.size() < need) throw FormatError("FSH compressed bitmap too small");
                    pixels = unpacked;
                } else {
                    if (body.size() < need) throw FormatError(std::format("FSH bitmap {}x{} type 0x{:02X} truncated", w, h, base));
                    pixels = body.first(need);
                    // Extra mip levels: count halvings that fit, capped by the header's nibble (misc[3] >> 12).
                    std::size_t used = need, mw = w, mh = h;
                    unsigned cap = misc[3] >> 12;
                    while (b.mipLevels < cap && (mw > 1 || mh > 1)) {
                        mw = std::max<std::size_t>(1, mw / 2); mh = std::max<std::size_t>(1, mh / 2);
                        std::size_t lv = (mw * mh * bitsPerPixel(base) + 7) / 8;
                        if (used + lv > body.size()) break;
                        used += lv;
                        ++b.mipLevels;
                    }
                }
                c.hasBitmap = true;
            } else if (isPaletteType(type)) {
                if (!pal) pal = readPalette(type, w, body);
            } else if (o == offset) {
                throw FormatError(std::format("FSH unknown record type 0x{:02X} at {}", type, o));
            }
            // other attachment types are skipped
        }
        if (!next) break;
        o += next;
    }
    if (c.hasBitmap) {
        bool indexed = c.bitmap.type == 0x7A || c.bitmap.type == 0x7B;
        // RGB menu buttons key index 255 even when declared in the palette (PMOPTION Matchfr, all three states).
        if (button && c.bitmap.type == 0x7B && pal && pal->type == 0x24 && pal->rgba.size() == 256)
            pal->rgba[255][3] = 0;
        if (indexed && pal) c.bitmap.paletteType = pal->type, c.bitmap.palette = pal->rgba;
        if (indexed) {
            std::size_t n = std::size_t(c.bitmap.width) * c.bitmap.height;
            c.bitmap.indices.resize(n);
            for (std::size_t i = 0; i < n; ++i)
                c.bitmap.indices[i] = c.bitmap.type == 0x7B ? pixels[i] : std::uint8_t((i & 1) ? pixels[i / 2] & 15 : pixels[i / 2] >> 4);
        }
        if (indexed && !pal && c.bitmap.type == 0x7A) { // 4-bit without palette: intensity ramp (FNTF fonts)
            Palette ramp{0, {}};
            for (unsigned i = 0; i < 16; ++i) ramp.rgba.push_back({255, 255, 255, std::uint8_t(i * 17)});
            c.bitmap.rgba = toRgba(c.bitmap.type, c.bitmap.width, c.bitmap.height, pixels, &ramp);
        } else {
            c.bitmap.rgba = toRgba(c.bitmap.type, c.bitmap.width, c.bitmap.height, pixels, pal ? &*pal : nullptr);
        }
    }
    return c;
}

} // namespace

const char* fshTypeName(std::uint8_t t) {
    switch (t & 0x7F) {
    case 0x7A: return "4bit-pal";
    case 0x7B: return "8bit-pal";
    case 0x7D: return "argb8888";
    case 0x7F: return "rgb888";
    case 0x78: return "rgb565";
    case 0x6D: return "argb4444";
    case 0x7E: return "argb1555";
    default: return "";
    }
}

FshBitmap decodeFshBitmap(std::span<const std::uint8_t> data, std::size_t offset, std::size_t end) {
    auto c = walk(data, offset, end);
    if (!c.hasBitmap) throw FormatError(std::format("FSH record at {} is not a bitmap (type 0x{:02X})", offset, c.firstType));
    return std::move(c.bitmap);
}

bool FshFile::isFsh(std::span<const std::uint8_t> d) {
    return d.size() >= 16 && d[0] == 'S' && d[1] == 'H' && d[2] == 'P' && d[3] == 'I';
}

FshFile FshFile::parse(std::span<const std::uint8_t> data) {
    if (!isFsh(data)) throw FormatError("not a SHPI file");
    ByteReader r(data, 4);
    FshFile f;
    f.declaredSize = r.u32le();
    std::uint32_t count = r.u32le();
    f.dirId = r.fixedString(4);
    if (count > (data.size() - 16) / 8) throw FormatError(std::format("SHPI entry count {} implausible", count));
    std::vector<std::uint32_t> starts;
    for (std::uint32_t i = 0; i < count; ++i) {
        FshEntry e;
        auto tag = r.bytes(4);
        e.tag.assign(tag.begin(), tag.end());
        e.offset = r.u32le();
        if (e.offset < 16 + 8 * count || e.offset >= data.size())
            throw FormatError(std::format("SHPI entry '{}' offset {} out of range", e.tag, e.offset));
        starts.push_back(e.offset);
        f.entries.push_back(std::move(e));
    }
    std::ranges::sort(starts);
    for (auto& e : f.entries) {
        auto it = std::ranges::upper_bound(starts, e.offset);
        std::size_t end = it == starts.end() ? data.size() : *it;
        auto c = walk(data, e.offset, end, e.tag.starts_with("BTN"));
        e.firstType = c.firstType;
        e.comments = std::move(c.comments);
        if (c.hasBitmap) e.bitmap = std::move(c.bitmap);
    }
    return f;
}

} // namespace f99::formats
