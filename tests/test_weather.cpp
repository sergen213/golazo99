// Weather particles (presentation/weather.hpp, exe 0x421F70 / 0x4221A4) without game data: particle
// counts and spawn ranges per weather, the per-frame motion (speed * ms / 32 per layer direction), the
// camera shift of the 5 depth layers, streak geometry (doubled for type 2), and the flake fade-out.
#include "check.hpp"

#include "f99/presentation/weather.hpp"

#include <cmath>
#include <vector>

using namespace f99::presentation;

int main() {
    std::vector<Weather::Line> lines;
    std::vector<Weather::Flake> flakes;
    const Weather::View still{};

    for (int w : {0, 1}) {
        Weather none;
        none.init(w, still);
        none.update(still, lines, flakes);
        CHECK(none.type() == 0 && none.particles().empty() && lines.empty() && flakes.empty());
    }

    Weather rain;
    rain.init(2, still);
    CHECK(rain.type() == 1 && rain.particles().size() == 0x186);
    for (const auto& p : rain.particles()) {
        CHECK(p.layer >= 0 && p.layer <= 4 && p.colour == 0x7C9194u);
        CHECK(p.speed >= 5.0f && p.speed < 13.0f);
        CHECK(p.x >= 0 && p.x < 640 && p.y >= 10 && p.y < 490); // first spawn: frame ms 0 -> anywhere (0x422EC4)
    }

    // One frame at 32 ms (m = 1, scale 640/640): x += speed (dx 1), y += speed, no camera shift.
    std::vector<Weather::Particle> before(rain.particles().begin(), rain.particles().end());
    rain.setFrameMs(32);
    rain.update(still, lines, flakes);
    int moved = 0, drawn = 0;
    for (std::size_t i = 0; i < before.size(); ++i) {
        const auto& a = before[i];
        const auto& b = rain.particles()[i];
        float x = a.x + a.speed;
        while (x > 640.0f) x -= 640.0f;
        const bool respawned = int(float(a.life) - a.speed) < 1 || a.y + a.speed > 480.0f;
        if (respawned) {
            CHECK(b.y == 0.0f); // later spawns start at the top (0x422D7E)
            continue;
        }
        CHECK(b.x == x && b.y == a.y + a.speed && b.life == int(float(a.life) - a.speed));
        ++moved;
        drawn += 0.0f < x && x < 640.0f && 0.0f < b.y && b.y < 480.0f;
    }
    CHECK(moved > 300 && int(lines.size()) == drawn);
    for (const auto& l : lines) {
        // streak (x, y) -> (x + 0.75 k, y + 1.25 k), k = 6 / (layer + 1) + 3: 3.15..6.75 / 5.25..11.25 px
        CHECK(l.x1 - l.x0 >= 3 && l.x1 - l.x0 <= 7 && l.y1 - l.y0 >= 5 && l.y1 - l.y0 <= 12 && l.colour == 0x7C9194u);
    }

    // Camera yaw +400 (65536 per turn), eye still: layer i shifts by 400 / (4 + 0.75 i) on top of its motion.
    before.assign(rain.particles().begin(), rain.particles().end());
    rain.setFrameMs(0);
    lines.clear();
    rain.update({400, 0, 0, 0}, lines, flakes);
    for (std::size_t i = 0; i < before.size(); ++i) {
        const auto& a = before[i];
        const auto& b = rain.particles()[i];
        if (int(float(a.life)) < 1) continue;
        float x = a.x + 400.0f / (4.0f + float(a.layer) * 0.75f);
        while (x > 640.0f) x -= 640.0f;
        CHECK(b.x == x && b.y == a.y);
    }

    // Weather 3: 0x177 paler streaks, two lines per drawn particle, the second one pixel to the right.
    Weather sleet;
    sleet.init(3, still);
    CHECK(sleet.type() == 2 && sleet.particles().size() == 0x177);
    for (const auto& p : sleet.particles()) CHECK(p.colour == 0xAEC3C6u && p.speed >= 4.0f && p.speed < 11.0f && p.life >= 200 && p.life < 500);
    lines.clear();
    sleet.setFrameMs(16);
    sleet.update(still, lines, flakes);
    CHECK(!lines.empty() && lines.size() % 2 == 0);
    for (std::size_t i = 0; i < lines.size(); i += 2) CHECK(lines[i + 1].x0 - lines[i].x0 == 1 && lines[i + 1].y0 == lines[i].y0 && lines[i + 1].y1 == lines[i].y1);

    // Weather 4: 0x37 flakes; when the life runs out the alpha drops by 25 per frame until a respawn.
    Weather snow;
    snow.init(4, still);
    CHECK(snow.type() == 3 && snow.particles().size() == 0x37);
    for (const auto& p : snow.particles()) CHECK(p.alpha >= 156 && p.alpha < 256 && p.speed > 1.0f && p.speed < 12.0f);
    snow.setFrameMs(0);
    for (int f = 0; f < 3; ++f) {
        flakes.clear();
        snow.update(still, lines, flakes);
    }
    CHECK(!flakes.empty());
    const Weather::Particle p0 = snow.particles()[0];
    snow.setFrameMs(5000); // life 1200..2784 / (layer + 1) runs out at once; flakes leave the screen and respawn
    flakes.clear();
    snow.update(still, lines, flakes);
    const Weather::Particle p1 = snow.particles()[0];
    CHECK(p1.alpha == p0.alpha - 25 || p1.y < 10.0f); // faded, or already respawned at the top (0x422BB2)
    return 0;
}
