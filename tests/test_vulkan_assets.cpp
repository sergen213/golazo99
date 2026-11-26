// Original-asset scenes rendered offscreen (needs F99_GAME_DIR and a Vulkan device).
#include "vk_test.hpp"

#include "scenes.hpp"

using namespace f99::render;

int main() {
    auto game = gameDirOrSkip();
    VkTest t({PresentMode::Original, Aspect::Pillarbox4x3, false});

    // ui, original mode at 640x480: the title screen comes out 1:1 (nearest), quantised to the RGB565
    // target with ordered dither: every channel within one 5-bit step of the source.
    Image title = f99::app::loadTitleScreen(game);
    CHECK(title.width == 640 && title.height == 480);
    {
        f99::app::Scene s = f99::app::buildScene("ui", *t.r, game);
        Image img = t.r->renderOffscreen(s.frame(), 640, 480);
        std::size_t diff = 0;
        for (std::size_t i = 0; i < img.rgba.size(); i += 4)
            for (int c = 0; c < 3; ++c) diff += std::abs(int(img.rgba[i + c]) - int(title.rgba[i + c])) > 9;
        CHECK(diff == 0);
    }
    // pitch: grass below the horizon, the dark clear colour above, the overlay top-left.
    for (PresentMode mode : {PresentMode::Original, PresentMode::Enhanced}) {
        t.r->setSettings({mode, Aspect::Widescreen, true});
        f99::app::Scene s = f99::app::buildScene("pitch", *t.r, game);
        Image img = t.r->renderOffscreen(s.frame(), 1280, 720);
        auto grass = pixel(img, 640, 600);
        CHECK(grass[1] > 60 && grass[1] > grass[0] + 20 && grass[1] > grass[2] + 20);
        auto sky = pixel(img, 1000, 100);
        CHECK(sky[2] > sky[1] && sky[1] < 40);
        // UI area is the centred 960x720 rect (scale 1.5): overlay (12,12,160,120) -> (178,18)-(418,198).
        CHECK(pixel(img, 300, 100) != sky);
    }
    t.finish();
    return 0;
}
