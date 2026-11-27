#pragma once
// Weather particles of the match view (FIFA99.EXE 0x421F70 init, 0x4221A4 per-frame update + draw,
// 0x422CD8 / 0x422ADC spawn, 0x423030 streak line, 0x422934 flake quad), D3D path. Screen space in
// the 640x480 viewport (0x5B36EC..F8). The exe runs this x87 code with Direct3D's single-precision
// FPU control word, so every operation is a float operation in the exe's order. docs/MATCH_RENDERING.md.
#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace f99::presentation {

class Weather {
public:
    // Records of 0x24 bytes at 0x626F60.
    struct Particle {
        float speed = 0;         // +0x00
        std::uint32_t colour = 0; // +0x04
        int alpha = 0;           // +0x08
        int life = 0;            // +0x0C
        int layer = 0;           // +0x10: depth layer 0..4
        float x = 0, y = 0;      // +0x14 / +0x18
    };
    // 0x423030: D3D line (x0, y0) colour | 0 << 24 -> (x1, y1) colour | alpha << 24.
    struct Line {
        int x0, y0, x1, y1;
        std::uint32_t colour; // 0xRRGGBB
        std::uint8_t alpha;
    };
    // 0x422934: WEATHER.FSH shape "000<layer>" from (x, y) at its texel size, vertex colour white | alpha << 24.
    struct Flake {
        int layer, x, y;
        std::uint8_t alpha;
    };
    // Camera globals of the frame (0x5A3E50 yaw, 0x5A3E54 pitch: 65536 per turn; 0x5A3E64 / 0x5A3E6C eye x / z).
    struct View {
        int yaw = 0, pitch = 0, eyeX = 0, eyeZ = 0;
    };

    // 0x421F70(EAX = weather 0x65EED4): 2 -> streaks type 1 (0x186), 3 -> streaks type 2 (0x177), 4 -> flakes
    // type 3 (0x37); anything else none. All 500 records are spawned either way.
    void init(int weather, const View& view);
    // 0x422148: frame milliseconds 0x57D4E0 (MatchLoop 0x41B84D sets it only for intervals below 200 ms).
    void setFrameMs(int ms) { frameMs_ = float(ms); }
    // Camera of the previous frame (0x57D4EC.. are refreshed after every update; init reads stale globals).
    void setView(const View& view) { prev_ = view; }
    // 0x4221A4: moves every particle and appends what it draws this frame.
    void update(const View& view, std::vector<Line>& lines, std::vector<Flake>& flakes);

    [[nodiscard]] int type() const { return type_; }
    [[nodiscard]] std::span<const Particle> particles() const { return {p_.data(), std::size_t(count_)}; }
    std::uint32_t seed = 1; // rand 0x48534D state (Watcom LCG; shared with the rest of the game in the exe)

private:
    int rand();
    void spawnStreak(int i, int type); // 0x422CD8
    void spawnFlake(int i);            // 0x422ADC

    int left_ = 0, right_ = 640, top_ = 0, bottom_ = 480; // 0x57D4CC / D0 / D4 / D8
    float frameMs_ = 0;   // 0x57D4E0 (0.0 at start-up)
    int type_ = 0;        // 0x57D4E8
    int count_ = 0;       // 0x57D4E4
    View prev_{};         // 0x57D4EC / 0x57D4F0 / 0x626F48 / 0x626F4C
    std::array<float, 5> shift_{}; // 0x62B5BC
    std::array<Particle, 500> p_{};
};

} // namespace f99::presentation
