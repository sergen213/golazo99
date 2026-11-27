// Port of the FIFA99.EXE v1.1 in-match cameras. Parameter values were read from the per-mode init
// functions (rotation CamRot_init* 0x4C3BAC.., position CamPos_init* 0x544FAC..) and the FOV table
// i16 0x57FAD8; see docs/MATCH_RENDERING.md and docs/reverse/MATCH_CAMERAS.md for every address.
// Angles use the exe's own trig (sim: sine table 0x582EB4 via 0x44F300/0x44F370/0x460BD0, octant atan
// 0x461A10, Math_length 0x479570) and its rounding fixed-point multiply; only the final view
// (cameraForward / verticalFovDeg4x3) converts to float.
#include "f99/presentation/camera.hpp"

#include "exe_tables.inc"
#include "f99/sim/ball.hpp"
#include "f99/sim/fixed.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <numbers>
#include <span>

namespace f99::presentation {

namespace {

constexpr double kTurn = 65536.0;

struct HeightKey {
    int xAdd, y, zKey;
};

struct ModeParams {
    // rotation (0x589C50 flags, 0x589C84..)
    unsigned flags;
    int pitchA, pitchB, yawA, yawB, yawDiv, pitchDiv;
    std::span<const int> yawZoneKeys;  // thresholds (entries 1..n-2 of 0x589D6C), key ball z
    std::span<const int> yawMax, yawMin; // e08[i], de4[i]
    std::span<const int> pitchZoneKeys; // thresholds of 0x589CA8, key ball x if flag 0x4000 else z
    std::span<const int> pitchMax, pitchMin; // d44[i], d20[i]
    int yawBox[4], pitchBox[4];          // x0, x1, z0, z1 (flags 0x20000 / 0x10000)
    int hiY, hiTrig, hiPitchB, hiPitchA, hiDiv;
    glm::ivec3 hiOff;
    int looseOn, looseOff, looseB, looseA, looseDiv;
    std::span<const int> leadKeys;       // thresholds of 0x673800 (key look-at z)
    std::span<const int> lead0, lead1;   // 0x673818 (side 0) / 0x67382C (side 1)
    // position (0x59F610..)
    unsigned posFlags; // 2 = height table
    int offX, height, offZ, div, hdiv;
    int boxX0, boxX1, boxZ0, boxZ1;
    std::span<const HeightKey> table0, table1;
};

constexpr unsigned kYawZones = 0x400, kPitchZones = 0x200, kPitchKeyX = 0x4000, kYawBox = 0x20000, kPitchBox = 0x10000;
constexpr unsigned kHighBall = 0x100000, kLooseYaw = 0x200000;

// Tele (0)
constexpr int kTeleYawKeys[] = {-2000, 2000}, kTeleYawMax[] = {16768, 18768, 24576}, kTeleYawMin[] = {8192, 14000, 15500};
constexpr int kXKeys[] = {-1000, -500, 500, 1000};
constexpr int kTelePitchMax[] = {60900, 61050, 61200, 61350, 61500}, kTelePitchMin[] = {60500, 60700, 60900, 61100, 61300};
constexpr int kLeadKeys[] = {-1750, -250, 250, 1750};
constexpr int kTeleLead0[] = {100, 100, 200, 300, 300}, kTeleLead1[] = {300, 300, 200, 100, 100};
// Height tables {x add, height, z key} are static exe data, extracted by reverse/tables/gen_presentation_tables.py.
template <std::size_t N> constexpr std::array<HeightKey, N> heights(const std::int32_t (&t)[N][3]) {
    std::array<HeightKey, N> r{};
    for (std::size_t i = 0; i < N; ++i) r[i] = {t[i][0], t[i][1], t[i][2]};
    return r;
}
constexpr auto kTeleH0 = heights(exe::kCamHeightTele0), kTeleH1 = heights(exe::kCamHeightTele1);
// Sideline (1)
constexpr int kSidePitchMax[] = {61750, 61750, 61750, 61750, 61750}, kSidePitchMin[] = {61400, 61400, 61400, 61400, 61400};
constexpr int kLead100[] = {100, 100, 100, 100, 100};
constexpr auto kSideH0 = heights(exe::kCamHeightSide0), kSideH1 = heights(exe::kCamHeightSide1);
// Action (2)
constexpr int kActionPitchMax[] = {61500, 61500, 61500, 61500, 61500}, kActionPitchMin[] = {60000, 60000, 60000, 60000, 60000};
constexpr int kLead300[] = {300}, kLead200[] = {200}, kLead150[] = {150};
// Goal (3)
constexpr int kGoalPitchKeys[] = {-1500, -500, 500, 1000};
constexpr int kGoalPitchMax[] = {63000, 63000, 63000, 62000, 62000}, kGoalPitchMin[] = {59700, 59700, 59700, 59700, 59700};
constexpr auto kGoalH = heights(exe::kCamHeightGoal);
// Stadium (4)
constexpr int kStadYawKeys[] = {-2000, -750, 750, 2000}, kStadYawMax[] = {12250, 12000, 11750, 11500, 11250}, kStadYawMin[] = {7000, 7000, 7000, 7000, 7000};
constexpr int kStadPitchMax[] = {61500, 61500, 61500, 61500, 61500}, kStadPitchMin[] = {59000, 59400, 59800, 61000, 61000};
// Tower (7)
constexpr int kTowerLeadKeys[] = {-1750, -250, 250}, kLead500[] = {500, 500, 500, 500};

// Mode table, index = CameraMode for 0..5 and 7 (6 = Ball Cam has its own update).
constexpr ModeParams kModes[8] = {
    // 0 Tele: CamRot_initTele 0x4C3BAC, CamPos_initTele 0x544FAC
    {kPitchBox | kPitchKeyX | kYawZones | kPitchZones, 62500, 61900, 24576, 8192, 50, 48, kTeleYawKeys, kTeleYawMax, kTeleYawMin, kXKeys,
     kTelePitchMax, kTelePitchMin, {0, 0, 0, 0}, {-2000, 2000, 3000, 3500}, 240, 100, 59500, 62000, 30, {0, -100, 0}, 100, 5, 13000, 20000,
     20, kLeadKeys, kTeleLead0, kTeleLead1, 2, 1700, 650, 0, 24, 64, 50, 3350, -2500, 2500, kTeleH0, kTeleH1},
    // 1 Sideline: 0x4C413C / 0x5450D0
    {kPitchKeyX | kPitchZones, 63000, 58000, 19200, 14000, 40, 30, {}, {}, {}, kXKeys, kSidePitchMax, kSidePitchMin, {0, 0, 0, 0},
     {0, 0, 0, 0}, 100, 100, 32768, 63500, 30, {0, -75, 0}, 50, 1, 12000, 21000, 20, kLeadKeys, kLead100, kLead100, 2, 1200, 550, 0, 20, 64,
     -200, 2800, -2700, 2700, kSideH0, kSideH1},
    // 2 Action: 0x4C43BC / 0x54517C
    {kPitchZones, 62000, 60000, 1000, 64500, 50, 50, {}, {}, {}, kXKeys, kActionPitchMax, kActionPitchMin, {0, 0, 0, 0}, {0, 0, 0, 0}, 240,
     100, 32768, 62500, 40, {0, 0, 0}, 100, 5, 62000, 3000, 20, {}, kLead300, kLead300, 0, 0, 700, -1500, 20, 64, -1800, 1800, -3800, 800,
     {}, {}},
    // 3 Goal (End): 0x4C4598 / 0x545214
    {kPitchZones, 63000, 58000, 1500, 64000, 50, 50, {}, {}, {}, kGoalPitchKeys, kGoalPitchMax, kGoalPitchMin, {0, 0, 0, 0}, {0, 0, 0, 0},
     160, 100, 32768, 63200, 30, {0, 0, 0}, 50, 1, 61000, 3500, 20, {}, kLead200, kLead200, 2, 0, 700, -1350, 20, 64, -1800, 1800, -3900,
     900, kGoalH, kGoalH},
    // 4 Stadium: 0x4C4778 / 0x5452B8
    {kYawBox | kPitchBox | kPitchKeyX | kYawZones | kPitchZones, 62000, 59500, 13500, 6000, 50, 40, kStadYawKeys, kStadYawMax, kStadYawMin,
     kXKeys, kStadPitchMax, kStadPitchMin, {-2000, 1600, -3250, 3500}, {-2000, 1000, -4000, 4000}, 240, 100, 32768, 62200, 25, {0, 0, 0},
     100, 5, 4500, 10500, 20, {}, kLead200, kLead200, 0, 1000, 700, -1100, 32, 64, 0, 2900, -3450, 1350, {}, {}},
    // 5 Shoulder: 0x4C4A68 / 0x545338
    {0, 63000, 62000, 10500, 3000, 50, 50, {}, {}, {}, {}, {}, {}, {0, 0, 0, 0}, {0, 0, 0, 0}, 160, 100, 32768, 63500, 30, {0, 0, 0}, 50, 1,
     3000, 8200, 20, {}, kLead150, kLead150, 0, 950, 600, -1650, 24, 64, -750, 2750, -3850, 2450, {}, {}},
    // 6 Ball Cam (BallCam_update 0x4E90B4) has its own update; this row is unused
    {0, 0, 0, 0, 0, 1, 1, {}, {}, {}, {}, {}, {}, {0, 0, 0, 0}, {0, 0, 0, 0}, 0, 0, 0, 0, 1, {0, 0, 0}, 0, 0, 0, 0, 1, {}, {}, {}, 0, 0, 240, 0,
     1, 1, 0, 0, 0, 0, {}, {}},
    // 7 Tower: 0x4C3EE0 / 0x545058 (flags 0x6000: zones off)
    {kPitchKeyX | 0x2000, 57500, 56500, 17600, 15000, 65, 50, {}, {}, {}, {}, {}, {}, {0, 0, 0, 0}, {0, 0, 0, 0}, 200, 100, 49152, 58500, 30,
     {0, 0, 0}, 150, 5, 13500, 19500, 25, kTowerLeadKeys, kLead500, kLead500, 0, 1600, 1520, 0, 24, 64, -150, 3150, -2550, 2550, {}, {}},
};

double rad(int a16) { return double(a16) * 2.0 * std::numbers::pi / kTurn; }
int sin16x(int len, int a16) { return sim::fx(len, sim::Math_sin16(a16)); }
int cos16x(int len, int a16) { return sim::fx(len, sim::Math_cos16(a16)); }
int hdist(int dx, int dz) { return sim::Math_length(dx, dz); }
int wrap16(int a) { return a & 0xFFFF; }
int signed16(int a) { return std::int16_t(std::uint16_t(a)); }
int absDiff16(int a, int b) { return std::abs(signed16(a - b)); } // Angle16_absDiff 0x4C2F80

struct Angles {
    int yaw, pitch;
};
// Cam_anglesTo 0x4C2F04: d = eye - target.
Angles anglesTo(glm::ivec3 eye, glm::ivec3 t) {
    glm::ivec3 d = eye - t;
    int hd = hdist(d.x, d.z);
    return {wrap16(0x18000 - atan2_16(d.x, d.z)), wrap16(0x10000 - atan2_16(d.y, hd))};
}

int zoneOf(int key, std::span<const int> thresholds) {
    int i = 0;
    for (int t : thresholds) i += key >= t;
    return i;
}

bool inBox(const int b[4], glm::ivec3 p) { return p.x > b[0] && p.x < b[1] && p.z > b[2] && p.z < b[3]; }

glm::ivec3 toInt(glm::vec3 v) { return {int(v.x), int(v.y), int(v.z)}; }

} // namespace

int atan2_16(int y, int x) { return sim::Math_atan2_16(y, x); } // 0x461A10: +-0x8000 at -x

int follow16(int cur, int target, int div, int& vel, int frames) {
    int diff = signed16(target - cur);
    vel = (diff / div + vel) / 2; // C division truncates toward zero, as Watcom's idiv
    int step = vel * frames;
    if ((diff >= 0 && step > diff) || (diff < 0 && step < diff)) step = diff;
    return wrap16(cur + step);
}

int clampYaw16(int a, int A, int B) {
    if (A < B) return a < 0x8000 ? std::min(a, A) : std::max(a, B); // window wraps through 0
    if (a > A) a = A;
    if (a < B) a = B;
    return a;
}

int clampPitch16(int a, int A, int B) {
    if (A < B) return a < 0x8000 ? std::min(a, A) : std::max(a, B);
    if (a < 0x8000) return A;
    if (a > A) a = A;
    if (a < B) a = B;
    return a;
}

glm::vec3 cameraForward(int yaw16, int pitch16) {
    double y = rad(yaw16), p = rad(pitch16);
    return {float(-std::sin(y) * std::cos(p)), float(std::sin(p)), float(std::cos(y) * std::cos(p))};
}

float verticalFovDeg4x3(int fovHalf16) {
    return float(2.0 * std::atan(std::tan(rad(fovHalf16)) * 3.0 / 4.0) * 180.0 / std::numbers::pi);
}

int padOrientation(int exeMode, int yaw16) { // 0x45A448
    const int y = yaw16 & 0xFFFF;
    if (exeMode == 0 || exeMode == 1 || exeMode == 0x18) return 1; // tele, sideline, throw-in
    if (exeMode == 6) return y > 0x4000 && y <= 0xC000 ? 2 : 0;    // ball cam: one axis only
    if (exeMode == 4 || exeMode == 5) return 0;
    return y <= 0x2000 ? 0 : y <= 0x6000 ? 1 : y <= 0xA000 ? 2 : y <= 0xE000 ? 3 : 0;
}

// User camera update (stub 0x4E9640 and siblings): FOV glide step, the follow camera on the work
// values (reset when 0x589C50 & 2), then Cam_publish 0x4E8880 (eye and angles snap, cam+0x14 = 1).
void MatchCamera::userUpdate(const MatchSnapshot& s, int frames) {
    // Modes 0..8 run their own update; mode 19 runs the user camera's (0x48C3D4 via table 0x583408).
    const CameraMode mode = exeMode_ <= 8 ? CameraMode(exeMode_) : mode_;
    int how = 1;
    if (mode == CameraMode::Ball) how = ballCam(s);
    else stepFov(dt_), follow(s, frames, mode);
    if (how == 0) return;
    cur_.eye = eye_, cur_.yaw = yaw_, cur_.pitch = pitch_;
    tgt_.eye = eye_, tgt_.yaw = yaw_, tgt_.pitch = pitch_;
    if (how == 1) active_[0] = 0; // Cam_publish 0x4E8880; the orbit's 0x4EA144 keeps the position glide
    active_[1] = 0;
    started_ = 1;
}

// BallCam_update 0x4E90B4: behind the ball facing the attacked goal; the side follows the last toucher
// (dead ball) or, after 2.5 s (0x28000) of a slow focus, the possessor; when the possessor attacks the
// other way for 4 s (timer > 0x40000) the camera swings round the ball at 90 deg/s (0x4E9FCC glide).
int MatchCamera::ballCam(const MatchSnapshot& s) {
    const glm::vec2 dims = pitchDimensions(s.pitchSize);
    const int halfW = int(dims.x) / 2, halfL = int(dims.y) / 2;
    smoothBall_ = reset_ ? toInt(s.ball.pos) : (smoothBall_ + toInt(s.ball.pos)) / 2; // 0x544574
    reset_ = false;
    // 0x4E8984: clamp to the pitch; beyond a goal line after a goal (0x46797C), outside replays (0x580DFC), the centre.
    glm::ivec3 b{std::clamp(smoothBall_.x, -halfW, halfW), smoothBall_.y, smoothBall_.z};
    if (b.z > halfL || b.z < -halfL) {
        b.z = std::clamp(b.z, -halfL, halfL);
        if (dv_.valid && dv_.goalState) b = {};
    }
    auto candidate = [&] { return dv_.possessorValid ? dv_.possessorSide : dv_.lastToucherValid ? dv_.lastToucherSide : ballSide_; };
    auto orbitEye = [&](int gz) { // eye 960 behind the ball on the line from (0, gz) and its yaw
        const int a = atan2_16(b.z - gz, b.x);
        eye_ = {b.x + cos16x(960, a), 240, b.z + sin16x(960, a)};
        return wrap16(atan2_16(eye_.z - gz, eye_.x) + 0x4000);
    };
    if (ballSide_ == -1) ballSide_ = dv_.teamSide[dv_.phaseTeam & 1];
    else if (dv_.phase != 9) ballSide_ = dv_.lastToucherValid ? dv_.lastToucherSide : dv_.possessorValid ? dv_.possessorSide : ballSide_;
    ballSide_ &= 1;
    if (ballTimer_ <= 0x40000) { // steady
        yaw_ = ballYaw_ = orbitEye(ballSide_ ? -0xC80 : 0xC80);
        pitch_ = 0xFA00;
        stepFov(dt_);
        if (avg_.y < 0x80) ballTimer_ += dt_;
        if (ballTimer_ >= 0x28000) {
            if (candidate() == ballSide_) ballTimer_ = 0;
            else ballOrbit_ = 0;
        }
        return 1;
    }
    if (!ballOrbit_) { // start the swing toward the possessor's (else the last toucher's) side
        const int cand = candidate();
        if (cand == ballSide_) return ballTimer_ = 0, 0;
        ballSide_ = cand & 1;
        ballDir_ = (b.x > 0) == (ballSide_ != 0) ? 1 : -1;
        tgt_.eye = eye_, tgt_.yaw = yaw_, tgt_.pitch = pitch_; // 0x4E9FCC: target = work, 4 s, 1 turn
        dur_[0] = 0x40000, elapsed_[0] = 0, inv_[0] = 0x4000, active_[0] |= 1; // inv = 0x10000 / 0x40000
        ballOrbit_ = 1;
        return 0;
    }
    const glm::ivec3 eyeSave = eye_;
    const int tgtYaw = orbitEye(ballSide_ ? -halfL : halfL); // 0x67949C
    eye_ = eyeSave;
    if (!(active_[0] & 1) || dur_[0] - elapsed_[0] - dt_ < 0) return ballOrbit_ = 0, ballTimer_ = 0, 0;
    elapsed_[0] += dt_; // 0x4EA0B4
    const int prog = sim::fx(elapsed_[0], inv_[0]);
    if (elapsed_[0] >= dur_[0]) finishPos();
    const int polar = wrap16(wrap16(ballYaw_ - 0x4000) + ballDir_ * prog);
    eye_ = {b.x + cos16x(960, polar), 240, b.z + sin16x(960, polar)};
    yaw_ = wrap16(atan2_16(eye_.z - b.z, eye_.x - b.x) + 0x4000);
    pitch_ = 0xFA00;
    const int d = wrap16(ballDir_ == 1 ? tgtYaw - ballYaw_ : ballYaw_ - tgtYaw);
    if (d <= prog) ballOrbit_ = 0, ballTimer_ = 0;
    return 2;
}

void MatchCamera::follow(const MatchSnapshot& s, int frames, CameraMode mode) {
    const glm::ivec3 ball = toInt(s.ball.pos);
    const glm::vec2 dims = pitchDimensions(s.pitchSize);
    const int halfW = int(dims.x) / 2, halfL = int(dims.y) / 2;
    const PlayerView* holder = s.possessor >= 0 && s.possessor < int(s.players.size()) ? &s.players[std::size_t(s.possessor)] : nullptr;
    const int holderDir = holder ? s.attackDir[holder->team & 1] : 0;

    // Smoothed ball (CamPos_smoothBall 0x544574): snap on reset, else half-average per tick.
    smoothBall_ = reset_ ? ball : (smoothBall_ + ball) / 2;

    if (mode == CameraMode::Replay) { // OrbitCam_update 0x48D18C
        const glm::ivec3 b{std::clamp(ball.x, -(halfW - 0x80), halfW - 0x80), ball.y, std::clamp(ball.z, -(halfL - 0x80), halfL - 0x80)};
        const int dist = s.camera.orbitDist, limW = halfW + 0x140, limL = halfL + 0x140;
        const int up = sin16x(dist, s.camera.orbitElev);
        int ox = sin16x(dist, s.camera.orbitYaw), oz = -cos16x(dist, s.camera.orbitYaw); // polar 0x48C028
        auto fit = [](int& o, int& other, int b0, int lim) { // scale the offset back onto the limit line
            const int e = b0 + o > lim ? lim : b0 + o < -lim ? -lim : 0;
            if (e) other = int(std::int64_t(other) * (e - b0) / o), o = e - b0;
        };
        fit(ox, oz, b.x, limW);
        fit(oz, ox, b.z, limL);
        eye_ = {b.x + ox, 0, b.z + oz};
        const int hd = hdist(b.x - eye_.x, b.z - eye_.z);
        eye_.y = std::max(0xA0, dist ? int(std::int64_t(b.y + up) * hd / dist) : 0);
        yaw_ = wrap16(s.camera.orbitYaw);
        pitch_ = wrap16(atan2_16(b.y - eye_.y, hd));
        reset_ = false;
        return;
    }

    const ModeParams& m = kModes[std::size_t(mode)];
    // --- position (CamPos_follow 0x5448B8) ---
    int gx = smoothBall_.x + m.offX, gz = smoothBall_.z + m.offZ, yT = m.height;
    if (m.posFlags & 2) {
        if (holder) side_ = holderDir >= 0 ? 1 : 0;
        std::span<const HeightKey> tab = side_ ? m.table1 : m.table0;
        int key = eye_.z, n = int(tab.size()), k = 1;
        while (k < n - 1 && key >= tab[std::size_t(k)].zKey) ++k;
        const HeightKey &a = tab[std::size_t(k - 1)], &c = tab[std::size_t(k)];
        float t = float(key - a.zKey) / float(c.zKey - a.zKey); // 16.16 in the exe, not clamped
        yT = a.y + int(float(c.y - a.y) * t);
        gx += a.xAdd + int(float(c.xAdd - a.xAdd) * t);
        if (!reset_) {
            int q = (yT - eye_.y) / m.hdiv;
            if (q) eye_.y += q * frames;
            else eye_.y += std::clamp(yT - eye_.y, -frames, frames);
        }
    } else {
        eye_.y = m.height;
    }
    if (reset_) {
        eye_ = {std::clamp(smoothBall_.x + m.offX, m.boxX0, m.boxX1), m.height, std::clamp(smoothBall_.z + m.offZ, m.boxZ0, m.boxZ1)};
        velX_ = velZ_ = 0;
    } else {
        gx = std::clamp(gx, m.boxX0, m.boxX1);
        gz = std::clamp(gz, m.boxZ0, m.boxZ1);
        velX_ = (velX_ + (gx - eye_.x) / m.div * frames) / 2;
        velZ_ = (velZ_ + (gz - eye_.z) / m.div * frames) / 2;
        eye_.x += velX_;
        eye_.z += velZ_;
    }

    // --- look-at (FollowCam_computeLookat 0x4C30D8): ball, led ahead of the ball holder ---
    glm::ivec3 look = ball;
    if (leadGate_ && s.phase != 0 && leadGate_ <= frame_) leadGate_ = 0; // 0x4C3293..0x4C32B1
    if (holder && !leadGate_) {
        int i = zoneOf(look.z, m.leadKeys);
        std::span<const int> leads = holderDir >= 0 ? m.lead1 : m.lead0;
        int lead = leads[std::size_t(std::min<int>(i, int(leads.size()) - 1))];
        if (holder->role == Role::Goalkeeper) look.z += holder->pos.z > 0 ? -lead : lead; // flag 0x1000
        else {
            // 0x4C33ED: Math_sinCos16, x -= fx(lead << 16, -s) >> 16, z += fx(lead << 16, c) >> 16.
            sim::Fixed sn, cs;
            sim::Math_sinCos16(int(holder->facing) << 6, &sn, &cs);
            look.x -= sim::fx(lead << 16, -sn) >> 16, look.z += sim::fx(lead << 16, cs) >> 16;
        }
    }
    Angles S = anglesTo(eye_, look);

    // --- angle windows (0x4C37A0 step 5) ---
    bool yawZones = (m.flags & kYawZones) && !((m.flags & kYawBox) && inBox(m.yawBox, ball));
    bool pitchZones = (m.flags & kPitchZones) && !((m.flags & kPitchBox) && inBox(m.pitchBox, ball));
    if (yawZones) {
        int i = zoneOf(ball.z, m.yawZoneKeys);
        S.yaw = clampYaw16(S.yaw, m.yawMax[std::size_t(i)], m.yawMin[std::size_t(i)]);
    } else {
        S.yaw = clampYaw16(S.yaw, m.yawA, m.yawB);
    }
    if (pitchZones) {
        int i = zoneOf((m.flags & kPitchKeyX) ? ball.x : ball.z, m.pitchZoneKeys);
        S.pitch = clampPitch16(S.pitch, m.pitchMax[std::size_t(i)], m.pitchMin[std::size_t(i)]);
    } else {
        S.pitch = clampPitch16(S.pitch, m.pitchA, m.pitchB);
    }

    // --- loose-ball overrides (FollowCam_looseBallOverride 0x4C3634) ---
    if (!holder) {
        glm::ivec3 p = ball;
        if (p.y > m.hiY) {
            p += m.hiOff;
            Angles q = anglesTo(eye_, p);
            if (overrides_ & kHighBall) {
                S.pitch = clampPitch16(q.pitch, m.hiPitchA, m.hiPitchB);
            } else {
                glm::ivec3 d = eye_ - p;
                int raw = wrap16(atan2_16(d.y, hdist(d.x, d.z))); // Cam_anglesToRaw: un-negated (original quirk)
                if (absDiff16(raw, S.pitch) > m.hiTrig) S.pitch = clampPitch16(raw, m.hiPitchA, m.hiPitchB), overrides_ |= kHighBall;
            }
        } else {
            overrides_ &= ~kHighBall;
        }
        Angles q = anglesTo(eye_, p);
        int d = absDiff16(q.yaw, S.yaw);
        if (overrides_ & kLooseYaw) {
            if (d < m.looseOff) overrides_ &= ~kLooseYaw;
        } else if (d > m.looseOn) {
            S.yaw = clampYaw16(q.yaw, m.looseA, m.looseB);
            overrides_ |= kLooseYaw;
        }
    } else {
        overrides_ &= ~(kHighBall | kLooseYaw);
    }

    // --- smoothing (Angle16_follow 0x4C2FC4) ---
    if (reset_) {
        yaw_ = S.yaw, pitch_ = S.pitch, velYaw_ = velPitch_ = 0;
    } else {
        pitch_ = follow16(pitch_, S.pitch, (overrides_ & kHighBall) ? m.hiDiv : m.pitchDiv, velPitch_, frames);
        yaw_ = follow16(yaw_, S.yaw, (overrides_ & kLooseYaw) ? m.looseDiv : m.yawDiv, velYaw_, frames);
    }
    reset_ = false;
}

render::Camera MatchCamera::camera() const {
    render::Camera c;
    c.eye = glm::vec3(cur_.eye);
    c.target = c.eye + cameraForward(cur_.yaw & 0xFFFF, cur_.pitch & 0xFFFF) * 1000.0f;
    c.verticalFovDeg = verticalFovDeg4x3(cur_.fov);
    // The exe projects with near 1 / far 60000 render units (0.25 / 15000 game units, 0x47FBA0) into a
    // linear z buffer; a perspective depth buffer needs a larger near plane for precision.
    c.nearZ = 8.0f;
    c.farZ = 15000.0f;
    c.leftHanded = true;
    return c;
}

} // namespace f99::presentation
