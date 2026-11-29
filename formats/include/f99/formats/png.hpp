#pragma once
// RGBA8 <-> PNG (libpng): encoding for the texture/font exporters, decoding for model pack textures (docs/MODELS.md).
#include <cstdint>
#include <span>
#include <vector>

namespace f99::formats {
// `rgba` holds width*height*4 bytes, top-down. Throws std::runtime_error on failure.
std::vector<std::uint8_t> encodePng(std::uint32_t width, std::uint32_t height, std::span<const std::uint8_t> rgba);

struct PngImage {
    std::uint32_t width = 0, height = 0;
    std::vector<std::uint8_t> rgba; // top-down
};
PngImage decodePng(std::span<const std::uint8_t> png); // any PNG colour type, as RGBA8; throws std::runtime_error
}
