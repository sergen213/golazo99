// Models page: which model each replaceable model uses ([graphics] referee_model): FIFA 99's or a model pack, importing
// rigged glTF models as packs, with a software 3D viewer of the choice as a match draws it. docs/MODELS.md.
#include "mainwindow.hpp"

#include "f99/presentation/model_pack.hpp"
#include "f99/presentation/model_preview.hpp"

#include <QComboBox>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QUrl>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <cmath>
#include <filesystem>
#include <functional>
#include <utility>
#include <limits>

namespace f99::launcher {

namespace {

namespace fs = std::filesystem;
using presentation::PreviewPart;

// Z-buffered, textured, lambert-lit triangles into a QImage: drag turns the model, the wheel zooms.
class ModelView : public QWidget {
  public:
    ModelView() {
        setMinimumSize(320, 420);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }
    std::function<void()> firstShown; // loads the model when the page is first opened, not at launcher start
    void show(std::vector<PreviewPart> parts, QString message = {}) {
        parts_ = std::move(parts), message_ = std::move(message);
        lo_ = glm::vec3(std::numeric_limits<float>::max()), hi_ = -lo_;
        for (const auto& p : parts_)
            for (const auto& v : p.vertices) lo_ = glm::min(lo_, v.pos), hi_ = glm::max(hi_, v.pos);
        update();
    }

  protected:
    void showEvent(QShowEvent*) override {
        if (firstShown) std::exchange(firstShown, nullptr)();
    }
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.fillRect(rect(), palette().window());
        if (parts_.empty()) {
            painter.drawText(rect().adjusted(16, 16, -16, -16), Qt::AlignCenter | Qt::TextWordWrap, message_);
            return;
        }
        const qreal dpr = devicePixelRatioF();
        const int w = std::max(1, int(width() * dpr)), h = std::max(1, int(height() * dpr));
        QImage img(w, h, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        std::vector<float> depth(std::size_t(w) * h, std::numeric_limits<float>::max());
        // Orthographic view of the bounding box, turned about the vertical axis through its centre.
        const glm::vec3 c = (lo_ + hi_) * 0.5f;
        const float size = std::max(hi_.y - lo_.y, std::max(hi_.x - lo_.x, hi_.z - lo_.z)) * 1.1f / zoom_;
        if (!(size > 0) || !std::isfinite(size)) return;
        const float px = float(std::min(w, h)) / size, cy = std::cos(pitch_), sy = std::sin(pitch_);
        const float ca = std::cos(yaw_), sa = std::sin(yaw_);
        auto turn = [&](glm::vec3 p) {
            p = {ca * p.x + sa * p.z, p.y, -sa * p.x + ca * p.z};
            return glm::vec3(p.x, cy * p.y - sy * p.z, sy * p.y + cy * p.z);
        };
        const glm::vec3 light = glm::normalize(glm::vec3(0.4f, 0.7f, 0.6f));
        for (const auto& part : parts_) {
            std::vector<glm::vec3> s(part.vertices.size());
            std::vector<float> shade(part.vertices.size());
            for (std::size_t i = 0; i < s.size(); ++i) {
                const glm::vec3 v = turn(part.vertices[i].pos - c), n = turn(part.vertices[i].normal);
                s[i] = {w * 0.5f + v.x * px, h * 0.5f - v.y * px, -v.z};
                shade[i] = 0.35f + 0.65f * std::max(0.0f, glm::dot(n, light));
            }
            const auto& tex = part.texture;
            for (std::size_t t = 0; t + 2 < part.indices.size(); t += 3) {
                const std::uint32_t i0 = part.indices[t], i1 = part.indices[t + 1], i2 = part.indices[t + 2];
                const glm::vec3 a = s[i0], b = s[i1], d = s[i2];
                const float area = (b.x - a.x) * (d.y - a.y) - (b.y - a.y) * (d.x - a.x);
                if (std::abs(area) < 1e-6f) continue;
                const int x0 = std::max(0, int(std::floor(std::min({a.x, b.x, d.x})))), x1 = std::min(w - 1, int(std::ceil(std::max({a.x, b.x, d.x}))));
                const int y0 = std::max(0, int(std::floor(std::min({a.y, b.y, d.y})))), y1 = std::min(h - 1, int(std::ceil(std::max({a.y, b.y, d.y}))));
                const glm::vec2 u0 = part.vertices[i0].uv, u1 = part.vertices[i1].uv, u2 = part.vertices[i2].uv;
                for (int y = y0; y <= y1; ++y) {
                    auto* row = reinterpret_cast<QRgb*>(img.scanLine(y));
                    for (int x = x0; x <= x1; ++x) {
                        const float fx = float(x) + 0.5f, fy = float(y) + 0.5f;
                        const float l1 = ((d.x - a.x) * (fy - a.y) - (d.y - a.y) * (fx - a.x)) / -area;
                        const float l2 = ((b.x - a.x) * (fy - a.y) - (b.y - a.y) * (fx - a.x)) / area;
                        const float l0 = 1 - l1 - l2;
                        if (l0 < 0 || l1 < 0 || l2 < 0) continue;
                        const float z = l0 * a.z + l1 * b.z + l2 * d.z;
                        float& zb = depth[std::size_t(y) * w + x];
                        if (z >= zb) continue;
                        std::uint8_t r = 128, g = 128, bl = 128;
                        if (!tex.rgba.empty()) {
                            const glm::vec2 uv = l0 * u0 + l1 * u1 + l2 * u2;
                            if (!std::isfinite(uv.x) || !std::isfinite(uv.y)) continue;
                            const auto tx = std::uint32_t((uv.x - std::floor(uv.x)) * float(tex.width)) % tex.width;
                            const auto ty = std::uint32_t((uv.y - std::floor(uv.y)) * float(tex.height)) % tex.height;
                            const std::uint8_t* px4 = &tex.rgba[(std::size_t(ty) * tex.width + tx) * 4];
                            if (px4[3] < 128) continue; // alpha test, as the match's kAlphaTest cutouts
                            r = px4[0], g = px4[1], bl = px4[2];
                        } else if (tex.width) {
                            r = g = bl = 0;
                        }
                        zb = z;
                        const float k = l0 * shade[i0] + l1 * shade[i1] + l2 * shade[i2];
                        row[x] = qRgb(int(r * k), int(g * k), int(bl * k));
                    }
                }
            }
        }
        img.setDevicePixelRatio(dpr);
        painter.drawImage(0, 0, img);
        painter.drawText(rect().adjusted(8, 8, -8, -8), Qt::AlignBottom | Qt::AlignHCenter, "Drag to turn, wheel to zoom");
    }
    void mousePressEvent(QMouseEvent* e) override { last_ = e->position(); }
    void mouseMoveEvent(QMouseEvent* e) override {
        const QPointF d = e->position() - last_;
        last_ = e->position();
        yaw_ += float(d.x()) * 0.01f;
        pitch_ = std::clamp(pitch_ + float(d.y()) * 0.01f, -1.2f, 1.2f);
        update();
    }
    void wheelEvent(QWheelEvent* e) override {
        zoom_ = std::clamp(zoom_ * (e->angleDelta().y() > 0 ? 1.15f : 1 / 1.15f), 0.5f, 6.0f);
        update();
    }

