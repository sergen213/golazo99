#include "install.hpp"

#include "f99/assets/install.hpp"
#include "f99/assets/iso.hpp"
#include "f99/config/settings.hpp"
#include "f99/platform/paths.hpp"

#include <archive.h>
#include <archive_entry.h>

#include <QProcess>
#include <QSettings>
#include <QStandardPaths>

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <winioctl.h>
#endif

namespace f99::launcher::install {
namespace fs = std::filesystem;
namespace {

constexpr const char* kMarker = ".golazo99-install";

fs::path recordFile() { return config::defaultPath().parent_path() / "install-root"; }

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
    if (!fs::is_regular_file(program(payload, "fifa99-launcher")))
        throw std::runtime_error("no Golazo99 program files in " + payload.string());
    auto staging = root / "versions" / ("." + v + ".partial");
    fs::remove_all(staging);
    fs::create_directories(staging);
    fs::copy(payload / "usr", staging / "usr", fs::copy_options::recursive | fs::copy_options::copy_symlinks);
    placeVersion(staging, root, v);
}

bool isGame(assets::Layout l) {
    using enum assets::Layout;
    return l == CdTree || l == InstalledTree || l == DataTree || l == IsoImage || l == ZippedIso;
}

QString q(const fs::path& p) { return QString::fromStdString(p.string()); }

#ifdef _WIN32
// ---- Windows: `current` is a directory junction (no privilege needed, unlike symlinks); shortcuts are .lnk files.

std::wstring wide(const fs::path& p) { return p.wstring(); }

// Creates `link` as a junction to the absolute directory `target` (FSCTL_SET_REPARSE_POINT, IO_REPARSE_TAG_MOUNT_POINT).
void makeJunction(const fs::path& target, const fs::path& link) {
    fs::create_directory(link);
    const std::wstring subst = L"\\??\\" + wide(fs::absolute(target).lexically_normal()), print = wide(target);
    const auto substBytes = USHORT(subst.size() * sizeof(wchar_t)), printBytes = USHORT(print.size() * sizeof(wchar_t));
    // REPARSE_DATA_BUFFER (MountPointReparseBuffer): 8-byte header, 4 USHORTs, then both NUL-terminated strings.
    std::vector<unsigned char> buf(8 + 8 + substBytes + 2 + printBytes + 2);
    auto put16 = [&](std::size_t at, USHORT v) { std::memcpy(buf.data() + at, &v, 2); };
    const DWORD tag = IO_REPARSE_TAG_MOUNT_POINT;
    std::memcpy(buf.data(), &tag, 4);
    put16(4, USHORT(buf.size() - 8));
    put16(8, 0), put16(10, substBytes), put16(12, USHORT(substBytes + 2)), put16(14, printBytes);
    std::memcpy(buf.data() + 16, subst.data(), substBytes);
    std::memcpy(buf.data() + 16 + substBytes + 2, print.data(), printBytes);
    HANDLE h = CreateFileW(link.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    DWORD n = 0;
    const bool ok = h != INVALID_HANDLE_VALUE &&
                    DeviceIoControl(h, FSCTL_SET_REPARSE_POINT, buf.data(), DWORD(buf.size()), nullptr, 0, &n, nullptr);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    if (!ok) {
        RemoveDirectoryW(link.c_str());
        throw std::runtime_error("cannot create the junction " + link.string() + " -> " + target.string());
    }
}

bool isJunction(const fs::path& p) {
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT);
}

// Removes the junction itself, never what it points to (std::filesystem::remove_all would descend into it).
void removeLink(const fs::path& p) {
    if (isJunction(p)) RemoveDirectoryW(p.c_str());
}

// The directory a junction resolves to.
fs::path junctionTarget(const fs::path& p) {
    HANDLE h = CreateFileW(p.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};
    std::wstring buf(1024, L'\0');
    const DWORD n = GetFinalPathNameByHandleW(h, buf.data(), DWORD(buf.size()), FILE_NAME_NORMALIZED);
    CloseHandle(h);
    if (n == 0 || n >= buf.size()) return {};
    return fs::path(buf.substr(0, n));
}

struct Com {
    bool owned = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE));
    ~Com() {
        if (owned) CoUninitialize();
    }
};

