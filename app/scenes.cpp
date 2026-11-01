#include "scenes.hpp"

#include "f99/file.hpp"
#include "f99/formats/big.hpp"
#include "f99/formats/fsh.hpp"
#include "f99/formats/refpack.hpp"

#include <stdexcept>
#include <string>

namespace f99::app {

using namespace f99::render;

Image loadFsh(std::span<const std::uint8_t> data, std::string_view tag) {
    auto fsh = formats::FshFile::parse(data);
    for (const auto& e : fsh.entries)
        if (e.bitmap && (tag.empty() || e.tag == tag)) return {e.bitmap->width, e.bitmap->height, e.bitmap->rgba};
    throw std::runtime_error("FSH has no matching bitmap");
}

Image loadTitleScreen(const std::filesystem::path& gameDir) {
    auto big = readFile(findCaseInsensitive(gameDir, "DATA/FEART/TITLE/TITLE.BIG"));
    auto dir = formats::BigArchive::parse(big);
    const formats::BigEntry* e = dir.find("titlscrn.fsh");
    if (!e) throw std::runtime_error("TITLE.BIG: titlscrn.fsh missing");
    return loadFsh(formats::refpack::decompressIfNeeded(formats::BigArchive::payload(big, *e)));
}

Image loadPitchTexture(const std::filesystem::path& gameDir, std::string_view variant) {
    return loadFsh(readFile(findCaseInsensitive(gameDir, "DATA/STADIUM/PITCH_" + std::string(variant) + ".FSH")), "gras");
}

// Horizontal quad at height y spanning +-hx, +-hz, counter-clockwise seen from above.
static MeshData groundQuad(float hx, float hz, float y, float tile, std::uint32_t rgba) {
    auto v = [&](float x, float z) { return Vertex{{x, y, z}, {0, 1, 0}, {x / tile, z / tile}, rgba}; };
    return {{v(-hx, -hz), v(-hx, hz), v(hx, hz), v(hx, -hz)}, {0, 1, 2, 0, 2, 3}, {}};
}

Scene buildScene(std::string_view name, Renderer& r, const std::filesystem::path& gameDir, std::string_view pitchVariant) {
    Scene s;
    TextureId title = r.createTexture(loadTitleScreen(gameDir), Wrap::Clamp, "feart/title/titlscrn");
    if (name == "ui") {
        s.ui.draw(title, {0, 0, SpriteBatch::kWidth, SpriteBatch::kHeight});
        return s;
    }
    if (name != "pitch") throw std::invalid_argument("unknown scene '" + std::string(name) + "' (pitch, ui)");

    TextureId grass = r.createTexture(loadPitchTexture(gameDir, pitchVariant), Wrap::Repeat, "stadium/pitch_" + std::string(pitchVariant));
    // Run-off area around the field: same grass, darkened, a hair below to avoid z-fighting.
    MeshId runoff = r.createMesh(groundQuad(kPitchLength / 2 + 10, kPitchWidth / 2 + 8, -0.02f, kGrassTileMetres, packRgba(170, 170, 170)), "runoff");
    MeshId pitch = r.createMesh(groundQuad(kPitchLength / 2, kPitchWidth / 2, 0.0f, kGrassTileMetres, 0xFFFFFFFFu), "pitch");
    s.draws.push_back({runoff, {grass}, glm::mat4(1.0f)});
    s.draws.push_back({pitch, {grass}, glm::mat4(1.0f)});

    // Broadcast camera: main stand at the halfway line, high and looking across the field.
    // Vertical FOV is fixed, so a widescreen output shows more touchline (Hor+).
    s.camera.eye = {0, 30, -(kPitchWidth / 2 + 42)};
    s.camera.target = {0, 0, -4};
    s.camera.verticalFovDeg = 38.0f;
    s.camera.nearZ = 1.0f;
    s.camera.farZ = 500.0f;
    s.clearColor = {0.04f, 0.06f, 0.12f, 1.0f};
    s.ui.draw(title, {12, 12, 160, 120}); // 2D overlay through the sprite batch
    return s;
}

} // namespace f99::app
