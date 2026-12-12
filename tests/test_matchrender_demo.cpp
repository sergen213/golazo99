// Offscreen render of the match-demo scene (original stadium, kitted players, ball, HUD) from all eight
// cameras in original and widescreen enhanced mode with the validation layer on: zero messages, a
// non-trivial picture, and the PUCONSCR scoreboard box where the layout puts it.
#include "check.hpp"
#include "vk_test.hpp"

#include "match_demo.hpp"
#include "frontend_preview.hpp"
#include "f99/formats/fcdb.hpp"

#include <algorithm>
#include <charconv>
#include <cstdio>

using namespace f99;
using namespace f99::render;

static void cameras(VkTest& t, const std::filesystem::path& dir) {
    app::MatchDemo demo(*t.r, dir, {}, presentation::CameraMode::Tele);
    std::vector<Material> original;
    for (int c = 0; c < 8; ++c) {
        demo.camera.setMode(presentation::CameraMode(c));
        demo.settle(60);
        for (bool enhanced : {false, true}) {
            t.r->setSettings(enhanced ? RenderSettings{PresentMode::Enhanced, Aspect::Widescreen, true} : RenderSettings{});
            const Frame& frame = demo.frame(enhanced);
            if (!c && !enhanced)
                for (const auto& d : frame.draws) original.push_back(d.material);
            Image img = t.r->renderOffscreen(frame, enhanced ? 854 : 640, 480);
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
        if (!c) {
            // Set a flag moving, then change only FOV at the same instant. A shot cut must
            // invalidate the image history without re-settling cloth or advancing the players.
            demo.snapshot.effectsSeconds += 1.0 / 30;
            const Frame& moving = demo.frame(true);
            CHECK(!moving.cameraCut);
            const std::vector<glm::mat4> joints(moving.joints.begin(), moving.joints.end());
            Camera view = moving.camera;
            view.verticalFovDeg += 0.25f;
            CHECK(!demo.scene->build(demo.snapshot, view, true, demo.camera.yaw()).cameraCut);
            demo.scene->markCut();
            view.verticalFovDeg += 5;
            const Frame& cut = demo.scene->build(demo.snapshot, view, true, demo.camera.yaw());
            CHECK(cut.cameraCut && std::ranges::equal(joints, cut.joints));
            CHECK(!demo.scene->build(demo.snapshot, view, true, demo.camera.yaw()).cameraCut);
            t.r->setSettings({});
            const Frame& restored = demo.frame(false);
            CHECK(!restored.lighting.enabled && restored.shadowLights.empty());
            CHECK(std::ranges::equal(restored.draws, original, {}, &DrawItem::material));
        }
    }
}

int main() {
    const auto dir = gameDirOrSkip();
    VkTest t;
    const RenderStats initial = t.r->stats();
    cameras(t, dir);
    CHECK(t.r->stats().textures == initial.textures && t.r->stats().meshes == initial.meshes);
    t.r->setSettings({});

    const presentation::GameData data(dir);
    const auto db = formats::FcdbDatabase::parse(data.file("DATA/CMN/FE/FCDB.DBI"));
    std::vector<int> teams;
    for (std::size_t i = 0; i < db.teams.size(); ++i)
        if (db.teams[i].roster.size() >= 11) teams.push_back(int(i));
    CHECK(teams.size() >= 4);

    // Editing a look must not retain every previous kit. Keep a preview active across match loads.
    app::PlayerPreviewRenderer preview(dir);
    ui::PlayerPreview player;
    player.rect = {0, 0, 640, 480};
    Image uiImage{640, 480, std::vector<std::uint8_t>(640 * 480 * 4)};
    player.team = db.teams[std::size_t(teams[0])].raw;
    preview.draw(*t.r, player, 0, uiImage);
    const auto active = t.r->stats().textures;
    preview.close(*t.r);
    const auto closed = t.r->stats().textures;
    CHECK(closed < active);
    for (std::size_t i = 1; i < 3; ++i) {
        player.team = db.teams[std::size_t(teams[i])].raw;
        preview.draw(*t.r, player, 0, uiImage);
    }
    preview.close(*t.r);
    CHECK(t.r->stats().textures == closed);
    preview.draw(*t.r, player, 0, uiImage);
    const RenderStats idle = t.r->stats();
    auto checkReleased = [&] {
        const RenderStats now = t.r->stats();
        CHECK(now.textures == idle.textures && now.meshes == idle.meshes);
        CHECK(now.imageBytes == idle.imageBytes && now.bufferBytes == idle.bufferBytes);
    };
    // Failing after stadium uploads must unwind the partially loaded scene too.
    presentation::MatchSetup setup;
    setup.teamIndex[0] = -1;
    CHECK_THROWS(presentation::MatchScene(*t.r, data, setup));
    checkReleased();

    unsigned cycles = 2;
    if (const char* value = std::getenv("F99_SCENE_CYCLES")) {
        const auto end = value + std::string_view(value).size();
        const auto result = std::from_chars(value, end, cycles);
        CHECK(result.ec == std::errc{} && result.ptr == end && cycles > 0);
    }
    std::uint32_t peak = 0;
    for (unsigned i = 0; i < cycles; ++i) {
        setup.teamIndex = {teams[(2 * i) % teams.size()], teams[(2 * i + 1) % teams.size()]};
        setup.time = i % 2 ? presentation::TimeOfDay::Night : presentation::TimeOfDay::Day;
        {
            app::MatchDemo match(*t.r, dir, setup, presentation::CameraMode::Tele);
            match.scene->prewarm(match.snapshot);
            match.settle(60);
            const Frame& frame = match.frame(false);
            CHECK(std::ranges::any_of(frame.draws, [](const DrawItem& d) { return d.tint != 0; }));
            peak = std::max(peak, t.r->stats().textures);
        }
        checkReleased();
    }
    std::fprintf(stderr, "%u Original cycles, peak %u textures; idle %u textures, %u meshes, %llu image + %llu buffer bytes\n",
                 cycles, peak, idle.textures, idle.meshes, static_cast<unsigned long long>(idle.imageBytes), static_cast<unsigned long long>(idle.bufferBytes));
    preview.draw(*t.r, player, 1, uiImage); // still valid after the match slots were recycled
    preview.close(*t.r);
    t.finish();
    return 0;
}