void writeLink(const fs::path& lnk, const fs::path& target, const fs::path& icon) {
    Com com;
    IShellLinkW* link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, reinterpret_cast<void**>(&link))))
        throw std::runtime_error("cannot create shortcuts (IShellLink)");
    link->SetPath(target.c_str());
    link->SetWorkingDirectory(target.parent_path().c_str());
    link->SetDescription(L"Settings, updates and Play for FIFA 99 Native");
    link->SetIconLocation(icon.c_str(), 0);
    IPersistFile* file = nullptr;
    HRESULT hr = link->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&file));
    if (SUCCEEDED(hr)) {
        fs::create_directories(lnk.parent_path());
        hr = file->Save(lnk.c_str(), TRUE);
        file->Release();
    }
    link->Release();
    if (FAILED(hr)) throw std::runtime_error("cannot write " + lnk.string());
}

fs::path linkTarget(const fs::path& lnk) {
    Com com;
    IShellLinkW* link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, reinterpret_cast<void**>(&link))))
        return {};
    fs::path out;
    IPersistFile* file = nullptr;
    if (SUCCEEDED(link->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&file)))) {
        wchar_t buf[MAX_PATH * 4] = L"";
        if (SUCCEEDED(file->Load(lnk.c_str(), STGM_READ)) && SUCCEEDED(link->GetPath(buf, int(std::size(buf)), nullptr, SLGP_RAWPATH)))
            out = buf;
        file->Release();
    }
    link->Release();
    return out;
}

constexpr const char* kShortcut = "Golazo99.lnk";
constexpr const char* kUninstallKey = R"(HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Uninstall\Golazo99)";

fs::path menuShortcut() {
    auto d = QStandardPaths::writableLocation(QStandardPaths::ApplicationsLocation).toStdString(); // Start Menu\Programs
    return d.empty() ? fs::path{} : fs::path(d) / kShortcut;
}

// Our shortcuts point into <root>; one pointing elsewhere belongs to another install and stays.
void removeShortcut(const fs::path& p, const fs::path& root) {
    std::error_code ec;
    if (p.empty() || !fs::exists(p, ec)) return;
    const std::wstring t = linkTarget(p).lexically_normal().wstring(), r = (root.lexically_normal() / "").wstring();
    if (t.size() >= r.size() && CompareStringOrdinal(t.c_str(), int(r.size()), r.c_str(), int(r.size()), TRUE) == CSTR_EQUAL)
        fs::remove(p, ec);
}

#else
// ---- Linux: freedesktop .desktop entries.

constexpr const char* kShortcut = "golazo99.desktop";

fs::path menuShortcut() { return platform::userDirs("golazo99").data.parent_path() / "applications" / kShortcut; }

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

void removeShortcut(const fs::path& p, const fs::path& root) {
    std::error_code ec;
    if (!p.empty() && slurp(p).find("X-Golazo99-InstallRoot=" + root.string() + "\n") != std::string::npos)
        fs::remove(p, ec);
}
#endif

fs::path desktopShortcut() {
    auto d = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation).toStdString();
    return d.empty() ? fs::path{} : fs::path(d) / kShortcut;
}

} // namespace

fs::path program(const fs::path& dir, const std::string& name) { return dir / "usr" / "bin" / (name + kExeSuffix); }

std::string releaseArchive(const std::string& version) {
#ifdef _WIN32
    return "golazo99-" + version + "-windows-x64.zip";
#else
    return "golazo99-" + version + "-x86_64.tar.gz";
#endif
}

fs::path defaultRoot() {
#ifdef _WIN32
    return platform::userDirs("Programs").data / "Golazo99"; // %LOCALAPPDATA%\Programs: per-user installs, no admin
#else
    return platform::userDirs("golazo99").data;
#endif
}

fs::path recordedRoot() {
    std::string line;
    std::ifstream f(recordFile());
    std::getline(f, line);
    return !line.empty() && isInstall(line) ? fs::path(line) : fs::path{};
}

bool isInstall(const fs::path& root) { return !root.empty() && fs::is_regular_file(root / kMarker); }

