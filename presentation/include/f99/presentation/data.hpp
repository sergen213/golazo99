#pragma once
// Original data access for the presentation layer: case-insensitive paths under the game root and
// BIG/VIV/PAK members (RefPack-decompressed). The patch 1.1 install layout and the CD both work.
#include "f99/formats/fsh.hpp"
#include "f99/renderer/renderer.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>
#include <vector>

namespace f99::presentation {

class GameData {
public:
    explicit GameData(std::filesystem::path root) : root_(std::move(root)) {}
    [[nodiscard]] const std::filesystem::path& root() const { return root_; }
    [[nodiscard]] bool exists(std::string_view rel) const;
    [[nodiscard]] std::vector<std::uint8_t> file(std::string_view rel) const;                        // throws if missing
    [[nodiscard]] std::vector<std::uint8_t> member(std::string_view archive, std::string_view name) const; // throws if missing
    [[nodiscard]] std::vector<std::string> members(std::string_view archive) const;

private:
    std::filesystem::path root_;
};

// FSH bitmap -> RGBA image.
render::Image toImage(const formats::FshBitmap& b);
// Bitmap of the entry tagged `tag` (FSH tags are space padded: "cl" matches "cl  "), if any.
std::optional<render::Image> fshImage(const formats::FshFile& f, std::string_view tag);

} // namespace f99::presentation
