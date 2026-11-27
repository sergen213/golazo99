// golazo99-setup: installs Golazo99 for the current user from the AppImage (or a portable tree):
// program files into <root>/versions/<v>, game data from your ISO/ZIP/folder, settings, app-menu and
// desktop shortcuts. The installed launcher then updates itself (launcher/src/updates.cpp).
//   golazo99-setup                                  wizard (also: uninstall, run without installing)
//   golazo99-setup --install SOURCE [--dest DIR] [--no-desktop-shortcut] [--payload DIR]
//   golazo99-setup --uninstall [DIR]
#include "install.hpp"

#include "f99/assets/install.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QFileDialog>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QVBoxLayout>
#include <QWizard>
#include <QtConcurrent/QtConcurrentRun>

#include <cstdio>
#include <print>
#include <string_view>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace f99::launcher;

namespace {

QString q(const fs::path& p) { return QString::fromStdString(p.string()); }
fs::path p(const QString& s) { return fs::path(s.trimmed().toStdString()); }

// The tree holding usr/ that this program runs from: the AppImage mount or a portable/installed copy.
fs::path selfPayload() {
    std::error_code ec;
    return fs::read_symlink("/proc/self/exe", ec).parent_path().parent_path().parent_path();
}

QLabel* wrapped(const QString& text) {
    auto* l = new QLabel(text);
    l->setWordWrap(true);
    l->setTextInteractionFlags(Qt::TextBrowserInteraction);
    return l;
}

struct State {
    fs::path payload, source, root;
    bool desktop = true, runPortable = false;
};

class WelcomePage : public QWizardPage {
  public:
    explicit WelcomePage(State& s) : s_(s) {
        setTitle("Welcome to Golazo99 Setup");
        auto* v = new QVBoxLayout(this);
        v->addWidget(wrapped(
            "This installs Golazo99 " F99_VERSION " (FIFA 99 Native) for your user account: the game, its launcher, "
            "and a shortcut in the application menu. You need your own FIFA 99 CD, ISO/ZIP image or Windows "
            "installation; nothing from it is executed. Once installed, the launcher updates itself."));
        installed_ = wrapped({});
        v->addWidget(installed_);
        auto* row = new QHBoxLayout;
        uninstall_ = new QPushButton("Uninstall…");
        auto* portable = new QPushButton("Run without installing");
        portable->setEnabled(fs::is_regular_file(s_.payload / "usr/bin/fifa99-launcher"));
        row->addWidget(uninstall_);
        row->addStretch();
        row->addWidget(portable);
        v->addStretch();
        v->addLayout(row);
        connect(uninstall_, &QPushButton::clicked, this, [this] { uninstall(); });
        connect(portable, &QPushButton::clicked, this, [this] {
            s_.runPortable = true;
            wizard()->reject();
        });
        refresh();
    }

  private:
    void refresh() {
        auto root = install::recordedRoot();
        uninstall_->setVisible(!root.empty());
        installed_->setText(root.empty() ? QString()
                                         : QString("Golazo99 %1 is installed in %2. Continue to upgrade or repair it.")
                                               .arg(QString::fromStdString(install::currentVersion(root)), q(root)));
    }
    void uninstall() {
        auto root = install::recordedRoot();
        if (QMessageBox::question(this, "Uninstall Golazo99",
                                  QString("Remove the program files, extracted game data and shortcuts in %1?\n\n"
                                          "Your saves, settings and original game files are kept.")
                                      .arg(q(root))) != QMessageBox::Yes)
            return;
        try {
            install::uninstall(root);
            QMessageBox::information(this, "Uninstall Golazo99", "Golazo99 was removed.");
        } catch (const std::exception& e) {
            QMessageBox::critical(this, "Uninstall Golazo99", e.what());
        }
        refresh();
    }
    State& s_;
    QLabel* installed_;
    QPushButton* uninstall_;
};

class SourcePage : public QWizardPage {
  public:
    explicit SourcePage(State& s) : s_(s) {
        setTitle("Game files");
        setSubTitle("Choose your FIFA 99 CD (or a copy of it), an ISO or ZIP image, or a Windows installation.");
        auto* v = new QVBoxLayout(this);
        path_ = new QLineEdit;
        auto* row = new QHBoxLayout;
        auto* image = new QPushButton("Image (ISO/ZIP)…");
        auto* folder = new QPushButton("Folder…");
        row->addWidget(path_, 1);
        row->addWidget(image);
        row->addWidget(folder);
        v->addLayout(row);
        info_ = wrapped({});
        v->addWidget(info_);
        v->addWidget(wrapped("<small>Images are copied into the installation (only the DATA files, about 450 MB). "
                             "Folders are used where they are, so keep them in place.</small>"));
        v->addStretch();
        connect(path_, &QLineEdit::textChanged, this, [this] { check(); });
        connect(image, &QPushButton::clicked, this, [this] {
            auto f = QFileDialog::getOpenFileName(this, "FIFA 99 image", {}, "Disc images (*.iso *.ISO *.zip *.ZIP)");
            if (!f.isEmpty()) path_->setText(f);
        });
        connect(folder, &QPushButton::clicked, this, [this] {
            auto d = QFileDialog::getExistingDirectory(this, "FIFA 99 folder (CD, copy of the CD or installation)");
            if (!d.isEmpty()) path_->setText(d);
        });
        // Prefill with whatever the launcher's auto-detect finds (~/Games, removable media).
        auto* w = new QFutureWatcher<std::vector<f99::assets::Detection>>(this);
        connect(w, &QFutureWatcherBase::finished, this, [this, w] {
            for (auto& d : w->result())
                if (path_->text().isEmpty() && d.layout != f99::assets::Layout::PatchDir) path_->setText(q(d.path));
            w->deleteLater();
        });
        w->setFuture(QtConcurrent::run([] { return f99::assets::searchCommonLocations(); }));
        check();
    }
    [[nodiscard]] bool isComplete() const override { return ok_; }

