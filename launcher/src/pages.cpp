// Game files, Graphics, Audio, Saves, Logs and Troubleshooting pages.
#include "mainwindow.hpp"

#include "f99/assets/install.hpp"
#include "f99/assets/iso.hpp"
#include "f99/assets/manifest.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QFileDialog>
#include <QFontDatabase>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <filesystem>
#include <format>

namespace f99::launcher {
namespace fs = std::filesystem;

namespace {

QString q(const std::string& s) { return QString::fromStdString(s); }
QString q(std::string_view s) { return QString::fromUtf8(s.data(), qsizetype(s.size())); }
QString q(const fs::path& p) { return QString::fromStdString(p.string()); }
fs::path p(const QString& s) { return fs::path(s.toStdString()); }

QWidget* scrollPage(QWidget* inner) {
    auto* sa = new QScrollArea;
    sa->setWidget(inner);
    sa->setWidgetResizable(true);
    sa->setFrameShape(QFrame::NoFrame);
    return sa;
}

QLabel* heading(const QString& text) {
    auto* l = new QLabel("<h2>" + text + "</h2>");
    return l;
}

void openFolder(const fs::path& dir) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    QDesktopServices::openUrl(QUrl::fromLocalFile(q(dir)));
}

QPlainTextEdit* monoText() {
    auto* t = new QPlainTextEdit;
    t->setReadOnly(true);
    t->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    t->setLineWrapMode(QPlainTextEdit::NoWrap);
    return t;
}

template <class T, class F, class Done> void runAsync(QObject* owner, F work, Done done) {
    auto* w = new QFutureWatcher<T>(owner);
    QObject::connect(w, &QFutureWatcher<T>::finished, owner, [w, done] {
        done(w->future());
        w->deleteLater();
    });
    w->setFuture(QtConcurrent::run(work));
}

constexpr const char* kGameHelp =
    R"(<p><b>Supplying the game.</b> FIFA 99 Native contains no game content: it needs the data
of your own FIFA 99 CD (Europe edition; other editions are reported as unknown variants).</p>
<ul>
<li><b>CD or mounted ISO:</b> add the folder that contains <tt>DATA</tt> and <tt>Fifa99.exe</tt>.</li>
<li><b>ISO or ZIP image:</b> add the file, then <i>Extract</i> it once to <tt>%1</tt>; the extracted folder replaces the image
(only the <tt>DATA</tt> files are copied, nothing is executed).</li>
<li><b>Windows installation:</b> add the folder that contains <tt>FIFA99.EXE</tt>, <tt>data</tt> and <tt>user</tt>.</li>
<li><b>Patch 1.1 (optional):</b> unpack <tt>fifa99patch.exe</tt> with <tt>7z x fifa99patch.exe -opatch</tt> and select that folder.
Installations that already have the patch need nothing extra.</li>
</ul>
<p><i>Validate</i> compares every data file with the known Europe CD and patch 1.1 hashes and lists what each missing
or damaged group of files costs. The game is playable when all required groups are intact.</p>)";

} // namespace

// ---- Game files -------------------------------------------------------------------------------

