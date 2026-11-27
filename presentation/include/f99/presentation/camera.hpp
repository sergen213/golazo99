#pragma once
// The original in-match cameras (docs/MATCH_RENDERING.md, "Cameras"). Like the exe, the camera is
// stepped once per 30 Hz game tick with the tick's 60 Hz frame count (normally 2) in integer game
// units and 16-bit angles (65536 per turn); the app interpolates the render camera between ticks (as the players).
#include <array>
#include <cstdint>
#include <utility>

#include "f99/presentation/snapshot.hpp"
#include "f99/renderer/renderer.hpp"

namespace f99::presentation {

// Signed 16-bit angle helpers (65536 per turn), as used by the camera code.
[[nodiscard]] int atan2_16(int y, int x);                 // Atan2_16 0x461A10
[[nodiscard]] int follow16(int cur, int target, int div, int& vel, int frames); // Angle16_follow 0x4C2FC4
[[nodiscard]] int clampYaw16(int a, int A, int B);        // Angle16_clampYaw 0x4C3548
[[nodiscard]] int clampPitch16(int a, int A, int B);      // Angle16_clampPitch 0x4C351C
// World forward vector of a camera with these angles: (-sin y cos p, sin p, cos y cos p).
[[nodiscard]] glm::vec3 cameraForward(int yaw16, int pitch16);
// Horizontal half-angle (65536/turn) -> vertical FOV in degrees of the 4:3 picture (Proj_setFocal 0x47F8B0).
[[nodiscard]] float verticalFovDeg4x3(int fovHalf16);
// D-pad orientation 0..3 (pad word bits 14-15) of a camera in active mode `exeMode` (cam+8) with yaw
// `yaw16` (cam+0x94): callback 0x42E660 -> 0x45A448, stored in the pad record byte +2 when the frame is
// built (0x460CC0). The sim's remap 0x580D8E turns it into "up = camera forward, right = screen right".
[[nodiscard]] int padOrientation(int exeMode, int yaw16);

// The exe camera object (0x1D0 bytes, Cam_init 0x45A128) and the camera director 0x467268. User
// cameras 0..8 run the follow/ball/orbit code below; the automatic modes 12..25 (set-piece, penalty,
// kick-off and stadium shots) are driven by presentation triggers through onTrigger(). See
// docs/reverse/MATCH_CAMERAS.md, "Camera director".
class MatchCamera {
public:
    // Cam_block cam+0x94.. / +0xC4.. / +0xF4..: angles, eye, FOV and their Hermite tangents.
    struct Block {
        std::int32_t yaw = 0, pitch = 0;
        glm::ivec3 eye{};
        std::int32_t fov = 0;
        std::int32_t angAux[2] = {};
        glm::ivec3 posAux{};
        std::int32_t fovAux = 0;
    };

    MatchCamera();
    // User camera selection with force (0x40A2EC EDX = 1 -> 0x45A444 + Cam_queueMode 0x45A4C4, glide 0):
    // the next tick applies it (Cam_applyPendingMode 0x45A578: reset flags; 0x45A52C snaps the FOV).
    void setMode(CameraMode m);
    [[nodiscard]] CameraMode mode() const { return mode_; } // user camera cam+0xC
    [[nodiscard]] int exeMode() const { return exeMode_; }  // active camera mode cam+8 (0..25)
    // Forces a snap on the next tick (0x589C50 |= 0x400002: kick-off, end of a cut-scene, replay jump).
    void reset() { reset_ = cut_ = true; }
    // True once after a snap (reset or mode change) since the last call: the app does not interpolate
    // the render camera across it (native, the exe draws one picture per tick).
    bool takeCut() { return std::exchange(cut_, false); }
    // One 30 Hz game tick (Cam_tickAll 0x45A64C); `frames` = 60 Hz frames simulated in it (DAT_0065F1E0).
    void tick(const MatchSnapshot& s, int frames = 2);
    // Camera director trigger handler 0x467268 (ids 0, 0x14..0x20, 0x25, 0x26, 0x2D, 0x2E), called the
    // moment the simulation fires the trigger, with the director view of that moment.
    void onTrigger(int id, const DirectorView& v);
    // Render camera in game units (left-handed like the original's view space).
    [[nodiscard]] render::Camera camera() const;

