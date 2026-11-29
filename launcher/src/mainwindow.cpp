#include "mainwindow.hpp"

#include <QCloseEvent>
#include <QDateTime>
#include <QDir>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <filesystem>

namespace f99::launcher {
namespace fs = std::filesystem;

MainWindow::MainWindow() {
    setWindowTitle("FIFA 99 Native Launcher");
    setWindowIcon(QIcon::fromTheme("io.github.fifa99native.Launcher", QIcon(":/icon.png")));
    ctx_.paths = paths();
    try {
        auto r = config::load(ctx_.paths.settings);
        ctx_.settings = std::move(r.settings);
        ctx_.loadWarnings = std::move(r.warnings);
        dirty_ = r.migrated;
    } catch (const std::exception& e) {
        ctx_.loadWarnings.push_back(e.what());
    }
    ctx_.changed = [this] { dirty_ = true; };

    auto* central = new QWidget;
    auto* root = new QVBoxLayout(central);
    auto* body = new QHBoxLayout;
    nav_ = new QListWidget;
    nav_->setFixedWidth(170);
    nav_->setIconSize({24, 24});
    stack_ = new QStackedWidget;
    body->addWidget(nav_);
    body->addWidget(stack_, 1);
    root->addLayout(body, 1);

    auto* bar = new QHBoxLayout;
    status_ = new QLabel;
    status_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    // Long messages (command lines, log paths) must not widen the window: the label takes the width it is given.
    status_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    ctx_.status = [this](const QString& s) { status_->setText(s), status_->setToolTip(s); };
    ctx_.playNetwork = [this] { play(true); };
    ctx_.gameRunning = [this] { return game_ && game_->state() != QProcess::NotRunning; };
    auto* save = new QPushButton("Save settings");
    auto* playBtn = new QPushButton(QIcon::fromTheme("media-playback-start"), "Play");
    playBtn->setDefault(true);
    playBtn->setMinimumWidth(120);
    bar->addWidget(status_, 1);
    bar->addWidget(save);
    bar->addWidget(playBtn);
    root->addLayout(bar);
    setCentralWidget(central);

    struct P {
        const char* name;
        const char* icon;
        QWidget* (*make)(Context&);
    };
    const P pages[] = {
        {"Game files", "folder-open", makeGameFilesPage},
        {"Graphics", "video-display", makeGraphicsPage},
        {"Models", "applications-graphics", makeModelsPage},
        {"Audio", "audio-volume-high", makeAudioPage},
        {"Controls", "input-gaming", makeControlsPage},
        {"Network", "network-wired", makeNetworkPage},
        {"Saves", "document-save", makeSavesPage},
        {"Logs", "text-x-generic", makeLogsPage},
        {"Troubleshooting", "help-about", makeTroubleshootingPage},
        {"Updates", "system-software-update", makeUpdatesPage},
    };
    for (auto& p : pages) {
        nav_->addItem(new QListWidgetItem(QIcon::fromTheme(p.icon), p.name));
        stack_->addWidget(p.make(ctx_));
    }
    connect(nav_, &QListWidget::currentRowChanged, stack_, &QStackedWidget::setCurrentIndex);
    nav_->setCurrentRow(0);
    connect(save, &QPushButton::clicked, this, [this] {
        if (saveSettings()) ctx_.status("Saved " + QString::fromStdString(ctx_.paths.settings.string()));
    });
    connect(playBtn, &QPushButton::clicked, this, [this] { play(); });

    if (!ctx_.loadWarnings.empty())
        status_->setText(
            QString("Settings: %1 problem(s) fixed with defaults, see Troubleshooting").arg(ctx_.loadWarnings.size()));
    else
        status_->setText("Settings: " + QString::fromStdString(ctx_.paths.settings.string()));
    resize(980, 680);
}

int MainWindow::pageCount() const { return stack_->count(); }
QString MainWindow::pageName(int i) const { return nav_->item(i)->text(); }
void MainWindow::showPage(int i) { nav_->setCurrentRow(i); }

bool MainWindow::saveSettings() {
    try {
        config::save(ctx_.paths.settings, ctx_.settings);
        dirty_ = false;
        return true;
    } catch (const std::exception& e) {
        QMessageBox::critical(this, "Cannot save settings", e.what());
        return false;
    }
}

void MainWindow::closeEvent(QCloseEvent* e) {
    if (dirty_ && !saveSettings()) {
        e->ignore();
        return;
    }
    e->accept();
}

void MainWindow::play(bool network) {
    if (game_ && game_->state() != QProcess::NotRunning) {
        ctx_.status("The game is already running.");
        return;
    }
    if (!saveSettings()) return;
    bool haveData = false;
    for (auto& d : ctx_.settings.game.data) haveData = haveData || fs::is_directory(d);
    if (!haveData) {
        QMessageBox::warning(this, "Game files needed",
                             "No game folder is configured. Add your FIFA 99 CD, installation or extracted ISO on the "
                             "Game files page (an ISO or ZIP must be extracted first).");
        showPage(0);
        return;
    }
    auto exe = findGame();
    if (exe.empty()) {
        QMessageBox::critical(this, "Game not found",
                              "The fifa99 executable was not found next to the launcher or in PATH.");
        return;
    }
    QDir().mkpath(QString::fromStdString(ctx_.paths.logs.string()));
    auto log = QString::fromStdString((ctx_.paths.logs / "").string()) +
               QDateTime::currentDateTime().toString("'fifa99-'yyyyMMdd-HHmmss'.log'");
    delete game_;
    game_ = new QProcess(this);
    game_->setProcessChannelMode(QProcess::MergedChannels);
    game_->setStandardOutputFile(log);
    game_->setWorkingDirectory(QString::fromStdString(ctx_.paths.logs.string()));
    connect(game_, &QProcess::finished, this, [this, log](int code, QProcess::ExitStatus st) {
        ctx_.status(st == QProcess::CrashExit ? QString("fifa99 crashed — log: %1").arg(log)
                                              : QString("fifa99 exited with code %1 — log: %2").arg(code).arg(log));
        if (ctx_.refreshLogs) ctx_.refreshLogs();
    });
    connect(game_, &QProcess::errorOccurred, this,
            [this](QProcess::ProcessError) { ctx_.status("Cannot start fifa99: " + game_->errorString()); });
    QStringList args;
    for (auto& a : gameArguments(ctx_.settings, network)) args << QString::fromStdString(a);
    game_->start(QString::fromStdString(exe.string()), args);
    ctx_.status("Running " + QString::fromStdString(exe.string()) + " " + args.join(' ') + " — log: " + log);
}

} // namespace f99::launcher
