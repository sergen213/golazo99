// Updates page: checks the latest GitHub release at startup and on request; in the AppImage, downloads
// the new AppImage (sha256-checked against the release's SHA256SUMS), replaces itself and restarts.
#include "mainwindow.hpp"

#include <QApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QVBoxLayout>
#include <QVersionNumber>

#include <cerrno>
#include <cstdio>
#include <cstring>

namespace f99::launcher {
namespace {

constexpr auto kLatest = "https://api.github.com/repos/sergen213/golazo99/releases/latest";
constexpr auto kReleases = "https://github.com/sergen213/golazo99/releases/latest";

// The AppImage runtime exports APPIMAGE (the .AppImage file itself); only that file can be replaced in place.
QString appImage() { return qEnvironmentVariable("APPIMAGE"); }

class UpdatesPage : public QWidget {
  public:
    explicit UpdatesPage(Context& c) : ctx_(c) {
        auto* v = new QVBoxLayout(this);
        v->addWidget(new QLabel("Installed version: " F99_VERSION));
        status_ = new QLabel(appImage().isEmpty()
                                 ? QString("Updates install themselves only in the AppImage; other builds can check, "
                                           "then download from <a href=\"%1\">%1</a>.")
                                       .arg(kReleases)
                                 : "Press “Check for updates”.");
        status_->setWordWrap(true);
        status_->setOpenExternalLinks(true);
        v->addWidget(status_);
        progress_ = new QProgressBar;
        progress_->hide();
        v->addWidget(progress_);
        auto* row = new QHBoxLayout;
        check_ = new QPushButton("Check for updates");
        apply_ = new QPushButton("Update and restart");
        apply_->setEnabled(false);
        row->addWidget(check_);
        row->addWidget(apply_);
        row->addStretch();
        v->addLayout(row);
        v->addStretch();
        connect(check_, &QPushButton::clicked, this, [this] { checkUpdates(); });
        connect(apply_, &QPushButton::clicked, this, [this] { downloadUpdate(); });
        checkUpdates();
    }

  private:
    void setStatus(const QString& s) { status_->setText(s); }

    // GET the latest release; when newer, remember its AppImage and checksum and tell the user.
    void checkUpdates() {
        check_->setEnabled(false);
        apply_->setEnabled(false);
        setStatus("Checking for updates…");
        QNetworkRequest req(QUrl(qEnvironmentVariable("F99_UPDATE_URL", kLatest)));
        req.setTransferTimeout(15000);
        auto* r = net_.get(req);
        connect(r, &QNetworkReply::finished, this, [this, r] {
            r->deleteLater();
            check_->setEnabled(true);
            const auto rel = QJsonDocument::fromJson(r->readAll()).object();
            const QString tag = rel["tag_name"].toString();
            if (r->error() != QNetworkReply::NoError || tag.isEmpty()) {
                setStatus("Update check failed: " + r->errorString());
                return;
            }
            const auto latest = QVersionNumber::fromString(tag.startsWith('v') ? tag.mid(1) : tag);
            if (latest <= QVersionNumber::fromString(F99_VERSION)) {
                setStatus(QString("Up to date (latest release %1).").arg(tag));
                return;
            }
            ctx_.status(QString("Golazo99 %1 is available — see the Updates page.").arg(tag));
            assetUrl_.clear();
            QUrl sums;
            for (const auto& a : rel["assets"].toArray()) {
                const QString n = a.toObject()["name"].toString();
                const QUrl u(a.toObject()["browser_download_url"].toString());
                if (n.endsWith("-x86_64.AppImage")) assetName_ = n, assetUrl_ = u;
                else if (n == "SHA256SUMS") sums = u;
            }
            const QString page = rel["html_url"].toString(kReleases);
            if (appImage().isEmpty() || assetUrl_.isEmpty() || sums.isEmpty()) {
                setStatus(QString("%1 is available: <a href=\"%2\">%2</a>").arg(tag, page));
                return;
            }
            setStatus(QString("%1 is available (<a href=\"%2\">release notes</a>). Press “Update and restart”.")
                          .arg(tag, page));
            // SHA256SUMS lines are "<hex>  <name>"; fetch it first so the download is verified as it streams.
            auto* s = net_.get(QNetworkRequest(sums));
            connect(s, &QNetworkReply::finished, this, [this, s] {
                s->deleteLater();
                expectedSum_.clear();
                for (const QString& line : QString::fromUtf8(s->readAll()).split('\n'))
                    if (line.section(' ', -1).trimmed() == assetName_)
                        expectedSum_ = line.section(' ', 0, 0).trimmed().toLower();
                if (s->error() != QNetworkReply::NoError || expectedSum_.size() != 64) {
                    setStatus("Could not read the release checksum for " + assetName_ + ": " + s->errorString());
                    return;
                }
                apply_->setEnabled(true);
            });
        });
    }

