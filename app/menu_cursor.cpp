#include "menu_cursor.hpp"

#include "f99/file.hpp"
#include "f99/formats/fsh.hpp"
#include "f99/log.hpp"
#include "f99/ui/hires.hpp"

#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_surface.h>
#include <SDL3/SDL_video.h>

#include <algorithm>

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
                const ui::Rect rect{0, 0, b.width, b.height};
                ui::HiResCompositor compositor;
                restored_ = {4u * b.width, 4u * b.height,
                             *compositor.compose({{0, -1, ui::DrawImage{nullptr, &b, rect, rect}}}, 4, true, b.width, b.height)};
                cx_ = b.centerX, cy_ = b.centerY;
                // [INFERENCE] mouse.fsh stores its arrow transposed (tip at the top left, edges along the diagonal swapped);
                // drawn as stored it is a downward wedge, so it is drawn transposed: the arrow of FEART/DEFAULT/MOUSE.FSH.
                if (inGame) {
                    for (auto* img : {&img_, &restored_}) {
                        render::Image t{img->height, img->width, std::vector<std::uint8_t>(img->rgba.size())};
                        for (std::uint32_t y = 0; y < img->height; ++y)
                            for (std::uint32_t x = 0; x < img->width; ++x)
                                std::copy_n(&img->rgba[(y * img->width + x) * 4], 4, &t.rgba[(x * t.width + y) * 4]);
                        *img = std::move(t);
                    }
                    std::swap(cx_, cy_);
                }
                break;
            }
    } catch (const std::exception& ex) {
        log::warn("menu pointer {}: {}", file, ex.what());
    }
}

void MenuCursor::update(SDL_Window* window, bool enhanced, bool shown) {
    if (img_.rgba.empty()) return; // no art: the system cursor stays
    if (!shown) {
        if (SDL_CursorVisible()) SDL_HideCursor();
        return;
    }
    // The menus' 640x480 → window mapping (fit4x3 on the pixel size, as toVirtual), in the window's points.
    int pw = 0, ph = 0;
    SDL_GetWindowSizeInPixels(window, &pw, &ph);
    const render::Rect fit = render::fit4x3(std::uint32_t(pw), std::uint32_t(ph));
    const float d = SDL_GetWindowPixelDensity(window);
    const float s = fit.w ? float(fit.w) / 640.0f / (d > 0 ? d : 1.0f) : 1.0f;
    const int w = std::max(1, int(float(img_.width) * s + 0.5f)), h = std::max(1, int(float(img_.height) * s + 0.5f));
    if (!cursor_ || size_ != w || enhanced_ != enhanced) {
        const auto& image = enhanced ? restored_ : img_;
        std::vector<std::uint8_t> px(std::size_t(w) * h * 4);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const std::size_t src = (std::size_t(y * int(image.height) / h) * image.width + x * int(image.width) / w) * 4;
                std::copy_n(&image.rgba[src], 4, &px[(std::size_t(y) * w + x) * 4]);
            }
        SDL_Surface* surf = SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_RGBA32, px.data(), w * 4);
        SDL_Cursor* c = surf ? SDL_CreateColorCursor(surf, std::clamp(int(float(cx_) * s), 0, w - 1),
                                                     std::clamp(int(float(cy_) * s), 0, h - 1))
                             : nullptr;
        SDL_DestroySurface(surf);
        if (!c) {
            log::warn("menu pointer: {}", SDL_GetError());
            img_ = {}; // keep the system cursor
            return;
        }
        release();
        cursor_ = c, size_ = w, enhanced_ = enhanced;
    }
    if (SDL_GetCursor() != cursor_) SDL_SetCursor(cursor_);
    if (!SDL_CursorVisible()) SDL_ShowCursor();
}

void MenuCursor::release() {
    if (cursor_) SDL_DestroyCursor(cursor_), cursor_ = nullptr;
}

} // namespace f99::app
