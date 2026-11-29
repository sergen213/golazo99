// Per-user directory resolution: XDG base directories, %APPDATA% / %LOCALAPPDATA% on Windows.
#include "check.hpp"

#include "f99/platform/paths.hpp"

#include <cstdlib>
#include <filesystem>

int main() {
    namespace fs = std::filesystem;
    const fs::path t = fs::temp_directory_path();
    auto set = [](const char* k, const fs::path& v) { setenv(k, v.string().c_str(), 1); };
    unsetenv("XDG_CONFIG_HOME"), unsetenv("XDG_DATA_HOME"), unsetenv("XDG_STATE_HOME");
#ifdef _WIN32
    for (const char* k : {"WINE_HOST_XDG_CONFIG_HOME", "WINE_HOST_XDG_DATA_HOME", "WINE_HOST_XDG_STATE_HOME"})
        unsetenv(k);
    set("APPDATA", t / "roam"), set("LOCALAPPDATA", t / "local");
    auto d = f99::platform::userDirs();
    CHECK(d.config == t / "roam" / "fifa99" && d.data == t / "local" / "fifa99");
    CHECK(d.state == t / "local" / "fifa99" && d.log == t / "local" / "fifa99" / "log");
    const char* fallback = "LOCALAPPDATA";
#else
    set("HOME", t / "u");
    auto d = f99::platform::userDirs();
    CHECK(d.config == t / "u/.config/fifa99" && d.data == t / "u/.local/share/fifa99");
    CHECK(d.state == t / "u/.local/state/fifa99" && d.log == t / "u/.local/state/fifa99/log");
    const char* fallback = "HOME";
#endif

    set("XDG_CONFIG_HOME", t / "cfg");
#ifdef _WIN32
    set("WINE_HOST_XDG_STATE_HOME", t / "host"); // Wine's name for the Linux side's XDG_STATE_HOME
#endif
    setenv("XDG_DATA_HOME", "relative/ignored", 1);
    const fs::path data = d.data.parent_path() / "x";
    d = f99::platform::userDirs("x");
    CHECK(d.config == t / "cfg" / "x" && d.data == data);
#ifdef _WIN32
    CHECK(d.state == t / "host" / "x");
#endif

    unsetenv(fallback), unsetenv("XDG_DATA_HOME");
    CHECK_THROWS(f99::platform::userDirs());

    const fs::path self = f99::platform::selfExe();
    CHECK(self.is_absolute() && self.stem() == "test_platform_paths" && fs::is_regular_file(self));
    return 0;
}