    [[nodiscard]] glm::ivec3 eye() const { return cur_.eye; }
    [[nodiscard]] int yaw() const { return cur_.yaw & 0xFFFF; }
    [[nodiscard]] int pitch() const { return cur_.pitch & 0xFFFF; }
    [[nodiscard]] int fovHalf16() const { return cur_.fov; }
    // Script camera (mode 25) bookkeeping for the app: 0x4E7E94 saved FOV, 0x4E8860 restore.
    void restoreFov(int fov) { if (fov) cur_.fov = fov; }

private:
    // --- user cameras 0..8 (camera.cpp) ---
    void userInit();                                  // Cam_modeInitFov 0x45A52C
    void follow(const MatchSnapshot& s, int frames, CameraMode mode);
    void userUpdate(const MatchSnapshot& s, int frames); // stubs 0x4E9640.. (FollowCam 0x4C37A0, BallCam 0x4E90B4, OrbitCam 0x48D18C)
    // --- glide engine 0x4E9820..0x4E9F98 (camera_director.cpp) ---
    void snapPos(const Block& w), snapAng(const Block& w), snapFov(const Block& w);
    void snapAll(const Block& w) { snapPos(w), snapAng(w), snapFov(w); }
    void finishPos(), finishAng(), finishFov();
    void glidePos(const Block& w, int dur), glideAng(const Block& w, int dur), glideFov(const Block& w, int dur);
    void glideAll(const Block& w, int dur) { glideFov(w, dur), glideAng(w, dur), glidePos(w, dur); }
    int stepPos(int dt), stepAng(int dt), stepFov(int dt);
    // --- director / automatic modes (camera_director.cpp) ---
    void queue(int mode, int glide, int delay);       // Cam_queueMode 0x45A4C4
    int takePending();                                // 0x45A50C
    void applyPending();                              // 0x45A578
    void initMode();                                  // init table 0x57FB20
    void updateMode(const MatchSnapshot& s, int frames); // update table 0x57FB88
    int modeFov() const;                              // Cam_modeFov 0x45A0A8
    void snapshot(const DirectorView& v);             // 0x467A44
    void ringFill(glm::ivec3 p);                      // 0x468094
    void ringAverage();                               // 0x467D3C
    void focusStep();                                 // 0x467E5C (trigger 0x1F)
    void shot(int flags, int table, const glm::ivec3* eyeOrg, const glm::ivec3* tgtOrg); // 0x45A734
    void setPieceInit(), setPieceUpdate();            // 0x48C068 / 0x48C0B4 (modes 12, 14, 15, 21)
    void followUpInit(), followUpUpdate();            // 0x48C49C / 0x48C62C (mode 13)
    int followUpYaw() const;                          // 0x48C3E4
    void penaltyInit(), penaltyUpdate();              // 0x48C290 / 0x48C2D0 (mode 16)
    void kickOffInit();                               // 0x48C334 (mode 19)
    void aimInit(), aimUpdate();                      // 0x48CDF0 / 0x48CE70 (mode 20)
    void panInit(), panUpdate();                      // 0x4E7DA8 / 0x4E7E3C (mode 23)
    void throwInInit(), throwInUpdate();              // 0x48C8E8 / 0x48CA18 (mode 24)

    // camera object
    CameraMode mode_ = CameraMode::Tele; // cam+0xC
    int exeMode_ = 0;                    // cam+8
    int started_ = 0;                    // cam+0x14
    unsigned flags_ = 0;                 // cam+0 (byte0 bits 0..7, byte1 bits 8..15)
    int dt_ = 0;                         // cam+4 (16.16 s)
    int pendCount_ = 0, pendMode_ = 0, pendGlide_ = 0, pendDelay_ = 0; // cam+0x20/+0x24/+0x38/+0x4C
    int shotIndex_ = 0, shotWait_ = 0;   // cam+0x18 / +0x1C
    int variant_ = 0;                    // cam+0x60
    int shotTable_ = 0;                  // cam+0x64 (offset into shotData_)
    int aimYaw_ = 0;                     // cam+0x68
    int replayFov_ = 0xE28;              // cam+0x78
    Block cur_, tgt_, work_;             // cam+0x94 / +0xC4 / +0xF4
    struct Herm { std::int32_t a, b, c, d; };
    Herm herm_[6] = {};                  // cam+0x124 pos xyz, +0x154 yaw/pitch, +0x174 fov
    int dur_[3] = {}, elapsed_[3] = {}, inv_[3] = {}, active_[3] = {}; // pos, ang, fov (+0x184..+0x1B0)
    bool reset_ = true;                  // 0x589C50 & 0x400002
    bool cut_ = true;                    // native: a reset was raised since takeCut()
    // director (0x580DE8.., 0x666D2C..)
    int retGlide_ = 1, retDelay_ = 0, retPending_ = 1, rememberedPhase_ = 0, ringReset_ = 0; // 0x580DE8..0x580DF8
    DirectorView dv_;                    // 0x666E24.. snapshot
    glm::ivec3 ring_[20]{};              // 0x666D2C
    int ringIndex_ = 0;                  // 0x666E1C
    glm::ivec3 avg_{}, focus_{}, lastFocus_{}; // 0x666E80 / 0x666E98 / 0x666EB0
    glm::ivec3 savedRestart_{};          // 0x66C5EC
    // mode 24 state 0x66C5F8..0x66C63C
    glm::ivec3 m24Partner_{}, m24Restart_{}, m24Tgt_{}, m24Eye_{};
    int m24Id_ = 0, m24Yaw_ = 0, m24Pitch_ = 0, m24Dx_ = 0, m24Dz_ = 0;
    std::array<std::uint8_t, 0x238> shotData_; // 0x58338C.. (0x583598 is rewritten by 0x48C58F)

    // user follow cameras (work values published to cur_)
    glm::ivec3 eye_{0, 650, 0}, smoothBall_{};
    int yaw_ = 0, pitch_ = 0, velYaw_ = 0, velPitch_ = 0, velX_ = 0, velZ_ = 0;
    int side_ = 0;           // height-table side (possessing team's attack direction)
    unsigned overrides_ = 0; // loose-ball override flags 0x100000 / 0x200000
    // Ball Cam state cam+0x1B8..+0x1C4 (BallCam_init 0x4E88A0, run once by Cam_init 0x45A128): side-change
    // timer (16.16 s), attacking side word (-1 = unset), orbiting word, swing direction, last steady yaw.
    int ballTimer_ = 0, ballSide_ = -1, ballOrbit_ = 0, ballDir_ = 1, ballYaw_ = -1;
    int ballCam(const MatchSnapshot& s); // BallCam_update 0x4E90B4: 0 no publish, 1 Cam_publish, 2 0x4EA144
    // Possession-lead gate DAT_00589EA0: set to frame + 60 by the kick-off mode 19 init 0x48C334;
    // FollowCam_computeLookat 0x4C30D8 applies no lead until frame >= gate and the phase is not 0.
    int frame_ = 0, leadGate_ = 0;
};

} // namespace f99::presentation
