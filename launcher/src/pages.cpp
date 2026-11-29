// Game files, Graphics, Audio, Network, Saves, Logs and Troubleshooting pages.
#include "mainwindow.hpp"

#include "f99/assets/install.hpp"
#include "f99/assets/iso.hpp"
#include "f99/assets/manifest.hpp"
#include "f99/gameplay/game.hpp"
#include "f99/gameplay/save.hpp"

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
#include <QSpinBox>
#include <QStandardItemModel>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <regex>

namespace f99::launcher {

using config::networkSetting;
using config::setNetworkSetting;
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
    using config::Presentation, config::Aspect, config::WindowMode, config::TextureFilter, config::OutputFilter,
        config::PostAA;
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
        QObject::connect(cb, &QComboBox::currentIndexChanged, cb,
                         [&c, &field, cb](int) { field = cb->currentData().toUInt(), c.changed(); });
        return cb;
    };
    form->addRow("Frame limit:", uintCombo(g.fpsLimit, {{"Off", 0},
                                                        {"30 fps", 30},
                                                        {"60 fps", 60},
                                                        {"75 fps", 75},
                                                        {"120 fps", 120},
                                                        {"144 fps", 144},
                                                        {"165 fps", 165},
                                                        {"240 fps", 240}}));
    form->addRow("Scaling (original):",
                 enumCombo(g.outputFilter, {{"Nearest (fit to window)", int(OutputFilter::Nearest)},
                                            {"Integer (whole multiples only)", int(OutputFilter::Integer)},
                                            {"Sharp bilinear", int(OutputFilter::Sharp)},
                                            {"CRT (scanlines + mask)", int(OutputFilter::Crt)}}));
    form->addRow("MSAA (enhanced):", uintCombo(g.msaa, {{"Off", 1}, {"2×", 2}, {"4×", 4}, {"8×", 8}}));
    auto* scale = new QComboBox;
    for (float f : {0.5f, 0.75f, 1.0f, 1.5f, 2.0f})
        scale->addItem(f == 1.0f  ? QString("100% (native)")
                       : f > 1.0f ? QString("%1% (supersampling)").arg(int(f * 100))
                                  : QString("%1%").arg(int(f * 100)),
                       f);
    scale->setCurrentIndex(std::max(0, scale->findData(g.renderScale)));
    QObject::connect(scale, &QComboBox::currentIndexChanged, scale,
                     [&c, &g, scale](int) { g.renderScale = scale->currentData().toFloat(), c.changed(); });
    form->addRow("Render scale (enhanced):", scale);
    form->addRow("Post anti-aliasing (enhanced):",
                 enumCombo(g.postAA, {{"Off", int(PostAA::Off)}, {"FXAA", int(PostAA::Fxaa)}}));
    form->addRow("Texture filtering (enhanced):",
                 enumCombo(g.filter, {{"Nearest", int(TextureFilter::Nearest)},
                                      {"Bilinear", int(TextureFilter::Bilinear)},
                                      {"Trilinear", int(TextureFilter::Linear)},
                                      {"Anisotropic", int(TextureFilter::Anisotropic)}}));
    form->addRow("Anisotropy:", uintCombo(g.anisotropy, {{"2×", 2}, {"4×", 4}, {"8×", 8}, {"16×", 16}}));
    form->addRow("", check("Soft player and ball shadows (enhanced)", g.shadows));
    form->addRow("Shadow resolution:", uintCombo(g.shadowResolution, {{"1024", 1024}, {"2048", 2048}, {"4096", 4096}}));
    form->addRow(
        "HUD scale (enhanced):",
        uintCombo(g.hudScale, {{"50%", 50}, {"75%", 75}, {"100%", 100}, {"125%", 125}, {"150%", 150}, {"200%", 200}}));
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

    // Enhanced lit match pipeline (render::RenderSettings lit fields; docs/RENDERER.md).
    auto* litBox = new QGroupBox("Match lighting and effects (enhanced)");
    auto* lf = new QFormLayout(litBox);
    v->addWidget(litBox);
    using config::Upscaler, config::AmbientOcclusion, config::GlobalIllumination, config::Tonemapper;
    const bool rtAvailable = std::ranges::any_of(
        vk.gpus, [&](const GpuInfo& gpu) { return gpu.rayQuery && (g.device.empty() || gpu.name == g.device); });
    lf->addRow("Anti-aliasing / upscaling:",
               enumCombo(g.upscaler, {{"Off", int(Upscaler::Off)},
                                      {"TAA (native resolution)", int(Upscaler::Taa)},
                                      {"FSR 3 Native AA", int(Upscaler::FsrNative)},
                                      {"FSR 3 Quality (1.5×)", int(Upscaler::FsrQuality)},
                                      {"FSR 3 Balanced (1.7×)", int(Upscaler::FsrBalanced)},
                                      {"FSR 3 Performance (2×)", int(Upscaler::FsrPerformance)}}));
    auto* sharp = new QSlider(Qt::Horizontal);
    sharp->setRange(0, 100);
    sharp->setValue(int(std::lround(g.sharpness * 100)));
    QObject::connect(sharp, &QSlider::valueChanged, sharp,
                     [&c, &g](int val) { g.sharpness = float(val) / 100.0f, c.changed(); });
    lf->addRow("Sharpening:", sharp);
    lf->addRow("", check("Frame generation (FSR 3, window only)", g.frameGeneration));
    lf->addRow("Ambient occlusion:", enumCombo(g.ao, {{"Off", int(AmbientOcclusion::Off)},
                                                      {"SSAO", int(AmbientOcclusion::Ssao)},
                                                      {"GTAO", int(AmbientOcclusion::Gtao)}}));
    auto* gi = enumCombo(g.gi, {{"Off", int(GlobalIllumination::Off)},
                                {"Sky ambient", int(GlobalIllumination::Ambient)},
                                {"Ray traced", int(GlobalIllumination::RayTraced)}});
    lf->addRow("Global illumination:", gi);
    auto* rtShadows = check("Ray-traced shadows", g.rtShadows);
    lf->addRow("", rtShadows);
    if (!rtAvailable) { // the game falls back by itself; grey the options out so the choice is honest
        if (auto* model = qobject_cast<QStandardItemModel*>(gi->model()))
            model->item(gi->findData(int(GlobalIllumination::RayTraced)))->setEnabled(false);
        rtShadows->setEnabled(false);
        rtShadows->setToolTip("This GPU/driver has no Vulkan ray query support.");
        gi->setToolTip("Ray-traced GI needs Vulkan ray query support.");
    }
    lf->addRow("", check("Contact shadows", g.contactShadows));
    lf->addRow("Tone mapping:", enumCombo(g.tonemapper, {{"AgX", int(Tonemapper::Agx)},
                                                         {"ACES", int(Tonemapper::Aces)},
                                                         {"Reinhard", int(Tonemapper::Reinhard)},
                                                         {"Off (clip at white)", int(Tonemapper::Off)}}));
    lf->addRow("", check("Automatic exposure", g.autoExposure));
    lf->addRow("", check("Bloom", g.bloom));
    lf->addRow("", check("Depth of field (replays and cut-scenes)", g.depthOfField));
    lf->addRow("", check("Motion blur", g.motionBlur));
    lf->addRow("", check("Vignette", g.vignette));
    lf->addRow("", check("Film grain", g.filmGrain));
    lf->addRow("", check("Chromatic aberration", g.chromaticAberration));
    lf->addRow("", check("HDR output (HDR10 displays)", g.hdrOutput));
    lf->addRow("HDR peak brightness:", uintCombo(g.hdrPeakNits, {{"400 nits", 400},
                                                                 {"600 nits", 600},
                                                                 {"1000 nits", 1000},
                                                                 {"1500 nits", 1500},
                                                                 {"2000 nits", 2000},
                                                                 {"4000 nits", 4000}}));
    lf->addRow("HDR paper white:", uintCombo(g.hdrPaperWhiteNits, {{"80 nits", 80},
                                                                   {"100 nits", 100},
                                                                   {"150 nits", 150},
                                                                   {"200 nits", 200},
                                                                   {"250 nits", 250},
                                                                   {"300 nits", 300}}));
    // Gameplay ball contacts (sim::Options::ballPhysics, docs/PHYSICS.md): applies to enhanced, non-network matches.
    auto* physBox = new QGroupBox("Physics (enhanced)");
    auto* pf = new QFormLayout(physBox);
    v->addWidget(physBox);
    using config::BallPhysics;
    auto* ball = enumCombo(c.settings.game.ballPhysics, {{"Jolt (round posts, spin, friction)", int(BallPhysics::Jolt)},
                                                         {"Original (FIFA 99 bounces)", int(BallPhysics::Original)}});
    ball->setToolTip("Network games always use the original ball physics, so every machine simulates the same match.");
    pf->addRow("Ball physics:", ball);
    if (!vk.loader) {
        auto* warn =
            new QLabel("<span style='color:#c02020'>Vulkan is unavailable: " + q(vk.error).toHtmlEscaped() + "</span>");
        warn->setWordWrap(true);
        v->addWidget(warn);
    }
    auto* note = new QLabel(
        "The original presentation always renders at 640×480; its scaling filter only changes how that image is "
        "enlarged. Every other option here applies to the enhanced presentation; only the ball physics changes "
        "gameplay.");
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