    // Download next to the AppImage (same filesystem, so the final rename is atomic), verify, swap, restart.
    void downloadUpdate() {
        if (ctx_.gameRunning && ctx_.gameRunning()) {
            setStatus("Quit the game first: restarting the launcher would end it.");
            return;
        }
        apply_->setEnabled(false);
        check_->setEnabled(false);
        const QString target = appImage();
        auto* file = new QFile(target + ".part", this);
        if (!file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            setStatus("Cannot write " + file->fileName() + ": " + file->errorString());
            delete file;
            check_->setEnabled(true);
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
        connect(r, &QNetworkReply::finished, this, [this, r, file, hash, target] {
            r->deleteLater();
            const QByteArray rest = r->readAll();
            hash->addData(rest);
            file->write(rest);
            const bool written = file->flush() && file->error() == QFileDevice::NoError;
            file->close();
            const QString got = QString::fromLatin1(hash->result().toHex());
            delete hash;
            progress_->hide();
            QString err;
            if (r->error() != QNetworkReply::NoError) err = "Download failed: " + r->errorString();
            else if (!written) err = "Writing the update failed: " + file->errorString();
            else if (got != expectedSum_) err = "Checksum mismatch; the download was discarded.";
            else if (!file->setPermissions(QFileInfo(target).permissions() | QFile::ExeOwner | QFile::ReadOwner))
                err = "Cannot make the update executable.";
            // rename(2) over the running AppImage is safe: the mounted runtime keeps the old inode open.
            else if (std::rename(QFile::encodeName(file->fileName()).constData(), QFile::encodeName(target).constData()))
                err = "Cannot replace " + target + ": " + QString::fromLocal8Bit(std::strerror(errno));
            if (!err.isEmpty()) {
                file->remove();
                file->deleteLater();
                setStatus(err);
                apply_->setEnabled(true);
                check_->setEnabled(true);
                return;
            }
            file->deleteLater();
            restart(target);
        });
    }

    // Start the new AppImage without this one's mount paths in its environment, then leave.
    void restart(const QString& target) {
        QProcess p;
        auto env = QProcessEnvironment::systemEnvironment();
        for (const char* k : {"LD_LIBRARY_PATH", "QT_PLUGIN_PATH", "APPDIR", "APPIMAGE", "ARGV0", "OWD"}) env.remove(k);
        p.setProcessEnvironment(env);
        p.setProgram(target);
        if (!p.startDetached()) {
            setStatus("Updated; restart the launcher to use the new version.");
            return;
        }
        QApplication::quit();
    }

    Context& ctx_;
    QNetworkAccessManager net_;
    QLabel* status_;
    QProgressBar* progress_;
    QPushButton *check_, *apply_;
    QString assetName_, expectedSum_;
    QUrl assetUrl_;
};

} // namespace

QWidget* makeUpdatesPage(Context& c) { return new UpdatesPage(c); }

} // namespace f99::launcher
