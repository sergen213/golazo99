#pragma once

#include "f99/renderer/renderer.hpp"
#include "f99/ui/frontend.hpp"

#include <filesystem>
#include <map>
#include <optional>

namespace f99::app {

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
