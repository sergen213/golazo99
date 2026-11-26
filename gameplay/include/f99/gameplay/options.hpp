#pragma once
// The 57-byte options block (user\options.sav image of DGROUP 0x633023; docs/formats/OPTIONS_SAV.md)
// with named offsets, the exe's defaults and its mapping onto f99::sim::Options.
#include <array>
#include <cstdint>
#include <span>

#include "f99/sim/pitch.hpp"
#include "f99/sim/rng.hpp"

namespace f99::gameplay {

inline constexpr std::size_t kOptionsBlockSize = 0x39; // 0x44E908 copies 14 dwords + 1 byte

// Byte offsets inside the block. Rows of the FOPTION screen (handler 0x491F28, row table built by
// 0x493428) and the match globals they feed (0x44E330 / 0x44E4A4 / 0x44E5A4 / 0x44E610).
namespace opt {
inline constexpr std::size_t
    Mode = 0x08,             // game mode byte 0x63302B (Game_setMode 0x44E8C4)
    Valid = 0x09,            // set to 1 by the defaults 0x44E200
    Difficulty = 0x0A,       // GAME: Amateur / Professional / World Class -> 0x65EEFC
    Offside = 0x0B,          // GAME: on/off -> rules bit 1 (0x65EF54)
    Injuries = 0x0C,         // GAME: on/off -> rules bit 2
    Bookings = 0x0D,         // GAME: on/off -> rules bit 0
    RefereeRandom = 0x0E,    // GAME: Defined / Random (random: strictness 50 + rand % 31)
    RefereeStrictness = 0x0F,// GAME: slider SLI2, 0..100 -> 0x65EF50
    Substitutions = 0x10,    // GAME: 3 / 5 / Unlimited -> 0x65EEE8 = 3 / 5 / 9999
    Fatigue = 0x11,          // GAME: on/off -> 0x65EEF4
    GameSpeed = 0x12,        // GAME: Normal / Fast / Faster / Fastest -> 0x65EED0
    KitClash = 0x13,         // GAME: on/off
    FieldDetail = 0x15,      // ADVD
    StadiumDetail = 0x16,    // ADVD
    ScreenSize = 0x17,       // ADVD: slider SLI1, 0..10
    MusicVolume = 0x1A,      // ADVD: 0..100 (audio channel 1)
    CommentaryVolume = 0x1C, // ADVD: 0..100 (channel 2)
    GameSfxVolume = 0x1E,    // ADVD: 0..100 (channel 3)
    MenuSfxVolume = 0x20,    // ADVD: 0..100 (channel 0 + 0x4AE0F8)
    Stadium = 0x21,          // stadium screen 0x4EC580 (per-match block 0x632FB1), table 0x58E051
    TimeOfDay = 0x22,        // stadium screen: 0/1/2 -> 0x65EF10 (not applied for modes 8..11)
    HalfLength = 0x23,       // MACH: 4/6/8/10/20/45 min (index 6 = 120 "ACTION", forced in golden goal)
    Language = 0x24,         // MACH: commentary/UI language -> 0x4A8180
    AutoReplay = 0x25,       // MACH: on/off -> rules bit 5
    Clock = 0x26,            // MACH: Continuous / Out of Play -> 0x65EEDC
    TimeDisplay = 0x27,      // MACH
    ScoreDisplay = 0x28,     // MACH
    Indicators = 0x29,       // MACH: visual indicators
    Radar = 0x2A,            // MACH
    PlayerNumbers = 0x2B,    // MACH
    Cinemas = 0x2C,          // MACH: out-of-play cinemas -> rules bit 6
    Weather = 0x2D,          // MACH: Clear / Rain / Snow / Hot / Sleet / Random -> 0x65EED4 (5 = random 0..4)
    Camera = 0x2E;           // MACH: Tele/Ball/Action/Shoulder/Tower/Sideline/Goal/Stadium
} // namespace opt

struct OptionsBlock {
    std::array<std::uint8_t, kOptionsBlockSize> raw{}; // exact memory/file image (magic "AFIFAFIF" at 0)

    std::uint8_t& operator[](std::size_t off) { return raw.at(off); }
    std::uint8_t operator[](std::size_t off) const { return raw.at(off); }

    // Options_setDefaults 0x44E200 (+0x44E234, 0x44E264, 0x44E294); `language` = installed language (0x66F8AC).
    static OptionsBlock defaults(std::uint8_t language = 1); // language values: 0 Dutch, 1 English, 2 French, 3 German, 4 Italian, 5 Brazilian, 6 Spanish, 7 Swedish (0x492ABE)
    // Options_load 0x43B0E8 semantics: both 'AFIF' magics required (throws std::runtime_error), then only the
    // bytes the loader copies (+0A..+14, +23, +25, +26, +2C, +2D) replace the defaults.
    static OptionsBlock parseOptionsSav(std::span<const std::uint8_t> file, std::uint8_t language = 1);
};

// Match_setupOptions / 0x44E330 + 0x44E4A4: options block + game mode -> match option globals.
// Random weather (0x44E47F: draw % 5) and random referee (0x44E559: 50 + draw % 31) draw from the input RNG
// 0x466FD0 in that order; with no RNG (tests) the draws are 0.
sim::Options toSimOptions(const OptionsBlock& b, std::uint8_t gameMode, sim::Rng* input = nullptr);

} // namespace f99::gameplay
