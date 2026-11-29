// Updates page: checks the latest GitHub release at startup and on request. Installed by golazo99-setup,
// it downloads the release archive (tar.gz; zip on Windows; sha256-checked against SHA256SUMS), unpacks it into
// versions/<v>, switches `current` and restarts; the previous version stays for rollback. Run from the AppImage, it
// replaces the AppImage file and restarts it. Other builds get a link.
// The latest tag comes from where github.com/.../releases/latest redirects (…/releases/tag/vX), not from the
// REST API: unauthenticated API calls are limited to 60 an hour per IP and then fail with 403. Assets are found
// by their fixed names next to it (…/releases/download/vX/golazo99-X-x86_64.{AppImage,tar.gz},
// golazo99-X-windows-x64.zip, SHA256SUMS).
#include "install.hpp"
#include "mainwindow.hpp"

#include <QApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QLabel>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProgressBar>
#include <QPushButton>
#include <QVBoxLayout>
#include <QVersionNumber>
#include <QtConcurrent/QtConcurrentRun>

#include <cerrno>
#include <cstdio>
#include <cstring>

namespace f99::launcher {
namespace {
namespace fs = std::filesystem;

constexpr auto kReleases = "https://github.com/sergen213/golazo99/releases/latest";

// The AppImage runtime exports APPIMAGE (the .AppImage file itself); only that file can be replaced in place.
#ifdef _WIN32
QString appImage() { return {}; }
#else
QString appImage() { return qEnvironmentVariable("APPIMAGE"); }
#endif
QString q(const fs::path& p) { return QString::fromStdString(p.string()); }

class UpdatesPage : public QWidget {
  public:
    explicit UpdatesPage(Context& c) : ctx_(c), root_(install::rootOfSelf()) {
        auto* v = new QVBoxLayout(this);
        v->addWidget(new QLabel("Installed version: " F99_VERSION));
        if (!root_.empty()) v->addWidget(new QLabel("Installed in " + q(root_)));
        status_ = new QLabel(root_.empty() && appImage().isEmpty()
                                 ? QString("This build cannot update itself (install it with golazo99-setup, or use "
                                           "the AppImage); check, then download from <a href=\"%1\">%1</a>.")
                                       .arg(kReleases)
                                 : "Press “Check for updates”.");
        status_->setWordWrap(true);
        status_->setOpenExternalLinks(true);
        v->addWidget(status_);
        progress_ = new QProgressBar;
        progress_->hide();
        v->addWidget(progress_);
        auto* row = new QHBoxLayout;
        check_ = new QPushButton("&Check for updates");
        apply_ = new QPushButton("&Update and restart");
        apply_->setEnabled(false);
        row->addWidget(check_);
        row->addWidget(apply_);
        for (auto& other : install::versions(root_))
            if (!root_.empty() && other != install::currentVersion(root_)) {
                auto* back = new QPushButton("Roll back to " + QString::fromStdString(other));
                row->addWidget(back);
                connect(back, &QPushButton::clicked, this, [this, other] { switchTo(other); });
            }
        // Setup only opens this launcher once installed, so removing it lives here (Windows: also Apps & features).
        if (const auto setup = install::program(root_ / "current", "golazo99-setup");
            !root_.empty() && fs::is_regular_file(setup)) {
            auto* remove = new QPushButton("Uninstall…");
            row->addWidget(remove);
            connect(remove, &QPushButton::clicked, this, [this, setup] {
                if (ctx_.gameRunning && ctx_.gameRunning()) return setStatus("Quit the game first.");
                if (install::startDetached(setup, {"--uninstall", root_.string(), "--confirm"}))
                    QApplication::quit();
                else
                    setStatus("Could not start " + q(setup) + ".");
            });
        }
        row->addStretch();
        v->addLayout(row);
        v->addStretch();
        connect(check_, &QPushButton::clicked, this, [this] { checkUpdates(); });
        connect(apply_, &QPushButton::clicked, this, [this] { downloadUpdate(); });
        checkUpdates();
    }

