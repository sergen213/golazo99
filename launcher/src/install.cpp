#include "install.hpp"

#include "f99/assets/install.hpp"
#include "f99/assets/iso.hpp"
#include "f99/config/settings.hpp"
#include "f99/platform/paths.hpp"

#include <archive.h>
#include <archive_entry.h>

#include <QProcess>
#include <QStandardPaths>

#include <cstdlib>
#include <fstream>
#include <memory>
#include <sstream>
#include <stdexcept>

namespace f99::launcher::install {
namespace fs = std::filesystem;
namespace {

constexpr const char* kMarker = ".golazo99-install";
constexpr const char* kShortcut = "golazo99.desktop";

fs::path recordFile() { return config::defaultPath().parent_path() / "install-root"; }
fs::path menuShortcut() { return platform::userDirs("golazo99").data.parent_path() / "applications" / kShortcut; }
fs::path desktopShortcut() {
    auto d = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation).toStdString();
    return d.empty() ? fs::path{} : fs::path(d) / kShortcut;
}

std::string slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream s;
    s << f.rdbuf();
    return s.str();
}

void writeFile(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f << text;
    if (!f.flush()) throw std::runtime_error("cannot write " + p.string());
}

// Desktop Entry Exec argument: double-quoted, with the spec's escapes (applied twice for backslash).
std::string execArg(const std::string& s) {
    std::string o = "\"";
    for (char c : s) {
        if (c == '"' || c == '`' || c == '$') o += "\\\\";
        if (c == '\\') o += "\\\\\\";
        if (c == '%') o += '%';
        o += c;
    }
    return o + '"';
}

// Moves a finished staging tree into versions/<v>, replacing an existing one (a running launcher keeps its inodes).
void placeVersion(const fs::path& staging, const fs::path& root, const std::string& v) {
    auto dest = root / "versions" / v, old = root / "versions" / ("." + v + ".old");
    fs::remove_all(old);
    if (fs::exists(dest)) fs::rename(dest, old);
    fs::rename(staging, dest);
    std::error_code ec;
    fs::remove_all(old, ec);
}
void installPayload(const fs::path& payload, const fs::path& root, const std::string& v) {
    std::error_code ec;
    if (fs::equivalent(payload, root / "versions" / v, ec)) return; // setup started from this very install
    if (fs::equivalent(payload, "/", ec)) // a system package (/usr/bin/golazo99-setup) would copy all of /usr
        throw std::runtime_error("run Setup from the AppImage or the portable archive");
    if (!fs::is_regular_file(payload / "usr/bin/fifa99-launcher"))
        throw std::runtime_error("no Golazo99 program files in " + payload.string());
    auto staging = root / "versions" / ("." + v + ".partial");
    fs::remove_all(staging);
    fs::create_directories(staging);
    fs::copy(payload / "usr", staging / "usr", fs::copy_options::recursive | fs::copy_options::copy_symlinks);
    placeVersion(staging, root, v);
}

void removeShortcut(const fs::path& p, const fs::path& root) {
    std::error_code ec;
    if (!p.empty() && slurp(p).find("X-Golazo99-InstallRoot=" + root.string() + "\n") != std::string::npos)
        fs::remove(p, ec);
}

bool isGame(assets::Layout l) {
    using enum assets::Layout;
    return l == CdTree || l == InstalledTree || l == DataTree || l == IsoImage || l == ZippedIso;
}

} // namespace

fs::path defaultRoot() { return platform::userDirs("golazo99").data; }

fs::path recordedRoot() {
    std::string line;
    std::ifstream f(recordFile());
    std::getline(f, line);
    return !line.empty() && isInstall(line) ? fs::path(line) : fs::path{};
}

bool isInstall(const fs::path& root) { return !root.empty() && fs::is_regular_file(root / kMarker); }

fs::path rootOfSelf() {
    if (const char* r = std::getenv("F99_INSTALL_ROOT"); r && *r) return isInstall(r) ? fs::path(r) : fs::path{};
    std::error_code ec;
    auto exe = fs::read_symlink("/proc/self/exe", ec); // <root>/versions/<v>/usr/bin/<exe>
    if (ec) return {};
    auto versionsDir = exe.parent_path().parent_path().parent_path().parent_path();
    return versionsDir.filename() == "versions" && isInstall(versionsDir.parent_path()) ? versionsDir.parent_path()
                                                                                        : fs::path{};
}

