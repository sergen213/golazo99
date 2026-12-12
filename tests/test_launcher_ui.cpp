// Drives the launcher pages offscreen like a user: add + extract an ISO, validate, change graphics,
// rebind keys with live key events, import/back up saves (originals untouched), save settings,
// logs and diagnostics. F99_GAME_DIR (optional) adds a real-install validation; F99_UI_SHOTS=<dir>
// stores a screenshot of each page after the interaction.
#include "check.hpp"
#include "install.hpp"
#include "mainwindow.hpp"

#include "f99/gameplay/options.hpp"
#include "f99/presentation/model_pack.hpp"
#include "rigged_fixture.hpp"

#include <archive.h>
#include <archive_entry.h>

#include <QApplication>
#include <QComboBox>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>
#include <QTimer>
#include <QTreeWidget>

#include <algorithm>
#include <fstream>
#include <functional>
#include <sstream>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace f99;

namespace {

QWidget* window;
QStackedWidget* stack() { return window->findChild<QStackedWidget*>(); }
QWidget* page(int i) { return stack()->widget(i); }

QPushButton* button(QWidget* root, const QString& text) {
    for (auto* b : root->findChildren<QPushButton*>())
        if (b->text() == text) return b;
    std::fprintf(stderr, "button '%s' not found\n", qPrintable(text));
    std::exit(1);
}

bool waitFor(const std::function<bool()>& cond, int ms = 60000) {
    QElapsedTimer t;
    t.start();
    while (!cond()) {
        QApplication::processEvents(QEventLoop::AllEvents, 20);
        if (t.elapsed() > ms) return false;
        QThread::msleep(5);
    }
    return true;
}

// Runs `f` on the next modal dialog (file dialog, message box, capture dialog).
void onModal(std::function<void(QWidget*)> f) {
    auto* t = new QTimer;
    QObject::connect(t, &QTimer::timeout, [t, f] {
        if (auto* w = QApplication::activeModalWidget()) {
            std::fprintf(stderr, "  modal: %s\n", w->metaObject()->className());
            t->stop();
            t->deleteLater();
            f(w);
        }
    });
    t->start(20);
}

// Types an absolute path into Qt's file dialog and accepts it, as a user would.
void chooseInDialog(QFileDialog* fd, const fs::path& path) {
    auto* edit = fd->findChild<QLineEdit*>("fileNameEdit");
    CHECK(edit);
    edit->setText(QString::fromStdString(path.string()));
    QMetaObject::invokeMethod(fd, "accept", Qt::QueuedConnection);
}

void shot(const char* name) {
    if (const char* dir = std::getenv("F99_UI_SHOTS")) {
        fs::create_directories(dir);
        CHECK(window->grab().save(QString("%1/%2.png").arg(dir, name)));
    }
}

std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

int openOut(archive* a, const fs::path& p) {
#ifdef _WIN32
    return archive_write_open_filename_w(a, p.c_str());
#else
    return archive_write_open_filename(a, p.c_str());
#endif
}

void writeIso(const fs::path& iso) {
    auto* a = archive_write_new();
    CHECK(archive_write_set_format_iso9660(a) == ARCHIVE_OK && openOut(a, iso) == ARCHIVE_OK);
    auto add = [&](const char* path, const std::string& data, bool dir) {
        auto* e = archive_entry_new();
        archive_entry_set_pathname(e, path);
        archive_entry_set_filetype(e, dir ? AE_IFDIR : AE_IFREG);
        archive_entry_set_perm(e, dir ? 0755 : 0644);
        archive_entry_set_size(e, dir ? 0 : la_int64_t(data.size()));
        CHECK(archive_write_header(a, e) == ARCHIVE_OK);
        if (!dir) CHECK(archive_write_data(a, data.data(), data.size()) == la_ssize_t(data.size()));
        archive_entry_free(e);
    };
    add("DATA", "", true);
    add("DATA/BE", "", true);
    add("DATA/BE/TEST.BIN", "match data", false);
    add("DATA/CMN", "", true);
    add("DATA/CMN/FE", "", true);
    add("DATA/CMN/FE/FCENG.BIN", "english text", false);
    add("AUTORUN.EXE", "MZ never extracted", false);
    CHECK(archive_write_close(a) == ARCHIVE_OK);
    archive_write_free(a);
}

// A release archive as packaging/portable/build-portable.sh (tar.gz) or packaging/windows/build-windows.sh (.zip)
// makes it: one top directory holding usr/. `entries`: {path, data}; data "->x" makes a symlink to x (tar only).
void writeArchive(const fs::path& out, const std::vector<std::pair<std::string, std::string>>& entries) {
    const bool zip = out.extension() == ".zip";
    auto* a = archive_write_new();
    CHECK((zip ? archive_write_set_format_zip(a) == ARCHIVE_OK
               : archive_write_set_format_pax_restricted(a) == ARCHIVE_OK &&
                     archive_write_add_filter_gzip(a) == ARCHIVE_OK) &&
          openOut(a, out) == ARCHIVE_OK);
    for (auto& [path, data] : entries) {
        auto* e = archive_entry_new();
        archive_entry_set_pathname(e, path.c_str());
        if (path.ends_with('/')) {
            archive_entry_set_filetype(e, AE_IFDIR);
            archive_entry_set_perm(e, 0755);
        } else if (data.starts_with("->")) {
            if (zip) {
                archive_entry_free(e);
                continue;
            }
            archive_entry_set_filetype(e, AE_IFLNK);
            archive_entry_set_symlink(e, data.c_str() + 2);
            archive_entry_set_perm(e, 0777);
        } else {
            archive_entry_set_filetype(e, AE_IFREG);
            archive_entry_set_perm(e, 0755);
            archive_entry_set_size(e, la_int64_t(data.size()));
        }
        CHECK(archive_write_header(a, e) == ARCHIVE_OK);
        if (archive_entry_filetype(e) == AE_IFREG)
            CHECK(archive_write_data(a, data.data(), data.size()) == la_ssize_t(data.size()));
        archive_entry_free(e);
    }
    CHECK(archive_write_close(a) == ARCHIVE_OK);
    archive_write_free(a);
}

} // namespace