QWidget* makeGameFilesPage(Context& c) {
    auto* page = new QWidget;
    auto* v = new QVBoxLayout(page);
    v->addWidget(heading("Game files"));

    auto* dataBox = new QGroupBox("Game data (first usable folder is used)");
    auto* dv = new QVBoxLayout(dataBox);
    auto* list = new QListWidget;
    list->setMaximumHeight(110);
    dv->addWidget(list);
    auto* row = new QHBoxLayout;
    auto* addDir = new QPushButton("Add folder…");
    auto* addImg = new QPushButton("Add ISO/ZIP…");
    auto* remove = new QPushButton("Remove");
    auto* up = new QPushButton("Move up");
    auto* detect = new QPushButton("Auto-detect");
    for (auto* b : {addDir, addImg, remove, up, detect}) row->addWidget(b);
    row->addStretch();
    dv->addLayout(row);
    v->addWidget(dataBox);

    auto* form = new QFormLayout;
    auto* patch = new QLineEdit(q(c.settings.game.patch));
    patch->setPlaceholderText("optional: unpacked official patch 1.1 folder");
    auto* patchBrowse = new QPushButton("Browse…");
    auto* prow = new QHBoxLayout;
    prow->addWidget(patch, 1);
    prow->addWidget(patchBrowse);
    form->addRow("Patch 1.1:", prow);
    auto* lang = new QComboBox;
    for (auto l : config::kLanguages)
        lang->addItem(QString("%1 (%2)").arg(q(config::languageName(l)), q(config::languageCode(l))), int(l));
    lang->setCurrentIndex(int(c.settings.game.language));
    lang->setToolTip("Selects DATA/CMN/FE/FC<lang>.BIN (menus) and FCDB_<lang>.DBI (database text)");
    form->addRow("Language:", lang);
    v->addLayout(form);

    auto* actions = new QHBoxLayout;
    auto* validate = new QPushButton(QIcon::fromTheme("dialog-ok"), "Validate");
    auto* extract = new QPushButton(QIcon::fromTheme("archive-extract"), "Extract ISO…");
    extract->setEnabled(false);
    auto* progress = new QProgressBar;
    progress->setVisible(false);
    actions->addWidget(validate);
    actions->addWidget(extract);
    actions->addWidget(progress, 1);
    v->addLayout(actions);

    auto* summary = new QLabel("Not validated yet.");
    summary->setWordWrap(true);
    summary->setTextInteractionFlags(Qt::TextSelectableByMouse);
    v->addWidget(summary);
    auto* report = new QTreeWidget;
    report->setHeaderLabels({"Feature", "Status", "Files ok", "Bad", "Without it"});
    report->setRootIsDecorated(false);
    report->header()->setSectionResizeMode(4, QHeaderView::Stretch);
    report->setMinimumHeight(170);
    v->addWidget(report, 1);

    auto* help = new QLabel(QString(kGameHelp).arg(q(c.paths.game).toHtmlEscaped()));
    help->setWordWrap(true);
    help->setTextFormat(Qt::RichText);
    v->addWidget(help);

    auto refill = [&c, list] {
        list->clear();
        for (auto& d : c.settings.game.data) {
            auto det = assets::detect(d);
            auto* it = new QListWidgetItem(QString("%1   [%2]").arg(q(d), q(assets::layoutName(det.layout))));
            it->setData(Qt::UserRole, q(d));
            it->setData(Qt::UserRole + 1, int(det.layout));
            it->setToolTip(q(det.detail));
            list->addItem(it);
        }
        if (list->count()) list->setCurrentRow(0);
    };
    auto addPath = [&c, refill](const fs::path& path) {
        auto& d = c.settings.game.data;
        if (std::ranges::find(d, path) == d.end()) d.push_back(path);
        c.changed();
        refill();
    };
    refill();

    QObject::connect(list, &QListWidget::currentRowChanged, extract, [list, extract](int r) {
        auto l = r >= 0 ? assets::Layout(list->item(r)->data(Qt::UserRole + 1).toInt()) : assets::Layout::Unknown;
        extract->setEnabled(l == assets::Layout::IsoImage || l == assets::Layout::ZippedIso);
    });
    QObject::connect(addDir, &QPushButton::clicked, page, [page, addPath] {
        auto d = QFileDialog::getExistingDirectory(page, "FIFA 99 folder (CD, installation or extracted data)");
        if (!d.isEmpty()) addPath(p(d));
    });
    QObject::connect(addImg, &QPushButton::clicked, page, [page, addPath] {
        auto f = QFileDialog::getOpenFileName(page, "FIFA 99 disc image", {},
                                              "Disc images (*.iso *.ISO *.zip *.ZIP);;All files (*)");
        if (!f.isEmpty()) addPath(p(f));
    });
    QObject::connect(remove, &QPushButton::clicked, page, [&c, list, refill] {
        int r = list->currentRow();
        if (r < 0) return;
        c.settings.game.data.erase(c.settings.game.data.begin() + r);
        c.changed();
        refill();
    });
    QObject::connect(up, &QPushButton::clicked, page, [&c, list, refill] {
        int r = list->currentRow();
        if (r <= 0) return;
        std::swap(c.settings.game.data[r], c.settings.game.data[r - 1]);
        c.changed();
        refill();
        list->setCurrentRow(r - 1);
    });
    QObject::connect(patch, &QLineEdit::editingFinished, page, [&c, patch] {
        c.settings.game.patch = p(patch->text().trimmed());
        c.changed();
    });
    QObject::connect(patchBrowse, &QPushButton::clicked, page, [&c, page, patch] {
        auto d = QFileDialog::getExistingDirectory(page, "Unpacked patch 1.1 folder");
        if (d.isEmpty()) return;
        patch->setText(d);
        c.settings.game.patch = p(d);
        c.changed();
    });
    QObject::connect(lang, &QComboBox::currentIndexChanged, page, [&c, lang](int) {
        c.settings.game.language = config::Language(lang->currentData().toInt());
        c.changed();
    });

    QObject::connect(detect, &QPushButton::clicked, page, [&c, page, detect, addPath] {
        detect->setEnabled(false);
        c.status("Searching ~/Games, removable media and " + q(c.paths.game) + "…");
        runAsync<std::vector<assets::Detection>>(
            page, [] { return assets::searchCommonLocations(); },
            [&c, page, detect, addPath](const QFuture<std::vector<assets::Detection>>& f) {
                detect->setEnabled(true);
                int added = 0;
                for (auto& d : f.result()) {
                    if (d.layout == assets::Layout::PatchDir) {
                        if (c.settings.game.patch.empty()) c.settings.game.patch = d.path, c.changed();
                        continue;
                    }
                    addPath(d.path);
                    ++added;
                }
                c.status(QString("Auto-detect: %1 game location(s) found").arg(added));
                if (!added)
                    QMessageBox::information(
                        page, "Nothing found",
                        "No FIFA 99 data was found in ~/Games, under /run/media or in the launcher's data folder. "
                        "Use Add folder or Add ISO/ZIP.");
            });
    });

    QObject::connect(validate, &QPushButton::clicked, page, [&c, page, list, validate, summary, report] {
        int r = std::max(0, list->currentRow());
        if (!list->count()) {
            summary->setText("Add a game folder or image first.");
            return;
        }
        auto path = p(list->item(r)->data(Qt::UserRole).toString());
        auto patchDir = c.settings.game.patch;
        if (!patchDir.empty() && assets::detect(patchDir).layout != assets::Layout::PatchDir) patchDir.clear();
        auto langFiles = std::pair{config::languageTextFile(c.settings.game.language),
                                   config::languageDatabaseFile(c.settings.game.language)};
        validate->setEnabled(false);
        summary->setText("Validating " + q(path) + " (hashing every data file)…");
        report->clear();
        runAsync<assets::Report>(
            page, [path, patchDir] { return assets::validate(path, patchDir); },
            [&c, validate, summary, report, langFiles](const QFuture<assets::Report>& f) {
                validate->setEnabled(true);
                assets::Report rep;
                try {
                    rep = f.result();
                } catch (const std::exception& e) {
                    summary->setText(
                        QString("<b>Validation failed:</b> %1").arg(q(std::string(e.what())).toHtmlEscaped()));
                    return;
                }
                c.missingFeatures.clear();
                for (auto& fs_ : rep.features) {
                    bool ok = fs_.bad == 0;
                    auto* it =
                        new QTreeWidgetItem({q(fs_.feature.name),
                                             ok                     ? "ok"
                                             : fs_.feature.required ? "MISSING (required)"
                                                                    : "missing",
                                             QString::number(fs_.ok), QString::number(fs_.bad), q(fs_.feature.effect)});
                    it->setForeground(1, ok                     ? QColor(0x2e, 0x8b, 0x3e)
                                         : fs_.feature.required ? QColor(0xc0, 0x20, 0x20)
                                                                : QColor(0xb0, 0x70, 0x00));
                    report->addTopLevelItem(it);
                    if (!ok)
                        c.missingFeatures.push_back(
                            std::format("{} ({} bad): {}", fs_.feature.name, fs_.bad, fs_.feature.effect));
                }
                for (int i = 0; i < report->columnCount() - 1; ++i) report->resizeColumnToContents(i);
                bool langOk = true;
                for (auto& fc : rep.files)
                    if ((fc.path == langFiles.first || fc.path == langFiles.second) &&
                        fc.status != assets::FileStatus::Ok)
                        langOk = false;
                summary->setText(
                    QString("<b>%1</b> — %2. Layout: %3.%4")
                        .arg(q(rep.variant()).toHtmlEscaped(),
                             rep.playable ? "<span style='color:#2e8b3e'>playable</span>"
                                          : "<span style='color:#c02020'>not playable</span>",
                             q(assets::layoutName(rep.source.layout)),
                             langOk
                                 ? QString()
                                 : QString(" <span style='color:#c02020'>Language files %1 / %2 are not intact.</span>")
                                       .arg(q(langFiles.first), q(langFiles.second))));
                c.status(rep.playable ? "Game files validated: playable" : "Game files validated: NOT playable");
            });
    });

    QObject::connect(extract, &QPushButton::clicked, page, [&c, page, list, extract, progress, refill] {
        int r = list->currentRow();
        if (r < 0) return;
        auto image = p(list->item(r)->data(Qt::UserRole).toString());
        auto dest = c.paths.game;
        if (QMessageBox::question(
                page, "Extract game data",
                QString("Copy the DATA files (about 450 MB) from\n%1\nto\n%2 ?").arg(q(image), q(dest))) !=
            QMessageBox::Yes)
            return;
        extract->setEnabled(false);
        progress->setVisible(true);
        progress->setRange(0, 1000);
        progress->setValue(0);
        runAsync<assets::ExtractResult>(
            page,
            [image, dest, progress] {
                return assets::extractIsoData(image, dest, [progress](const assets::ExtractProgress& ep) {
                    int v =
                        ep.imageBytesTotal ? int(1000.0 * double(ep.imageBytesDone) / double(ep.imageBytesTotal)) : 0;
                    auto text =
                        QString("%1 written, %2 unchanged — %3").arg(ep.written).arg(ep.skipped).arg(q(ep.current));
                    QMetaObject::invokeMethod(
                        progress,
                        [progress, v, text] {
                            progress->setValue(v);
                            progress->setFormat("%p%  " + text);
                        },
                        Qt::QueuedConnection);
                });
            },
            [&c, page, extract, progress, refill, image, dest](const QFuture<assets::ExtractResult>& f) {
                extract->setEnabled(true);
                progress->setVisible(false);
                try {
                    auto res = f.result();
                    auto& d = c.settings.game.data;
                    std::erase(d, dest);
                    d.insert(d.begin(), dest);
                    c.changed();
                    refill();
                    c.status(QString("Extracted: %1 written, %2 unchanged, %3 rejected unsafe entries")
                                 .arg(res.written)
                                 .arg(res.skipped)
                                 .arg(res.rejected.size()));
                } catch (const std::exception& e) {
                    QMessageBox::critical(page, "Extraction failed",
                                          QString("%1\n\n%2").arg(q(image), q(std::string(e.what()))));
                }
            });
    });
    return scrollPage(page);
}