  private:
    void check() {
        using enum f99::assets::Layout;
        auto d = f99::assets::detect(p(path_->text()));
        ok_ = d.layout == CdTree || d.layout == InstalledTree || d.layout == DataTree || d.layout == IsoImage ||
              d.layout == ZippedIso;
        if (ok_) s_.source = fs::absolute(d.path);
        info_->setText(path_->text().trimmed().isEmpty() ? QString()
                       : ok_ ? QString("✔ FIFA 99 %1 (%2)")
                                   .arg(QString::fromStdString(std::string(f99::assets::layoutName(d.layout))),
                                        QString::fromStdString(d.detail))
                             : QString("✘ Not FIFA 99 game files: %1").arg(QString::fromStdString(d.detail)));
        Q_EMIT completeChanged();
    }
    State& s_;
    QLineEdit* path_;
    QLabel* info_;
    bool ok_ = false;
};

class DestinationPage : public QWizardPage {
  public:
    explicit DestinationPage(State& s) : s_(s) {
        setTitle("Destination");
        setSubTitle("Where Golazo99 is installed. Updates go into the same folder.");
        setCommitPage(true); // no going back once installing has started
        setButtonText(QWizard::CommitButton, "Install");
        auto* v = new QVBoxLayout(this);
        path_ = new QLineEdit(q(install::recordedRoot().empty() ? install::defaultRoot() : install::recordedRoot()));
        auto* browse = new QPushButton("Browse…");
        auto* row = new QHBoxLayout;
        row->addWidget(path_, 1);
        row->addWidget(browse);
        v->addLayout(row);
        info_ = wrapped({});
        v->addWidget(info_);
        desktop_ = new QCheckBox("Create a desktop shortcut");
        desktop_->setChecked(true);
        v->addWidget(desktop_);
        v->addStretch();
        connect(path_, &QLineEdit::textChanged, this, [this] { Q_EMIT completeChanged(); });
        connect(browse, &QPushButton::clicked, this, [this] {
            auto d = QFileDialog::getExistingDirectory(this, "Install Golazo99 into");
            if (!d.isEmpty()) path_->setText(d);
        });
    }
    [[nodiscard]] bool isComplete() const override {
        auto why = install::checkDestination(p(path_->text()));
        info_->setText(QString::fromStdString(why));
        return why.empty();
    }
    bool validatePage() override {
        s_.root = p(path_->text());
        s_.desktop = desktop_->isChecked();
        return true;
    }

  private:
    State& s_;
    QLineEdit* path_;
    QLabel* info_;
    QCheckBox* desktop_;
};

class InstallPage : public QWizardPage {
  public:
    explicit InstallPage(State& s) : s_(s) {
        setTitle("Installing");
        auto* v = new QVBoxLayout(this);
        stage_ = wrapped({});
        bar_ = new QProgressBar;
        bar_->setRange(0, 100);
        retry_ = new QPushButton("Try again");
        retry_->hide();
        v->addWidget(stage_);
        v->addWidget(bar_);
        v->addWidget(retry_, 0, Qt::AlignLeft);
        v->addStretch();
        connect(retry_, &QPushButton::clicked, this, [this] { start(); });
    }
    void initializePage() override { start(); }
    [[nodiscard]] bool isComplete() const override { return done_; }

