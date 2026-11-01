#pragma once
// Discovery of user-supplied FIFA 99 game files and the official patch 1.1. Nothing found here is
// ever executed; detection only looks at names and the ISO9660/ZIP signatures. See docs/GAMEDATA.md.
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace f99::assets {

enum class Layout {
    Unknown,
    CdTree,        // copy of the CD: DATA/ + Fifa99.exe (upper case names)
    InstalledTree, // Windows install: FIFA99.EXE + data/ + user/ (lower case names)
    DataTree,      // DATA/ only, e.g. the output of extractIsoData()
    IsoImage,      // ISO9660 image file
    ZippedIso,     // ZIP archive containing one *.iso entry
    PatchDir,      // unpacked official patch 1.1 (patch.ini + fcdb.dbi + pitchm*.fsh)
};
std::string_view layoutName(Layout l);

struct Detection {
    Layout layout = Layout::Unknown;
    std::filesystem::path path;
    std::string detail; // human-readable reason / what was found
};

// Classifies one path. Never throws for unreadable or missing paths (returns Unknown with detail).
Detection detect(const std::filesystem::path& p);

// Directories searched by searchCommonLocations(): ~/Games (and its children), every mount under
// /run/media/$USER, $XDG_DATA_HOME/fifa99-native/game (default ~/.local/share/fifa99-native/game).
std::vector<std::filesystem::path> commonLocations();
// Detects every candidate in commonLocations() (plus *.iso/*.zip directly inside them); returns
// recognised game layouts only (patch directories included), in search order.
std::vector<Detection> searchCommonLocations();

// Canonical game path: upper case, '/' separators, no leading "./" or '/'. Returns "" when the
// path is empty, absolute-with-drive, or contains "." / ".." / empty components (traversal).
std::string normalizeGamePath(std::string_view p);
// True for names that are Windows executables or scripts (.exe .dll .com .bat ...).
bool isExecutableName(std::string_view name);

// Patch 1.1 files whose patch.ini destination lies under data\ (patchit `file=<glob>,<dir>` lines).
struct PatchFile {
    std::string gamePath;           // e.g. "DATA/CMN/FE/FCDB.DBI"
    std::filesystem::path source;   // file inside the patch directory
};
// Parses <patchDir>/patch.ini; throws std::runtime_error when it is missing.
std::vector<PatchFile> patchDataFiles(const std::filesystem::path& patchDir);

// Lower-case hex SHA-256 of a file (streamed) or a buffer.
std::string sha256File(const std::filesystem::path& p);
std::string sha256Hex(const unsigned char* data, std::size_t size);

} // namespace f99::assets