// ---- Graphics ---------------------------------------------------------------------------------

QWidget* makeGraphicsPage(Context& c) {
    auto* page = new QWidget;
    auto* v = new QVBoxLayout(page);
    v->addWidget(heading("Graphics"));
    auto* form = new QFormLayout;
    v->addLayout(form);
    auto& g = c.settings.graphics;

    auto enumCombo = [&](auto& field, std::initializer_list<std::pair<const char*, int>> items) {
        auto* cb = new QComboBox;
        for (auto& [label, val] : items) cb->addItem(label, val);
        cb->setCurrentIndex(std::max(0, cb->findData(int(field))));
        QObject::connect(cb, &QComboBox::currentIndexChanged, cb, [&c, &field, cb](int) {
            field = std::remove_reference_t<decltype(field)>(cb->currentData().toInt());
            c.changed();
        });
        return cb;
    };
    using config::Presentation, config::Aspect, config::WindowMode, config::TextureFilter, config::OutputFilter, config::PostAA;
    form->addRow(
        "Presentation:",
        enumCombo(g.presentation, {{"Original (640×480, pixel-exact 4:3)", int(Presentation::Original)},
                                   {"Enhanced (native resolution, MSAA, widescreen)", int(Presentation::Enhanced)}}));
    auto* res = new QComboBox;
    res->setEditable(true);
    res->addItem("desktop");
    for (auto r : {"640x480", "800x600", "1024x768", "1280x960", "1600x1200", "1280x720", "1920x1080", "2560x1440",
                   "3840x2160", "2560x1080", "3440x1440"})
        res->addItem(r);
    res->setCurrentText(g.width ? QString("%1x%2").arg(g.width).arg(g.height) : "desktop");
    QObject::connect(res, &QComboBox::currentTextChanged, res, [&c, &g](const QString& t) {
        auto parts = t.toLower().split('x');
        bool ok1 = false, ok2 = false;
        if (parts.size() == 2) {
            uint w = parts[0].trimmed().toUInt(&ok1), h = parts[1].trimmed().toUInt(&ok2);
            if (ok1 && ok2 && w >= 320 && h >= 240) g.width = w, g.height = h, c.changed();
        } else if (t == "desktop")
            g.width = g.height = 0, c.changed();
    });
    form->addRow("Resolution:", res);
    form->addRow("Aspect ratio:", enumCombo(g.aspect, {{"Auto (follow the window)", int(Aspect::Auto)},
                                                       {"4:3 (original, pillarboxed)", int(Aspect::R4x3)},
                                                       {"16:9", int(Aspect::R16x9)},
                                                       {"16:10", int(Aspect::R16x10)},
                                                       {"21:9", int(Aspect::R21x9)}}));
    form->addRow("Window:", enumCombo(g.window, {{"Windowed", int(WindowMode::Windowed)},
                                                 {"Borderless", int(WindowMode::Borderless)},
                                                 {"Fullscreen", int(WindowMode::Fullscreen)}}));
    auto check = [&](const char* label, bool& field) {
        auto* cb = new QCheckBox(label);
        cb->setChecked(field);
        QObject::connect(cb, &QCheckBox::toggled, cb, [&c, &field](bool on) { field = on, c.changed(); });
        return cb;
    };
    form->addRow("", check("Vertical sync", g.vsync));
    auto uintCombo = [&](std::uint32_t& field, std::initializer_list<std::pair<QString, std::uint32_t>> items) {
        auto* cb = new QComboBox;
        for (auto& [label, val] : items) cb->addItem(label, val);
        cb->setCurrentIndex(std::max(0, cb->findData(field)));
        QObject::connect(cb, &QComboBox::currentIndexChanged, cb, [&c, &field, cb](int) { field = cb->currentData().toUInt(), c.changed(); });
        return cb;
    };
    form->addRow("Frame limit:", uintCombo(g.fpsLimit, {{"Off", 0}, {"30 fps", 30}, {"60 fps", 60}, {"75 fps", 75}, {"120 fps", 120},
                                                       {"144 fps", 144}, {"165 fps", 165}, {"240 fps", 240}}));
    form->addRow("Scaling (original):", enumCombo(g.outputFilter, {{"Nearest (fit to window)", int(OutputFilter::Nearest)},
                                                                   {"Integer (whole multiples only)", int(OutputFilter::Integer)},
                                                                   {"Sharp bilinear", int(OutputFilter::Sharp)},
                                                                   {"CRT (scanlines + mask)", int(OutputFilter::Crt)}}));
    form->addRow("MSAA (enhanced):", uintCombo(g.msaa, {{"Off", 1}, {"2×", 2}, {"4×", 4}, {"8×", 8}}));
    auto* scale = new QComboBox;
    for (float f : {0.5f, 0.75f, 1.0f, 1.5f, 2.0f})
        scale->addItem(f == 1.0f ? QString("100% (native)") : f > 1.0f ? QString("%1% (supersampling)").arg(int(f * 100)) : QString("%1%").arg(int(f * 100)), f);
    scale->setCurrentIndex(std::max(0, scale->findData(g.renderScale)));
    QObject::connect(scale, &QComboBox::currentIndexChanged, scale, [&c, &g, scale](int) { g.renderScale = scale->currentData().toFloat(), c.changed(); });
    form->addRow("Render scale (enhanced):", scale);
    form->addRow("Post anti-aliasing (enhanced):", enumCombo(g.postAA, {{"Off", int(PostAA::Off)}, {"FXAA", int(PostAA::Fxaa)}}));
    form->addRow("Texture filtering (enhanced):", enumCombo(g.filter, {{"Nearest", int(TextureFilter::Nearest)},
                                                                       {"Bilinear", int(TextureFilter::Bilinear)},
                                                                       {"Trilinear", int(TextureFilter::Linear)},
                                                                       {"Anisotropic", int(TextureFilter::Anisotropic)}}));
    form->addRow("Anisotropy:", uintCombo(g.anisotropy, {{"2×", 2}, {"4×", 4}, {"8×", 8}, {"16×", 16}}));
    form->addRow("", check("Soft player and ball shadows (enhanced)", g.shadows));
    form->addRow("Shadow resolution:", uintCombo(g.shadowResolution, {{"1024", 1024}, {"2048", 2048}, {"4096", 4096}}));
    form->addRow("HUD scale (enhanced):", uintCombo(g.hudScale, {{"50%", 50}, {"75%", 75}, {"100%", 100}, {"125%", 125}, {"150%", 150}, {"200%", 200}}));
    form->addRow("", check("Widescreen: HUD in the screen corners", g.hudAnchor));
    form->addRow("", check("High-resolution menus and text (enhanced)", g.uiUpscale));
    auto* dev = new QComboBox;
    dev->addItem("Automatic", "");
    auto vk = queryVulkan();
    for (auto& gpu : vk.gpus)
        dev->addItem(QString("%1 (%2, %3)")
                         .arg(q(gpu.name), q(gpu.type), q(gpu.driverName.empty() ? gpu.driverVersion : gpu.driverName)),
                     q(gpu.name));
    if (!g.device.empty() && dev->findData(q(g.device)) < 0) dev->addItem(q(g.device) + " (not present)", q(g.device));
    dev->setCurrentIndex(std::max(0, dev->findData(q(g.device))));
    QObject::connect(dev, &QComboBox::currentIndexChanged, dev,
                     [&c, &g, dev](int) { g.device = dev->currentData().toString().toStdString(), c.changed(); });
    form->addRow("Vulkan device:", dev);
    form->addRow("", check("Vulkan validation layers (debugging; slower)", g.validation));
    if (!vk.loader) {
        auto* warn =
            new QLabel("<span style='color:#c02020'>Vulkan is unavailable: " + q(vk.error).toHtmlEscaped() + "</span>");
        warn->setWordWrap(true);
        v->addWidget(warn);
    }
    auto* note =
        new QLabel("The original presentation always renders at 640×480; its scaling filter only changes how that image is "
                   "enlarged. Every other option here applies to the enhanced presentation and never changes gameplay.");
    note->setWordWrap(true);
    v->addWidget(note);
    v->addStretch();
    return scrollPage(page);
}

