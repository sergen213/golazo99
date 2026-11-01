#pragma once
// DATA/CMN/AI/GEN4TBLS.T formation tables (BIGF archive of G99*.FMT). See docs/formats/GEN4TBLS.md.
#include <array>
#include <cstdint>
#include <span>
#include <string>

namespace f99::formats {

inline constexpr int kFormationSlots = 17, kFormationZones = 299;

struct Gen4Tables {
    std::string header;                         // G99HD bytes ("400\r\n")
    std::array<std::int8_t, 17 * 4> ko{};       // [slot][x0,z0,x1,z1]
    std::array<std::int8_t, 17 * 299 * 4> pl{}; // [slot][zone][ax,az,dx,dz]
    std::array<std::int16_t, 17 * 4> pk{};      // [slot][x0,z0,x1,z1]
    std::array<std::int8_t, 17 * 299 * 4> fk{}; // [slot][zone][variant][x,z]
    std::array<std::int32_t, 25> at{};          // [mentality*5 + roleClass]
    std::array<std::int32_t, 5> df{};           // [mentality]
    // Whole-file parse; throws FormatError on a missing member or wrong member size.
    static Gen4Tables parse(std::span<const std::uint8_t> data);
};

} // namespace f99::formats
