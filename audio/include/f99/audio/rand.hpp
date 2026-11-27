#pragma once
// The executable's audio/front-end "rand" 0x49715C: six-word add-with-carry generator (state 0x586860..0x586874),
// seeded by 0x4971C2 (from 0x466FA0 with the input-RNG seed << 25). One stream in the exe: the front-end jukebox,
// the match audio load (0x433D0C, chants 0x431E68, commentary 0x46A4F4) and the in-match audio all draw from it.
#include <array>
#include <cstdint>

namespace f99::audio {

class Rand49715c {
public:
    using State = std::array<std::uint32_t, 6>;
    explicit Rand49715c(std::uint32_t seed) { // 0x4971C2
        constexpr std::uint32_t k[6] = {0xF22D0E56, 0x96041893, 0x3DF3B646, 0x40DDE76D, 0x97327AE1, 0xD1A9FBE7};
        std::uint32_t a = seed;
        for (int i = 0; i < 6; ++i) s_[std::size_t(i)] = a += k[i];
    }
    explicit Rand49715c(const State& s) : s_(s) {}
    std::uint32_t next() { // 0x49715C
        std::uint64_t t = std::uint64_t(s_[5]) + s_[4];
        std::uint32_t a = s_[4] = std::uint32_t(t);
        for (int i = 3; i >= 1; --i) t = std::uint64_t(a) + s_[std::size_t(i)] + (t >> 32), a = s_[std::size_t(i)] = std::uint32_t(t);
        t = std::uint64_t(a) + s_[0] + (t >> 32), a = std::uint32_t(t);
        if (++s_[5] == 0 && ++s_[4] == 0 && ++s_[3] == 0 && ++s_[2] == 0 && ++s_[1] == 0) ++a;
        return s_[0] = a;
    }
    [[nodiscard]] const State& state() const { return s_; }

private:
    State s_{};
};

} // namespace f99::audio
