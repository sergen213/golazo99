// SPDX-License-Identifier: GPL-3.0-or-later
// f99-asset-explorer: browse, preview and compare original FIFA 99 data (docs/TOOLS.md).
//   f99-asset-explorer ls PATH                       directory or BIG/VIV archive: entries with size and format
//   f99-asset-explorer view SPEC [--entry N|TAG] [--png OUT] [--term [--cols N]]
//        image preview of an FSH texture file (every entry, or one) or an FFN font atlas: PNG (one entry, or a
//        contact sheet of all) and/or a 24-bit ANSI terminal preview. SPEC = file or ARCHIVE:MEMBER.
//   f99-asset-explorer diff A B [--overlay] [--by-name] [--json]
//        version compare of two install/CD trees, two files or two archives: added / removed / changed files
//        (SHA-256), and for changed BIG/VIV archives the changed members. --overlay: B is a patch over A (files
//        only in A are not listed); --by-name: match files by name (a flat patch folder against a CD tree).
// Read-only on the inputs; nothing from the game is ever written except where --png points.
#include "common/explore.hpp"
#include "common/identify.hpp"
#include "common/json.hpp"
#include "f99/file.hpp"
#include "f99/formats/big.hpp"
#include "f99/formats/ffn.hpp"
#include "f99/formats/fsh.hpp"
#include "f99/formats/png.hpp"
#include "f99/formats/refpack.hpp"

#include <cstdio>
#include <filesystem>
#include <format>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace f99;
using namespace f99::formats;
using namespace f99::tools;

