#pragma once
// Window input -> the original's coordinate / key spaces (front end and in-match pause screens).
#include <cstdint>
#include <utility>

namespace f99::app {

// Screen-space pixel (window drawable) -> 640x480 virtual coordinates (UI is the centred 4:3 rect).
std::pair<int, int> toVirtual(int px, int py, std::uint32_t outW, std::uint32_t outH);
// SDL scan code -> the PC set-1 scan code the exe's keyboard tables are indexed by (0 = none).
int pcScanCode(int sdlScancode);

} // namespace f99::app
