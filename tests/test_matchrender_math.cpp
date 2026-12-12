// Presentation math without game data: snapshot interpolation, 16-bit camera angle helpers, the
// camera conventions of the exe (forward vector, 4:3 FOV) and the camera state machine.
#include "check.hpp"

#include "f99/presentation/camera.hpp"
#include "f99/presentation/script_cam.hpp"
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

    // A script can change only the FOV. A glide is continuous; zero duration cuts the shot.
    ScriptCam script;
    script.begin(0, 0, {}, 3200);
    ScriptCamEvent fov{};
    fov.raw[0] = 30, fov.raw[0xC] = 0xD;
    script.apply(fov);
    CHECK(script.takeCut() && !script.takeCut());
    // Walkouts can snap and start a glide on the same tick. Only the first sample bypasses averaging.
    fov.raw[0] = 15, fov.raw[0xA] = 15;
    script.apply(fov);
    CHECK(!script.takeCut());
    const glm::ivec3 pos[23]{};
    script.update(0, pos);
    CHECK(script.fovHalf16() == 5461);
    script.update(0x8000, pos);
    CHECK(script.fovHalf16() == 4778);
    script.update(0x10000, pos);
    CHECK(script.fovHalf16() == 3754);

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
    {
        // BallCam_update 0x4E90B4: the possessor attacks the other end; the timer runs to 4 s (> 0x40000,
        // 0x888 per two-frame tick), then the camera swings half a turn round the ball at 0x10000 per 4 s (2 s).
        MatchCamera bc;
        bc.setMode(CameraMode::Ball);
        MatchSnapshot d;
        d.dir.valid = true;
        d.ball.pos = {100, 0, 0};
        bc.tick(d);
        CHECK(bc.eye().z < -900);
        d.dir.possessorValid = true, d.dir.possessorSide = 1;
        int t = 0;
        for (; t < 120; ++t) bc.tick(d);
        CHECK(bc.eye().z < -900); // still steady
        for (; t < 151; ++t) bc.tick(d);
        std::fprintf(stderr, "ball cam mid-swing: eye (%d %d %d) yaw %#x\n", bc.eye().x, bc.eye().y, bc.eye().z, bc.yaw());
        CHECK(std::abs(bc.eye().x - 100) > 600); // swinging, not cut
        for (; t < 300; ++t) bc.tick(d);
        CHECK(bc.eye().z > 900 && std::abs(bc.yaw() - 0x8000) < 0x200 && bc.pitch() == 0xFA00);
    }
    // A user camera change queues the mode with glide 0 (0x40A2EC: EDX = 0 -> Cam_queueMode 0x45A4C4), so
    // Cam_applyPendingMode 0x45A578 sets cam+0x14 = 0 and Cam_modeInitFov 0x45A52C snaps the FOV.
    ballCam.setMode(CameraMode::Tower);
    ballCam.tick(s);
    CHECK(ballCam.fovHalf16() == 3900);
    // The app interpolates the render camera except across a snap: a mode change raises the cut once.
    CHECK(ballCam.takeCut() && !ballCam.takeCut());
    ballCam.tick(s);
    CHECK(!ballCam.takeCut());
    ballCam.reset();
    CHECK(ballCam.takeCut());
    // The Hermite glide (Cam_startFovGlide 0x4E9CEC, 1.5 s) runs when a mode is queued with glide, e.g.
    // the director's return from a set piece; see the kick-off FOV glide below.

    // --- camera director 0x467268 and the automatic modes ---
    {
        MatchCamera cam;
        MatchSnapshot d;
        d.dir.valid = true;
        d.dir.halfLength = 2560, d.dir.halfWidth = 1800;
        d.dir.penSpot[0] = {0, 0, -1984}, d.dir.penSpot[1] = {0, 0, 1984};
        cam.tick(d);
        cam.tick(d);
        // Corner (restart type 2) -> mode 14, frozen until trigger 0x20, then the set-piece shot 0x48C0B4:
        // variant 2 (yaw 0x2000), record 0x58339A (960 away, pitch 0xF000, FOV 0x7B8, +0x30 height).
        d.dir.phase = 2, d.dir.restartType = 2, d.dir.focus = {1700, 0, 2500};
        cam.onTrigger(0x1F, d.dir);
        cam.onTrigger(0x14, d.dir);
        const glm::ivec3 before = cam.eye();
        cam.tick(d);
        CHECK(cam.exeMode() == 14 && cam.eye() == before);
        cam.onTrigger(0x20, d.dir);
        cam.tick(d);
        std::fprintf(stderr, "corner shot: eye (%d %d %d) yaw %#x pitch %#x fov %d\n", cam.eye().x, cam.eye().y, cam.eye().z, cam.yaw(), cam.pitch(), cam.fovHalf16());
        CHECK(std::abs(cam.eye().x - (1700 + 679)) <= 2 && std::abs(cam.eye().z - (2500 - 679)) <= 2 && std::abs(cam.eye().y - 446) <= 2);
        CHECK(cam.yaw() == 0x2000 && cam.pitch() == 0xF000 && cam.fovHalf16() == 0x7B8);
        // Back to the user camera (trigger 0): corner return without glide -> FOV snaps.
        cam.onTrigger(0, d.dir);
        cam.tick(d);
        CHECK(cam.exeMode() == 0 && cam.fovHalf16() == 3200);
        // Penalty (type 4) -> mode 16: shot 0x5833B0 cuts to the spot + (0, 240, -992) (ball z > 0).
        d.dir.phase = 4, d.dir.restartType = 4, d.dir.ball = {0, 0, 100};
        cam.onTrigger(0x14, d.dir);
        cam.tick(d);
        CHECK(cam.exeMode() == 16 && cam.eye() == glm::ivec3(0, 240, 992) && cam.fovHalf16() == 0x848);
        // Trigger 0 returns after the 1 s delay 0x580DEC = 0x10000: 31 two-frame ticks of 0x888.
        cam.onTrigger(0, d.dir);
        for (int i = 0; i < 30; ++i) cam.tick(d);
        CHECK(cam.exeMode() == 16);
        cam.tick(d);
        CHECK(cam.exeMode() == 0);
        // Kick-off (type 0) -> mode 19: the FOV starts 0x5DC wider and glides back over 2.5 s (0x48C334).
        d.dir.phase = 0, d.dir.restartType = 0;
        cam.onTrigger(0x14, d.dir);
        cam.tick(d);
        CHECK(cam.exeMode() == 19 && cam.fovHalf16() > 3200 + 1400 && cam.fovHalf16() < 3200 + 0x5DC);
        for (int i = 0; i < 80; ++i) cam.tick(d);
        CHECK(cam.fovHalf16() == 3200);
    }
    return 0;
}
