// f99-gamedata: find, validate and unpack user-supplied FIFA 99 game data. See docs/GAMEDATA.md.
#include "f99/assets/install.hpp"
#include "f99/assets/iso.hpp"
#include "f99/assets/manifest.hpp"
#include "f99/assets/vfs.hpp"
#include "f99/file.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <exception>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

namespace fs = std::filesystem;
using namespace f99::assets;

namespace {

int usage() {
    std::fprintf(stderr,
                 "usage: f99-gamedata detect [<path>]            (no path: search common locations)\n"
                 "       f99-gamedata validate <path> [--patch <dir>] [--verbose]\n"
                 "       f99-gamedata extract-iso <iso-or-zip> <dest>\n"
                 "       f99-gamedata resolve <game-path> [--game <dir>] [--patch <dir>] [--user <dir>] [--decompress] [--out <file>]\n"
                 "       f99-gamedata manifest-gen <cd-root> <patch-dir>   (writes assets/src/europe_manifest.inc to stdout)\n");
    return 2;
}

// Value of "--name <v>" in args, or "".
std::string option(std::vector<std::string>& args, const std::string& name) {
    auto it = std::ranges::find(args, name);
    if (it == args.end() || it + 1 == args.end()) return {};
    std::string v = *(it + 1);
    args.erase(it, it + 2);
    return v;
}
bool flag(std::vector<std::string>& args, const std::string& name) {
    auto it = std::ranges::find(args, name);
    if (it == args.end()) return false;
    args.erase(it);
    return true;
}

void printDetection(const Detection& d) {
    std::printf("%-15s %s  (%s)\n", std::string(layoutName(d.layout)).c_str(), d.path.c_str(), d.detail.c_str());
}

int cmdDetect(std::vector<std::string>& a) {
    if (!a.empty()) {
        Detection d = detect(a[0]);
        printDetection(d);
        return d.layout == Layout::Unknown ? 1 : 0;
    }
    std::printf("searching:");
    for (const auto& l : commonLocations()) std::printf(" %s", l.c_str());
    std::printf("\n");
    auto found = searchCommonLocations();
    for (const auto& d : found) printDetection(d);
    if (found.empty()) std::printf("no FIFA 99 game data found\n");
    return found.empty() ? 1 : 0;
}

int cmdValidate(std::vector<std::string>& a) {
    std::string patch = option(a, "--patch");
    bool verbose = flag(a, "--verbose");
    if (a.size() != 1) return usage();
    Report r = validate(a[0], patch);
    printDetection(r.source);
    std::printf("variant: %s\n", r.variant().c_str());
    for (const auto& f : r.features) {
        if (f.ok + f.bad == 0) continue;
        std::printf("  %-18s %-8s %4d ok %4d bad%s%s\n", std::string(f.feature.name).c_str(), f.feature.required ? "required" : "optional", f.ok, f.bad,
                    f.bad ? "  -> " : "", f.bad ? std::string(f.feature.effect).c_str() : "");
    }
    int shown = 0;
    for (const auto& c : r.files) {
        if (c.status == FileStatus::Ok && !verbose) continue;
        if (!verbose && ++shown > 40) continue;
        std::printf("  %-15s %s%s\n", std::string(statusName(c.status)).c_str(), c.path.c_str(), c.status == FileStatus::Ok && c.patched ? " (patch 1.1)" : "");
    }
    if (shown > 40) std::printf("  ... %d more (use --verbose)\n", shown - 40);
    std::printf("result: %s\n", r.playable ? "OK (playable)" : "FAILED (required data missing or damaged)");
    return r.playable ? 0 : 1;
}

int cmdExtract(std::vector<std::string>& a) {
    if (a.size() != 2) return usage();
    auto last = std::chrono::steady_clock::now();
    auto res = extractIsoData(a[0], a[1], [&](const ExtractProgress& p) {
        auto now = std::chrono::steady_clock::now();
        if (now - last < std::chrono::milliseconds(500) && !p.current.empty()) return;
        last = now;
        double pct = p.imageBytesTotal ? 100.0 * double(p.imageBytesDone) / double(p.imageBytesTotal) : 0;
        std::fprintf(stderr, "\r%5.1f%%  written %d  skipped %d  %-50.50s", pct, p.written, p.skipped, p.current.c_str());
    });
    std::fprintf(stderr, "\n");
    std::printf("%s: written %d, skipped %d (identical), ignored %d (outside DATA/ or executable), rejected %zu\n", res.dest.c_str(), res.written,
                res.skipped, res.ignored, res.rejected.size());
    for (const auto& r : res.rejected) std::printf("  rejected: %s\n", r.c_str());
    return 0;
}

int cmdResolve(std::vector<std::string>& a) {
    std::string game = option(a, "--game"), patch = option(a, "--patch"), user = option(a, "--user"), out = option(a, "--out");
    bool decompress = flag(a, "--decompress");
    if (a.size() != 1) return usage();
    if (game.empty()) {
        for (const auto& d : searchCommonLocations())
            if (d.layout == Layout::CdTree || d.layout == Layout::InstalledTree || d.layout == Layout::DataTree) { game = d.path.string(); break; }
        if (game.empty()) { std::fprintf(stderr, "no game tree found; pass --game <dir>\n"); return 1; }
    }
    Vfs v;
    v.mountTree(game, Layer::Base);
    if (!patch.empty()) v.mountPatch(patch);
    if (!user.empty()) v.mountTree(user, Layer::User);
    std::string file = a[0].substr(0, a[0].find(':'));
    auto r = v.resolve(file);
    if (!r) { std::printf("not found: %s\n", file.c_str()); return 1; }
    static constexpr const char* layers[] = {"base", "patch", "user"};
    auto bytes = v.read(a[0], decompress);
    std::printf("%s  %s  %zu bytes%s\n", layers[int(r->layer)], r->file.c_str(), bytes->size(), a[0].size() > file.size() ? " (member)" : "");
    if (!out.empty()) f99::writeFile(out, *bytes);
    return 0;
}

int cmdManifestGen(std::vector<std::string>& a) {
    if (a.size() != 2) return usage();
    struct Row { std::string path; std::uint64_t size; std::string sha; Origin origin; };
    std::vector<Row> rows;
    fs::path data = f99::findCaseInsensitive(a[0], "DATA");
    if (data.empty()) throw std::runtime_error("no DATA/ in " + a[0]);
    for (const auto& e : fs::recursive_directory_iterator(data)) {
        if (!e.is_regular_file() || isExecutableName(e.path().filename().string())) continue;
        rows.push_back({normalizeGamePath("DATA/" + fs::relative(e.path(), data).generic_string()), e.file_size(), sha256File(e.path()), Origin::Base});
    }
    for (const auto& pf : patchDataFiles(a[1])) rows.push_back({pf.gamePath, fs::file_size(pf.source), sha256File(pf.source), Origin::Patch});
    std::ranges::sort(rows, [](const Row& x, const Row& y) { return std::tie(x.path, x.origin) < std::tie(y.path, y.origin); });
    std::printf("// Generated by f99-gamedata manifest-gen: Europe CD DATA/ (Base) + official patch 1.1 data files (Patch).\n"
                "// Relative path, size, SHA-256 only; no game content. Executables and scripts are excluded.\n");
    for (const auto& r : rows)
        std::printf("{\"%s\", %lluu, \"%s\", Origin::%s},\n", r.path.c_str(), static_cast<unsigned long long>(r.size), r.sha.c_str(),
                    r.origin == Origin::Base ? "Base" : "Patch");
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    std::string cmd = argv[1];
    std::vector<std::string> args(argv + 2, argv + argc);
    try {
        if (cmd == "detect") return cmdDetect(args);
        if (cmd == "validate") return cmdValidate(args);
        if (cmd == "extract-iso") return cmdExtract(args);
        if (cmd == "resolve") return cmdResolve(args);
        if (cmd == "manifest-gen") return cmdManifestGen(args);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    return usage();
}
