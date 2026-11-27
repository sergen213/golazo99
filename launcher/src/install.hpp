#pragma once
// Per-user installation made by golazo99-setup (docs/INSTALL.md "Installer"):
//   <root>/.golazo99-install   marker; nothing is installed into or removed from a root without it
//   <root>/versions/<x.y.z>/   self-contained payload (usr/bin, usr/lib, usr/plugins, ...)
//   <root>/current             symlink to versions/<x.y.z>, switched atomically by updates
//   <root>/game/               DATA files extracted from an ISO/ZIP (folders are referenced in place)
// plus $XDG_DATA_HOME/applications/golazo99.desktop (and optionally one on the desktop).
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace f99::launcher::install {

std::filesystem::path defaultRoot();  // $XDG_DATA_HOME/golazo99
std::filesystem::path recordedRoot(); // the root of the last install, empty when none is left
bool isInstall(const std::filesystem::path& root);
// The installation this process runs from (<root>/versions/<v>/usr/bin/<exe>), else empty.
// F99_INSTALL_ROOT overrides it (tests).
std::filesystem::path rootOfSelf();
std::string currentVersion(const std::filesystem::path& root);
std::vector<std::string> versions(const std::filesystem::path& root);
std::filesystem::path launcher(const std::filesystem::path& root); // <root>/current/usr/bin/fifa99-launcher

// "" when `root` may receive an install (missing, empty or ours), else the reason it may not.
std::string checkDestination(const std::filesystem::path& root);

struct Options {
    std::filesystem::path source;  // ISO/ZIP image or game folder (CD copy, Windows install, DATA tree)
    std::filesystem::path root;    // destination
    std::filesystem::path payload; // directory holding usr/ (the AppImage's mount, a portable tree)
    bool desktopShortcut = true;
};
using Progress = std::function<void(const std::string& stage, int percent)>; // percent -1: unknown
// Full install or repair: payload → versions/<this version>, data, settings, `current`, shortcuts.
// Returns the game data folder written into settings.ini. Throws std::runtime_error.
std::filesystem::path run(const Options& o, const Progress& progress = {});

// Unpacks a release archive (golazo99-<v>-x86_64.tar.gz) into versions/<version>. Entries outside
// its top directory, unsafe names and symlinks leaving the tree are rejected. Throws.
void extractRelease(const std::filesystem::path& tarGz, const std::filesystem::path& root, const std::string& version);
// Points `current` at versions/<version> (atomic rename) and removes every other version except
// the one it replaced, which stays for rollback.
void activate(const std::filesystem::path& root, const std::string& version);
void writeShortcuts(const std::filesystem::path& root, bool desktop);
// Starts `program` detached without the AppImage runtime's variables (APPIMAGE, APPDIR, ...).
bool startDetached(const std::filesystem::path& program, const std::vector<std::string>& args = {});
// Removes what the installer created (shortcuts, versions, current, game/, marker), then the root
// if it is left empty. Referenced game folders, settings and saves are not touched.
void uninstall(const std::filesystem::path& root);

} // namespace f99::launcher::install
