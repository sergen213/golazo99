// Offscreen render of the match-demo scene (original stadium, kitted players, ball, HUD) from all eight
// cameras in original and widescreen enhanced mode with the validation layer on: zero messages, a
// non-trivial picture, and the PUCONSCR scoreboard box where the layout puts it.
#include "check.hpp"
#include "vk_test.hpp"

#include "match_demo.hpp"

#include <cstdio>

using namespace f99;
using namespace f99::render;

int main() {
    auto dir = gameDirOrSkip();
    VkTest t;
    app::MatchDemo demo(*t.r, dir, {}, presentation::CameraMode::Tele);
    for (int c = 0; c < 8; ++c) {
        demo.camera.setMode(presentation::CameraMode(c));
        demo.settle(60);
        for (bool enhanced : {false, true}) {
            t.r->setSettings(enhanced ? RenderSettings{PresentMode::Enhanced, Aspect::Widescreen, true} : RenderSettings{});
            Image img = t.r->renderOffscreen(demo.frame(enhanced), enhanced ? 854 : 640, 480);
            // Distinct colours in a coarse grid: grass, players, lines, HUD...
            std::array<int, 4096> seen{};
            int distinct = 0;
            for (std::size_t p = 0; p < img.rgba.size(); p += 4) {
                int key = (img.rgba[p] >> 4) << 8 | (img.rgba[p + 1] >> 4) << 4 | (img.rgba[p + 2] >> 4);
                distinct += !seen[std::size_t(key)]++;
            }
            std::fprintf(stderr, "%-9s %-8s %d colour buckets\n", presentation::cameraName(presentation::CameraMode(c)), enhanced ? "enhanced" : "original", distinct);
            CHECK(distinct > 60);
            // Scoreboard BOX1 0xFFA4A187 at (1,3,79,21) of the 640x480 UI; enhanced widescreen anchors it to the
            // left screen edge (RenderSettings::hudAnchor), so it sits at the same offset from x = 0 either way.
            const int x0 = 0;
            CHECK(near(pixel(img, std::uint32_t(x0 + 20), 20), 0xA4, 0xA1, 0x87, enhanced ? 4 : 9)); // original: RGB565 + dither
        }
    }
    t.finish();
    return 0;
}
