#include "f99/platform/paths.hpp"

#include <cstdlib>
#include <stdexcept>
#include <string>

#ifdef _WIN32
#include <windows.h>
#endif

namespace f99::platform {

// A rooted path; on Windows "/tmp/x" (no drive) means the current drive's \tmp\x, as for every other program.
static std::filesystem::path env(const char* var) {
    const char* v = std::getenv(var); // UTF-8: the executables' manifest sets activeCodePage UTF-8 on Windows
    std::filesystem::path p = v ? v : "";
    return p.has_root_directory() ? std::filesystem::absolute(p) : std::filesystem::path{};
}

static std::filesystem::path base(const char* var, const char* fallbackVar, const char* rel) {
    if (auto v = env(var); !v.empty()) return v;
#ifdef _WIN32
    // Under Wine the Linux side's XDG_* reach the program renamed WINE_HOST_XDG_* (scripts and tests that give each
    // instance its own directories rely on them).
    if (auto v = env(("WINE_HOST_" + std::string(var)).c_str()); !v.empty()) return v;
#endif
    auto home = env(fallbackVar);
    if (home.empty()) throw std::runtime_error(std::string("neither ") + var + " nor " + fallbackVar + " is set");
    return home / rel;
}

UserDirs userDirs(std::string_view app) {
    UserDirs d;
#ifdef _WIN32
    d.config = base("XDG_CONFIG_HOME", "APPDATA", "") / app;
    d.data = base("XDG_DATA_HOME", "LOCALAPPDATA", "") / app;
    d.state = base("XDG_STATE_HOME", "LOCALAPPDATA", "") / app;
#else
    d.config = base("XDG_CONFIG_HOME", "HOME", ".config") / app;
    d.data = base("XDG_DATA_HOME", "HOME", ".local/share") / app;
    d.state = base("XDG_STATE_HOME", "HOME", ".local/state") / app;
#endif
    d.log = d.state / "log";
    return d;
}

std::filesystem::path selfExe() {
#ifdef _WIN32
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, buf.data(), DWORD(buf.size()));
        if (n == 0) return {};
        if (n < buf.size()) return std::filesystem::path(buf.substr(0, n));
        buf.resize(buf.size() * 2);
    }
#else
    std::error_code ec;
    auto p = std::filesystem::read_symlink("/proc/self/exe", ec);
    return ec ? std::filesystem::path{} : p;
#endif
}

std::filesystem::path bundledDir(std::string_view name) {
    std::error_code ec;
    if (auto exe = selfExe(); !exe.empty())
        if (auto d = exe.parent_path().parent_path() / "share/fifa99-native" / name; std::filesystem::is_directory(d, ec)) return d;
#ifdef F99_SOURCE_DIR
    if (auto d = std::filesystem::path(F99_SOURCE_DIR) / "assets" / name; std::filesystem::is_directory(d, ec)) return d;
#endif
    return {};
}

} // namespace f99::platform