std::string currentVersion(const fs::path& root) {
    std::error_code ec;
    return fs::read_symlink(root / "current", ec).filename().string();
}

std::vector<std::string> versions(const fs::path& root) {
    std::vector<std::string> v;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(root / "versions", ec))
        if (e.is_directory() && !e.path().filename().string().starts_with('.'))
            v.push_back(e.path().filename().string());
    return v;
}

fs::path launcher(const fs::path& root) { return root / "current/usr/bin/fifa99-launcher"; }

std::string checkDestination(const fs::path& root) {
    std::error_code ec;
    if (root.empty() || root.is_relative()) return "Choose an absolute folder.";
    if (!fs::exists(root, ec) || isInstall(root)) return {};
    if (!fs::is_directory(root, ec)) return root.string() + " is not a folder.";
    if (!fs::is_empty(root, ec)) return root.string() + " already holds other files; choose an empty or new folder.";
    return {};
}

fs::path run(const Options& o, const Progress& progress) {
    auto report = [&](const std::string& s, int pct) {
        if (progress) progress(s, pct);
    };
    if (auto why = checkDestination(o.root); !why.empty()) throw std::runtime_error(why);
    auto det = assets::detect(o.source);
    if (!isGame(det.layout))
        throw std::runtime_error(o.source.string() + " is not FIFA 99 game data (" + det.detail + ")");

    fs::create_directories(o.root);
    if (!isInstall(o.root)) writeFile(o.root / kMarker, "Golazo99 installation\n");
    report("Copying Golazo99 " F99_VERSION, 5);
    installPayload(o.payload, o.root, F99_VERSION);

    fs::path data = fs::absolute(o.source).lexically_normal();
    if (det.layout == assets::Layout::IsoImage || det.layout == assets::Layout::ZippedIso) {
        data = o.root / "game";
        assets::extractIsoData(o.source, data, [&](const assets::ExtractProgress& p) {
            report("Extracting game data: " + p.current,
                   p.imageBytesTotal ? 10 + int(85.0 * double(p.imageBytesDone) / double(p.imageBytesTotal)) : -1);
        });
    }

    report("Writing settings and shortcuts", 96);
    auto settings = config::load(config::defaultPath()).settings;
    settings.game.data = {data};
    config::save(config::defaultPath(), settings);
    activate(o.root, F99_VERSION);
    writeShortcuts(o.root, o.desktopShortcut);
    report("Installed", 100);
    return data;
}

void extractRelease(const fs::path& tarGz, const fs::path& root, const std::string& version) {
    auto staging = root / "versions" / ("." + version + ".partial");
    fs::remove_all(staging);
    fs::create_directories(staging);
    std::unique_ptr<archive, int (*)(archive*)> r(archive_read_new(), archive_read_free);
    std::unique_ptr<archive, int (*)(archive*)> w(archive_write_disk_new(), archive_write_free);
    archive_read_support_filter_gzip(r.get());
    archive_read_support_format_tar(r.get());
    // Entry paths are rewritten below to absolute paths under `staging`, hence no NOABSOLUTEPATHS.
    archive_write_disk_set_options(w.get(), ARCHIVE_EXTRACT_PERM | ARCHIVE_EXTRACT_TIME |
                                                ARCHIVE_EXTRACT_SECURE_SYMLINKS | ARCHIVE_EXTRACT_SECURE_NODOTDOT);
    auto fail = [&](archive* a) {
        throw std::runtime_error(tarGz.string() + ": " + (archive_error_string(a) ? archive_error_string(a) : "error"));
    };
    if (archive_read_open_filename(r.get(), tarGz.c_str(), 1 << 16) != ARCHIVE_OK) fail(r.get());

    std::string top;
    // Path below the archive's top directory; "" for the top directory itself. Throws for anything else.
    auto inside = [&](const char* stored) {
        std::string s = stored ? stored : "";
        while (s.ends_with('/')) s.pop_back();
        auto slash = s.find('/');
        if (top.empty()) top = s.substr(0, slash);
        if (s == top) return std::string{};
        auto rest = slash == std::string::npos ? std::string{} : assets::safeRelativePath(s.substr(slash + 1));
        if (s.substr(0, slash) != top || rest.empty()) throw std::runtime_error("unsafe entry in update: " + s);
        return (staging / rest).string();
    };
    archive_entry* e = nullptr;
    for (int rc; (rc = archive_read_next_header(r.get(), &e)) != ARCHIVE_EOF;) {
        if (rc < ARCHIVE_WARN) fail(r.get());
        auto path = inside(archive_entry_pathname(e));
        if (path.empty()) continue;
        archive_entry_set_pathname(e, path.c_str());
        if (const char* link = archive_entry_hardlink(e)) archive_entry_set_hardlink(e, inside(link).c_str());
        if (const char* target = archive_entry_symlink(e)) {
            std::string t = target;
            if (t.starts_with('/') || ("/" + t + "/").find("/../") != std::string::npos)
                throw std::runtime_error("unsafe symlink in update: " + path + " -> " + t);
        }
        if (archive_write_header(w.get(), e) < ARCHIVE_WARN) fail(w.get());
        const void* buf;
        size_t size;
        la_int64_t offset;
        while ((rc = archive_read_data_block(r.get(), &buf, &size, &offset)) == ARCHIVE_OK)
            if (archive_write_data_block(w.get(), buf, size, offset) < ARCHIVE_WARN) fail(w.get());
        if (rc != ARCHIVE_EOF) fail(r.get());
        if (archive_write_finish_entry(w.get()) < ARCHIVE_WARN) fail(w.get());
    }
    if (!fs::is_regular_file(staging / "usr/bin/fifa99-launcher"))
        throw std::runtime_error(tarGz.string() + " is not a Golazo99 release archive");
    placeVersion(staging, root, version);
}

