#pragma once
// "match-demo" scene: both teams lined up for a kick-off in an original stadium, players idling or
// jogging on MOAI.VIV clips, the ball on the centre spot, HUD, any of the eight original cameras.
#include "f99/presentation/camera.hpp"
#include "f99/presentation/match_scene.hpp"

#include <filesystem>
#include <memory>

namespace f99::app {

struct MatchDemo {
    presentation::GameData data;
    std::unique_ptr<presentation::MatchScene> scene;
    presentation::MatchCamera camera;
    presentation::MatchSnapshot snapshot;

    MatchDemo(render::Renderer& r, const std::filesystem::path& gameDir, const presentation::MatchSetup& setup, presentation::CameraMode mode);
    // One 30 Hz game tick: advances the clips by 2 frames and steps the camera.
    void tick();
    // Settles the camera (and animations) for `ticks` game ticks, e.g. before a screenshot.
    void settle(int ticks);
    [[nodiscard]] const render::Frame& frame(bool enhanced);
};

} // namespace f99::app