// ---- Audio ------------------------------------------------------------------------------------

QWidget* makeAudioPage(Context& c) {
    auto* page = new QWidget;
    auto* v = new QVBoxLayout(page);
    v->addWidget(heading("Audio"));
    auto* form = new QFormLayout;
    v->addLayout(form);
    auto& a = c.settings.audio;
    auto slider = [&](const char* label, int& field) {
        auto* row = new QHBoxLayout;
        auto* s = new QSlider(Qt::Horizontal);
        s->setRange(0, 100);
        s->setValue(field);
        auto* val = new QLabel(QString("%1%").arg(field));
        val->setMinimumWidth(40);
        QObject::connect(s, &QSlider::valueChanged, s,
                         [&c, &field, val](int x) { field = x, val->setText(QString("%1%").arg(x)), c.changed(); });
        row->addWidget(s, 1);
        row->addWidget(val);
        form->addRow(label, row);
    };
    slider("Master:", a.master);
    slider("Music:", a.music);
    slider("Sound effects:", a.sfx);
    slider("Commentary:", a.commentary);
    slider("Crowd:", a.crowd);
    auto* dev = new QComboBox;
    dev->addItem("System default", "");
    for (auto& d : openalDevices()) dev->addItem(q(d), q(d));
    if (!a.device.empty() && dev->findData(q(a.device)) < 0) dev->addItem(q(a.device) + " (not present)", q(a.device));
    dev->setCurrentIndex(std::max(0, dev->findData(q(a.device))));
    QObject::connect(dev, &QComboBox::currentIndexChanged, dev,
                     [&c, &a, dev](int) { a.device = dev->currentData().toString().toStdString(), c.changed(); });
    form->addRow("Output device:", dev);
    auto* note = new QLabel("Commentary, music and crowd need the corresponding files from the CD; Validate on the "
                            "Game files page shows which are present.");
    note->setWordWrap(true);
    v->addWidget(note);
    v->addStretch();
    return scrollPage(page);
}

