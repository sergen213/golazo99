#include "frontend_art.hpp"

#include "f99/bytes.hpp"
#include "f99/file.hpp"
#include "f99/formats/png.hpp"
#include "f99/gameplay/save.hpp"
#include "f99/log.hpp"
#include "f99/platform/paths.hpp"
#include "f99/ui/ui.hpp"

#include <algorithm>
#include <format>

namespace f99::app {
namespace {

// Round the two edges independently so adjoining sprites share a pixel boundary at 2160p.
int edge(int x) { return (9 * x + 1) / 2; }

struct Layer {
    std::string key;
    ui::Rect pixels;
};

Layer layerFor(const ui::Screen& screen, const ui::DrawCommand& command) {
    const auto& object = screen.name(command.object);
    if (const auto* image = std::get_if<ui::DrawImage>(&command.cmd)) {
        if (!image->file || image->owned) return {};
        for (const auto& entry : image->file->entries) {
            if (!entry.bitmap || &*entry.bitmap != image->bitmap) continue;
            const auto& d = image->dst;
            return {object + "-" + entry.tag,
                    {edge(d.x), edge(d.y), edge(d.x + d.w) - edge(d.x), edge(d.y + d.h) - edge(d.y)}};
        }
    } else if (std::holds_alternative<ui::DrawText>(command.cmd)) {
        // The text layers include their shadow and transparent margins, not just the LAY text box.
        if (object == "PRES") return {object, {2106, 2025, 603, 99}};
        if (object == "HELP" && screen.focus() >= 0)
            return {"HELP-" + screen.name(screen.focus()), {216, 1967, 828, 85}};
    }
    return {};
}

render::Image loadLayer(const std::filesystem::path& path, const Layer& layer) {
    if (!std::filesystem::is_regular_file(path) || std::filesystem::file_size(path) > 40 * 1024 * 1024)
        throw FormatError("missing or oversized PNG");
    const auto bytes = readFile(path);
    // Check IHDR before the decoder allocates a buffer using dimensions supplied by the pack.
    ByteReader header(bytes, 12);
    const auto& p = layer.pixels;
    if (p.w <= 0 || p.h <= 0 || p.w > 3840 || p.h > 2160 || header.fixedString(4) != "IHDR" ||
        header.u32be() != std::uint32_t(p.w) || header.u32be() != std::uint32_t(p.h))
        throw FormatError("unexpected PNG dimensions");
    auto png = formats::decodePng(bytes);
    return {png.width, png.height, std::move(png.rgba)};
}

bool fullScreen(const ui::Rect& r) {
    return r.x == 0 && r.y == 0 && r.w == ui::kVirtualWidth && r.h == ui::kVirtualHeight;
}

float virtualWidth(const render::Renderer& renderer, std::uint32_t width, std::uint32_t height) {
    return renderer.settings().aspect == render::Aspect::Pillarbox4x3 ? 640 : float(width) * 480 / float(height);
}

} // namespace

glm::vec4 ScenePhoto::menuRect(const render::Renderer& renderer, std::uint32_t width, std::uint32_t height) {
    // Match toVirtual's pixel boundaries in the renderer's height-480 coordinate system.
    if (!width || !height || renderer.settings().aspect == render::Aspect::Pillarbox4x3) return {0, 0, 640, 480};
    const auto fit = render::fit4x3(width, height);
    if (!fit.h) return {0, 0, 640, 480};
    const auto units = [height](float px) { return px * 480 / float(height); };
    return {320 + units(float(fit.x) - float(width) / 2), units(float(fit.y)), units(float(fit.w)), units(float(fit.h))};
}

void ScenePhoto::reset(render::Renderer& renderer) {
    if (texture_) renderer.destroyTexture(texture_);
    texture_ = 0;
    source_.reset();
}

bool ScenePhoto::draw(render::Renderer& renderer, render::SpriteBatch& batch, std::vector<ui::DrawCommand>& commands,
                      std::uint32_t width, std::uint32_t height) {
    const auto* image = commands.empty() ? nullptr : std::get_if<ui::DrawImage>(&commands.front().cmd);
    // Video and palette edits own mutable copies. Only a complete, unmodified disc bitmap qualifies.
    if (!image || !image->file || image->owned || !fullScreen(image->src) || !fullScreen(image->dst) ||
        image->bitmap->width != ui::kVirtualWidth || image->bitmap->height != ui::kVirtualHeight ||
        renderer.settings().mode != render::PresentMode::Enhanced || !width || !height) {
        reset(renderer);
        return false;
    }
    const auto menu = menuRect(renderer, width, height);
    const bool tall = menu.w < 480;
    if (source_.get() != image->bitmap || tall_ != tall) {
        reset(renderer);
        // Retain the owning file, including on a miss: a subsequent screen can reuse a freed bitmap's address.
        source_ = std::shared_ptr<const formats::FshBitmap>(image->file, image->bitmap);
        tall_ = tall;
        for (std::size_t i = 3; i < source_->rgba.size(); i += 4)
            if (source_->rgba[i] != 255) return false;
        const auto root = platform::bundledDir("ui");
        if (root.empty()) return false;
        const Layer layer{std::format("{:016X}{}", ui::bitmapHash(*source_), tall ? "-TALL" : ""),
                          tall ? ui::Rect{0, 0, 720, 1280} : ui::Rect{0, 0, 3840, 1080}};
        render::Image photo;
        try {
            photo = loadLayer(root / "SCENES" / (layer.key + ".png"), layer);
        } catch (const std::runtime_error& e) {
            log::warn("UI pack SCENES/{}: {}; using standard background", layer.key, e.what());
            return false;
        }
        texture_ = renderer.createTexture(photo, render::Wrap::Clamp);
    }
    if (!texture_) return false;

    // The centre always maps exactly to the controls, including odd-sized windows. Crop each margin
    // from the inner edge; only the painted extensions expand beyond 32:9 or 9:16.
    const float view = virtualWidth(renderer, width, height);
    const float origin = tall ? 0 : 320 - view / 2;
    const float first = tall ? menu.y : menu.x, size = tall ? menu.w : menu.z;
    const float before = first - origin, after = (tall ? 480 : view) - before - size;
    const float margin = tall ? 370.0f / 1280 : 1200.0f / 3840;
    const float uvPerUnit = (1 - 2 * margin) / size;
    auto strip = [&](float start, float length, float lo, float hi) {
        if (length <= 0) return;
        if (tall) batch.draw(texture_, {menu.x, start, menu.z, length}, {0, lo, 1, hi});
        else batch.draw(texture_, {start, menu.y, length, menu.w}, {lo, 0, hi, 1});
    };
    strip(origin, before, std::max(0.0f, margin - before * uvPerUnit), margin);
    strip(first, size, margin, 1 - margin);
    strip(first + size, after, 1 - margin, std::min(1.0f, 1 - margin + after * uvPerUnit));
    commands.erase(commands.begin());
    return true;
}

std::optional<glm::vec4> FrontEndArt::draw(render::Renderer& renderer, render::SpriteBatch& batch, ui::FrontEnd& fe,
                                           std::uint32_t width, std::uint32_t height) {
    if (!fe.hasScreen() || !width || !height) return {};
    auto* base = fe.below();
    auto& screen = base ? *base : fe.screen();
    const auto& name = screen.ref().name;
    if (name != screen_) {
        std::vector<render::TextureId> ids;
        ids.reserve(textures_.size());
        for (const auto& [_, id] : textures_) ids.push_back(id);
        renderer.releaseResources(ids, {});
        textures_.clear();
        screen_ = name;
        directory_.clear();
        overrides_.clear();
        if (name == "LEGALSCR" || name == "TITLE" || name == "MATCHSEL") {
            if (auto root = platform::bundledDir("ui"); !root.empty()) directory_ = root / name;
            auto dir = gameplay::dataDir() / "ui" / name;
            std::error_code ec;
            if (std::filesystem::is_directory(dir, ec)) overrides_ = std::move(dir);
        }
    }
    if ((directory_.empty() && overrides_.empty()) || fe.resources().language() != ui::Language::English) return {};
    const auto commands = screen.draw();
    if (commands.empty()) return {};

    auto drawLayer = [&](const Layer& layer, glm::vec4 dst, glm::vec4 uv = {0, 0, 1, 1}) {
        auto [it, inserted] = textures_.try_emplace(layer.key);
        if (inserted) {
            render::Image image;
            try {
                if (layer.key.empty() ||
                    layer.key.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-") != std::string::npos)
                    throw FormatError("unknown UI layer");
                const auto file = layer.key + ".png";
                if (!overrides_.empty()) {
                    std::error_code ec;
                    const auto path = overrides_ / file;
                    if (std::filesystem::is_regular_file(path, ec)) {
                        try {
                            image = loadLayer(path, layer);
                        } catch (const std::runtime_error& e) {
                            log::warn("Ignoring UI override {}/{}: {}", name, layer.key, e.what());
                        }
                    }
                }
                if (image.rgba.empty()) {
                    if (directory_.empty()) throw FormatError("missing bundled artwork");
                    image = loadLayer(directory_ / file, layer);
                }
            } catch (const std::runtime_error& e) {
                log::warn("UI pack {}/{}: {}; using standard menu", name, layer.key, e.what());
                directory_.clear();
                overrides_.clear();
                batch.clear();
                return false;
            }
            it->second = renderer.createTexture(image, render::Wrap::Clamp);
        }
        batch.draw(it->second, dst, uv);
        return true;
    };

    const auto menu = ScenePhoto::menuRect(renderer, width, height);
    const float viewWidth = virtualWidth(renderer, width, height);
    const float viewX = 320 - viewWidth / 2;
    const bool legal = name == "LEGALSCR";
    glm::vec4 core = menu;
    if (legal) {
        const float w = std::min(viewWidth, 3840 / 4.5f), h = w * 9 / 16;
        core = {320 - w / 2, 240 - h / 2, w, h};
    }

    // Crop from the edge touching the core. Only the extensions stretch beyond the painted area.
    if (core.z < viewWidth) {
        const ui::Rect side{0, 0, legal ? 1920 : 2400, 2160};
        const float span = float(side.w) / 4.5f;
        const float left = core.x - viewX, right = viewWidth - core.z - left;
        if (!drawLayer({"EXT-LEFT", side}, {viewX, 0, left, 480}, {1 - std::min(left / span, 1.0f), 0, 1, 1}) ||
            !drawLayer({"EXT-RIGHT", side}, {core.x + core.z, 0, right, 480}, {0, 0, std::min(right / span, 1.0f), 1}))
            return {};
    } else if (core.w < 480) {
        const ui::Rect end{0, 0, legal ? 1920 : 1440, legal ? 1167 : 740};
        const float span = core.z * float(end.h) / float(end.w);
        const float top = core.y, bottom = 480 - core.w - top;
        if (!drawLayer({"EXT-TOP", end}, {viewX, 0, viewWidth, top}, {0, 1 - std::min(top / span, 1.0f), 1, 1}) ||
            !drawLayer({"EXT-BOTTOM", end}, {viewX, core.y + core.w, viewWidth, bottom},
                       {0, 0, 1, std::min(bottom / span, 1.0f)}))
            return {};
    }

    for (const auto& command : commands) {
        auto layer = layerFor(screen, command);
        auto& p = layer.pixels;
        if (legal) p = {0, 0, 3840, 2160};
        const auto dst = legal ? core
                               : glm::vec4{core.x + p.x / 2880.0f * core.z, core.y + p.y / 2160.0f * core.w,
                                           p.w / 2880.0f * core.z, p.h / 2160.0f * core.w};
        if (!drawLayer(layer, dst)) return {};
    }
    return menu;
}

} // namespace f99::app