  private:
    std::vector<PreviewPart> parts_;
    QString message_;
    glm::vec3 lo_{0.0f}, hi_{0.0f};
    float yaw_ = 0.5f, pitch_ = 0.1f, zoom_ = 1.0f;
    QPointF last_;
};

// Copies a model into userModelDir()/<id>/ as a model pack (docs/MODELS.md) and returns its id. A model.ini brings its
// whole folder; a .glb/.gltf gets one written: its buffers copied, each material's base colour as mat<N>.png (any image
// format Qt reads; colour-only materials as a flat swatch), the FIFA 99 joints guessed from the bone names. `note` gets
// what the user must fix, if anything.
} // namespace

std::string importModel(const fs::path& src, QString& note) {
    const fs::path root = presentation::userModelDir();
    fs::create_directories(root);
    const bool pack = src.filename() == "model.ini";
    std::string base;
    for (char ch : (pack ? src.parent_path().filename() : src.stem()).string())
        base += std::isalnum(static_cast<unsigned char>(ch)) ? char(std::tolower(static_cast<unsigned char>(ch))) : '-';
    if (base.empty() || base == "fifa99") base = "model";
    std::string id = base;
    for (int n = 2; fs::exists(root / id); ++n) id = base + "-" + std::to_string(n);
    const fs::path dir = root / id;
    if (pack) {
        fs::copy(src.parent_path(), dir, fs::copy_options::recursive);
        return id;
    }
    fs::create_directories(dir);
    try {
        QFile f(QString::fromStdString(src.string()));
        if (!f.open(QIODevice::ReadOnly)) throw std::runtime_error("cannot read " + src.string());
        const QByteArray bytes = f.readAll();
        QByteArray json = bytes, bin;
        const bool glb = bytes.startsWith("glTF");
        if (glb) {
            json.clear();
            for (qsizetype o = 12; o + 8 <= bytes.size();) {
                quint32 len, type;
                std::memcpy(&len, bytes.constData() + o, 4), std::memcpy(&type, bytes.constData() + o + 4, 4);
                if (type == 0x4E4F534A) json = bytes.mid(o + 8, len);
                else if (type == 0x004E4942) bin = bytes.mid(o + 8, len);
                o += 8 + ((qsizetype(len) + 3) & ~qsizetype(3));
            }
        }
        const QJsonObject j = QJsonDocument::fromJson(json).object();
        const std::string model = glb ? "model.glb" : "model.gltf";
        fs::copy_file(src, dir / model);
        // Buffers: copied next to the model under their relative names; kept in memory for embedded images.
        std::vector<QByteArray> buffers;
        auto uriBytes = [&](const QString& uri) {
            if (uri.startsWith("data:")) return QByteArray::fromBase64(uri.mid(uri.indexOf(',') + 1).toLatin1());
            const fs::path rel = fs::path(QUrl::fromPercentEncoding(uri.toUtf8()).toStdString()).lexically_normal();
            if (rel.is_absolute() || rel.string().starts_with("..")) throw std::runtime_error("file outside the model's folder: " + rel.string());
            QFile in(QString::fromStdString((src.parent_path() / rel).string()));
            if (!in.open(QIODevice::ReadOnly)) throw std::runtime_error("cannot read " + (src.parent_path() / rel).string());
            return in.readAll();
        };
        for (const auto b : j["buffers"].toArray()) {
            const QString uri = b.toObject()["uri"].toString();
            if (uri.isEmpty()) { buffers.push_back(bin); continue; }
            buffers.push_back(uriBytes(uri));
            if (!uri.startsWith("data:")) {
                const fs::path rel = fs::path(QUrl::fromPercentEncoding(uri.toUtf8()).toStdString()).lexically_normal();
                fs::create_directories((dir / rel).parent_path());
                fs::copy_file(src.parent_path() / rel, dir / rel, fs::copy_options::overwrite_existing);
            }
        }
        QStringList textures;
        const QJsonArray materials = j["materials"].toArray();
        for (qsizetype m = 0; m < materials.size(); ++m) {
            const QJsonObject pbr = materials[m].toObject()["pbrMetallicRoughness"].toObject();
            QImage img;
            if (pbr.contains("baseColorTexture")) {
                const auto entry = [](const QJsonArray& array, int index) {
                    if (index < 0 || index >= array.size()) throw std::runtime_error("glTF: invalid base colour texture reference");
                    return array[index].toObject();
                };
                const auto texture = entry(j["textures"].toArray(), pbr["baseColorTexture"].toObject()["index"].toInt(-1));
                const auto image = entry(j["images"].toArray(), texture["source"].toInt(-1));
                QByteArray data;
                if (image.contains("uri")) data = uriBytes(image["uri"].toString());
                else {
                    const auto view = entry(j["bufferViews"].toArray(), image["bufferView"].toInt(-1));
                    const auto index = view["buffer"].toInt(-1);
                    const auto buffer = entry(j["buffers"].toArray(), index);
                    const auto offset = view.contains("byteOffset") ? view["byteOffset"].toInteger(-1) : 0;
                    const auto length = view["byteLength"].toInteger();
                    const auto& imageBuffer = buffers.at(std::size_t(index));
                    const auto limit = buffer["byteLength"].toInteger();
                    if (offset < 0 || length <= 0 || limit > imageBuffer.size() || offset > limit || length > limit - offset)
                        throw std::runtime_error("glTF: base colour image outside its buffer");
                    data = imageBuffer.mid(offset, length);
                }
                img = QImage::fromData(data);
                if (img.isNull()) note += QString("Material %1: its image could not be read (KTX2/Basis is not supported).\n").arg(m);
            }
            const QJsonArray f = pbr["baseColorFactor"].toArray();
            const QColor tint = f.size() == 4 ? QColor::fromRgbF(float(f[0].toDouble()), float(f[1].toDouble()), float(f[2].toDouble()), float(f[3].toDouble())) : QColor(Qt::white);
            if (img.isNull()) img = QImage(4, 4, QImage::Format_RGBA8888), img.fill(tint);
            else if (tint != QColor(Qt::white)) { // the factor multiplies the texture
                img = img.convertToFormat(QImage::Format_RGBA8888);
                for (int y = 0; y < img.height(); ++y) {
                    auto* px = img.scanLine(y);
                    for (int x = 0; x < img.width() * 4; x += 4)
                        px[x] = uchar(px[x] * tint.redF()), px[x + 1] = uchar(px[x + 1] * tint.greenF()), px[x + 2] = uchar(px[x + 2] * tint.blueF()), px[x + 3] = uchar(px[x + 3] * tint.alphaF());
                }
            }
            const QString name = QString("mat%1.png").arg(m);
            img.convertToFormat(QImage::Format_RGBA8888).save(QString::fromStdString((dir / name.toStdString()).string()));
            textures << name;
        }

        const presentation::RiggedModel rig = presentation::loadGltf(dir / model);
        const presentation::JointMap joints = presentation::guessJoints(rig);
        QString ini = QString("; Golazo99 model pack (docs/MODELS.md), imported from %1\n[model]\nname = %2\nslot = referee\nsource = %3\n")
                          .arg(QString::fromStdString(src.filename().string()), QString::fromStdString(src.stem().string()), QString::fromStdString(model));
        if (!textures.isEmpty()) ini += "textures = " + textures.join(' ') + "\n";
        ini += "\n[joints] ; FIFA 99 joint = bone of the model; guessed from the bone names, check them\n";
        QStringList missing;
        for (std::size_t k = 1; k < presentation::kRigJoints; ++k) {
            const QString joint = QString::fromUtf8(formats::PlayerRig::kNames[k].data(), qsizetype(formats::PlayerRig::kNames[k].size()));
            ini += joint + " = " + (joints[k] >= 0 ? QString::fromStdString(rig.bones[std::size_t(joints[k])].name) : QString()) + "\n";
            if (joints[k] < 0 && presentation::jointRequired(k)) missing << joint;
        }
        QFile out(QString::fromStdString((dir / "model.ini").string()));
        if (!out.open(QIODevice::WriteOnly) || out.write(ini.toUtf8()) < 0) throw std::runtime_error("cannot write " + (dir / "model.ini").string());
        if (!missing.isEmpty()) {
            QStringList bones;
            for (const auto& b : rig.bones) bones << QString::fromStdString(b.name);
            note += QString("No bone was found for %1. Name them in the [joints] section of %2.\nThe model's bones: %3\n")
                        .arg(missing.join(", "), QString::fromStdString((dir / "model.ini").string()), bones.join(", "));
        }
    } catch (...) {
        std::error_code ec;
        fs::remove_all(dir, ec);
        throw;
    }
    return id;
}

QWidget* makeModelsPage(Context& c) {
    auto* page = new QWidget;
    auto* v = new QVBoxLayout(page);
    v->addWidget(new QLabel("<h2>Models</h2>"));
    auto* intro = new QLabel("Replace models of the match with any rigged model: one made in a 3D tool and exported as glTF "
                             "(.glb/.gltf), or one from another game. The FIFA 99 animations drive it. The viewer shows the "
                             "choice as a match draws it, in the standing pose the players are rounded in.");
    intro->setWordWrap(true);
    v->addWidget(intro);
    auto* row = new QHBoxLayout;
    v->addLayout(row, 1);

    auto* box = new QGroupBox("Referee");
    auto* bv = new QVBoxLayout(box);
    auto* list = new QListWidget;
    bv->addWidget(list, 1);
    auto* buttons = new QHBoxLayout;
    auto* importButton = new QPushButton("Import model...");
    auto* removeButton = new QPushButton("Remove");
    buttons->addWidget(importButton);
    buttons->addWidget(removeButton);
    bv->addLayout(buttons);
    auto* kit = new QComboBox;
    auto* kitRow = new QFormLayout;
    kitRow->addRow("Variant in the viewer:", kit);
    bv->addLayout(kitRow);
    auto* note = new QLabel("In a match a model with kit variants wears the one that differs most from both teams' shirts.");
    note->setWordWrap(true);
    bv->addWidget(note);
    row->addWidget(box);

    auto* view = new ModelView;
    row->addWidget(view, 1);

    // The list: FIFA 99's model, then the packs (item data: pack id, "" for FIFA 99; tooltip: its folder).
    auto fill = [&c, list, removeButton] {
        QSignalBlocker block(list);
        list->clear();
        auto* item = new QListWidgetItem("FIFA 99 (original)");
        item->setData(Qt::UserRole, QString());
        list->addItem(item);
        for (const auto& p : presentation::modelPacks("referee")) {
            item = new QListWidgetItem(QString::fromStdString(p.name) + (p.user ? "  (imported)" : ""));
            item->setData(Qt::UserRole, QString::fromStdString(p.id));
            item->setData(Qt::UserRole + 1, p.user);
            item->setToolTip(QString::fromStdString(p.dir.string()));
            list->addItem(item);
        }
        list->setCurrentRow(0);
        for (int i = 1; i < list->count(); ++i)
            if (list->item(i)->data(Qt::UserRole).toString().toStdString() == c.settings.graphics.refereeModel) list->setCurrentRow(i);
        removeButton->setEnabled(list->currentItem()->data(Qt::UserRole + 1).toBool());
    };
    fill();

    auto refresh = [&c, view, list, kit](bool keepVariant) {
        const auto data = std::ranges::find_if(c.settings.game.data, [](const fs::path& d) { return fs::is_directory(d); });
        if (data == c.settings.game.data.end()) {
            view->show({}, "Add your FIFA 99 game folder on the Game files page to see the models (an ISO or ZIP must be extracted first).");
            return;
        }
        fs::path dir;
        if (const QString id = list->currentItem() ? list->currentItem()->data(Qt::UserRole).toString() : QString(); !id.isEmpty())
            if (const auto p = presentation::findModelPack(id.toStdString())) dir = p->dir;
        try {
            const int chosen = keepVariant ? std::max(0, kit->currentIndex()) : 0;
            auto preview = presentation::refereePreview(presentation::GameData(*data), dir, std::size_t(chosen));
            QSignalBlocker block(kit);
            kit->clear();
            for (const auto& name : preview.variants) kit->addItem(QString::fromStdString(name));
            kit->setCurrentIndex(std::min(chosen, kit->count() - 1));
            kit->setEnabled(kit->count() > 0);
            view->show(std::move(preview.parts));
        } catch (const std::exception& e) {
            view->show({}, QString("The model could not be loaded: %1").arg(e.what()));
        }
    };
    QObject::connect(list, &QListWidget::currentRowChanged, page, [&c, list, removeButton, refresh](int row) {
        if (row < 0) return;
        const QString id = list->item(row)->data(Qt::UserRole).toString();
        c.settings.graphics.refereeModel = id.isEmpty() ? "fifa99" : id.toStdString();
        c.changed();
        removeButton->setEnabled(list->item(row)->data(Qt::UserRole + 1).toBool());
        refresh(false);
    });
    QObject::connect(kit, &QComboBox::currentIndexChanged, page, [refresh](int) { refresh(true); });
    QObject::connect(importButton, &QPushButton::clicked, page, [&c, page, fill, refresh] {
        const QString f = QFileDialog::getOpenFileName(page, "Rigged model", {}, "Rigged models (*.glb *.gltf model.ini)");
        if (f.isEmpty()) return;
        QString warn;
        try {
            const std::string id = importModel(f.toStdString(), warn);
            c.settings.graphics.refereeModel = id;
            c.changed();
            fill(); // selects the new pack
            refresh(false);
            if (!warn.isEmpty()) QMessageBox::warning(page, "Import model", warn);
        } catch (const std::exception& e) {
            QMessageBox::warning(page, "Import model", QString("The model could not be imported: %1").arg(e.what()));
        }
    });
    QObject::connect(removeButton, &QPushButton::clicked, page, [&c, page, list, fill, refresh] {
        auto* item = list->currentItem();
        if (!item || !item->data(Qt::UserRole + 1).toBool()) return;
        const auto p = presentation::findModelPack(item->data(Qt::UserRole).toString().toStdString());
        if (!p || QMessageBox::question(page, "Remove model", QString("Delete the imported model \"%1\" (%2)?").arg(QString::fromStdString(p->name), QString::fromStdString(p->dir.string()))) != QMessageBox::Yes)
            return;
        std::error_code ec;
        fs::remove_all(p->dir, ec);
        c.settings.graphics.refereeModel = "fifa99";
        c.changed();
        fill();
        refresh(false);
    });
    view->firstShown = [refresh] { refresh(false); };
    return page;
}

} // namespace f99::launcher
