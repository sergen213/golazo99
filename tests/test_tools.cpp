// SPDX-License-Identifier: GPL-3.0-or-later
// Developer tools helpers (tools/common/explore.hpp): GIF encoder (decoded back by an independent LZW
// decoder), ANSI terminal preview, contact sheet, line raster and the tree / BIG version compare. Synthetic
// data only; with F99_GAME_DIR (+ F99_ORIGINALS_DIR) also the CD tree against the official patch folder.
#include "check.hpp"
#include "common/explore.hpp"
#include "f99/file.hpp"

#include <cstring>
#include <filesystem>
#include <string>
#include <unistd.h>

using namespace f99::tools;
namespace fs = std::filesystem;

namespace {

// Minimal GIF decoder (global palette, LZW with dictionary growth) returning the palette indices of each frame.
std::vector<std::vector<std::uint8_t>> decodeGif(const std::vector<std::uint8_t>& g, int& w, int& h) {
    CHECK(g.size() > 13 && std::memcmp(g.data(), "GIF89a", 6) == 0);
    w = g[6] | g[7] << 8, h = g[8] | g[9] << 8;
    std::size_t p = 13 + (g[10] & 0x80 ? 3u << ((g[10] & 7) + 1) : 0);
    std::vector<std::vector<std::uint8_t>> frames;
    while (p < g.size() && g[p] != 0x3B) {
        if (g[p] == 0x21) { // extension: skip sub-blocks
            p += 2;
            while (g[p]) p += g[p] + 1u;
            ++p;
            continue;
        }
        CHECK(g[p] == 0x2C);
        p += 10;
        const int minSize = g[p++];
        std::vector<std::uint8_t> data;
        while (g[p])
            data.insert(data.end(), g.begin() + std::ptrdiff_t(p + 1), g.begin() + std::ptrdiff_t(p + 1 + g[p])),
                p += g[p] + 1u;
        ++p;
        const int clear = 1 << minSize, end = clear + 1;
        std::vector<std::vector<std::uint8_t>> dict;
        int size = minSize + 1;
        auto reset = [&] {
            dict.assign(std::size_t(clear + 2), {});
            for (int i = 0; i < clear; ++i) dict[std::size_t(i)] = {std::uint8_t(i)};
            size = minSize + 1;
        };
        reset();
        std::vector<std::uint8_t> out, prev;
        std::size_t bit = 0;
        for (;;) {
            int c = 0;
            for (int i = 0; i < size; ++i, ++bit) c |= ((data[bit / 8] >> (bit % 8)) & 1) << i;
            if (c == clear) {
                reset(), prev.clear();
                continue;
            }
            if (c == end) break;
            std::vector<std::uint8_t> e;
            if (std::size_t(c) < dict.size())
                e = dict[std::size_t(c)];
            else
                e = prev, e.push_back(prev[0]);
            if (!prev.empty()) {
                auto n = prev;
                n.push_back(e[0]);
                dict.push_back(n);
                if (dict.size() == std::size_t(1) << size && size < 12) ++size;
            }
            out.insert(out.end(), e.begin(), e.end());
            prev = e;
        }
        frames.push_back(out);
    }
    return frames;
}

void gif() {
    std::vector<std::array<std::uint8_t, 3>> pal = {{0, 0, 0}, {255, 0, 0}, {0, 255, 0}, {0, 0, 255}};
    GifWriter g(37, 11, pal);
    Rgba a(37, 11), b(37, 11, {250, 5, 5, 255});
    for (std::uint32_t y = 0; y < 11; ++y)
        for (std::uint32_t x = 0; x < 37; ++x) {
            auto* p = a.at(x, y);
            p[(x + y) % 3] = 255; // red / green / blue pattern
        }
    g.frame(a, 5);
    g.frame(b, 5);
    int w = 0, h = 0;
    auto frames = decodeGif(g.finish(), w, h);
    CHECK(w == 37 && h == 11 && frames.size() == 2 && g.frames() == 2);
    CHECK(frames[0].size() == 37u * 11u && frames[1].size() == 37u * 11u);
    for (std::uint32_t y = 0; y < 11; ++y)
        for (std::uint32_t x = 0; x < 37; ++x) {
            CHECK(frames[0][y * 37 + x] == 1 + (x + y) % 3);
            CHECK(frames[1][y * 37 + x] == 1); // nearest colour
        }
}

void images() {
    Rgba img(8, 4, {255, 0, 0, 255});
    for (std::uint32_t x = 0; x < 8; ++x) img.at(x, 3)[3] = 0; // transparent bottom row
    auto s = ansiPreview(img, 4);
    // 4 columns x 1 row (8x4 at 2 px per column -> 2x2 px per half cell), one reset per line.
    std::size_t blocks = 0;
    for (std::size_t i = s.find("\u2580"); i != std::string::npos; i = s.find("\u2580", i + 1)) ++blocks;
    CHECK(blocks == 4);
    CHECK(s.starts_with("\x1b[38;2;255;0;0m"));
    CHECK(s.ends_with("\x1b[0m\n"));
    // Bottom half averages red with the checkerboard behind the transparent row.
    CHECK(s.find("\x1b[48;2;255;0;0m") == std::string::npos);

    auto sheet = contactSheet({Rgba(3, 2), Rgba(5, 4), Rgba(1, 1)}, 2);
    CHECK(sheet.w == 2 * (5 + 2) && sheet.h == 2 * (4 + 2));
    CHECK(sheet.at(1, 1)[0] == 0 && sheet.at(0, 0)[0] == 24); // first image at (1,1), gap colour around it

    Rgba c(10, 10);
    drawLine(c, 1, 1, 8, 8, {9, 9, 9, 255}, 0.5f);
    for (std::uint32_t i = 1; i <= 8; ++i) CHECK(c.at(i, i)[0] == 9);
    CHECK(c.at(8, 1)[0] == 0);
}

std::vector<std::uint8_t> big(const std::vector<std::pair<std::string, std::string>>& members) {
    std::vector<std::uint8_t> b = {'B', 'I', 'G', 'F', 0, 0, 0, 0, 0, 0, 0, std::uint8_t(members.size()), 0, 0, 0, 0};
    auto be32 = [&](std::uint32_t v) {
        for (int s = 24; s >= 0; s -= 8) b.push_back(std::uint8_t(v >> s));
    };
    std::uint32_t hdr = 16;
    for (const auto& m : members) hdr += 8 + std::uint32_t(m.first.size()) + 1;
    std::uint32_t off = hdr;
    for (const auto& m : members) {
        be32(off), be32(std::uint32_t(m.second.size()));
        b.insert(b.end(), m.first.begin(), m.first.end());
        b.push_back(0);
        off += std::uint32_t(m.second.size());
    }
    for (const auto& m : members) b.insert(b.end(), m.second.begin(), m.second.end());
    return b;
}

void put(const fs::path& p, const std::string& s) {
    fs::create_directories(p.parent_path());
    f99::writeFile(p, std::span(reinterpret_cast<const std::uint8_t*>(s.data()), s.size()));
}

void compare() {
    const fs::path t = fs::temp_directory_path() / ("f99_test_tools_" + std::to_string(::getpid()));
    fs::remove_all(t);
    put(t / "a/DATA/same.txt", "same");
    put(t / "a/DATA/old.txt", "old");
    put(t / "a/DATA/mod.txt", "v1");
    put(t / "b/data/SAME.TXT", "same"); // case-insensitive match
    put(t / "b/data/mod.txt", "v22");
    put(t / "b/data/new.txt", "new");
    auto a = big({{"x\\one", "111"}, {"two", "22"}, {"gone", "g"}}),
         b = big({{"X\\ONE", "111"}, {"two", "2Z"}, {"added", "aa"}});
    f99::writeFile(t / "a/DATA/arch.big", a);
    f99::writeFile(t / "b/data/arch.big", b);

    auto d = diffTrees(t / "a", t / "b", false, false);
    CHECK(d.identical == 1 && d.entries.size() == 4);
    auto find = [&](const std::string& k) -> const DiffEntry& {
        for (const auto& e : d.entries)
            if (e.key == k) return e;
        CHECK(!"missing diff entry");
        std::abort();
    };
    CHECK(find("DATA/OLD.TXT").kind == DiffEntry::Removed);
    CHECK(find("DATA/NEW.TXT").kind == DiffEntry::Added && find("DATA/NEW.TXT").sizeB == 3);
    CHECK(find("DATA/MOD.TXT").kind == DiffEntry::Changed && find("DATA/MOD.TXT").sizeA == 2);
    const auto& arch = find("DATA/ARCH.BIG");
    CHECK(arch.kind == DiffEntry::Changed && arch.members.size() == 3);
    for (const auto& m : arch.members)
        CHECK((m.key == "TWO" && m.kind == DiffEntry::Changed) || (m.key == "GONE" && m.kind == DiffEntry::Removed) ||
              (m.key == "ADDED" && m.kind == DiffEntry::Added));

    // Overlay: files only in A are not reported. By name: a flat folder matches files in subdirectories.
    put(t / "p/MOD.TXT", "v3");
    auto o = diffTrees(t / "a", t / "p", true, true);
    CHECK(o.identical == 0 && o.entries.size() == 1 && o.entries[0].key == "MOD.TXT" &&
          o.entries[0].kind == DiffEntry::Changed);
    fs::remove_all(t);
}

void original() {
    auto root = gameDirOrSkip();
    const char* o = std::getenv("F99_ORIGINALS_DIR");
    const fs::path patch = o ? fs::path(o) / "generated/patch_official" : fs::path();
    if (patch.empty() || !fs::is_directory(patch)) {
        std::fprintf(stderr, "F99_ORIGINALS_DIR/generated/patch_official missing: skipping the patch compare\n");
        return;
    }
    // Official 1.1 patch folder over the CD: new pitch textures, changed exe and databases, nothing removed.
    auto d = diffTrees(root, patch, true, true);
    std::size_t added = 0, changed = 0;
    bool exe = false, pitch = false;
    for (const auto& e : d.entries) {
        added += e.kind == DiffEntry::Added, changed += e.kind == DiffEntry::Changed;
        CHECK(e.kind != DiffEntry::Removed);
        exe = exe || (e.key == "FIFA99.EXE" && e.kind == DiffEntry::Changed);
        pitch = pitch || (e.key.starts_with("PITCHM") && e.kind == DiffEntry::Added);
    }
    CHECK(exe && pitch && added > 0 && changed > 0);
    std::fprintf(stderr, "patch vs CD: %zu identical, %zu added, %zu changed\n", d.identical, added, changed);
}

} // namespace

int main() {
    gif();
    images();
    compare();
    original();
    return 0;
}