// ---- Saves ------------------------------------------------------------------------------------

namespace {

bool isSaveName(const fs::path& f) {
    auto n = QString::fromStdString(f.filename().string()).toLower();
    return n.endsWith(".sav") || n == "mltset.dat";
}

// Copies the save files of `from` into `to` (created). Never modifies `from`.
int copySaves(const fs::path& from, const fs::path& to) {
    fs::create_directories(to);
    int n = 0;
    for (auto& e : fs::directory_iterator(from))
        if (e.is_regular_file() && isSaveName(e.path())) {
            fs::copy_file(e.path(), to / e.path().filename(), fs::copy_options::overwrite_existing);
            ++n;
        }
    return n;
}

} // namespace

QWidget* makeSavesPage(Context& c) {
    auto* page = new QWidget;
    auto* v = new QVBoxLayout(page);
    v->addWidget(heading("Saves"));
    auto backups = c.paths.saves.parent_path() / "save-backups";
    auto* info =
        new QLabel(QString("Saves live in <tt>%1</tt>; backups in <tt>%2</tt>. Importing copies the original game's "
                           "<tt>USER/*.sav</tt> and <tt>mltset.dat</tt>; the originals are never changed.")
                       .arg(q(c.paths.saves).toHtmlEscaped(), q(backups).toHtmlEscaped()));
    info->setWordWrap(true);
    v->addWidget(info);
    auto* tree = new QTreeWidget;
    tree->setHeaderLabels({"File", "Size", "Modified"});
    tree->setRootIsDecorated(false);
    v->addWidget(tree, 1);
    auto* row = new QHBoxLayout;
    auto* import = new QPushButton("Import original saves…");
    auto* backup = new QPushButton("Back up now");
    auto* restoreList = new QComboBox;
    auto* restore = new QPushButton("Restore");
    auto* open = new QPushButton("Open folder");
    row->addWidget(import);
    row->addWidget(backup);
    row->addStretch();
    row->addWidget(new QLabel("Backup:"));
    row->addWidget(restoreList);
    row->addWidget(restore);
    row->addWidget(open);
    v->addLayout(row);

    auto refresh = [&c, tree, restoreList, backups] {
        tree->clear();
        std::error_code ec;
        if (fs::is_directory(c.paths.saves, ec))
            for (auto& e : fs::directory_iterator(c.paths.saves, ec)) {
                if (!e.is_regular_file()) continue;
                QFileInfo fi(q(e.path()));
                tree->addTopLevelItem(new QTreeWidgetItem({fi.fileName(), QString("%1 bytes").arg(fi.size()),
                                                           fi.lastModified().toString("yyyy-MM-dd HH:mm:ss")}));
            }
        tree->sortItems(0, Qt::AscendingOrder);
        for (int i = 0; i < 3; ++i) tree->resizeColumnToContents(i);
        restoreList->clear();
        std::vector<std::string> names;
        if (fs::is_directory(backups, ec))
            for (auto& e : fs::directory_iterator(backups, ec))
                if (e.is_directory()) names.push_back(e.path().filename().string());
        std::ranges::sort(names, std::greater{});
        for (auto& n : names) restoreList->addItem(q(n));
    };
    auto backupNow = [&c, backups]() -> int {
        std::error_code ec;
        if (!fs::is_directory(c.paths.saves, ec) || fs::is_empty(c.paths.saves, ec)) return 0;
        auto dir = backups / QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss").toStdString();
        return copySaves(c.paths.saves, dir);
    };
    refresh();

    QObject::connect(import, &QPushButton::clicked, page, [&c, page, refresh, backupNow] {
        auto d = QFileDialog::getExistingDirectory(page, "Original FIFA 99 installation (or its USER folder)");
        if (d.isEmpty()) return;
        fs::path src = p(d);
        for (auto& e : fs::directory_iterator(src))
            if (e.is_directory() && QString::fromStdString(e.path().filename().string()).toLower() == "user")
                src = e.path();
        try {
            if (fs::equivalent(src, c.paths.saves)) return;
        } catch (...) {
        }
        try {
            backupNow();
            int n = copySaves(src, c.paths.saves);
            c.status(QString("Imported %1 save file(s) from %2").arg(n).arg(q(src)));
            if (!n) QMessageBox::information(page, "No saves", "No *.sav or mltset.dat files were found in " + q(src));
        } catch (const std::exception& e) {
            QMessageBox::critical(page, "Import failed", e.what());
        }
        refresh();
    });
    QObject::connect(backup, &QPushButton::clicked, page, [&c, page, refresh, backupNow] {
        try {
            int n = backupNow();
            c.status(n ? QString("Backed up %1 file(s)").arg(n) : QString("Nothing to back up"));
        } catch (const std::exception& e) {
            QMessageBox::critical(page, "Backup failed", e.what());
        }
        refresh();
    });
    QObject::connect(restore, &QPushButton::clicked, page, [&c, page, restoreList, refresh, backupNow, backups] {
        if (restoreList->currentText().isEmpty()) return;
        auto from = backups / restoreList->currentText().toStdString();
        if (QMessageBox::question(page, "Restore saves",
                                  "Replace the current saves with backup " + restoreList->currentText() +
                                      "?\nThe current saves are backed up first.") != QMessageBox::Yes)
            return;
        try {
            backupNow();
            int n = copySaves(from, c.paths.saves);
            c.status(QString("Restored %1 file(s)").arg(n));
        } catch (const std::exception& e) {
            QMessageBox::critical(page, "Restore failed", e.what());
        }
        refresh();
    });
    QObject::connect(open, &QPushButton::clicked, page, [&c] { openFolder(c.paths.saves); });
    return page;
}

