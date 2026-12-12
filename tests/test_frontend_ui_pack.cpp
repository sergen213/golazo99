// Enhanced uses bundled art without user files, independently of the classic UI scaler.
#include "f99/file.hpp"
#include "f99/formats/png.hpp"
#include "frontend.hpp"
#include "vk_test.hpp"

#include <unistd.h>

using namespace f99;
namespace fs = std::filesystem;

int main() {
    const auto game = gameDirOrSkip();
    VkTest t;
    const auto dir = fs::temp_directory_path() / ("f99_ui_pack_" + std::to_string(::getpid()));
    CHECK(fs::create_directory(dir));
    for (const char* key : {"XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_STATE_HOME"})
        CHECK(setenv(key, dir.c_str(), 1) == 0);
    const auto layer = dir / "fifa99-native/ui/LEGALSCR/BACK-BACK.png";

    using render::PresentMode;
    auto shot = [&](PresentMode mode, bool upscale) {
        render::RenderSettings settings{mode, render::Aspect::Widescreen, false};
        settings.uiUpscale = upscale;
        t.r->setSettings(settings);
        app::FrontEndScene scene(game, "LEGALSCR");
        scene.setOutputSize(1280, 720);
        return t.r->renderOffscreen(scene.frame(*t.r), 1280, 720);
    };
    const auto bundled = shot(PresentMode::Enhanced, true);
    const auto original = shot(PresentMode::Original, true);
    CHECK(near(pixel(original, 80, 360), 0, 0, 0));
    CHECK(pixel(bundled, 80, 360)[2] > 20);
    CHECK(shot(PresentMode::Enhanced, false).rgba == bundled.rgba);

    {
        std::vector<std::uint8_t> green(3840u * 2160 * 4, 255);
        for (std::size_t i = 0; i < green.size(); i += 4) green[i] = green[i + 2] = 0;
        writeFile(layer, formats::encodePng(3840, 2160, green));
    }
    const auto wide = shot(PresentMode::Enhanced, true);
    // The original UI spans x=160..1119. Check both gutters and the centre, top to bottom.
    for (auto x : {0u, 640u, 1279u})
        for (auto y : {0u, 360u, 719u}) CHECK(near(pixel(wide, x, y), 0, 255, 0));
    CHECK(shot(PresentMode::Enhanced, false).rgba == wide.rgba);
    CHECK(shot(PresentMode::Original, true).rgba == original.rgba);

    fs::resize_file(layer, 48); // valid dimensions, truncated image data
    CHECK(shot(PresentMode::Enhanced, true).rgba == bundled.rgba);

    // Resize a live screen, not just a fresh scene. Keep the same 768x576 play area in each capture.
    app::FrontEndScene scene(game, "TITLE");
    auto resize = [&](unsigned w, unsigned h) {
        scene.setOutputSize(w, h);
        return t.r->renderOffscreen(scene.frame(*t.r), w, h);
    };
    for (const char* screen : {"TITLE", "MATCHSEL", "FTEAM", "FOPTION"}) {
        scene.fe().gotoScreen(screen);
        scene.fe().tick(20);
        const auto center = resize(768, 576);
        for (const auto& [w, h] : {std::pair{1024u, 576u}, {2048u, 576u}, {768u, 1366u}, {1024u, 576u}}) {
            const auto frame = resize(w, h);
            const auto dx = (w - center.width) / 2, dy = (h - center.height) / 2;
            for (unsigned side : {0u, 1u}) {
                unsigned lit = 0;
                for (unsigned i = 1; i < 16; ++i) {
                    const auto c = pixel(frame, dx ? side * (w - 1) : i * w / 16, dy ? side * (h - 1) : i * h / 16);
                    if (c[0] + c[1] + c[2] > 12) ++lit;
                }
                CHECK(lit > 10);
            }
            unsigned error = 0;
            for (unsigned y = 0; y < center.height; y += 8)
                for (unsigned x = 0; x < center.width; x += 8)
                    for (unsigned c = 0; c < 3; ++c)
                        error += std::abs(pixel(center, x, y)[c] - pixel(frame, x + dx, y + dy)[c]);
            CHECK(error < 3 * (center.width / 8) * (center.height / 8));
        }
    }
    fs::remove_all(dir);
    t.finish();
    return 0;
}
