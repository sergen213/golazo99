#include "menu_cursor.hpp"

#include "f99/file.hpp"
#include "f99/formats/fsh.hpp"
#include "f99/log.hpp"

#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_video.h>

namespace f99::app {

MenuCursor::MenuCursor(const std::filesystem::path& gameDir, bool inGame) {
    const char* file = inGame ? "DATA/BEART/GLOBAL/MOUSE.FSH" : "DATA/FEART/GLOBAL/FECURSOR.FSH";
    const char* tag = inGame ? "ptr0" : "CRSR";
    try {
        const auto path = findCaseInsensitive(gameDir, file);
        if (path.empty()) return;
        const auto fsh = formats::FshFile::parse(readFile(path));
        for (const auto& e : fsh.entries)
            if (e.bitmap && e.tag == tag) {
                const auto& b = *e.bitmap;
                img_ = {b.width, b.height, b.rgba};
                cx_ = b.centerX, cy_ = b.centerY;
                // [INFERENCE] mouse.fsh stores its arrow transposed (tip at the top left, edges along the diagonal swapped);
                // drawn as stored it is a downward wedge, so it is drawn transposed: the arrow of FEART/DEFAULT/MOUSE.FSH.
                if (inGame) {
                    render::Image t{b.height, b.width, std::vector<std::uint8_t>(b.rgba.size())};
                    for (std::uint32_t y = 0; y < b.height; ++y)
                        for (std::uint32_t x = 0; x < b.width; ++x)
                            for (int c = 0; c < 4; ++c) t.rgba[(x * t.width + y) * 4 + c] = b.rgba[(y * b.width + x) * 4 + c];
                    img_ = std::move(t), std::swap(cx_, cy_);
                }
                break;
            }
    } catch (const std::exception& ex) {
        log::warn("menu pointer {}: {}", file, ex.what());
    }
}

void MenuCursor::draw(render::Renderer& r, render::SpriteBatch& batch, SDL_Window* window) {
    if (img_.rgba.empty()) return; // no art: the system cursor stays
    if (SDL_CursorVisible()) SDL_HideCursor();
    if (SDL_GetMouseFocus() != window) return;
    if (!tex_) tex_ = r.createTexture(img_, render::Wrap::Clamp);
    float mx = 0, my = 0;
    SDL_GetMouseState(&mx, &my);
    int pw = 0, ph = 0;
    SDL_GetWindowSizeInPixels(window, &pw, &ph);
    const float d = SDL_GetWindowPixelDensity(window);
    const render::Rect fit = render::fit4x3(std::uint32_t(pw), std::uint32_t(ph)); // the FE / menu input mapping (toVirtual)
    if (!fit.w || !fit.h) return;
    const float vx = (mx * d - float(fit.x)) * 640.0f / float(fit.w), vy = (my * d - float(fit.y)) * 480.0f / float(fit.h);
    batch.draw(tex_, {vx - float(cx_), vy - float(cy_), float(img_.width), float(img_.height)});
}

void MenuCursor::release(render::Renderer& r) {
    if (tex_) r.destroyTexture(tex_), tex_ = 0;
}

} // namespace f99::app
