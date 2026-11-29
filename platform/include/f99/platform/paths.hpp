#pragma once
// Per-user directories: the XDG Base Directory specification, and on Windows %APPDATA% / %LOCALAPPDATA%
// (an absolute XDG_* variable still wins there, which tests use).
#include <filesystem>
#include <string_view>

namespace f99::platform {

struct UserDirs {
    std::filesystem::path config; // $XDG_CONFIG_HOME/<app>  (default ~/.config/<app>; Windows %APPDATA%\<app>)
    std::filesystem::path data;  // $XDG_DATA_HOME/<app>    (default ~/.local/share/<app>; Windows %LOCALAPPDATA%\<app>)
    std::filesystem::path state; // $XDG_STATE_HOME/<app>   (default ~/.local/state/<app>; Windows %LOCALAPPDATA%\<app>)
    std::filesystem::path log;   // <state>/log
};

// Resolves the directories without creating them. Relative XDG values are ignored, as the
// spec requires. Throws std::runtime_error when neither the XDG variable nor $HOME (Windows:
// %APPDATA% / %LOCALAPPDATA%) is set.
UserDirs userDirs(std::string_view app = "fifa99");

// The running executable (/proc/self/exe, GetModuleFileNameW); empty when unknown.
std::filesystem::path selfExe();

} // namespace f99::platform
