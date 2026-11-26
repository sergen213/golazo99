#include "f99/gameplay/options.hpp"

#include <stdexcept>

namespace f99::gameplay {

namespace {
constexpr std::uint8_t kMagic[4] = {'A', 'F', 'I', 'F'};
}

OptionsBlock OptionsBlock::defaults(std::uint8_t language) {
    OptionsBlock b;
    for (int i = 0; i < 8; ++i) b.raw[std::size_t(i)] = kMagic[i % 4]; // 0x44E203
    // 0x44E234 (game rules)
    b[opt::Difficulty] = 0, b[opt::Offside] = 1, b[opt::Injuries] = 1, b[opt::Bookings] = 1, b[opt::RefereeRandom] = 1;
    b[opt::RefereeStrictness] = 0x32, b[opt::Substitutions] = 0, b[opt::Fatigue] = 1, b[opt::GameSpeed] = 0, b[opt::KitClash] = 1;
    b[0x14] = 1;
    // 0x44E264 (detail + audio; +0x19/+0x1B/+0x1D/+0x1F = 1 precede each volume, meaning untraced)
    b[opt::FieldDetail] = 1, b[opt::StadiumDetail] = 1, b[opt::ScreenSize] = 0x0A;
    b[0x19] = 1, b[opt::MusicVolume] = 0x50, b[0x1B] = 1, b[opt::CommentaryVolume] = 0x46;
    b[0x1D] = 1, b[opt::GameSfxVolume] = 0x50, b[0x1F] = 1, b[opt::MenuSfxVolume] = 0x50;
    // 0x44E294 (presentation). The language is taken from the install when 0x459B84(0xC) == 0 (no network session).
    b[opt::HalfLength] = 0, b[opt::AutoReplay] = 1, b[opt::Clock] = 0, b[opt::PlayerNumbers] = 0, b[opt::Weather] = 0;
    b[opt::Language] = language;
    b[opt::TimeDisplay] = 1, b[opt::ScoreDisplay] = 1, b[opt::Indicators] = 1, b[opt::Radar] = 0, b[opt::Camera] = 0, b[opt::Cinemas] = 1;
    b[opt::Valid] = 1; // 0x44E22B
    return b;
}

OptionsBlock OptionsBlock::parseOptionsSav(std::span<const std::uint8_t> f, std::uint8_t language) {
    if (f.size() < kOptionsBlockSize) throw std::runtime_error("options.sav: short file");
    for (int i = 0; i < 8; ++i)
        if (f[std::size_t(i)] != kMagic[i % 4]) throw std::runtime_error("options.sav: bad AFIF magic");
    OptionsBlock b = defaults(language);
    // Options_load 0x43B0E8 copies exactly these ranges from the file.
    for (std::size_t o = 0x0A; o <= 0x14; ++o) b.raw[o] = f[o];
    for (std::size_t o : {opt::HalfLength, opt::AutoReplay, opt::Clock, opt::Cinemas, opt::Weather}) b.raw[o] = f[o];
    return b;
}

sim::Options toSimOptions(const OptionsBlock& b, std::uint8_t mode, sim::Rng* input) {
    auto draw = [&] { return input ? input->next() : 0u; };
    sim::Options o;
    // 0x44E330: half length table 0x44E2FC (index > 6 leaves the global unchanged).
    if (b[opt::HalfLength] <= 6) o.halfLengthMinutes = sim::kHalfLengthMinutes[b[opt::HalfLength]];
    o.clockMode = b[opt::Clock];
    o.surfaceColumn = b[opt::Weather] == 5 ? int(draw() % 5) : b[opt::Weather] < 5 ? b[opt::Weather] : 0; // 5: 0x44E47F
    // 0x65EF54 rule bits: 0 bookings, 1 offside, 2 injuries, 5 auto replay, 6 cinemas.
    std::uint8_t rules = 0;
    rules |= b[opt::Bookings] & 1;
    rules |= (b[opt::Offside] & 1) << 1;
    rules |= (b[opt::Injuries] & 1) << 2;
    rules |= (b[opt::AutoReplay] & 1) << 5;
    rules |= (b[opt::Cinemas] & 1) << 6;
    o.rules = rules;
    // 0x44E4A4
    o.refereeStrictness = b[opt::RefereeRandom] ? int(50 + draw() % 31) : b[opt::RefereeStrictness]; // 0x44E559
    o.fatigueInjuries = b[opt::Fatigue] != 0;
    o.gameSpeed = b[opt::GameSpeed];
    o.aiAssist = b[opt::Difficulty]; // 0x65EEFC
    (void)mode; // modes 8..11 skip 0x65EF10 (time of day), which sim::Options does not carry
    return o;
}

} // namespace f99::gameplay
