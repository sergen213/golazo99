#pragma once
// The original menu pointer over the front-end and in-match screens. The FE init 0x4868E0 gives every screen a pointer
// object (class 0x516004): fecursor.fsh "CRSR" in the front end, mouse.fsh "ptr0" in the in-match screens
// (0x45C224 = 0x65F96C, set by 0x45B390). It is the system (hardware) cursor with that art, scaled like the 640x480
// menus, so it moves at the compositor's rate instead of a frame or more behind the mouse as a drawn sprite would.
#include "f99/renderer/renderer.hpp"

#include <filesystem>

struct SDL_Window;
struct SDL_Cursor;

namespace f99::app {

class MenuCursor {
public:
    // Missing art: the default system cursor stays.
    MenuCursor(const std::filesystem::path& gameDir, bool inGame);
    // Once a frame: `shown` = this pointer over `window` (rebuilt when the window's menu scale changes); else hidden.
    void update(SDL_Window* window, bool enhanced, bool shown = true);
    // Frees the cursor (SDL frees any left at shutdown, so a long-lived one needs no call).
    void release();

private:
    render::Image img_, restored_;
    bool enhanced_ = false;
    int cx_ = 0, cy_ = 0; // FSH centre = hot spot
    SDL_Cursor* cursor_ = nullptr;
    int size_ = 0; // width of cursor_'s image
};

} // namespace f99::app
