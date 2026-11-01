// Presentation math without game data: snapshot interpolation, 16-bit camera angle helpers, the
// camera conventions of the exe (forward vector, 4:3 FOV) and the camera state machine.
#include "check.hpp"

#include "f99/presentation/camera.hpp"
#include "f99/presentation/snapshot.hpp"

#include <cmath>
#include <cstdio>

using namespace f99::presentation;

namespace {
bool close(float a, float b, float eps = 1e-3f) { return std::abs(a - b) <= eps; }
} // namespace

int main() {
    // --- snapshot interpolation ---
    CHECK(close(lerpAngle(1000, 24, 0.5f), 0));      // shortest arc through 0
    CHECK(close(lerpAngle(24, 1000, 0.25f), 12));
    CHECK(close(lerpAngle(100, 300, 0.5f), 200));
    MatchSnapshot a, b;
    a.players[3].pos = {0, 0, 0}, b.players[3].pos = {100, 0, -50};
    a.players[3].clip = b.players[3].clip = 7;
    a.players[3].clipTime = 10, b.players[3].clipTime = 12;
    b.players[4].clip = 9, b.players[4].clipTime = 3; // clip changed: take the newer clip and time
    a.players[4].clipTime = 40;
    a.ball.pos = {0, 10, 0}, b.ball.pos = {20, 0, 40};
    a.hud.clockSeconds = 59, b.hud.clockSeconds = 60;
    b.hud.score = {1, 0};
    MatchSnapshot m = interpolate(a, b, 0.25f);
    CHECK(close(m.players[3].pos.x, 25) && close(m.players[3].pos.z, -12.5f));
    CHECK(close(m.players[3].clipTime, 10.5f));
    CHECK(m.players[4].clip == 9 && close(m.players[4].clipTime, 3));
    CHECK(close(m.ball.pos.y, 7.5f) && close(m.ball.pos.z, 10));
    CHECK(close(m.hud.clockSeconds, 59.25f) && m.hud.score[0] == 1);
    CHECK(pitchDimensions(2) == glm::vec2(3648, 5088) && pitchDimensions(4) == glm::vec2(3648, 5088) && pitchDimensions(0) == glm::vec2(4080, 5664));
    CameraMode cm;
    CHECK(parseCameraName("tower", cm) && cm == CameraMode::Tower && std::string(cameraName(CameraMode::End)) == "end");
    CHECK(!parseCameraName("blimp", cm));

    // --- 16-bit angle helpers (Atan2_16, Angle16_follow, clamps) ---
    CHECK(atan2_16(0, 1000) == 0 && atan2_16(1000, 0) == 0x4000 && atan2_16(0, -1000) == 0x8000 && atan2_16(-1000, 0) == -0x4000);
    int vel = 0, cur = 0;
    for (int i = 0; i < 200; ++i) {
        int prev = cur;
        cur = follow16(cur, 1000, 50, vel, 2);
        CHECK(cur >= prev && cur <= 1000); // approaches without overshoot
    }
    CHECK(1000 - cur < 50); // integer filter: settles once diff/div truncates to 0 (like the exe)
    vel = 0;
    CHECK(follow16(65000, 500, 1, vel, 2) == 500);  // wraps through 0, clamped at the target
    CHECK(clampYaw16(30000, 24576, 8192) == 24576 && clampYaw16(100, 24576, 8192) == 8192 && clampYaw16(16384, 24576, 8192) == 16384);
    CHECK(clampYaw16(60000, 1000, 64500) == 64500 && clampYaw16(500, 1000, 64500) == 500); // window through 0
    CHECK(clampPitch16(100, 62500, 61900) == 62500 && clampPitch16(61000, 62500, 61900) == 61900);

    // --- conventions: yaw 0 looks +z, yaw 16384 looks -x, negative pitch looks down; 4:3 FOV of 3200 ---
    glm::vec3 f0 = cameraForward(0, 0), f1 = cameraForward(16384, 0), fd = cameraForward(0, 65536 - 4096);
    CHECK(close(f0.z, 1) && close(f1.x, -1) && fd.y < 0 && fd.z > 0);
    CHECK(close(verticalFovDeg4x3(3200), 26.73f, 0.01f) && close(verticalFovDeg4x3(3900), 32.80f, 0.01f));

    // --- camera state machine ---
    MatchSnapshot s; // ball at the centre spot, nobody in possession
    MatchCamera tele;
    tele.tick(s);
    CHECK(tele.eye() == glm::ivec3(1700, 650, 0)); // reset: ball + offset (CamPos_initTele), fixed height 650
    CHECK(tele.fovHalf16() == 3200);
    for (int i = 0; i < 300; ++i) tele.tick(s);
    std::fprintf(stderr, "tele after 10 s: eye (%d %d %d) yaw %d pitch %d\n", tele.eye().x, tele.eye().y, tele.eye().z, tele.yaw(), tele.pitch());
    CHECK(tele.eye().y == 800);                                     // height table 0x59F65C
    CHECK(tele.yaw() >= 14000 && tele.yaw() <= 18768);              // yaw window of zone 1
    CHECK(tele.pitch() >= 60900 && tele.pitch() <= 61200);          // pitch window of zone 2 (key ball x = 0)
    {
        auto c = tele.camera();
        CHECK(c.leftHanded && c.eye.x > 1700 && c.target.x < c.eye.x); // looks toward -x from the +x side (x add of the height table)
    }
    MatchCamera ballCam;
    ballCam.setMode(CameraMode::Ball);
    ballCam.tick(s);
    CHECK(ballCam.eye() == glm::ivec3(0, 240, -960) && ballCam.yaw() == 0 && ballCam.pitch() == 0xFA00); // BallCam_update steady state
    // A mode change glides the FOV over 1.5 s (45 ticks) with a smoothstep.
    ballCam.setMode(CameraMode::Tower);
    ballCam.tick(s);
    CHECK(ballCam.fovHalf16() > 2752 && ballCam.fovHalf16() < 3900);
    for (int i = 0; i < 50; ++i) ballCam.tick(s);
    CHECK(ballCam.fovHalf16() == 3900);
    return 0;
}