// ---- Network ----------------------------------------------------------------------------------

namespace {

// The game database from the first configured folder it loads from (the ISO/ZIP entries cannot).
std::optional<gameplay::Game> loadGame(const config::Settings& s) {
    for (auto& d : s.game.data) try {
            if (fs::is_directory(d)) return gameplay::Game::load(d, config::languageFileCode(s.game.language));
        } catch (const std::exception&) {
        }
    return std::nullopt;
}

} // namespace

QWidget* makeNetworkPage(Context& c) {
    auto* page = new QWidget;
    auto* v = new QVBoxLayout(page);
    v->addWidget(heading("Network play"));
    auto* intro = new QLabel("Play always opens the game's menus, where Multiplayer hosts, browses or joins network "
                             "games: Network finds games on the local network; Internet hosts with a join code (the "
                             "game opens the router port by UPnP, PCP or NAT-PMP and asks a STUN server for the public address) or "
                             "joins a friend's join code or address. The lobby shares the host address, UDP port and "
                             "machine name below. The button below is a shortcut that skips the menus and starts a "
                             "direct network friendly with these settings.");
    intro->setWordWrap(true);
    v->addWidget(intro);
    auto* form = new QFormLayout;
    v->addLayout(form);
    auto set = [&c](const char* key, const QString& value) {
        setNetworkSetting(c.settings, key, value.trimmed().toStdString());
        c.changed();
    };
    auto* mode = new QComboBox;
    mode->addItem("Host the match", "host");
    mode->addItem("Join a host", "join");
    mode->setCurrentIndex(std::max(0, mode->findData(q(networkSetting(c.settings, "mode", "host")))));
    form->addRow("Role:", mode);
    auto line = [&](const char* label, const char* key, const char* fallback, const char* tip) {
        auto* e = new QLineEdit(q(networkSetting(c.settings, key)));
        e->setPlaceholderText(fallback);
        e->setToolTip(tip);
        QObject::connect(e, &QLineEdit::textEdited, e, [set, key](const QString& t) { set(key, t); });
        form->addRow(label, e);
        return e;
    };
    auto spin = [&](const char* label, const char* key, int lo, int hi, int fallback) {
        auto* s = new QSpinBox;
        s->setRange(lo, hi);
        s->setValue(QString::fromStdString(networkSetting(c.settings, key, std::to_string(fallback))).toInt());
        QObject::connect(s, &QSpinBox::valueChanged, s, [set, key](int x) { set(key, QString::number(x)); });
        form->addRow(label, s);
        return s;
    };
    auto* address = line("Host address:", "address", "lan",
                         "lan (find a host on the local network by broadcast), the host's join code "
                         "(XXXXXX-XXXXXX-XXXXXX-XXXXXX, new for every game), or a local-network IPv4/IPv6 address or name, "
                         "optionally :port");
    spin("UDP port:", "port", 1, 65535, 1106);
    auto* machines = spin("Machines:", "machines", 2, 8, 2);
    // Teams by FCDB index (the friendly the host sends to every machine); names when the game files load.
    auto game = loadGame(c.settings);
    auto team = [&](const char* label, const char* key, int fallback) -> QWidget* {
        int cur = QString::fromStdString(networkSetting(c.settings, key, std::to_string(fallback))).toInt();
        if (!game) return spin(label, key, 0, 9999, fallback);
        auto* cb = new QComboBox;
        for (std::size_t i = 0; i < game->data.db.teams.size(); ++i)
            cb->addItem(QString("%1 (%2)").arg(q(game->data.teamName(i))).arg(i), int(i));
        cb->setCurrentIndex(std::max(0, cb->findData(cur)));
        QObject::connect(cb, &QComboBox::currentIndexChanged, cb,
                         [set, key, cb](int) { set(key, QString::number(cb->currentData().toInt())); });
        form->addRow(label, cb);
        return cb;
    };
    auto* home = team("Home team:", "home", 110);
    auto* away = team("Away team:", "away", 69);
    line("Sides of this machine:", "sides", "host h, client a",
         "Comma-separated sides of this machine's controllers in device order (keyboard first, then gamepads): h or a");
    line("Machine name:", "name", "Machine Name", "Shown to the other machines");
    auto enable = [=] {
        auto m = mode->currentData().toString();
        address->setEnabled(m == "join");
        for (auto* w : {static_cast<QWidget*>(machines), home, away}) w->setEnabled(m == "host");
    };
    QObject::connect(mode, &QComboBox::currentIndexChanged, mode, [set, mode, enable](int) {
        set("mode", mode->currentData().toString());
        enable();
    });
    enable();
    auto* start = new QPushButton(QIcon::fromTheme("network-connect"), "Start network match");
    start->setToolTip("Launches the game straight into a network friendly (host: waits until every machine joined)");
    QObject::connect(start, &QPushButton::clicked, start, [&c] { c.playNetwork(); });
    auto* row = new QHBoxLayout;
    row->addWidget(start);
    row->addStretch();
    v->addLayout(row);
    auto* note = new QLabel(
        "Network play is a lockstep friendly over UDP (LAN broadcast discovery or a direct address, IPv4 or IPv6; "
        "port 1106 is the original IPX socket number). Every machine needs the same game files. The host starts the "
        "match once all machines have joined; options come from the host. The game's menus also offer friendlies, "
        "seasons, Golden Goal, Training drills and local multiplayer (several keyboards/gamepads per side).");
    note->setWordWrap(true);
    v->addWidget(note);
    v->addStretch();
    return scrollPage(page);
}

