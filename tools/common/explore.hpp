// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Shared by f99-asset-explorer and f99-anim-inspect (header-only, unit-tested by tests/test_tools.cpp):
// animated GIF encoder, terminal (24-bit ANSI half-block) image preview, contact sheets, line raster,
// and a version compare of two file trees / BIG archives.
#include "f99/assets/install.hpp"
#include "f99/file.hpp"
#include "f99/formats/big.hpp"
#include "f99/formats/refpack.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace f99::tools {

// ---------------------------------------------------------------- images

struct Rgba {
    std::uint32_t w = 0, h = 0;
    std::vector<std::uint8_t> px; // RGBA8, row-major, top-down
    Rgba() = default;
    Rgba(std::uint32_t w_, std::uint32_t h_, std::array<std::uint8_t, 4> fill = {0, 0, 0, 255})
        : w(w_), h(h_), px(std::size_t(w_) * h_ * 4) {
        for (std::size_t i = 0; i < px.size(); i += 4)
            std::copy(fill.begin(), fill.end(), px.begin() + std::ptrdiff_t(i));
    }
    std::uint8_t* at(std::uint32_t x, std::uint32_t y) { return &px[(std::size_t(y) * w + x) * 4]; }
    [[nodiscard]] const std::uint8_t* at(std::uint32_t x, std::uint32_t y) const {
        return &px[(std::size_t(y) * w + x) * 4];
    }
    void blit(const Rgba& s, std::uint32_t dx, std::uint32_t dy) {
        for (std::uint32_t y = 0; y < s.h && dy + y < h; ++y)
            for (std::uint32_t x = 0; x < s.w && dx + x < w; ++x) std::copy_n(s.at(x, y), 4, at(dx + x, dy + y));
    }
};

// Images laid out in a grid of `cols` columns (cell = largest image + 2 px gap), dark background.
inline Rgba contactSheet(const std::vector<Rgba>& imgs, std::uint32_t cols) {
    std::uint32_t cw = 1, ch = 1;
    for (const auto& i : imgs) cw = std::max(cw, i.w), ch = std::max(ch, i.h);
    cols = std::max<std::uint32_t>(1, std::min<std::uint32_t>(cols, std::uint32_t(imgs.size())));
    const auto rows = std::uint32_t((imgs.size() + cols - 1) / cols);
    Rgba out(cols * (cw + 2), std::max<std::uint32_t>(1, rows) * (ch + 2), {24, 24, 30, 255});
    for (std::size_t i = 0; i < imgs.size(); ++i)
        out.blit(imgs[i], std::uint32_t(i % cols) * (cw + 2) + 1, std::uint32_t(i / cols) * (ch + 2) + 1);
    return out;
}

// Alpha composited over a grey checkerboard (transparent texels stay visible as a pattern).
inline std::array<std::uint8_t, 3> overChecker(const std::uint8_t* p, std::uint32_t x, std::uint32_t y) {
    const int bg = ((x / 4 + y / 4) & 1) ? 96 : 64;
    std::array<std::uint8_t, 3> c{};
    for (int a = 0; a < 3; ++a) c[std::size_t(a)] = std::uint8_t((p[a] * p[3] + bg * (255 - p[3])) / 255);
    return c;
}

// 24-bit ANSI preview: each character is two pixels (U+2580 upper half block, fg = top, bg = bottom),
// box-filtered to at most `cols` characters wide.
inline std::string ansiPreview(const Rgba& img, std::uint32_t cols) {
    if (!img.w || !img.h) return {};
    cols = std::max<std::uint32_t>(1, std::min(cols, img.w));
    const double sx = double(img.w) / cols;
    const auto rows = std::max<std::uint32_t>(1, std::uint32_t(std::lround(img.h / sx / 2)));
    const double sy = double(img.h) / (rows * 2.0);
    auto sample = [&](std::uint32_t cx, std::uint32_t py) {
        const auto x0 = std::uint32_t(cx * sx), x1 = std::max(x0 + 1, std::uint32_t((cx + 1) * sx));
        const auto y0 = std::uint32_t(py * sy), y1 = std::max(y0 + 1, std::uint32_t((py + 1) * sy));
        unsigned sum[3] = {}, n = 0;
        for (auto y = y0; y < y1 && y < img.h; ++y)
            for (auto x = x0; x < x1 && x < img.w; ++x, ++n) {
                auto c = overChecker(img.at(x, y), x, y);
                for (int a = 0; a < 3; ++a) sum[a] += c[std::size_t(a)];
            }
        n = std::max(n, 1u);
        return std::array<unsigned, 3>{sum[0] / n, sum[1] / n, sum[2] / n};
    };
    std::string out;
    for (std::uint32_t r = 0; r < rows; ++r) {
        for (std::uint32_t c = 0; c < cols; ++c) {
            auto t = sample(c, r * 2), b = sample(c, r * 2 + 1);
            out += std::format("\x1b[38;2;{};{};{}m\x1b[48;2;{};{};{}m\u2580", t[0], t[1], t[2], b[0], b[1], b[2]);
        }
        out += "\x1b[0m\n";
    }
    return out;
}

