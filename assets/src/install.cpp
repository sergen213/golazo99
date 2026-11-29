#include "f99/assets/install.hpp"
#include "f99/assets/iso.hpp"
#include "f99/platform/paths.hpp"
#include "sha256.hpp"

#ifdef _WIN32
#include <windows.h>
#endif
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <stdexcept>

namespace fs = std::filesystem;

namespace f99::assets {

namespace {

std::string upper(std::string_view s) {
    std::string r(s);
    for (auto& c : r) c = char(std::toupper(static_cast<unsigned char>(c)));
    return r;
}

std::string trim(std::string_view s) {
    auto b = s.find_first_not_of(" \t\r\n");
    if (b == std::string_view::npos) return {};
    return std::string(s.substr(b, s.find_last_not_of(" \t\r\n") - b + 1));
}

// Upper-cased names of the direct children of a directory -> real paths.
struct Listing {
    std::vector<std::pair<std::string, fs::directory_entry>> items;
    const fs::directory_entry* find(std::string_view upperName) const {
        for (const auto& [n, e] : items)
            if (n == upperName) return &e;
        return nullptr;
    }
    bool hasDir(std::string_view n) const { auto* e = find(n); std::error_code ec; return e && e->is_directory(ec); }
    bool hasFile(std::string_view n) const { auto* e = find(n); std::error_code ec; return e && e->is_regular_file(ec); }
};

Listing list(const fs::path& dir) {
    Listing l;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
        l.items.emplace_back(upper(it->path().filename().string()), *it);
    return l;
}

bool hasMagic(const fs::path& p, std::uint64_t off, std::string_view magic) {
    std::ifstream f(p, std::ios::binary);
    std::string buf(magic.size(), '\0');
    if (!f.seekg(static_cast<std::streamoff>(off)) || !f.read(buf.data(), static_cast<std::streamsize>(buf.size()))) return false;
    return buf == magic;
}

Detection detectImage(const fs::path& p, Layout kind) {
    Detection d{kind, p, {}};
    try {
        IsoReader r(p);
        IsoReader::Entry e;
        bool data = false, be = false, exe = false;
        // Directory records come first in libarchive's location-ordered walk, so DATA/ and DATA/BE/
        // are seen after ~1 MiB of the image; the exe is reported only if it appears before them.
        while (r.imageBytesConsumed() < (std::uint64_t{32} << 20) && r.next(e)) {
            std::string u = upper(e.path);
            while (!u.empty() && u.back() == '/') u.pop_back();
            data |= u == "DATA";
            be |= u == "DATA/BE";
            exe |= u == "FIFA99.EXE";
            if (data && be) break;
        }
        if (!(data && be)) return {Layout::Unknown, p, "image without DATA/BE/ (not a FIFA 99 disc)"};
        d.detail = std::string(kind == Layout::ZippedIso ? "ZIP-wrapped " : "") + "ISO9660 image with DATA/" + (exe ? " and FIFA99.EXE" : "");
    } catch (const std::exception& ex) {
        return {Layout::Unknown, p, std::string("unreadable image: ") + ex.what()};
    }
    return d;
}

} // namespace

std::string_view layoutName(Layout l) {
    switch (l) {
    case Layout::CdTree: return "cd-tree";
    case Layout::InstalledTree: return "installed-tree";
    case Layout::DataTree: return "data-tree";
    case Layout::IsoImage: return "iso-image";
    case Layout::ZippedIso: return "zipped-iso";
    case Layout::PatchDir: return "patch-1.1";
    case Layout::Unknown: break;
    }
    return "unknown";
}

Detection detect(const fs::path& p) {
    std::error_code ec;
    if (!fs::exists(p, ec)) return {Layout::Unknown, p, "does not exist"};
    if (fs::is_regular_file(p, ec)) {
        if (hasMagic(p, 0x8001, "CD001")) return detectImage(p, Layout::IsoImage);
        if (hasMagic(p, 0, "PK\x03\x04")) return detectImage(p, Layout::ZippedIso);
        return {Layout::Unknown, p, "regular file that is neither an ISO9660 image nor a ZIP"};
    }
    if (!fs::is_directory(p, ec)) return {Layout::Unknown, p, "not a file or directory"};
    Listing l = list(p);
    bool data = l.hasDir("DATA");
    if (data) {
        Listing dl = list(l.find("DATA")->path());
        if (!dl.hasDir("BE") && !dl.hasDir("FE")) data = false;
    }
    bool exe = l.hasFile("FIFA99.EXE");
    if (data && exe && l.hasDir("USER")) return {Layout::InstalledTree, p, "FIFA99.EXE + data/ + user/"};
    if (data && exe) return {Layout::CdTree, p, "Fifa99.exe + DATA/"};
    if (data) return {Layout::DataTree, p, "DATA/ only"};
    if (l.hasFile("PATCH.INI") && l.hasFile("FCDB.DBI")) return {Layout::PatchDir, p, "patch.ini + fcdb.dbi"};
    return {Layout::Unknown, p, "no DATA/ directory with BE/ or FE/"};
}

std::vector<fs::path> commonLocations() {
    std::vector<fs::path> out;
#ifdef _WIN32
    // CD/DVD and removable drives, the original's default install folder (EA SPORTS\FIFA 99), %USERPROFILE%\Games.
    const DWORD drives = GetLogicalDrives();
    for (char d = 'C'; d <= 'Z'; ++d) { // A: and B: are floppies: probing an empty one stalls
        if (!(drives & (1u << (d - 'A')))) continue;
        const char root[] = {d, ':', '\\', 0};
        const UINT type = GetDriveTypeA(root);
        if (type == DRIVE_CDROM || type == DRIVE_REMOVABLE) out.emplace_back(root);
    }
    for (const char* var : {"ProgramFiles(x86)", "ProgramFiles", "ProgramW6432"})
        if (const char* v = std::getenv(var); v && *v) out.push_back(fs::path(v) / "EA SPORTS");
    if (const char* home = std::getenv("USERPROFILE"); home && *home) out.push_back(fs::path(home) / "Games");
#else
    const char* home = std::getenv("HOME");
    const char* user = std::getenv("USER");
    if (home && *home) out.push_back(fs::path(home) / "Games");
    if (user && *user) {
        for (const char* base : {"/run/media/", "/media/"}) {
            std::error_code ec;
            for (fs::directory_iterator it(fs::path(base) / user, ec), end; !ec && it != end; it.increment(ec))
                out.push_back(it->path());
        }
    }
#endif
    try {
        out.push_back(platform::userDirs("fifa99-native").data / "game");
    } catch (const std::runtime_error&) { // no home directory: nothing more to look at
    }
    return out;
}

std::vector<Detection> searchCommonLocations() {
    std::vector<Detection> found;
    auto consider = [&](const fs::path& p) {
        Detection d = detect(p);
        const bool known = d.layout != Layout::Unknown;
        if (known) found.push_back(std::move(d));
        return known;
    };
    auto children = [](const fs::path& dir) {
        std::vector<fs::path> c;
        std::error_code ec;
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            std::string ext = upper(it->path().extension().string());
            if (it->is_directory(ec) || ext == ".ISO" || ext == ".ZIP") c.push_back(it->path());
        }
        std::ranges::sort(c);
        return c;
    };
    for (const auto& loc : commonLocations()) {
        std::error_code ec;
        if (!fs::is_directory(loc, ec) || consider(loc)) continue;
        for (const auto& c : children(loc)) // depth 2: ~/Games/<game>/<install>
            if (!consider(c) && fs::is_directory(c, ec))
                for (const auto& g : children(c)) consider(g);
    }
    return found;
}