fs::path rootOf(const fs::path& exe) {
    // Windows reports the path as launched (shortcuts go through the `current` junction); Linux resolves symlinks.
    const auto base = exe.parent_path().parent_path().parent_path(); // versions/<v> or current
    if (base.filename() == "current" && isInstall(base.parent_path())) return base.parent_path();
    const auto versionsDir = base.parent_path();
    return versionsDir.filename() == "versions" && isInstall(versionsDir.parent_path()) ? versionsDir.parent_path()
                                                                                        : fs::path{};
}

fs::path rootOfSelf() {
    if (const char* r = std::getenv("F99_INSTALL_ROOT"); r && *r) return isInstall(r) ? fs::path(r) : fs::path{};
    const auto exe = platform::selfExe();
    return exe.empty() ? fs::path{} : rootOf(exe);
}

std::string currentVersion(const fs::path& root) {
#ifdef _WIN32
    return junctionTarget(root / "current").filename().string();
#else
    std::error_code ec;
    return fs::read_symlink(root / "current", ec).filename().string();
#endif
}

std::vector<std::string> versions(const fs::path& root) {
    std::vector<std::string> v;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(root / "versions", ec))
        if (e.is_directory() && !e.path().filename().string().starts_with('.'))
            v.push_back(e.path().filename().string());
    return v;
}

fs::path launcher(const fs::path& root) { return program(root / "current", "fifa99-launcher"); }