// ---- Logs -------------------------------------------------------------------------------------

QWidget* makeLogsPage(Context& c) {
    auto* page = new QWidget;
    auto* v = new QVBoxLayout(page);
    v->addWidget(heading("Logs"));
    auto* row = new QHBoxLayout;
    auto* files = new QComboBox;
    files->setMinimumWidth(320);
    auto* refreshBtn = new QPushButton("Refresh");
    auto* copy = new QPushButton("Copy");
    auto* open = new QPushButton("Open folder");
    row->addWidget(files, 1);
    row->addWidget(refreshBtn);
    row->addWidget(copy);
    row->addWidget(open);
    v->addLayout(row);
    auto* text = monoText();
    v->addWidget(text, 1);

    auto show = [text, files] {
        QFile f(files->currentData().toString());
        if (!f.open(QIODevice::ReadOnly)) {
            text->setPlainText(files->count() ? "Cannot read " + f.fileName()
                                              : "No logs yet. Logs are written when the game is started with Play.");
            return;
        }
        constexpr qint64 kMax = 2 << 20; // the tail of very long logs
        if (f.size() > kMax) f.seek(f.size() - kMax);
        text->setPlainText(QString::fromUtf8(f.readAll()));
        text->moveCursor(QTextCursor::End);
    };
    auto refresh = [&c, files, show] {
        files->blockSignals(true);
        files->clear();
        std::vector<std::pair<fs::file_time_type, fs::path>> logs;
        std::error_code ec;
        if (fs::is_directory(c.paths.logs, ec))
            for (auto& e : fs::directory_iterator(c.paths.logs, ec))
                if (e.is_regular_file() && e.path().extension() == ".log")
                    logs.emplace_back(e.last_write_time(), e.path());
        std::ranges::sort(logs, std::greater{});
        for (auto& [t, f] : logs) files->addItem(q(f.filename()), q(f));
        files->blockSignals(false);
        show();
    };
    c.refreshLogs = refresh;
    refresh();
    QObject::connect(files, &QComboBox::currentIndexChanged, page, [show](int) { show(); });
    QObject::connect(refreshBtn, &QPushButton::clicked, page, refresh);
    QObject::connect(copy, &QPushButton::clicked, page, [&c, text] {
        QApplication::clipboard()->setText(text->toPlainText());
        c.status("Log copied to the clipboard");
    });
    QObject::connect(open, &QPushButton::clicked, page, [&c] { openFolder(c.paths.logs); });
    return page;
}