// Line with round caps of the given radius (anti-aliasing not needed for previews).
inline void drawLine(Rgba& img, float x0, float y0, float x1, float y1, std::array<std::uint8_t, 4> c,
                     float radius = 1.0f) {
    const float len = std::hypot(x1 - x0, y1 - y0);
    const int steps = std::max(1, int(len * 2));
    const int r = int(std::ceil(radius));
    for (int i = 0; i <= steps; ++i) {
        const float t = float(i) / float(steps), x = x0 + (x1 - x0) * t, y = y0 + (y1 - y0) * t;
        for (int dy = -r; dy <= r; ++dy)
            for (int dx = -r; dx <= r; ++dx) {
                if (float(dx * dx + dy * dy) > radius * radius) continue;
                const long px = std::lround(x) + dx, py = std::lround(y) + dy;
                if (px >= 0 && py >= 0 && px < long(img.w) && py < long(img.h))
                    std::copy(c.begin(), c.end(), img.at(std::uint32_t(px), std::uint32_t(py)));
            }
    }
}

// ---------------------------------------------------------------- GIF

// Animated GIF89a with a global palette of up to 16 colours (exact match, else nearest) and looping.
// LZW without dictionary growth: a clear code every 14 symbols keeps the code width at 5 bits, which is
// valid GIF and keeps the encoder trivially correct (files are larger than optimal; fine for previews).
class GifWriter {
  public:
    GifWriter(std::uint16_t w, std::uint16_t h, std::vector<std::array<std::uint8_t, 3>> palette)
        : w_(w), h_(h), pal_(std::move(palette)) {
        pal_.resize(16, {0, 0, 0});
        put("GIF89a");
        u16(w), u16(h);
        out_.push_back(0xF3); // global colour table, 8 bits/primary, 16 entries
        out_.push_back(0), out_.push_back(0);
        for (const auto& c : pal_) out_.insert(out_.end(), c.begin(), c.end());
        put("\x21\xFF\x0BNETSCAPE2.0\x03\x01");
        u16(0), out_.push_back(0); // loop forever
    }
    void frame(const Rgba& img, std::uint16_t delayCentiseconds) {
        put("\x21\xF9\x04");
        out_.push_back(0x04); // dispose: none, no transparency
        u16(delayCentiseconds), out_.push_back(0), out_.push_back(0);
        out_.push_back(0x2C);
        u16(0), u16(0), u16(w_), u16(h_), out_.push_back(0);
        constexpr int kMin = 4, kClear = 1 << kMin, kEnd = kClear + 1, kWidth = kMin + 1;
        out_.push_back(kMin);
        std::vector<std::uint8_t> data;
        std::uint32_t acc = 0;
        int bits = 0, run = 0;
        auto code = [&](int c) {
            acc |= std::uint32_t(c) << bits, bits += kWidth;
            while (bits >= 8) data.push_back(std::uint8_t(acc)), acc >>= 8, bits -= 8;
        };
        code(kClear);
        for (std::uint16_t y = 0; y < h_; ++y)
            for (std::uint16_t x = 0; x < w_; ++x) {
                if (run == (1 << kMin) - 2) code(kClear), run = 0;
                code(index(x < img.w && y < img.h ? img.at(x, y) : nullptr)), ++run;
            }
        code(kEnd);
        if (bits) data.push_back(std::uint8_t(acc));
        for (std::size_t i = 0; i < data.size(); i += 255) {
            const auto n = std::min<std::size_t>(255, data.size() - i);
            out_.push_back(std::uint8_t(n));
            out_.insert(out_.end(), data.begin() + std::ptrdiff_t(i), data.begin() + std::ptrdiff_t(i + n));
        }
        out_.push_back(0);
        ++frames_;
    }
    [[nodiscard]] std::vector<std::uint8_t> finish() {
        auto o = out_;
        o.push_back(0x3B);
        return o;
    }
    [[nodiscard]] int frames() const { return frames_; }

  private:
    int index(const std::uint8_t* p) const {
        if (!p) return 0;
        int best = 0, bestD = 1 << 30;
        for (int i = 0; i < 16; ++i) {
            int d = 0;
            for (int a = 0; a < 3; ++a)
                d += (p[a] - pal_[std::size_t(i)][std::size_t(a)]) * (p[a] - pal_[std::size_t(i)][std::size_t(a)]);
            if (d < bestD) bestD = d, best = i;
        }
        return best;
    }
    void put(std::string_view s) { out_.insert(out_.end(), s.begin(), s.end()); }
    void u16(std::uint16_t v) { out_.push_back(std::uint8_t(v)), out_.push_back(std::uint8_t(v >> 8)); }
    std::uint16_t w_, h_;
    std::vector<std::array<std::uint8_t, 3>> pal_;
    std::vector<std::uint8_t> out_;
    int frames_ = 0;
};