  private:
    void setStatus(const QString& s) { status_->setText(s); }
    void idle() {
        progress_->hide();
        check_->setEnabled(true);
        apply_->setEnabled(!expectedSum_.isEmpty());
    }

    // Find the latest release tag; when newer, remember its package and checksum and tell the user.
    void checkUpdates() {
        check_->setEnabled(false);
        apply_->setEnabled(false);
        expectedSum_.clear();
        setStatus("Checking for updates…");
        QNetworkRequest req(QUrl(qEnvironmentVariable("F99_UPDATE_URL", kReleases)));
        req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        req.setTransferTimeout(15000);
        auto* r = net_.get(req);
        connect(r, &QNetworkReply::finished, this, [this, r] {
            r->deleteLater();
            check_->setEnabled(true);
            if (r->error() != QNetworkReply::NoError) {
                setStatus("Update check failed: " + r->errorString());
                return;
            }
            // github.com answers with a redirect to …/releases/tag/vX; a file:// test release is that page itself.
            const QUrl target = r->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl();
            const QUrl page = target.isEmpty() ? r->url() : r->url().resolved(target);
            const QString tag = page.path().section('/', -1);
            if (page.path().section('/', -2, -2) != "tag") {
                setStatus("Update check failed: no release found at " + r->url().toString());
                return;
            }
            version_ = tag.startsWith('v') ? tag.mid(1) : tag;
            const auto latest = QVersionNumber::fromString(version_);
            if (latest.isNull() || latest.toString() != version_) { // also names versions/<v>
                setStatus("Update check failed: unexpected release tag " + tag);
                return;
            }
            if (latest <= QVersionNumber::fromString(F99_VERSION)) {
                setStatus(QString("Up to date (latest release %1).").arg(tag));
                return;
            }
            ctx_.status(QString("Golazo99 %1 is available — see the Updates page.").arg(tag));
            const QString link = page.toString();
            if (root_.empty() && appImage().isEmpty()) {
                setStatus(QString("%1 is available: <a href=\"%2\">%2</a>").arg(tag, link));
                return;
            }
            const QUrl dir = page.resolved(QUrl("../download/" + tag + "/")); // …/releases/download/vX/
            assetName_ = QString::fromStdString(root_.empty() ? "golazo99-" + version_.toStdString() + "-x86_64.AppImage"
                                                              : install::releaseArchive(version_.toStdString()));
            assetUrl_ = dir.resolved(QUrl(assetName_));
            const QUrl sums = dir.resolved(QUrl("SHA256SUMS"));
            setStatus(QString("%1 is available (<a href=\"%2\">release notes</a>). Press “Update and restart”.")
                          .arg(tag, link));
            // SHA256SUMS lines are "<hex>  <name>"; fetch it first so the download is verified as it streams.
            auto* s = net_.get(QNetworkRequest(sums));
            connect(s, &QNetworkReply::finished, this, [this, s] {
                s->deleteLater();
                QString sum;
                for (const QString& line : QString::fromUtf8(s->readAll()).split('\n'))
                    if (line.section(' ', -1).trimmed() == assetName_)
                        sum = line.section(' ', 0, 0).trimmed().toLower();
                if (s->error() != QNetworkReply::NoError || sum.size() != 64) {
                    setStatus("Could not read the release checksum for " + assetName_ + ": " + s->errorString());
                    return;
                }
                expectedSum_ = sum;
                apply_->setEnabled(true);
            });
        });
    }