// ---- Saves ------------------------------------------------------------------------------------

namespace {

std::string lower(std::string s) {
    std::ranges::transform(s, s.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
    return s;
}

// Original USER files whose format the game keeps unchanged in <dataDir>/user (gameplay/save.hpp).
bool isUserFileName(const std::string& lowerName) {
    static const std::regex re(
        R"(default\.sav|xfer\.db|tmmng\.db|custom\.db|cusplyr\.db|replay\d\d\.sav|mltset\.dat|mltdir\.dat)");
    return std::regex_match(lowerName, re);
}

// The game's files under a data dir (or a backup of it), relative: options.sav, saves/game%04d.f99s, user/...
std::vector<fs::path> gameFiles(const fs::path& dir) {
    std::vector<fs::path> out;
    std::error_code ec;
    if (fs::is_regular_file(dir / "options.sav", ec)) out.emplace_back("options.sav");
    for (const char* sub : {"saves", "user"})
        if (fs::is_directory(dir / sub, ec))
            for (auto& e : fs::directory_iterator(dir / sub, ec)) {
                auto n = e.path().filename().string();
                if (e.is_regular_file() && (sub[0] == 's' ? n.ends_with(".f99s") : isUserFileName(n)))
                    out.push_back(fs::path(sub) / n);
            }
    std::ranges::sort(out);
    return out;
}

// Copies the game's files of `from` into `to`. Never modifies `from`.
int copyGameFiles(const fs::path& from, const fs::path& to) {
    int n = 0;
    for (auto& rel : gameFiles(from)) {
        fs::create_directories((to / rel).parent_path());
        fs::copy_file(from / rel, to / rel, fs::copy_options::overwrite_existing);
        ++n;
    }
    return n;
}

std::vector<std::uint8_t> readBytes(const fs::path& f) {
    std::ifstream in(f, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read");
    return {std::istreambuf_iterator<char>(in), {}};
}

struct ImportResult {
    int files = 0;
    QStringList errors;
};

// An original USER folder into the game's data dir. options.sav goes through the Options_load port
// (0x43B0E8), game%04d.sav through the save loader port (0x43A744, needs the game files) into the native
// slot of the same number; highlights, default teams and team-management tables keep their format and are
// copied. The originals are only read.
ImportResult importOriginal(const fs::path& src, const fs::path& dataDir, const config::Settings& s) {
    ImportResult r;
    static const std::regex gameSave(R"(game(\d{4})\.sav)");
    std::optional<gameplay::Game> game;
    std::vector<fs::directory_entry> entries{fs::directory_iterator(src), fs::directory_iterator{}};
    std::ranges::sort(entries);
    for (auto& e : entries) {
        if (!e.is_regular_file()) continue;
        auto name = lower(e.path().filename().string());
        std::smatch m;
        try {
            if (name == "options.sav") {
                fs::create_directories(dataDir);
                gameplay::saveOptions(gameplay::importOriginalOptions(e.path()), dataDir / "options.sav");
            } else if (isUserFileName(name)) {
                fs::create_directories(dataDir / "user");
                fs::copy_file(e.path(), dataDir / "user" / name, fs::copy_options::overwrite_existing);
            } else if (std::regex_match(name, m, gameSave)) {
                if (!game && !(game = loadGame(s)))
                    throw std::runtime_error("converting needs the game files (Game files page)");
                auto g = *game;
                gameplay::importOriginalSave(readBytes(e.path()), g);
                fs::create_directories(dataDir / "saves");
                gameplay::writeSave(dataDir / "saves" / ("game" + m[1].str() + ".f99s"), g,
                                    gameplay::competitionTitle(g));
            } else
                continue;
            ++r.files;
        } catch (const std::exception& ex) {
            r.errors << QString("%1: %2").arg(q(e.path().filename()), QString::fromUtf8(ex.what()));
        }
    }
    return r;
}

} // namespace

QWidget* makeSavesPage(Context& c) {
    auto* page = new QWidget;
    auto* v = new QVBoxLayout(page);
    v->addWidget(heading("Saves"));
    auto dataDir = c.paths.saves.parent_path();
    auto backups = dataDir / "save-backups";
    auto* info = new QLabel(
        QString("The game keeps its files in <tt>%1</tt>: <tt>saves/game####.f99s</tt> (saved games), "
                "<tt>options.sav</tt> and <tt>user/</tt> (highlights, default teams, edited teams and transfers, "
                "multiplayer settings). "
                "Backups go to <tt>%2</tt>. <i>Import</i> reads an original FIFA 99 <tt>USER</tt> folder: options and "
                "saved games are converted (saved games need the game files), the other files are copied; the "
                "originals are never changed.")
            .arg(q(dataDir).toHtmlEscaped(), q(backups).toHtmlEscaped()));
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

    auto refresh = [tree, restoreList, dataDir, backups] {
        tree->clear();
        for (auto& rel : gameFiles(dataDir)) {
            QFileInfo fi(q(dataDir / rel));
            tree->addTopLevelItem(new QTreeWidgetItem(
                {q(rel), QString("%1 bytes").arg(fi.size()), fi.lastModified().toString("yyyy-MM-dd HH:mm:ss")}));
        }
        for (int i = 0; i < 3; ++i) tree->resizeColumnToContents(i);
        restoreList->clear();
        std::vector<std::string> names;
        std::error_code ec;
        if (fs::is_directory(backups, ec))
            for (auto& e : fs::directory_iterator(backups, ec))
                if (e.is_directory()) names.push_back(e.path().filename().string());
        std::ranges::sort(names, std::greater{});
        for (auto& n : names) restoreList->addItem(q(n));
    };
    auto backupNow = [dataDir, backups]() -> int {
        if (gameFiles(dataDir).empty()) return 0;
        return copyGameFiles(dataDir, backups / QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss").toStdString());
    };
    refresh();

    QObject::connect(import, &QPushButton::clicked, page, [&c, page, refresh, backupNow, dataDir] {
        auto d = QFileDialog::getExistingDirectory(page, "Original FIFA 99 installation (or its USER folder)");
        if (d.isEmpty()) return;
        fs::path src = p(d);
        for (auto& e : fs::directory_iterator(src))
            if (e.is_directory() && lower(e.path().filename().string()) == "user") src = e.path();
        try {
            backupNow();
            auto r = importOriginal(src, dataDir, c.settings);
            c.status(QString("Imported %1 file(s) from %2").arg(r.files).arg(q(src)));
            if (!r.errors.isEmpty())
                QMessageBox::warning(page, "Some files were not imported", r.errors.join('\n'));
            else if (!r.files)
                QMessageBox::information(page, "No saves",
                                         "No FIFA 99 files (OPTIONS.SAV, GAME####.SAV, REPLAY##.SAV, DEFAULT.SAV, "
                                         "XFER/TMMNG/CUSTOM/CUSPLYR.DB, MLTSET/MLTDIR.DAT) were found in " +
                                             q(src));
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
    QObject::connect(
        restore, &QPushButton::clicked, page, [&c, page, restoreList, refresh, backupNow, backups, dataDir] {
            if (restoreList->currentText().isEmpty()) return;
            auto from = backups / restoreList->currentText().toStdString();
            if (QMessageBox::question(page, "Restore saves",
                                      "Replace the current saves with backup " + restoreList->currentText() +
                                          "?\nThe current saves are backed up first.") != QMessageBox::Yes)
                return;
            try {
                backupNow();
                int n = copyGameFiles(from, dataDir);
                c.status(QString("Restored %1 file(s)").arg(n));
            } catch (const std::exception& e) {
                QMessageBox::critical(page, "Restore failed", e.what());
            }
            refresh();
        });
    QObject::connect(open, &QPushButton::clicked, page, [dataDir] { openFolder(dataDir); });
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
