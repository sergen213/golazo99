#pragma once
// Demo scenes built from original FIFA 99 assets (used by the app and the asset tests).
#include "f99/renderer/renderer.hpp"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string_view>
#include <vector>

namespace f99::app {

// ponytail: provisional pitch size (common 105 x 68 m default) until the exe RE confirms the
// game's own pitch dimensions; the texture tile size is likewise a visual estimate.
inline constexpr float kPitchLength = 105.0f, kPitchWidth = 68.0f, kGrassTileMetres = 10.5f;

struct Scene {
    render::Camera camera;
    std::vector<render::DrawItem> draws;
    render::SpriteBatch ui;
    glm::vec4 clearColor{0, 0, 0, 1};
    [[nodiscard]] render::Frame frame() const { return {camera, draws, &ui, clearColor, {}, nullptr, {}, nullptr, {}}; }
};

// First decoded bitmap of an FSH file (optionally the entry with tag `tag`), as RGBA8.
render::Image loadFsh(std::span<const std::uint8_t> data, std::string_view tag = {});
// DATA/FEART/TITLE/TITLE.BIG -> titlscrn.fsh, the 640x480 title-screen background.
render::Image loadTitleScreen(const std::filesystem::path& gameDir);
// DATA/STADIUM/PITCH_<variant>.FSH grass texture (NM = 256x256 RGB565 with mips).
render::Image loadPitchTexture(const std::filesystem::path& gameDir, std::string_view variant = "NM");

// "pitch": textured pitch + broadcast camera + small title overlay; "ui": full-screen title.
// Throws std::invalid_argument for unknown names.
Scene buildScene(std::string_view name, render::Renderer& r, const std::filesystem::path& gameDir, std::string_view pitchVariant = "NM");

} // namespace f99::app
