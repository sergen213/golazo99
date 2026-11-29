// fifa99-launcher: settings, game-file setup and diagnostics for FIFA 99 Native.
//   fifa99-launcher                      GUI
//   fifa99-launcher --page controls      GUI opened on a page
//   fifa99-launcher --self-test          headless check of settings round trip + game detection (CI)
//   fifa99-launcher --screenshot-pages DIR   renders every page to DIR/NN-name.png (use QT_QPA_PLATFORM=offscreen)
//   fifa99-launcher --validate [PATH]    headless Validate of the game files (exit 0 = playable)
//   fifa99-launcher --import-model FILE  imports a rigged .glb/.gltf as a model pack (docs/MODELS.md), prints its id
#include "common.hpp"
#include "mainwindow.hpp"

#include "f99/assets/install.hpp"
#include "f99/assets/manifest.hpp"
#include "f99/config/settings.hpp"
#include "f99/platform/process.hpp"

#include <QApplication>
#include <QDir>

#include <cstdio>
#include <cstdlib>
#include <format>
#include <print>

using namespace f99;
namespace fs = std::filesystem;

namespace {

int selfTest() {
    int failures = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::println("[{}] {}", ok ? "PASS" : "FAIL", what);
        failures += !ok;
    };
    auto p = launcher::paths();
    std::println("fifa99-launcher {} self-test", F99_VERSION);

    // 1. Settings: the user's file parses; a fully populated model survives serialize/parse and an
    //    atomic save/load next to it without warnings.
    config::Settings user;
    try {
        auto r = config::load(p.settings);
        user = r.settings;
        check(true, std::format("load {} ({}, {} warning(s))", p.settings.string(),
                                r.existed ? "exists" : "absent, defaults", r.warnings.size()));
        for (auto& w : r.warnings) std::println("       {}", w);
    } catch (const std::exception& e) {
        check(false, std::format("load {}: {}", p.settings.string(), e.what()));
    }
    config::Settings s = user;
    s.game.data.push_back("/self-test/FIFA 99");
    s.game.language = config::Language::Sv;
    s.graphics.presentation = config::Presentation::Enhanced;
    s.graphics.aspect = config::Aspect::R16x10;
    s.graphics.width = 1920, s.graphics.height = 1200;
    s.audio.crowd = 33;
    s.bindingsFor("gamepad.selftest").actions[0] = {"dpup"};
    s.unknown.push_back({"selftest", {{"kept", "yes"}}});
    auto text = config::serialize(s);
    auto back = config::parse(text);
    check(back.warnings.empty() && config::serialize(back.settings) == text, "settings serialize/parse round trip");
    auto tmp = p.settings;
    tmp += std::format(".selftest-{}", QCoreApplication::applicationPid());
    try {
        config::save(tmp, s);
        auto loaded = config::load(tmp);
        check(loaded.existed && config::serialize(loaded.settings) == text,
              "atomic save + reload in " + tmp.parent_path().string());
    } catch (const std::exception& e) {
        check(false, std::string("save/reload: ") + e.what());
    }
    std::error_code ec;
    fs::remove(tmp, ec);

    // 2. Game detection: every configured path (and F99_GAME_DIR) must be a recognised layout.
    std::vector<fs::path> candidates = user.game.data;
    if (const char* g = std::getenv("F99_GAME_DIR"); g && *g) candidates.emplace_back(g);
    for (auto& c : candidates) {
        auto d = assets::detect(c);
        check(d.layout != assets::Layout::Unknown && d.layout != assets::Layout::PatchDir,
              std::format("detect {}: {} ({})", c.string(), assets::layoutName(d.layout), d.detail));
    }
    if (!user.game.patch.empty()) {
        auto d = assets::detect(user.game.patch);
        check(d.layout == assets::Layout::PatchDir,
              std::format("detect patch {}: {}", user.game.patch.string(), assets::layoutName(d.layout)));
    }
    auto found = assets::searchCommonLocations();
    check(true, std::format("search common locations: {} candidate(s)", found.size()));
    for (auto& d : found) std::println("       {} [{}]", d.path.string(), assets::layoutName(d.layout));
    if (candidates.empty())
        std::println(
            "       (no game path configured and F99_GAME_DIR unset: detection of a real install not exercised)");