  private:
    void start() {
        retry_->hide();
        done_ = false;
        Q_EMIT completeChanged();
        auto* w = new QFutureWatcher<QString>(this);
        connect(w, &QFutureWatcherBase::finished, this, [this, w] {
            w->deleteLater();
            if (const QString err = w->result(); !err.isEmpty()) {
                stage_->setText("Installation failed: " + err);
                retry_->show();
                return;
            }
            done_ = true;
            Q_EMIT completeChanged();
            wizard()->next();
        });
        auto* self = this;
        install::Options o{s_.source, s_.root, s_.payload, s_.desktop};
        w->setFuture(QtConcurrent::run([o, self] {
            try {
                install::run(o, [self](const std::string& stage, int pct) {
                    QMetaObject::invokeMethod(self, [self, text = QString::fromStdString(stage), pct] {
                        self->stage_->setText(text);
                        if (pct >= 0) self->bar_->setValue(pct);
                    });
                });
                return QString();
            } catch (const std::exception& e) {
                return QString::fromUtf8(e.what());
            }
        }));
    }
    State& s_;
    QLabel* stage_;
    QProgressBar* bar_;
    QPushButton* retry_;
    bool done_ = false;
};

class FinishPage : public QWizardPage {
  public:
    explicit FinishPage(State& s) : s_(s) {
        setTitle("Golazo99 is installed");
        auto* v = new QVBoxLayout(this);
        text_ = wrapped({});
        start_ = new QCheckBox("Start Golazo99 now");
        start_->setChecked(true);
        v->addWidget(text_);
        v->addWidget(start_);
        v->addStretch();
    }
    void initializePage() override {
        text_->setText(QString("Golazo99 %1 is installed in %2. Start it from the application menu (Games ▸ "
                               "Golazo99); it checks for updates and installs them itself. You can delete the "
                               "AppImage.")
                           .arg(F99_VERSION, q(s_.root)));
    }
    bool validatePage() override {
        if (start_->isChecked() && !install::startDetached(install::launcher(s_.root)))
            QMessageBox::warning(this, "Golazo99", "The launcher could not be started.");
        return true;
    }

  private:
    State& s_;
    QLabel* text_;
    QCheckBox* start_;
};

int gui(int argc, char** argv, State& s) {
    QApplication app(argc, argv);
    QApplication::setApplicationName("golazo99-setup");
    QApplication::setApplicationVersion(F99_VERSION);
    QApplication::setDesktopFileName("io.github.fifa99native.Launcher");
    QWizard w;
    w.setWindowTitle("Golazo99 Setup");
    w.setWindowIcon(QIcon(":/icon.png"));
    w.setPixmap(QWizard::LogoPixmap,
                QPixmap(":/icon.png").scaled(64, 64, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    w.setOption(QWizard::NoBackButtonOnLastPage);
    w.addPage(new WelcomePage(s));
    w.addPage(new SourcePage(s));
    w.addPage(new DestinationPage(s));
    w.addPage(new InstallPage(s));
    w.addPage(new FinishPage(s));
    w.resize(720, 480);
    w.show();
    return app.exec();
}

} // namespace

int main(int argc, char** argv) {
    State s;
    s.payload = selfPayload();
    enum { Gui, Install, Uninstall } mode = Gui;
    for (int i = 1; i < argc; ++i) {
        std::string_view a = argv[i];
        auto value = [&] { return i + 1 < argc ? fs::path(argv[++i]) : fs::path{}; };
        if (a == "--install")
            mode = Install, s.source = value();
        else if (a == "--uninstall") {
            mode = Uninstall;
            if (i + 1 < argc && argv[i + 1][0] != '-') s.root = value();
        } else if (a == "--dest")
            s.root = value();
        else if (a == "--payload")
            s.payload = value();
        else if (a == "--no-desktop-shortcut")
            s.desktop = false;
        else if (a == "--version")
            return std::println("golazo99-setup {}", F99_VERSION), 0;
        else if (a == "-h" || a == "--help") {
            std::println("usage: golazo99-setup [--install SOURCE [--dest DIR] [--no-desktop-shortcut] "
                         "[--payload DIR]] [--uninstall [DIR]] [--version]");
            return 0;
        }
    }
    if (mode == Gui) {
        int rc = gui(argc, argv, s);
        if (!s.runPortable) return rc;
        // exec, not spawn: the AppImage stays mounted only while this process lives.
        auto exe = (s.payload / "usr/bin/fifa99-launcher").string();
        ::execl(exe.c_str(), exe.c_str(), static_cast<char*>(nullptr));
        std::perror(exe.c_str());
        return 1;
    }
    QCoreApplication app(argc, argv);
    try {
        if (s.root.empty())
            s.root =
                mode == Install || install::recordedRoot().empty() ? install::defaultRoot() : install::recordedRoot();
        if (mode == Uninstall) {
            install::uninstall(s.root);
            std::println("Removed Golazo99 from {}", s.root.string());
            return 0;
        }
        auto data = install::run({fs::absolute(s.source), fs::absolute(s.root), s.payload, s.desktop},
                                 [](const std::string& stage, int pct) {
                                     static std::string last;
                                     auto head = stage.substr(0, stage.find(':')) + " " + std::to_string(pct / 10);
                                     if (head != last) std::println("[{:3}%] {}", pct, stage), last = head;
                                 });
        std::println("Installed Golazo99 {} in {} (game data: {})", F99_VERSION, s.root.string(), data.string());
        return 0;
    } catch (const std::exception& e) {
        std::println(stderr, "golazo99-setup: {}", e.what());
        return 1;
    }
}
