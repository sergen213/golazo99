#pragma once
// The original menu pointer, drawn over the front-end and in-match screens at the mouse position. The FE init 0x4868E0
// gives every screen a pointer object (class 0x516004): fecursor.fsh "CRSR" in the front end, mouse.fsh "ptr0" in
// the in-match screens (0x45C224 = 0x65F96C, set by 0x45B390). The system cursor stays hidden over the game window.
#include "f99/renderer/renderer.hpp"

#include <filesystem>

struct SDL_Window;

namespace f99::app {

class MenuCursor {
public:
    // Missing art: draw() adds nothing.
    MenuCursor(const std::filesystem::path& gameDir, bool inGame);
    // Appends the pointer to `batch` (640x480 virtual space) while the mouse is over `window`.
    void draw(render::Renderer& r, render::SpriteBatch& batch, SDL_Window* window);
    void release(render::Renderer& r);

private:
    render::Image img_;
    int cx_ = 0, cy_ = 0; // FSH centre = hot spot
    render::TextureId tex_ = 0;
};

} // namespace f99::app
