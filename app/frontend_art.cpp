#include "frontend_art.hpp"

#include "f99/bytes.hpp"
#include "f99/file.hpp"
#include "f99/formats/png.hpp"
#include "f99/gameplay/save.hpp"
#include "f99/log.hpp"
#include "f99/platform/paths.hpp"

#include <algorithm>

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

} // namespace

bool FrontEndArt::draw(render::Renderer& renderer, render::SpriteBatch& batch, ui::FrontEnd& fe, float aspect) {
    if (!fe.hasScreen()) return false;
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
    if ((directory_.empty() && overrides_.empty()) || fe.resources().language() != ui::Language::English) return false;

    for (const auto& command : screen.draw()) {
        auto layer = layerFor(screen, command);
        auto& p = layer.pixels;
        if (name == "LEGALSCR") p = {0, 0, 3840, 2160};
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
        if (name == "LEGALSCR") {
            const float w = 480 * std::min(aspect, 16.0f / 9), h = w * 9 / 16;
            batch.draw(it->second, {320 - w / 2, 240 - h / 2, w, h});
        } else {
            batch.draw(it->second, {p.x / 4.5f, p.y / 4.5f, p.w / 4.5f, p.h / 4.5f});
        }
    }
    return !batch.runs().empty();
}

} // namespace f99::app
