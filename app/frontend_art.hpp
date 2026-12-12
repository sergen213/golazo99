#pragma once

#include "f99/renderer/renderer.hpp"
#include "f99/ui/frontend.hpp"

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace f99::app {

// Shared by the front end and full-screen pause menus. One immutable FSH image owns the current photo.
class ScenePhoto {
  public:
    static glm::vec4 menuRect(const render::Renderer& renderer, std::uint32_t width, std::uint32_t height);
    // Removes only the background command, and only when its replacement was drawn.
    bool draw(render::Renderer& renderer, render::SpriteBatch& batch, std::vector<ui::DrawCommand>& commands,
              std::uint32_t width, std::uint32_t height);
    void reset(render::Renderer& renderer);

  private:
    std::shared_ptr<const formats::FshBitmap> source_;
    render::TextureId texture_ = 0;
    bool tall_ = false;
};

// HD layers follow the live menu draw list, not a separate copy of the menu state.
class FrontEndArt {
  public:
    // On success, return the virtual 4:3 rectangle for any live pop-up.
    std::optional<glm::vec4> draw(render::Renderer& renderer, render::SpriteBatch& batch, ui::FrontEnd& fe,
                                  std::uint32_t width, std::uint32_t height);

  private:
    std::string screen_;
    std::filesystem::path directory_, overrides_;
    std::map<std::string, render::TextureId> textures_;
};

} // namespace f99::app