void activate(const fs::path& root, const std::string& version) {
    if (!fs::is_directory(root / "versions" / version))
        throw std::runtime_error("version " + version + " is not installed");
    auto previous = currentVersion(root);
    auto next = root / ".current.new";
    fs::remove(next);
    fs::create_directory_symlink(fs::path("versions") / version, next);
    fs::rename(next, root / "current"); // rename(2) replaces the old symlink atomically
    if (previous != version)
        for (auto& v : versions(root))
            if (v != version && v != previous) fs::remove_all(root / "versions" / v);
    writeFile(recordFile(), root.string() + "\n");
}

void writeShortcuts(const fs::path& root, bool desktop) {
    const auto icon = root / "current/usr/share/icons/hicolor/256x256/apps/io.github.fifa99native.Launcher.png";
    const auto text = "[Desktop Entry]\nType=Application\nName=Golazo99\n"
                      "Comment=Settings, updates and Play for FIFA 99 Native\n"
                      "Exec=" +
                      execArg(launcher(root).string()) + "\nIcon=" + icon.string() +
                      "\nCategories=Game;SportsGame;\nTerminal=false\nX-Golazo99-InstallRoot=" + root.string() + "\n";
    writeFile(menuShortcut(), text);
    auto onDesktop = desktopShortcut();
    if (onDesktop.empty()) return;
    if (!desktop) return removeShortcut(onDesktop, root);
    if (!fs::is_directory(onDesktop.parent_path())) return;
    writeFile(onDesktop, text);
    fs::permissions(onDesktop, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec,
                    fs::perm_options::add);
    // GNOME starts desktop files only once trusted; elsewhere gio is absent or harmless.
    QProcess::execute("gio", {"set", QString::fromStdString(onDesktop.string()), "metadata::trusted", "true"});
}

bool startDetached(const fs::path& program, const std::vector<std::string>& args) {
    QProcess p;
    auto env = QProcessEnvironment::systemEnvironment();
    for (const char* k : {"LD_LIBRARY_PATH", "QT_PLUGIN_PATH", "APPDIR", "APPIMAGE", "ARGV0", "OWD"}) env.remove(k);
    p.setProcessEnvironment(env);
    p.setProgram(QString::fromStdString(program.string()));
    QStringList a;
    for (auto& s : args) a << QString::fromStdString(s);
    p.setArguments(a);
    return p.startDetached();
}

void uninstall(const fs::path& root) {
    if (!isInstall(root)) throw std::runtime_error(root.string() + " is not a Golazo99 installation");
    removeShortcut(menuShortcut(), root);
    removeShortcut(desktopShortcut(), root);
    for (auto* name : {"current", ".current.new", "versions", "game", kMarker}) fs::remove_all(root / name);
    std::error_code ec;
    if (fs::is_empty(root, ec)) fs::remove(root, ec);
    if (slurp(recordFile()) == root.string() + "\n") fs::remove(recordFile(), ec);
}

} // namespace f99::launcher::install