// ---------------------------------------------------------------- version compare

struct FileInfo {
    std::filesystem::path rel; // relative path as found
    std::uint64_t size = 0;
    std::string sha256;
};

// Files of a tree keyed by upper-case relative path ('/' separators), or by upper-case file name.
inline std::map<std::string, FileInfo> scanTree(const std::filesystem::path& root, bool byName) {
    std::map<std::string, FileInfo> out;
    auto upper = [](std::string s) {
        for (auto& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
        return s;
    };
    if (std::filesystem::is_regular_file(root)) {
        out[upper(root.filename().string())] = {root.filename(), std::filesystem::file_size(root),
                                                assets::sha256File(root)};
        return out;
    }
    for (auto it = std::filesystem::recursive_directory_iterator(
             root, std::filesystem::directory_options::skip_permission_denied);
         it != std::filesystem::recursive_directory_iterator(); ++it) {
        if (!it->is_regular_file()) continue;
        auto rel = std::filesystem::relative(it->path(), root);
        out[upper(byName ? rel.filename().string() : rel.generic_string())] = {rel, it->file_size(),
                                                                               assets::sha256File(it->path())};
    }
    return out;
}

struct DiffEntry {
    enum Kind { Added, Removed, Changed } kind;
    std::string key;
    std::uint64_t sizeA = 0, sizeB = 0;
    std::vector<DiffEntry> members; // BIG/VIV archives changed in both: member-level differences
};
struct TreeDiff {
    std::vector<DiffEntry> entries;
    std::size_t identical = 0;
};

// Members of a (possibly RefPack-wrapped) BIG archive: upper-case name -> {size, sha256 of the decompressed member}.
inline std::map<std::string, std::pair<std::uint64_t, std::string>> bigMembers(std::span<const std::uint8_t> raw) {
    std::map<std::string, std::pair<std::uint64_t, std::string>> out;
    auto data = formats::refpack::decompressIfNeeded(raw);
    if (!formats::BigArchive::isBig(data)) return out;
    auto dir = formats::BigArchive::parse(data);
    for (const auto& e : dir.entries) {
        auto m = formats::refpack::decompressIfNeeded(formats::BigArchive::payload(data, e));
        std::string k = e.name;
        for (auto& c : k) c = c == '\\' ? '/' : char(std::toupper(static_cast<unsigned char>(c)));
        out[k] = {m.size(), assets::sha256Hex(m.data(), m.size())};
    }
    return out;
}

// A vs B. `overlay`: B is a patch/overlay of A (files only in A are not reported). `byName`: match by file
// name (a flat patch folder against a CD tree). Changed archives get a member-level diff.
inline TreeDiff diffTrees(const std::filesystem::path& a, const std::filesystem::path& b, bool overlay, bool byName) {
    auto ta = scanTree(a, byName), tb = scanTree(b, byName);
    TreeDiff d;
    for (const auto& [k, fa] : ta) {
        auto it = tb.find(k);
        if (it == tb.end()) {
            if (!overlay) d.entries.push_back({DiffEntry::Removed, k, fa.size, 0, {}});
            continue;
        }
        const auto& fb = it->second;
        if (fa.sha256 == fb.sha256) {
            ++d.identical;
            continue;
        }
        DiffEntry e{DiffEntry::Changed, k, fa.size, fb.size, {}};
        auto pa = std::filesystem::is_regular_file(a) ? a : a / fa.rel,
             pb = std::filesystem::is_regular_file(b) ? b : b / fb.rel;
        auto ma = bigMembers(readFile(pa)), mb = bigMembers(readFile(pb));
        for (const auto& [mk, va] : ma) {
            auto j = mb.find(mk);
            if (j == mb.end())
                e.members.push_back({DiffEntry::Removed, mk, va.first, 0, {}});
            else if (j->second.second != va.second)
                e.members.push_back({DiffEntry::Changed, mk, va.first, j->second.first, {}});
        }
        for (const auto& [mk, vb] : mb)
            if (!ma.contains(mk)) e.members.push_back({DiffEntry::Added, mk, 0, vb.first, {}});
        d.entries.push_back(std::move(e));
    }
    for (const auto& [k, fb] : tb)
        if (!ta.contains(k)) d.entries.push_back({DiffEntry::Added, k, 0, fb.size, {}});
    std::ranges::sort(d.entries, {}, &DiffEntry::key);
    return d;
}

} // namespace f99::tools