std::string checkDestination(const fs::path& root) {
    std::error_code ec;
    if (root.empty() || !root.is_absolute()) return "Choose an absolute folder.";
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

void extractRelease(const fs::path& archivePath, const fs::path& root, const std::string& version) {
    auto staging = root / "versions" / ("." + version + ".partial");
    fs::remove_all(staging);
    fs::create_directories(staging);
    std::unique_ptr<archive, int (*)(archive*)> r(archive_read_new(), archive_read_free);
    std::unique_ptr<archive, int (*)(archive*)> w(archive_write_disk_new(), archive_write_free);
    archive_read_support_filter_gzip(r.get());
    archive_read_support_format_tar(r.get());
    archive_read_support_format_zip(r.get()); // the Windows release
    // Entry paths are rewritten below to absolute paths under `staging`, hence no NOABSOLUTEPATHS.
    archive_write_disk_set_options(w.get(), ARCHIVE_EXTRACT_PERM | ARCHIVE_EXTRACT_TIME |
                                                ARCHIVE_EXTRACT_SECURE_SYMLINKS | ARCHIVE_EXTRACT_SECURE_NODOTDOT);
    auto fail = [&](archive* a) {
        throw std::runtime_error(archivePath.string() + ": " + (archive_error_string(a) ? archive_error_string(a) : "error"));
    };
#ifdef _WIN32
    if (archive_read_open_filename_w(r.get(), archivePath.c_str(), 1 << 16) != ARCHIVE_OK) fail(r.get());
#else
    if (archive_read_open_filename(r.get(), archivePath.c_str(), 1 << 16) != ARCHIVE_OK) fail(r.get());
#endif

    std::string top;
    // Path below the archive's top directory; "" for the top directory itself. Throws for anything else.
    auto inside = [&](const char* stored) {
        std::string s = stored ? stored : "";
        while (s.ends_with('/')) s.pop_back();
        auto slash = s.find('/');
        if (top.empty()) top = s.substr(0, slash);
        if (s == top) return fs::path{};
        auto rest = slash == std::string::npos ? std::string{} : assets::safeRelativePath(s.substr(slash + 1));
        if (s.substr(0, slash) != top || rest.empty()) throw std::runtime_error("unsafe entry in update: " + s);
        return staging / rest;
    };
    archive_entry* e = nullptr;
    for (int rc; (rc = archive_read_next_header(r.get(), &e)) != ARCHIVE_EOF;) {
        if (rc < ARCHIVE_WARN) fail(r.get());
        auto path = inside(archive_entry_pathname(e));
        if (path.empty()) continue;
#ifdef _WIN32
        archive_entry_copy_pathname_w(e, path.c_str());
        if (const char* link = archive_entry_hardlink(e)) archive_entry_copy_hardlink_w(e, inside(link).c_str());
#else
        archive_entry_set_pathname(e, path.c_str());
        if (const char* link = archive_entry_hardlink(e)) archive_entry_set_hardlink(e, inside(link).c_str());
#endif
        if (const char* target = archive_entry_symlink(e)) {
            std::string t = target;
            if (t.starts_with('/') || ("/" + t + "/").find("/../") != std::string::npos)
                throw std::runtime_error("unsafe symlink in update: " + path.string() + " -> " + t);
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
    if (!fs::is_regular_file(program(staging, "fifa99-launcher")))
        throw std::runtime_error(archivePath.string() + " is not a Golazo99 release archive");
    placeVersion(staging, root, version);
}

void activate(const fs::path& root, const std::string& version) {
    if (!fs::is_directory(root / "versions" / version))
        throw std::runtime_error("version " + version + " is not installed");
    auto previous = currentVersion(root);
    auto next = root / ".current.new";
#ifdef _WIN32
    removeLink(next);
    makeJunction(root / "versions" / version, next);
    removeLink(root / "current"); // a junction cannot be renamed over another: a brief gap without `current`
    if (!MoveFileExW(next.c_str(), (root / "current").c_str(), 0))
        throw std::runtime_error("cannot switch " + (root / "current").string() + " to " + version);
#else
    fs::remove(next);
    fs::create_directory_symlink(fs::path("versions") / version, next);
    fs::rename(next, root / "current"); // rename(2) replaces the old symlink atomically
#endif
    if (previous != version)
        for (auto& v : versions(root))
            if (v != version && v != previous) fs::remove_all(root / "versions" / v);
    writeFile(recordFile(), root.string() + "\n");
}

void writeShortcuts(const fs::path& root, bool desktop) {
#ifdef _WIN32
    // The shortcuts go through the `current` junction, so they keep working across updates.
    const auto target = launcher(root);
    writeLink(menuShortcut(), target, target);
    if (auto onDesktop = desktopShortcut(); !onDesktop.empty()) {
        if (!desktop) removeShortcut(onDesktop, root);
        else if (fs::is_directory(onDesktop.parent_path())) writeLink(onDesktop, target, target);
    }
    // "Apps & features" entry; --confirm asks before removing and shows the result (there is no console).
    QSettings u(kUninstallKey, QSettings::NativeFormat);
    const auto setup = program(root / "current", "golazo99-setup");
    u.setValue("DisplayName", "Golazo99");
    u.setValue("DisplayVersion", F99_VERSION);
    u.setValue("Publisher", "Golazo99 contributors");
    u.setValue("DisplayIcon", q(target));
    u.setValue("InstallLocation", q(root));
    u.setValue("URLInfoAbout", "https://github.com/sergen213/golazo99");
    u.setValue("UninstallString", QString("\"%1\" --uninstall \"%2\" --confirm").arg(q(setup), q(root)));
    u.setValue("QuietUninstallString", QString("\"%1\" --uninstall \"%2\"").arg(q(setup), q(root)));
    u.setValue("NoModify", 1);
    u.setValue("NoRepair", 1);
    u.sync();
#else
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
#endif
}

bool startDetached(const fs::path& program, const std::vector<std::string>& args) {
    QProcess p;
    auto env = QProcessEnvironment::systemEnvironment();
    for (const char* k : {"LD_LIBRARY_PATH", "QT_PLUGIN_PATH", "APPDIR", "APPIMAGE", "ARGV0", "OWD"}) env.remove(k);
    p.setProcessEnvironment(env);
    p.setProgram(q(program));
    QStringList a;
    for (auto& s : args) a << QString::fromStdString(s);
    p.setArguments(a);
    return p.startDetached();
}

void uninstall(const fs::path& root) {
    if (!isInstall(root)) throw std::runtime_error(root.string() + " is not a Golazo99 installation");
    removeShortcut(menuShortcut(), root);
    removeShortcut(desktopShortcut(), root);
#ifdef _WIN32
    if (QSettings u(kUninstallKey, QSettings::NativeFormat); u.value("InstallLocation").toString() == q(root)) u.remove("");
    removeLink(root / "current");
    removeLink(root / ".current.new");
#endif
    for (auto* name : {"current", ".current.new", "versions", "game", kMarker}) fs::remove_all(root / name);
    std::error_code ec;
    if (fs::is_empty(root, ec)) fs::remove(root, ec);
    if (slurp(recordFile()) == root.string() + "\n") fs::remove(recordFile(), ec);
}

} // namespace f99::launcher::install
