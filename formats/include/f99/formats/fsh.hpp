#pragma once
// EA "SHPI" shape/texture container (.FSH; also inside .BIG, RefPack-wrapped .PAK/.NEW).
// See docs/formats/FSH.md for the layout and the confidence of each field.
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace f99::formats {

// One FSH bitmap record decoded to RGBA8 (row-major, top-down, 4 bytes per pixel).
struct FshBitmap {
    std::uint8_t type = 0;   // record type with the 0x80 "RefPack-compressed" bit stripped
    bool compressed = false; // pixel data was RefPack-compressed (type | 0x80)
    std::uint16_t width = 0, height = 0;
    std::int16_t centerX = 0, centerY = 0, posX = 0, posY = 0; // header misc[0..3], signed
    std::uint8_t mipLevels = 0;   // extra mip levels present after the base level (only base is decoded)
    std::uint8_t paletteType = 0; // palette record used (0 = none)
    std::vector<std::uint8_t> rgba;
    // Paletted bitmaps (4/8-bit) only: one palette index per pixel and the attached palette as
    // RGBA. FIFA 99 recolours player textures by rewriting palette rows (docs/MATCH_RENDERING.md).
    std::vector<std::uint8_t> indices;
    std::vector<std::array<std::uint8_t, 4>> palette;
};

struct FshEntry {
    std::string tag;     // 4-char directory tag
    std::uint32_t offset = 0;
    std::uint8_t firstType = 0; // type of the first record in the chain
    std::optional<FshBitmap> bitmap; // empty for palette-only entries (e.g. "!tr1")
    std::vector<std::string> comments; // 0x6F text attachments
};

struct FshFile {
    std::uint32_t declaredSize = 0; // header size field; loose CD files carry an extra 8-byte "\0cRC" trailer
    std::string dirId;              // "GIMX" or "MATT" in FIFA 99 data
    std::vector<FshEntry> entries;

    [[nodiscard]] static bool isFsh(std::span<const std::uint8_t> data);
    // Parses the directory and decodes every bitmap; throws FormatError.
    static FshFile parse(std::span<const std::uint8_t> data);
};

// Decodes the record chain starting at `offset` (a 16-byte bitmap header followed by attached
// palette/comment records). `end` bounds the chain. Used by FshFile and by FNTF fonts, whose
// glyph atlas is a bare bitmap record without a SHPI wrapper. Throws FormatError.
FshBitmap decodeFshBitmap(std::span<const std::uint8_t> data, std::size_t offset, std::size_t end);

// Pixel-format name for a record type ("8bit-pal", "rgb565", ...), or "" when unknown.
[[nodiscard]] const char* fshTypeName(std::uint8_t type);

} // namespace f99::formats
