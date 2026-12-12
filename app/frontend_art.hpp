#pragma once

#include "f99/renderer/renderer.hpp"
#include "f99/ui/frontend.hpp"

#include <filesystem>
#include <map>

namespace f99::app {

// HD layers follow the live menu draw list, not a separate copy of the menu state.
class FrontEndArt {
  public:
    bool draw(render::Renderer& renderer, render::SpriteBatch& batch, ui::FrontEnd& fe, float aspect);

  private:
    std::string screen_;
    std::filesystem::path directory_, overrides_;
    std::map<std::string, render::TextureId> textures_;
};

} // namespace f99::app