// ---- Troubleshooting --------------------------------------------------------------------------

QWidget* makeTroubleshootingPage(Context& c) {
    auto* page = new QWidget;
    auto* v = new QVBoxLayout(page);
    v->addWidget(heading("Troubleshooting"));
    auto* text = monoText();
    v->addWidget(text, 1);
    auto* row = new QHBoxLayout;
    auto* refresh = new QPushButton("Refresh");
    auto* copy = new QPushButton(QIcon::fromTheme("edit-copy"), "Copy diagnostics");
    row->addStretch();
    row->addWidget(refresh);
    row->addWidget(copy);
    v->addLayout(row);
    auto tips = new QLabel(
        "<b>Common problems.</b> <i>No Vulkan device</i>: install your GPU's Vulkan driver (Mesa RADV/ANV, NVIDIA). "
        "<i>Not playable</i>: validate on Game files; required groups must be intact. <i>ISO listed but game does not "
        "start</i>: "
        "extract the image first. Include the diagnostics and the latest log when reporting a bug.");
    tips->setWordWrap(true);
    v->addWidget(tips);

    auto fill = [&c, text] {
        auto s = diagnostics();
        s += std::format("Qt {}\n", qVersion());
        if (!c.loadWarnings.empty()) {
            s += "Settings problems at startup (defaults used):\n";
            for (auto& w : c.loadWarnings) s += "  " + w + "\n";
        }
        if (!c.missingFeatures.empty()) {
            s += "Missing features (last validation):\n";
            for (auto& m : c.missingFeatures) s += "  " + m + "\n";
        } else
            s += "Missing features: validate on the Game files page to check.\n";
        text->setPlainText(q(s));
    };
    fill();
    QObject::connect(refresh, &QPushButton::clicked, page, fill);
    QObject::connect(copy, &QPushButton::clicked, page, [&c, text, fill] {
        fill();
        QApplication::clipboard()->setText(text->toPlainText());
        c.status("Diagnostics copied to the clipboard");
    });
    return page;
}

} // namespace f99::launcher
