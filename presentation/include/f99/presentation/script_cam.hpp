#pragma once
// Cut-scene camera (camera mode 25 = 0x19): the script camera block 0x6632EC (0xC0 bytes) written by
// the script camera events (Script_execCameraEvent 0x46312C) and stepped once per game tick by
// ScriptCam_update 0x4E821C. The simulation resolves the events (aiscript.cpp) and the app hands
// them over with the engine clock 0x663308; see docs/formats/AISCRIPT.md.
#include <array>
#include <cstdint>
#include <span>
#include <utility>

#include <glm/glm.hpp>

namespace f99::presentation {

// Mirror of sim::ScriptCamEvent (the presentation does not link the simulation).
struct ScriptCamEvent {
    std::uint8_t raw[16];    // the 16-byte script event (i16 x, y, z, -, i16 frame, i16 glide, u16 op)
    std::int32_t anchor[3];  // 0x6633CC..D4
    std::int16_t mirX, mirZ; // 0x6633C2 / 0x6633C4
    std::int32_t track;      // op 0x19 / 0x1B: player 0..21, 22 referee, -1 none
    bool trackFallback;      // out-of-range shirt: referee, flags untouched
};

class ScriptCam {
public:
    // Camera director trigger 0x2D (0x467268 -> mode 0x19, init 0x4E7E94): saves the FOV and takes
    // the current view as the starting view. The block was cleared by Script_reset 0x462B94.
    void begin(int yaw16, int pitch16, glm::ivec3 eye, int fovHalf16);
    // Trigger 0x2E (0x4E8860): the saved FOV to restore (0 = keep).
    [[nodiscard]] int savedFov() const { return savedFov_; }
    void end() { active_ = false; }
    [[nodiscard]] bool active() const { return active_; }

    // 0x46312C for one event.
    void apply(const ScriptCamEvent& e);
    // 0x4E821C. `clock` = 0x663308 (16.16 seconds), `pos` = posI of players 0..21 and the referee 22.
    void update(std::int32_t clock, std::span<const glm::ivec3, 23> pos);

    [[nodiscard]] int yaw() const { return out_[0]; }
    [[nodiscard]] int pitch() const { return out_[1]; }
    [[nodiscard]] glm::ivec3 eye() const { return {out_[2], out_[3], out_[4]}; }
    [[nodiscard]] int fovHalf16() const { return out_[5]; }
    // Port only: an event since the last call put the eye, look-at point or FOV straight on its value (glide 0),
    // i.e. the shot cut; the renderer must not interpolate the view across it.
    bool takeCut() { return std::exchange(cut_, false); }

private:
    std::uint8_t* at(std::uint32_t a) { return &blk_[a - 0x6632EC]; }
    std::int32_t r32(std::uint32_t a) const;
    void w32(std::uint32_t a, std::int32_t v);
    glm::ivec3 vec(std::uint32_t a) const { return {r32(a), r32(a + 4), r32(a + 8)}; }
    void wvec(std::uint32_t a, glm::ivec3 v) { w32(a, v.x), w32(a + 4, v.y), w32(a + 8, v.z); }
    glm::ivec3 tracked(std::uint32_t ptr, std::span<const glm::ivec3, 23> pos) const;

    std::array<std::uint8_t, 0xC0> blk_{};
    std::int32_t out_[6] = {};  // cam+0xF4: yaw, pitch, eye xyz, fov
    std::int32_t fovI_ = 0;     // 0x679470
    std::uint32_t smooth_ = 0;  // 0x679474: 1 eye, 2 angles, 4 fov set directly this tick
    std::int32_t savedFov_ = 0; // 0x679478
    std::int32_t tmp_[5] = {};  // 0x679484 pitch, 0x679488 yaw, 0x67948C..94 eye
    bool active_ = false;
    bool cut_ = false;
};

} // namespace f99::presentation
