#pragma once
// EA RefPack (QFS) LZ77 compression, header 0x10FB / 0x11FB / 0x90FB. See docs/formats/REFPACK.md.
#include <cstdint>
#include <span>
#include <vector>

namespace f99::formats::refpack {
[[nodiscard]] bool isCompressed(std::span<const std::uint8_t> data);
// Declared uncompressed size from the header (throws if not RefPack).
[[nodiscard]] std::uint32_t uncompressedSize(std::span<const std::uint8_t> data);
// Decompresses a complete RefPack stream; throws FormatError on malformed input. `consumed` (optional) receives
// the stream length up to and including the stop code (streams packed back to back, e.g. game%04d.sav).
std::vector<std::uint8_t> decompress(std::span<const std::uint8_t> data, std::size_t* consumed = nullptr);
// Compresses to a 10 FB stream (3-byte size, input < 16 MiB) the decoder above and the game read.
std::vector<std::uint8_t> compress(std::span<const std::uint8_t> data);
// Returns data unchanged when not compressed, otherwise decompressed.
std::vector<std::uint8_t> decompressIfNeeded(std::span<const std::uint8_t> data);
}
