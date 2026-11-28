#include "f99/platform/window.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>

#include <algorithm>
#include <stdexcept>
#include <string>

namespace f99::platform {

[[noreturn]] static void sdlFail(const char* what) { throw std::runtime_error(std::string(what) + ": " + SDL_GetError()); }

Window::Window(const char* title, int width, int height, bool fullscreen) {
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) sdlFail("SDL_InitSubSystem(VIDEO)");
    SDL_WindowFlags flags = SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (fullscreen) flags |= SDL_WINDOW_FULLSCREEN;
    window_ = SDL_CreateWindow(title, width, height, flags);
    if (!window_) {
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        sdlFail("SDL_CreateWindow");
    }
}

Window::~Window() {
    SDL_DestroyWindow(window_);
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

Window::Events Window::poll() {
    Events ev;
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        switch (e.type) {
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED: ev.quit = true; break;
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: ev.resized = true; break;
        case SDL_EVENT_KEY_DOWN:
            if (e.key.repeat) break;
            if (e.key.key == SDLK_ESCAPE) ev.quit = true;
            else if (e.key.key == SDLK_F11 || (e.key.key == SDLK_RETURN && (e.key.mod & SDL_KMOD_ALT))) toggleFullscreen();
            else if (e.key.key >= SDLK_F1 && e.key.key <= SDLK_F10) ev.functionKey = int(e.key.key - SDLK_F1) + 1;
            break;
        default: break;
        }
    }
    return ev;
}

void Window::toggleFullscreen() {
    // Borderless desktop fullscreen (no mode change); SDL reports the new pixel size by event.
    bool full = (SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN) != 0;
    if (!SDL_SetWindowFullscreen(window_, !full)) sdlFail("SDL_SetWindowFullscreen");
}

void Window::setMode(Mode m, int w, int h) {
    if (m == Mode::Windowed) {
        if (!SDL_SetWindowFullscreen(window_, false)) sdlFail("SDL_SetWindowFullscreen");
        SDL_SyncWindow(window_); // leaving fullscreen restores the old windowed size asynchronously; resize after it
        if (w > 0 && h > 0 && !SDL_SetWindowSize(window_, w, h)) sdlFail("SDL_SetWindowSize");
        return;
    }
    SDL_DisplayMode mode{};
    const bool exclusive = m == Mode::Fullscreen && w > 0 && h > 0 &&
                           SDL_GetClosestFullscreenDisplayMode(SDL_GetDisplayForWindow(window_), w, h, 0.0f, false, &mode);
    if (!SDL_SetWindowFullscreenMode(window_, exclusive ? &mode : nullptr)) sdlFail("SDL_SetWindowFullscreenMode");
    if (!SDL_SetWindowFullscreen(window_, true)) sdlFail("SDL_SetWindowFullscreen");
}

std::vector<std::pair<int, int>> Window::displayModes() const {
    std::vector<std::pair<int, int>> out;
    int n = 0;
    SDL_DisplayMode** modes = SDL_GetFullscreenDisplayModes(SDL_GetDisplayForWindow(window_), &n);
    for (int i = 0; i < n; ++i)
        if (std::pair p{modes[i]->w, modes[i]->h}; std::ranges::find(out, p) == out.end()) out.push_back(p);
    SDL_free(modes);
    return out;
}

bool Window::minimized() const { return (SDL_GetWindowFlags(window_) & SDL_WINDOW_MINIMIZED) != 0; }

std::pair<std::uint32_t, std::uint32_t> Window::pixelSize() const {
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(window_, &w, &h);
    return {static_cast<std::uint32_t>(w > 0 ? w : 0), static_cast<std::uint32_t>(h > 0 ? h : 0)};
}

std::vector<const char*> Window::vulkanInstanceExtensions() {
    Uint32 n = 0;
    const char* const* ext = SDL_Vulkan_GetInstanceExtensions(&n);
    if (!ext) sdlFail("SDL_Vulkan_GetInstanceExtensions");
    return {ext, ext + n};
}

} // namespace f99::platform
