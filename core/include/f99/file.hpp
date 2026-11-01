#pragma once
#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

namespace f99 {
// Reads a whole file; throws std::runtime_error with the path on failure.
std::vector<std::uint8_t> readFile(const std::filesystem::path& p);
// Writes atomically (temp file + rename), creating parent directories.
void writeFile(const std::filesystem::path& p, std::span<const std::uint8_t> data);
// Case-insensitive lookup of a relative path ("data/be/anim.big") under root.
// Original CD files are upper case, RIP files lower case.
std::filesystem::path findCaseInsensitive(const std::filesystem::path& root, const std::filesystem::path& rel);
}