std::string normalizeGamePath(std::string_view p) {
    std::string s(p);
    std::ranges::replace(s, '\\', '/');
    while (s.starts_with("./")) s.erase(0, 2);
    while (s.starts_with('/')) s.erase(0, 1);
    if (s.empty()) return {};
    std::string out;
    std::size_t start = 0;
    while (true) {
        std::size_t end = s.find('/', start);
        std::string_view part = std::string_view(s).substr(start, end == std::string::npos ? std::string::npos : end - start);
        if (part.empty() || part == "." || part == ".." || part.find(':') != part.npos || part.find('\0') != part.npos) return {};
        if (!out.empty()) out += '/';
        out += upper(part);
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return out;
}

bool isExecutableName(std::string_view name) {
    auto dot = name.rfind('.');
    if (dot == std::string_view::npos) return false;
    static constexpr std::array exts{".EXE", ".DLL", ".COM", ".BAT", ".CMD", ".PIF", ".SCR", ".VXD",
                                     ".DRV", ".SYS", ".CPL", ".OCX", ".MSI", ".LNK", ".VBS", ".JS"};
    std::string e = upper(name.substr(dot));
    return std::ranges::find(exts, e) != exts.end();
}

// DOS wildcards (patch.ini FILE= lines): * and ?, case-insensitive.
static bool globMatch(std::string_view glob, std::string_view name) {
    std::size_t g = 0, n = 0, star = std::string_view::npos, mark = 0;
    auto eq = [](char a, char b) { return std::toupper(static_cast<unsigned char>(a)) == std::toupper(static_cast<unsigned char>(b)); };
    while (n < name.size()) {
        if (g < glob.size() && (glob[g] == '?' || (glob[g] != '*' && eq(glob[g], name[n])))) ++g, ++n;
        else if (g < glob.size() && glob[g] == '*') star = g++, mark = n;
        else if (star != std::string_view::npos) g = star + 1, n = ++mark;
        else return false;
    }
    while (g < glob.size() && glob[g] == '*') ++g;
    return g == glob.size();
}

std::vector<PatchFile> patchDataFiles(const fs::path& patchDir) {
    Listing l = list(patchDir);
    const auto* ini = l.find("PATCH.INI");
    if (!ini) throw std::runtime_error("no patch.ini in " + patchDir.string());
    std::ifstream f(ini->path());
    std::vector<PatchFile> out;
    for (std::string line; std::getline(f, line);) {
        line = trim(line);
        if (line.empty() || line[0] == ';' || upper(line.substr(0, 5)) != "FILE=") continue;
        auto comma = line.find(',', 5);
        if (comma == std::string::npos) continue;
        std::string glob = trim(line.substr(5, comma - 5)), dest = trim(line.substr(comma + 1));
        std::string ndest = normalizeGamePath(dest);
        // Only data destinations matter at runtime (exe, thrash\ drivers, setup\ and readmes do not).
        if (glob.find('$') != std::string::npos || !(ndest == "DATA" || ndest.starts_with("DATA/"))) continue;
        for (const auto& [name, e] : l.items) {
            std::error_code ec;
            std::string real = e.path().filename().string();
            if (!e.is_regular_file(ec) || !globMatch(glob, real)) continue;
            out.push_back({ndest + "/" + name, e.path()});
        }
    }
    std::ranges::sort(out, {}, &PatchFile::gamePath);
    return out;
}

std::string sha256Hex(const unsigned char* data, std::size_t size) {
    Sha256 h;
    h.update(data, size);
    return h.hex();
}

std::string sha256File(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open " + p.string());
    Sha256 h;
    std::vector<char> buf(1 << 20);
    while (f.read(buf.data(), static_cast<std::streamsize>(buf.size())) || f.gcount() > 0)
        h.update(buf.data(), static_cast<std::size_t>(f.gcount()));
    return h.hex();
}

} // namespace f99::assets