    // Download next to its destination (same filesystem, so the final rename is atomic), verify, install, restart.
    void downloadUpdate() {
        if (ctx_.gameRunning && ctx_.gameRunning()) {
            setStatus("Quit the game first: restarting the launcher would end it.");
            return;
        }
        apply_->setEnabled(false);
        check_->setEnabled(false);
        const QString part = root_.empty() ? appImage() + ".part" : q(root_ / "versions" / ".download.part");
        auto* file = new QFile(part, this);
        if (!file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            setStatus("Cannot write " + file->fileName() + ": " + file->errorString());
            delete file;
            idle();
            return;
        }
        auto* hash = new QCryptographicHash(QCryptographicHash::Sha256);
        setStatus("Downloading " + assetName_ + "…");
        progress_->setValue(0);
        progress_->show();
        auto* r = net_.get(QNetworkRequest(assetUrl_));
        connect(r, &QNetworkReply::downloadProgress, this, [this](qint64 got, qint64 total) {
            progress_->setMaximum(total > 0 ? int(total / 1024) : 0);
            progress_->setValue(int(got / 1024));
        });
        connect(r, &QNetworkReply::readyRead, this, [r, file, hash] {
            const QByteArray b = r->readAll();
            hash->addData(b);
            file->write(b);
        });
        connect(r, &QNetworkReply::finished, this, [this, r, file, hash] {
            r->deleteLater();
            const QByteArray rest = r->readAll();
            hash->addData(rest);
            file->write(rest);
            const bool written = file->flush() && file->error() == QFileDevice::NoError;
            file->close();
            const QString got = QString::fromLatin1(hash->result().toHex());
            delete hash;
            file->deleteLater();
            QString err;
            if (r->error() != QNetworkReply::NoError)
                err = "Download failed: " + r->errorString();
            else if (!written)
                err = "Writing the update failed: " + file->errorString();
            else if (got != expectedSum_)
                err = "Checksum mismatch; the download was discarded.";
            if (!err.isEmpty()) {
                file->remove();
                setStatus(err);
                idle();
                return;
            }
            root_.empty() ? replaceAppImage(file) : installRelease(file->fileName());
        });
    }

    // rename(2) over the running AppImage is safe: the mounted runtime keeps the old inode open.
    void replaceAppImage(QFile* file) {
        const QString target = appImage();
        QString err;
        if (!file->setPermissions(QFileInfo(target).permissions() | QFile::ExeOwner | QFile::ReadOwner))
            err = "Cannot make the update executable.";
        else if (std::rename(QFile::encodeName(file->fileName()).constData(), QFile::encodeName(target).constData()))
            err = "Cannot replace " + target + ": " + QString::fromLocal8Bit(std::strerror(errno));
        if (!err.isEmpty()) {
            file->remove();
            setStatus(err);
            idle();
            return;
        }
        restart(target.toStdString(), {"--launcher"}); // AppRun opens Setup without it
    }

    void installRelease(const QString& archive) {
        setStatus("Installing " + version_ + "…");
        progress_->setMaximum(0);
        progress_->show();
        auto* w = new QFutureWatcher<QString>(this);
        connect(w, &QFutureWatcher<QString>::finished, this, [this, w, archive] {
            w->deleteLater();
            QFile::remove(archive);
            if (const QString err = w->result(); !err.isEmpty()) {
                setStatus("Update failed: " + err);
                idle();
                return;
            }
            restart(install::launcher(root_));
        });
        w->setFuture(QtConcurrent::run([root = root_, version = version_.toStdString(), archive] {
            try {
                install::extractRelease(archive.toStdString(), root, version);
                install::activate(root, version);
                return QString();
            } catch (const std::exception& e) {
                return QString::fromUtf8(e.what());
            }
        }));
    }

    void switchTo(const std::string& version) {
        if (ctx_.gameRunning && ctx_.gameRunning()) {
            setStatus("Quit the game first: restarting the launcher would end it.");
            return;
        }
        try {
            install::activate(root_, version);
        } catch (const std::exception& e) {
            setStatus(QString("Rollback failed: ") + e.what());
            return;
        }
        restart(install::launcher(root_));
    }

    void restart(const fs::path& program, const std::vector<std::string>& args = {}) {
        if (!install::startDetached(program, args)) {
            setStatus("Updated; restart the launcher to use the new version.");
            return;
        }
        QApplication::quit();
    }

    Context& ctx_;
    fs::path root_; // golazo99-setup installation this launcher runs from, else empty
    QNetworkAccessManager net_;
    QLabel* status_;
    QProgressBar* progress_;
    QPushButton *check_, *apply_;
    QString assetName_, expectedSum_, version_;
    QUrl assetUrl_;
};

} // namespace

QWidget* makeUpdatesPage(Context& c) { return new UpdatesPage(c); }

} // namespace f99::launcher