    // 3. Environment report (informational).
    std::print("{}", launcher::diagnostics());
    std::println("{}", failures ? std::format("self-test FAILED ({} failure(s))", failures)
                                : std::string("self-test passed"));
    return failures ? 1 : 0;
}

// Headless Validate (Game files page): PATH, else the first configured game folder, else the first
// auto-detected one. Exit 0 when playable.
int validateCli(std::string path) {
    config::Settings s;
    try {
        s = config::load(launcher::paths().settings).settings;
    } catch (const std::exception&) {
    }
    if (path.empty() && !s.game.data.empty()) path = s.game.data.front().string();
    if (path.empty())
        for (auto& d : assets::searchCommonLocations())
            if (d.layout != assets::Layout::PatchDir) {
                path = d.path.string();
                break;
            }
    if (path.empty()) return std::println(stderr, "no game files configured or found"), 2;
    try {
        auto rep = assets::validate(path, s.game.patch);
        std::println("{}: {} ({}), {}", path, rep.variant(), assets::layoutName(rep.source.layout),
                     rep.playable ? "playable" : "NOT playable");
        for (auto& f : rep.features)
            std::println("  {:<24} {:>5} ok {:>4} bad  {}", f.feature.name, f.ok, f.bad,
                         f.bad == 0           ? "ok"
                         : f.feature.required ? "MISSING (required)"
                                              : "missing");
        return rep.playable ? 0 : 1;
    } catch (const std::exception& e) {
        return std::println(stderr, "validate {}: {}", path, e.what()), 2;
    }
}

} // namespace

int main(int argc, char** argv) {
    platform::initProcess();
    QString page, shots;
    for (int i = 1; i < argc; ++i) {
        std::string_view a = argv[i];
        if (a == "--self-test") return selfTest();
        if (a == "--validate") return validateCli(i + 1 < argc && argv[i + 1][0] != '-' ? argv[i + 1] : "");
        if (a == "--version") return std::println("fifa99-launcher {}", F99_VERSION), 0;
        if (a == "--import-model" && i + 1 < argc) {
            QCoreApplication core(argc, argv); // image format plugins
            QString note;
            try {
                std::println("{}", launcher::importModel(argv[i + 1], note));
            } catch (const std::exception& e) {
                std::println(stderr, "import failed: {}", e.what());
                return 1;
            }
            if (!note.isEmpty()) std::println(stderr, "{}", note.toStdString());
            return note.isEmpty() ? 0 : 2;
        }
        if (a == "--page" && i + 1 < argc)
            page = argv[++i];
        else if (a == "--screenshot-pages" && i + 1 < argc)
            shots = argv[++i];
        else if (a == "-h" || a == "--help") {
            std::println("usage: fifa99-launcher [--page NAME] [--self-test] [--validate [GAME-DIR|ISO]] "
                         "[--import-model FILE] [--screenshot-pages DIR] [--version]");
            return 0;
        }
    }
    QApplication app(argc, argv); // also consumes Qt's own options (-platform, -style, ...)
    QApplication::setApplicationName("fifa99-launcher");
    QApplication::setApplicationVersion(F99_VERSION);
    QApplication::setDesktopFileName("io.github.fifa99native.Launcher");
    launcher::MainWindow w;
    for (int i = 0; i < w.pageCount(); ++i)
        if (w.pageName(i).compare(page, Qt::CaseInsensitive) == 0 ||
            w.pageName(i).section(' ', 0, 0).compare(page, Qt::CaseInsensitive) == 0)
            w.showPage(i);
    w.show();
    if (!shots.isEmpty()) {
        QDir().mkpath(shots);
        for (int i = 0; i < w.pageCount(); ++i) {
            w.showPage(i);
            for (int k = 0; k < 5; ++k) QApplication::processEvents();
            auto file = QString("%1/%2-%3.png")
                            .arg(shots)
                            .arg(i, 2, 10, QChar('0'))
                            .arg(w.pageName(i).toLower().replace(' ', '-'));
            if (!w.grab().save(file)) return std::println(stderr, "cannot write {}", file.toStdString()), 1;
            std::println("{}", file.toStdString());
        }
        return 0;
    }
    return app.exec();
}
