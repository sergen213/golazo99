#pragma once
// Team kits and player textures as FIFA99.EXE builds them at run time (docs/MATCH_RENDERING.md,
// "Kits"): every player texture is 8-bit indexed and each player gets one 256-entry palette whose
// rows 0..14 are colour ramps from COMMON.BIG:paljer.fsh chosen by kit colours, skin and hair.
#include "f99/formats/fcdb.hpp"
#include "f99/formats/fsh.hpp"
#include "f99/presentation/data.hpp"
#include "f99/renderer/renderer.hpp"

#include <array>
#include <map>
#include <string>

namespace f99::presentation {

// Kit struct (0x54 bytes in the exe, e.g. 0x5ABED8): palette-row colours and pattern indices.
struct Kit {
    int file = 0;                // pk%03d / gk%02d / rk%02d is file + 1
    std::array<int, 15> col{};   // PALJER colour index per palette row 0..14
    int shortsPattern = 0;       // shorts.fsh ?sh<n>
    int sockPattern = 0;         // socks.fsh ?sk<n>
};
enum class KitKind { Outfield, Goalkeeper, Referee };

// FCDB player appearance (player record w1, FUN_005202B0) and shirt number.
struct Look {
    int skin = 0;        // 0..3, w1 bits 16-17
    int hairColour = 1;  // 0..3, w1 bits 18-19
    int hairStyle = 2;   // 0..13 (13 = none), w1 bits 20-23
    int facialHair = 6;  // 0..5, 6 = none, w1 bits 24-26
    int face = 0;        // 0..8, w1 bits 27-30
    int number = 0;      // w4 bits 4-9
};
[[nodiscard]] Look lookOf(const formats::FcdbPlayer& p);
// Hair mesh group of a style (0x4159D8): 0 shaved, 1 long, 2 hair, 3 dread.
[[nodiscard]] int hairGroup(int style);

[[nodiscard]] Kit kitFromTeam(const formats::FcdbTeam& t, bool away);                   // Kit_fromTeam 0x4742D4
[[nodiscard]] std::array<Kit, 2> selectMatchKits(const formats::FcdbTeam& t0, const formats::FcdbTeam& t1); // 0x4744B8
[[nodiscard]] Kit goalkeeperKit(int file, const Kit& outfield);                          // 0x474724 + 0x410D08
[[nodiscard]] Kit refereeKit(int which);                                                 // 0x474880 + 0x410D08
[[nodiscard]] bool coloursClash(int a, int b);                                           // 0x474230

class KitTextures {
public:
    explicit KitTextures(const GameData& data);
    // Every runtime texture of one player (tag -> RGBA): kit shapes, skin shapes, shorts/socks/cleat
    // aliases, face composite and the jersey back with the shirt number (none for referees).
    [[nodiscard]] std::map<std::string, render::Image> build(KitKind kind, const Kit& kit, const Look& look) const;
    // The 256-entry palette of a player (Kit_applyPlayerPalette 0x413A9C).
    [[nodiscard]] std::array<std::array<std::uint8_t, 4>, 256> palette(const formats::FshBitmap& kitShape0, const Kit& kit, const Look& look) const;
    [[nodiscard]] std::array<std::uint8_t, 4> rampColour(int colourIndex, int step) const; // PALJER ramp entry

private:
    const formats::FshFile& kitFile(KitKind kind, int file) const;
    const GameData& data_;
    formats::FshFile paljer_, shorts_, socks_, cleat_, hfaces_, mfaces_, lfaces_, skin_;
    std::array<formats::FshFile, 3> numbers_; // ljnum, mjnum, hjnum
    mutable std::map<std::string, formats::FshFile> kits_;
};

} // namespace f99::presentation