int main(int argc, char** argv) {
    auto tmp = fs::temp_directory_path() / ("f99_launcher_ui_" + std::to_string(::getpid()));
    fs::remove_all(tmp);
    for (auto* d : {"config", "data", "state", "orig/USER", "tree/DATA/BE"}) fs::create_directories(tmp / d);
    setenv("XDG_CONFIG_HOME", (tmp / "config").c_str(), 1);
    setenv("XDG_DATA_HOME", (tmp / "data").c_str(), 1);
    setenv("XDG_STATE_HOME", (tmp / "state").c_str(), 1);
    unsetenv("F99_CONFIG");
    setenv("QT_QPA_PLATFORM", "offscreen", 1);
    unsetenv("QT_QPA_PLATFORMTHEME"); // portal/KDE themes would show native, unscriptable dialogs
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    const char* realGame = std::getenv("F99_GAME_DIR");
    bool haveReal = realGame && *realGame && fs::is_directory(realGame);
    fs::path gameDir = haveReal ? fs::path(realGame) : tmp / "tree";
    {
        std::ofstream(tmp / "tree/DATA/BE/ANIM.BIG") << "not a real file";
    }
    auto iso = tmp / "test.iso";
    writeIso(iso);
    auto settingsFile = tmp / "config/fifa99-native/settings.ini";
    fs::create_directories(settingsFile.parent_path());
    {
        std::ofstream(settingsFile) << "[meta]\nversion = 1\n[game]\ndata = " << gameDir.string()
                                    << "\n[mods]\nkeep = me\n";
    }
    // A local "release" (file:// URLs) for the Updates page: the running AppImage is old.AppImage; the new one is a
    // script that leaves a marker when the launcher restarts into it.
    auto appImage = tmp / "old.AppImage", restarted = tmp / "restarted";
    std::ofstream(appImage) << "old";
    // Laid out like github.com: the tag page …/releases/tag/vX, the assets in …/releases/download/vX/.
    const auto rel = tmp / "rel/download/v99.0.0";
    fs::create_directories(rel);
    fs::create_directories(tmp / "rel/tag");
    std::ofstream(tmp / "rel/tag/v99.0.0") << "release notes";
    const std::string newApp = "#!/bin/sh\ntouch '" + restarted.string() + "'\n";
    std::ofstream(rel / "golazo99-99.0.0-x86_64.AppImage") << newApp;
    {
        QCryptographicHash h(QCryptographicHash::Sha256);
        h.addData(QByteArray::fromStdString(newApp));
        std::ofstream(rel / "SHA256SUMS") << "0000000000000000000000000000000000000000000000000000000000000000  "
                                             "golazo99-99.0.0-x86_64.tar.gz\n"
                                          << h.result().toHex().toStdString() << "  golazo99-99.0.0-x86_64.AppImage\n";
    }
    setenv("APPIMAGE", appImage.c_str(), 1);

    QApplication app(argc, argv);
    // github.com answers releases/latest with a 302 to …/releases/tag/vX; the updater reads that redirect.
    QTcpServer latest;
    int redirects = 0;
    CHECK(latest.listen(QHostAddress::LocalHost));
    QObject::connect(&latest, &QTcpServer::newConnection, [&] {
        while (QTcpSocket* s = latest.nextPendingConnection()) {
            QObject::connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
            QObject::connect(s, &QTcpSocket::readyRead, s, [&, s] {
                s->readAll();
                ++redirects;
                s->write("HTTP/1.1 302 Found\r\nLocation: " +
                         QUrl::fromLocalFile(QString::fromStdString((tmp / "rel/tag/v99.0.0").string())).toEncoded() +
                         "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                s->disconnectFromHost();
            });
        }
    });
    setenv("F99_UPDATE_URL", qPrintable(QString("http://127.0.0.1:%1/releases/latest").arg(latest.serverPort())), 1);
    launcher::MainWindow w;
    window = &w;
    w.show();
    auto paths = launcher::paths();

    std::fprintf(stderr, "stage 1\n");
    // --- Game files: add the ISO through the file dialog, extract it, validate the game folder.
    w.showPage(0);
    auto* list = page(0)->findChild<QListWidget*>();
    CHECK(list && list->count() == 1);
    onModal([&](QWidget* m) {
        auto* fd = qobject_cast<QFileDialog*>(m);
        CHECK(fd);
        chooseInDialog(fd, iso);
    });
    button(page(0), "Add ISO/ZIP…")->click();
    std::fprintf(stderr, "  added: %d\n", list->count());
    CHECK(waitFor([&] { return list->count() == 2; }, 10000));
    CHECK(list->item(1)->text().contains("iso-image"));
    list->setCurrentRow(1);
    auto* extract = button(page(0), "Extract ISO…");
    CHECK(extract->isEnabled());
    onModal([](QWidget* m) {
        auto* mb = qobject_cast<QMessageBox*>(m);
        CHECK(mb);
        mb->button(QMessageBox::Yes)->click();
    });
    extract->click();
    std::fprintf(stderr, "  extract clicked\n");
    CHECK(waitFor([&] { return list->count() == 3 && list->item(0)->text().contains("data-tree"); }));
    CHECK(slurp(paths.game / "DATA/BE/TEST.BIN") == "match data" && !fs::exists(paths.game / "AUTORUN.EXE"));

    for (int i = 0; i < list->count(); ++i)
        if (list->item(i)->data(Qt::UserRole).toString().toStdString() == gameDir.string()) list->setCurrentRow(i);
    QLabel* summary = nullptr;
    for (auto* l : page(0)->findChildren<QLabel*>())
        if (l->text() == "Not validated yet.") summary = l;
    CHECK(summary);
    button(page(0), "Validate")->click();
    CHECK(waitFor([&] { return summary->text().contains("playable") || summary->text().contains("failed"); }, 300000));
    auto* report = page(0)->findChild<QTreeWidget*>();
    CHECK(report->topLevelItemCount() >= 8);
    if (haveReal)
        CHECK(!summary->text().contains("not playable"));
    else
        CHECK(summary->text().contains("not playable"));
    shot("game-files");

    std::fprintf(stderr, "stage 2\n");
    // --- Graphics: presentation combo edits the model.
    w.showPage(1);
    for (auto* cb : page(1)->findChildren<QComboBox*>()) {
        if (cb->itemText(0).startsWith("Original")) cb->setCurrentIndex(1);
        if (cb->itemText(0).startsWith("Jolt")) cb->setCurrentIndex(1); // ball physics -> original
    }
    shot("graphics");
    // --- Models: FIFA 99's referee, any local packs and an imported glTF model, which becomes the choice.
    w.showPage(2);
    {
        auto* models = page(2)->findChild<QListWidget*>();
        CHECK(models && models->count() == 1 + int(f99::presentation::modelPacks("referee").size()));
        const int before = models->count();
        f99::test::writeRiggedFixture(tmp / "Stick Ref.gltf");
        onModal([&](QWidget* m) {
            auto* fd = qobject_cast<QFileDialog*>(m);
            CHECK(fd);
            chooseInDialog(fd, tmp / "Stick Ref.gltf");
        });
        button(page(2), "Import model...")->click();
        CHECK(waitFor([&] { return models->count() == before + 1; }, 5000));
        CHECK(models->currentItem()->text() == "Stick Ref  (imported)");
        const fs::path pack = tmp / "data/fifa99-native/models/stick-ref";
        CHECK(fs::exists(pack / "model.gltf") && fs::exists(pack / "mat0.png"));
        CHECK(slurp(pack / "model.ini").find("LLowArm = mixamorig:LeftForeArm") != std::string::npos);

        // An out-of-range embedded texture must fail the import, not leave a blank kit in a new pack.
        auto broken = slurp(pack / "model.gltf");
        broken.insert(1, R"("textures":[{"source":0}],"images":[{"bufferView":4}],)");
        broken.insert(broken.find(R"("baseColorFactor")"), R"("baseColorTexture":{"index":0},)");
        broken.insert(broken.find(R"(],"accessors")"), R"(,{"buffer":0,"byteOffset":1024,"byteLength":999999})");
        std::ofstream(tmp / "Broken.gltf") << broken;
        QString note;
        CHECK_THROWS(launcher::importModel(tmp / "Broken.gltf", note));
        CHECK(!fs::exists(pack.parent_path() / "broken"));
    }
    shot("models");

    std::fprintf(stderr, "stage 3\n");
    // --- Controls: Bind (replace), Add input (append) with live key events, reset, gamepad view.
    w.showPage(4);
    auto* table = page(4)->findChild<QTableWidget*>();
    auto pressKey = [](int qtKey, quint32 nativeScanCode, const QString& text) {
        onModal([=](QWidget* m) {
            QKeyEvent e(QEvent::KeyPress, qtKey, Qt::NoModifier, nativeScanCode, 0, 0, text);
            QApplication::sendEvent(m, &e);
        });
    };
    table->selectRow(int(config::Action::Pass));
#ifdef _WIN32
    constexpr quint32 kF = 0x21, kRightCtrl = 0x11D; // PC set-1 scan codes, 0x100 = extended (E0) key
#else
    constexpr quint32 kF = 33 + 8, kRightCtrl = 97 + 8; // XKB keycodes: evdev code + 8
#endif
    pressKey(Qt::Key_F, kF, "f");
    button(page(4), "Bind…")->click();
    CHECK(table->item(int(config::Action::Pass), 1)->text() == "F");
    table->selectRow(int(config::Action::Pass));
    pressKey(Qt::Key_Control, kRightCtrl, ""); // right Ctrl via its native scan code
    button(page(4), "Add input…")->click();
    CHECK(table->item(int(config::Action::Pass), 1)->text() == "F, Right Ctrl");
    table->selectRow(int(config::Action::Pause));
    pressKey(Qt::Key_Escape, 0, ""); // no scan code: falls back to the key symbol
    button(page(4), "Bind…")->click();
    CHECK(table->item(int(config::Action::Pause), 1)->text() == "Escape");
    table->selectRow(int(config::Action::TacticPress));
    button(page(4), "Clear")->click();
    CHECK(table->item(int(config::Action::TacticPress), 1)->text() == "—");
    shot("controls");
    auto* device = page(4)->findChild<QComboBox*>();
    device->setCurrentIndex(device->findData("gamepad"));
    CHECK(table->item(int(config::Action::Pass), 1)->text() == "a");
    CHECK(table->item(int(config::Action::Skill2), 1)->text() == "righttrigger");
    device->setCurrentIndex(device->findData("keyboard"));

    std::fprintf(stderr, "stage 4\n");
    // --- Network: Play always runs the front end; "Start network match" builds the --net-* command line.
    w.showPage(5);
    CHECK((launcher::gameArguments(config::Settings{}) == std::vector<std::string>{"--scene", "frontend"}));
    auto* netMode = page(5)->findChild<QComboBox*>();
    netMode->setCurrentIndex(netMode->findData("host"));
    page(5)->findChildren<QSpinBox*>().at(1)->setValue(3); // port, machines, [home, away without game data]
    shot("network");

    // --- Saves: import originals (options converted, user files copied, others ignored), back up.
    auto options = gameplay::OptionsBlock::defaults();
    options[gameplay::opt::HalfLength] = 4;
    {
        std::ofstream(tmp / "orig/USER/OPTIONS.SAV", std::ios::binary)
            .write(reinterpret_cast<const char*>(options.raw.data()), std::streamsize(options.raw.size()));
    }
    {
        std::ofstream(tmp / "orig/USER/REPLAY03.SAV") << "highlight";
    }
    {
        std::ofstream(tmp / "orig/USER/CUSTOM.DB") << "custom";
    }
    {
        std::ofstream(tmp / "orig/USER/mltset.dat") << "multi";
    }
    {
        std::ofstream(tmp / "orig/USER/notes.txt") << "ignored";
    }
    auto before = fs::last_write_time(tmp / "orig/USER/OPTIONS.SAV");
    auto dataDir = paths.saves.parent_path();
    w.showPage(6);
    onModal([&](QWidget* m) {
        auto* fd = qobject_cast<QFileDialog*>(m);
        CHECK(fd);
        chooseInDialog(fd, tmp / "orig");
    });
    button(page(6), "Import original saves…")->click();
    CHECK(slurp(dataDir / "options.sav") == slurp(tmp / "orig/USER/OPTIONS.SAV"));
    CHECK(slurp(dataDir / "user/replay03.sav") == "highlight" && slurp(dataDir / "user/custom.db") == "custom");
    CHECK(slurp(dataDir / "user/mltset.dat") == "multi" && !fs::exists(dataDir / "user/notes.txt"));
    CHECK(fs::last_write_time(tmp / "orig/USER/OPTIONS.SAV") == before);
    CHECK(page(6)->findChild<QTreeWidget*>()->topLevelItemCount() == 4);
    button(page(6), "Back up now")->click();
    auto backups = dataDir / "save-backups";
    CHECK(fs::is_directory(backups) && std::distance(fs::directory_iterator(backups), fs::directory_iterator{}) == 1);
    CHECK(slurp(fs::directory_iterator(backups)->path() / "user/replay03.sav") == "highlight");
    shot("saves");

    std::fprintf(stderr, "stage 5\n");
    // --- Save settings: everything edited above lands in settings.ini, unknown sections kept.
    button(&w, "Save settings")->click();
    auto saved = config::load(settingsFile);
    CHECK(saved.warnings.empty());
    auto& s = saved.settings;
    CHECK(s.graphics.presentation == config::Presentation::Enhanced);
    CHECK(s.graphics.refereeModel == "stick-ref");
    CHECK(s.game.ballPhysics == config::BallPhysics::Original);
    CHECK((s.bindings("keyboard")->actions[size_t(config::Action::Pass)] == config::Binding{"F", "Right Ctrl"}));
    CHECK(s.bindings("keyboard")->actions[size_t(config::Action::TacticPress)].empty());
    CHECK(s.game.data.front() == paths.game && s.game.data.size() == 3);
    CHECK(slurp(settingsFile).find("[mods]\nkeep = me") != std::string::npos);
    {
        auto a = launcher::gameArguments(s, true);
        CHECK(a.size() > 4 && a[1] == "match" && std::ranges::find(a, std::string("--net-host")) != a.end());
        CHECK(std::ranges::find(a, std::string("--net-machines"))[1] == "3");
        // A saved host role never hijacks Play.
        CHECK((launcher::gameArguments(s) == std::vector<std::string>{"--scene", "frontend"}));
    }
    CHECK(button(page(5), "Start network match"));

    std::fprintf(stderr, "stage 6\n");
    // --- Logs and Troubleshooting.
    fs::create_directories(paths.logs);
    {
        std::ofstream(paths.logs / "fifa99-20261031-000000.log") << "log body line\n";
    }
    w.showPage(7);
    button(page(7), "Refresh")->click();
    CHECK(page(7)->findChild<QPlainTextEdit*>()->toPlainText().contains("log body line"));
    shot("logs");
    w.showPage(8);
    button(page(8), "Refresh")->click();
    auto diag = page(8)->findChild<QPlainTextEdit*>()->toPlainText();
    CHECK(diag.contains("Vulkan loader") && diag.contains("SDL 3.") &&
          diag.contains("Missing features (last validation)"));
    shot("troubleshooting");

    // --- Play: starts the game (offscreen SDL driver, so no window appears) with output captured.
    setenv("SDL_VIDEO_DRIVER", "offscreen", 1);
    auto countLogs = [&] { return std::distance(fs::directory_iterator(paths.logs), fs::directory_iterator{}); };
    auto logsBefore = countLogs();
    const int widthBefore = w.width();
    button(&w, "Play")->click();
    QLabel* status = nullptr;
    for (auto* l : w.findChildren<QLabel*>())
        if (l->text().startsWith("Running ") || l->text().startsWith("fifa99 exited") ||
            l->text().startsWith("fifa99 crashed"))
            status = l;
    CHECK(status);
    // The long "Running <command line> — log: <path>" message must not widen the window.
    QApplication::processEvents();
    CHECK(w.width() == widthBefore);
    // The game runs until closed: let it log for a moment (or exit on its own), then end it.
    auto* proc = w.findChild<QProcess*>();
    CHECK(proc);
    waitFor([&] { return proc->state() == QProcess::NotRunning; }, 4000);
    if (proc->state() != QProcess::NotRunning) proc->terminate();
    CHECK(waitFor(
        [&] { return status->text().startsWith("fifa99 exited") || status->text().startsWith("fifa99 crashed"); },
        30000));
    CHECK(countLogs() == logsBefore + 1);
    std::string newest;
    for (auto& e : fs::directory_iterator(paths.logs))
        if (e.path().filename().string() > newest && e.path().filename() != "fifa99-20261031-000000.log")
            newest = e.path().filename().string();
    auto log = slurp(paths.logs / newest);
    std::fprintf(stderr, "  %s: %s\n  game log: %.300s\n", qPrintable(status->text()), newest.c_str(), log.c_str());
    CHECK(log.find("[") != std::string::npos); // the game's log lines reached the file

    // --- Updates: the startup check found v99.0.0; updating swaps the AppImage and restarts into it. Not installed,
    // the Windows launcher can only link to the release.
    std::fprintf(stderr, "stage updates\n");
    w.showPage(9);
    auto* update = button(page(9), "&Update and restart");
    auto announcedOnPage = [&] {
        for (auto* l : page(9)->findChildren<QLabel*>())
            if (l->text().contains("v99.0.0 is available")) return true;
        return false;
    };
#ifdef _WIN32
    CHECK(waitFor(announcedOnPage, 10000) && redirects > 0 && !update->isEnabled());
    shot("updates");
#else
    CHECK(waitFor([&] { return update->isEnabled(); }, 10000));
    CHECK(announcedOnPage() && redirects > 0);
    shot("updates");
    update->click();
    CHECK(waitFor([&] { return fs::exists(restarted); }, 10000));
    CHECK(slurp(appImage) == newApp && !fs::exists(appImage.string() + ".part"));
#endif

    // --- golazo99-setup's install: program files, data extracted from the ISO, settings, menu entry.
    std::fprintf(stderr, "stage install\n");
    auto inst = tmp / "inst";
    fs::create_directories(tmp / "payload/usr/bin");
    std::ofstream(launcher::install::program(tmp / "payload", "fifa99-launcher")) << "#!/bin/sh\n";
#ifdef _WIN32
    const auto menu =
        fs::path(QStandardPaths::writableLocation(QStandardPaths::ApplicationsLocation).toStdString()) / "Golazo99.lnk";
#else
    const auto menu = tmp / "data/applications/golazo99.desktop";
#endif
    CHECK(!launcher::install::checkDestination(tmp / "tree").empty());                  // not empty and not ours
    CHECK_THROWS(launcher::install::run({tmp / "orig", inst, tmp / "payload", false})); // not game data
    auto data = launcher::install::run({iso, inst, tmp / "payload", false});
    CHECK(data == inst / "game" && slurp(inst / "game/DATA/BE/TEST.BIN") == "match data");
    CHECK(launcher::install::currentVersion(inst) == F99_VERSION && launcher::install::recordedRoot() == inst);
    CHECK(fs::exists(launcher::install::launcher(inst)));
    // The Updates page finds the install whether the launcher runs as versions/<v>/… or (Windows shortcuts, which
    // report the junction path) as current/…; anything else can't update itself.
    CHECK(launcher::install::rootOf(launcher::install::launcher(inst)) == inst);
    CHECK(launcher::install::rootOf(launcher::install::program(inst / "versions" / F99_VERSION, "fifa99-launcher")) ==
          inst);
    CHECK(launcher::install::rootOf(launcher::install::program(tmp / "payload", "fifa99-launcher")).empty());
    CHECK(config::load(paths.settings).settings.game.data == std::vector<fs::path>{inst / "game"});
#ifdef _WIN32
    CHECK(fs::is_regular_file(menu));
    {
        QSettings u(R"(HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Uninstall\Golazo99)",
                    QSettings::NativeFormat);
        CHECK(u.value("InstallLocation").toString().toStdString() == inst.string() &&
              u.value("UninstallString").toString().contains("golazo99-setup.exe"));
    }
#else
    CHECK(slurp(menu).find("Exec=\"" + launcher::install::launcher(inst).string() + "\"") != std::string::npos);
#endif

    // Release archives may not write outside their top directory or link out of it.
    writeArchive(tmp / "evil.tar.gz", {{"golazo99-9.9.9-x86_64/", ""}, {"golazo99-9.9.9-x86_64/../evil", "x"}});
    CHECK_THROWS(launcher::install::extractRelease(tmp / "evil.tar.gz", inst, "9.9.9"));
    writeArchive(tmp / "evil.tar.gz", {{"golazo99-9.9.9-x86_64/usr/lib/", ""},
                                       {"golazo99-9.9.9-x86_64/usr/lib/libx.so", "->../../../../../etc/passwd"}});
    CHECK_THROWS(launcher::install::extractRelease(tmp / "evil.tar.gz", inst, "9.9.9"));
    CHECK(!fs::exists(inst / "evil") && !fs::exists(inst / "versions/evil") && !fs::exists(inst / "versions/9.9.9"));

    // --- Updates in the installed launcher: the release archive → versions/99.0.0, `current` switched, restart into
    // it (a native stand-in that writes F99_TEST_MARKER).
    std::fprintf(stderr, "stage installed update\n");
    auto restarted2 = tmp / "restarted2";
    setenv("F99_TEST_MARKER", restarted2.c_str(), 1);
    const std::string newLauncher = slurp(F99_TEST_MARKER_EXE),
                      archiveName = launcher::install::releaseArchive("99.0.0");
    writeArchive(
        rel / archiveName,
        {{"golazo99-99.0.0-x86_64/", ""},
         {"golazo99-99.0.0-x86_64/usr/bin/", ""},
         {"golazo99-99.0.0-x86_64/usr/bin/fifa99-launcher" + std::string(launcher::install::kExeSuffix), newLauncher},
         {"golazo99-99.0.0-x86_64/fifa99", "->usr/bin/fifa99-launcher"}});
    std::ofstream(rel / "SHA256SUMS") << std::string(64, '0') << "  golazo99-99.0.0-x86_64.AppImage\n"
                                      << QCryptographicHash::hash(QByteArray::fromStdString(slurp(rel / archiveName)),
                                                                  QCryptographicHash::Sha256)
                                             .toHex()
                                             .toStdString()
                                      << "  " << archiveName << "\n";
    unsetenv("APPIMAGE");
    setenv("F99_INSTALL_ROOT", inst.c_str(), 1);
    const auto installedSettings = slurp(settingsFile);
    const auto importedPack = dataDir / "models/stick-ref/model.ini";
    const auto importedModel = slurp(importedPack);
    {
        launcher::MainWindow w2;
        window = &w2;
        w2.show();
        w2.showPage(9);
        auto* update2 = button(page(9), "&Update and restart");
        CHECK(waitFor([&] { return update2->isEnabled(); }, 10000));
        // The server changes the archive after the launcher fetches SHA256SUMS.
        auto originalSize = fs::file_size(rel / archiveName);
        std::ofstream(rel / archiveName, std::ios::binary | std::ios::app) << "corrupt";
        update2->click();
        CHECK(waitFor([&] {
            for (auto* label : page(9)->findChildren<QLabel*>())
                if (label->text().startsWith("Checksum mismatch")) return true;
            return false;
        }, 10000));
        CHECK(launcher::install::currentVersion(inst) == F99_VERSION && !fs::exists(restarted2));
        CHECK(!fs::exists(inst / "versions/.download.part") && !fs::exists(inst / "versions/99.0.0"));
        fs::resize_file(rel / archiveName, originalSize);
        update2->click();
        bool restartedOk = waitFor([&] { return fs::exists(restarted2); }, 20000);
        if (!restartedOk)
            for (auto* l : page(9)->findChildren<QLabel*>()) std::fprintf(stderr, "  %s\n", qPrintable(l->text()));
        CHECK(restartedOk);
    }
    CHECK(launcher::install::currentVersion(inst) == "99.0.0");
    auto versions = launcher::install::versions(inst);
    std::ranges::sort(versions);
    CHECK((versions == std::vector<std::string>{F99_VERSION, "99.0.0"})); // previous kept for rollback
#ifndef _WIN32                                                            // the Windows archive (zip) has no symlinks
    CHECK(fs::is_symlink(inst / "versions/99.0.0/fifa99"));
#endif
    CHECK(!fs::exists(inst / "versions/.download.part"));
    launcher::install::activate(inst, F99_VERSION); // rollback
    CHECK(launcher::install::currentVersion(inst) == F99_VERSION && launcher::install::versions(inst).size() == 2);

    CHECK(slurp(inst / "game/DATA/BE/TEST.BIN") == "match data");
    launcher::install::uninstall(inst);
    CHECK(!fs::exists(inst) && !fs::exists(menu) && fs::exists(iso) && launcher::install::recordedRoot().empty());
    CHECK(!installedSettings.empty() && slurp(settingsFile) == installedSettings);
    CHECK(!importedModel.empty() && slurp(importedPack) == importedModel);
    CHECK(slurp(dataDir / "user/replay03.sav") == "highlight" && slurp(dataDir / "user/custom.db") == "custom");

    w.close();
    fs::remove_all(tmp);
    return 0;
}