namespace {

int usage() {
    std::fputs("usage: f99-asset-explorer ls PATH\n"
               "       f99-asset-explorer view SPEC [--entry N|TAG] [--png OUT] [--term [--cols N]]\n"
               "       f99-asset-explorer diff A B [--overlay] [--by-name] [--json]\n"
               "SPEC: a file or ARCHIVE:MEMBER (BIG/VIV member, case-insensitive)\n",
               stderr);
    return 2;
}

std::string upper(std::string s) {
    for (auto& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

std::vector<std::uint8_t> loadSpec(const std::string& spec) {
    if (fs::is_regular_file(spec)) return refpack::decompressIfNeeded(readFile(spec));
    const auto c = spec.rfind(':');
    if (c == std::string::npos || !fs::is_regular_file(spec.substr(0, c)))
        throw std::runtime_error("not found: " + spec);
    auto data = refpack::decompressIfNeeded(readFile(spec.substr(0, c)));
    auto dir = BigArchive::parse(data);
    const BigEntry* e = dir.find(spec.substr(c + 1));
    if (!e) throw std::runtime_error("no member '" + spec.substr(c + 1) + "' in " + spec.substr(0, c));
    return refpack::decompressIfNeeded(BigArchive::payload(data, *e));
}

int cmdLs(const std::string& path) {
    if (fs::is_directory(path)) {
        std::vector<fs::directory_entry> es{fs::directory_iterator(path), {}};
        std::ranges::sort(es);
        for (const auto& e : es) {
            if (e.is_directory()) {
                std::printf("%-28s %10s  dir\n", (e.path().filename().string() + "/").c_str(), "");
                continue;
            }
            auto d = refpack::decompressIfNeeded(readFile(e.path()));
            std::printf("%-28s %10ju  %s%s\n", e.path().filename().string().c_str(), std::uintmax_t(e.file_size()),
                        identify(d).c_str(), hasCrcTrailer(readFile(e.path())) ? " (cRC trailer)" : "");
        }
        return 0;
    }
    auto data = loadSpec(path);
    if (!BigArchive::isBig(data)) {
        std::printf("%s: %zu bytes, %s\n", path.c_str(), data.size(), identify(data).c_str());
        return 0;
    }
    auto dir = BigArchive::parse(data);
    for (const auto& e : dir.entries) {
        auto raw = BigArchive::payload(data, e);
        auto m = refpack::decompressIfNeeded(raw);
        std::printf("%-28s %10u  %s%s\n", e.name.c_str(), e.size, identify(m).c_str(),
                    m.size() != raw.size() ? " (RefPack)" : "");
    }
    std::printf("%zu members\n", dir.entries.size());
    return 0;
}

int cmdView(int argc, char** argv) {
    std::string spec = argv[2], entry, png;
    bool term = false;
    std::uint32_t cols = 80;
    for (int i = 3; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--entry" && i + 1 < argc)
            entry = argv[++i];
        else if (a == "--png" && i + 1 < argc)
            png = argv[++i];
        else if (a == "--term")
            term = true;
        else if (a == "--cols" && i + 1 < argc)
            cols = std::uint32_t(std::stoul(argv[++i]));
        else
            return usage();
    }
    if (png.empty() && !term) term = true;
    auto d = loadSpec(spec);
    std::vector<std::pair<std::string, Rgba>> imgs;
    if (FshFile::isFsh(d)) {
        auto f = FshFile::parse(d);
        for (std::size_t i = 0; i < f.entries.size(); ++i) {
            auto& e = f.entries[i];
            std::string tag = e.tag.substr(0, e.tag.find_last_not_of(std::string(" \0", 2)) + 1);
            if (!entry.empty() && entry != std::to_string(i) && upper(entry) != upper(tag)) continue;
            if (!e.bitmap) {
                std::printf("%3zu %-4s palette/data record (type 0x%02x), no image\n", i, tag.c_str(), e.firstType);
                continue;
            }
            Rgba r;
            r.w = e.bitmap->width, r.h = e.bitmap->height, r.px = e.bitmap->rgba;
            std::printf("%3zu %-4s %4ux%-4u type 0x%02x%s\n", i, tag.c_str(), r.w, r.h, e.bitmap->type,
                        e.bitmap->compressed ? " RefPack" : "");
            imgs.emplace_back(std::format("{} {}", i, tag), std::move(r));
        }
    } else if (d.size() >= 4 && std::equal(d.begin(), d.begin() + 4, "FNTF")) {
        auto f = FfnFont::parse(d);
        Rgba r;
        r.w = f.atlas.width, r.h = f.atlas.height, r.px = f.atlas.rgba;
        std::printf("font atlas %ux%u, %zu glyphs\n", r.w, r.h, f.glyphs.size());
        imgs.emplace_back("atlas", std::move(r));
    } else {
        throw std::runtime_error(spec + ": " + identify(d) + " is not an image container (FSH or FFN)");
    }
    if (imgs.empty()) throw std::runtime_error("no image entry matches '" + entry + "'");
    if (term)
        for (const auto& [label, r] : imgs) std::printf("%s\n%s", label.c_str(), ansiPreview(r, cols).c_str());
    if (!png.empty()) {
        Rgba out = imgs.size() == 1 ? imgs[0].second : [&] {
            std::vector<Rgba> v;
            for (auto& p : imgs) v.push_back(p.second);
            return contactSheet(v, std::uint32_t(std::ceil(std::sqrt(double(v.size())))));
        }();
        writeFile(png, encodePng(out.w, out.h, out.px));
        std::printf("wrote %s (%ux%u%s)\n", png.c_str(), out.w, out.h, imgs.size() > 1 ? ", contact sheet" : "");
    }
    return 0;
}

int cmdDiff(int argc, char** argv) {
    bool overlay = false, byName = false, json = false;
    for (int i = 4; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--overlay")
            overlay = true;
        else if (a == "--by-name")
            byName = true;
        else if (a == "--json")
            json = true;
        else
            return usage();
    }
    auto d = diffTrees(argv[2], argv[3], overlay, byName);
    static const char* kKind[] = {"added", "removed", "changed"};
    std::size_t counts[3] = {};
    for (const auto& e : d.entries) ++counts[e.kind];
    if (json) {
        auto one = [](const DiffEntry& e) {
            return std::format(R"({{"kind":"{}","path":{},"sizeA":{},"sizeB":{})", kKind[e.kind], jstr(e.key), e.sizeA,
                               e.sizeB);
        };
        std::string o = std::format(R"({{"identical":{},"added":{},"removed":{},"changed":{},"entries":[)", d.identical,
                                    counts[0], counts[1], counts[2]);
        for (std::size_t i = 0; i < d.entries.size(); ++i) {
            o += (i ? "," : "") + one(d.entries[i]) + R"(,"members":[)";
            for (std::size_t j = 0; j < d.entries[i].members.size(); ++j)
                o += (j ? "," : "") + one(d.entries[i].members[j]) + "}";
            o += "]}";
        }
        std::puts((o + "]}").c_str());
    } else {
        for (const auto& e : d.entries) {
            std::printf("%-8s %-40s %10ju -> %ju\n", kKind[e.kind], e.key.c_str(), std::uintmax_t(e.sizeA),
                        std::uintmax_t(e.sizeB));
            for (const auto& m : e.members)
                std::printf("  %-8s %-38s %10ju -> %ju\n", kKind[m.kind], m.key.c_str(), std::uintmax_t(m.sizeA),
                            std::uintmax_t(m.sizeB));
        }
        std::printf("%zu identical, %zu added, %zu removed, %zu changed\n", d.identical, counts[0], counts[1],
                    counts[2]);
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) try {
    if (argc < 3) return usage();
    std::string cmd = argv[1];
    if (cmd == "ls") return cmdLs(argv[2]);
    if (cmd == "view") return cmdView(argc, argv);
    if (cmd == "diff" && argc >= 4) return cmdDiff(argc, argv);
    return usage();
} catch (const std::exception& e) {
    std::fprintf(stderr, "f99-asset-explorer: %s\n", e.what());
    return 1;
}
