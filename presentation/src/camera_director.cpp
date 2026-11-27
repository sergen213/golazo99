// Port of the FIFA99.EXE v1.1 camera director (0x467268) and the automatic camera modes 12..24, with
// the camera object's Hermite glide engine (0x4E9820..0x4E9F98). Integer arithmetic exactly as the
// exe: fixmul with the adc rounding of 0x4E99BC, the exe sin/cos/atan2 (simulation Math_* ports).
// Addresses and the mode table: docs/reverse/MATCH_CAMERAS.md, "Camera director".
#include "f99/presentation/camera.hpp"

#include "exe_tables.inc"

#include <cstring>

#include "f99/sim/ball.hpp"

namespace f99::presentation {

namespace {

constexpr std::uint32_t kShotBase = 0x58338C; // shotData_[0]
constexpr int kNoTable = -1;

// imul; shl edx,16; shr eax,16; adc eax,edx
std::int32_t fxmul(std::int32_t a, std::int32_t b) {
    const std::int64_t p = std::int64_t(a) * b;
    return std::int32_t(std::uint32_t(p >> 16) + std::uint32_t((p >> 15) & 1));
}
// cdq; idiv; shrd; idiv (0x4E9B5D, 0x48BF88)
std::int32_t fxdiv(std::int32_t a, std::int32_t b) {
    const std::int32_t q = a / b, r = a % b;
    return std::int32_t(std::uint32_t(q) << 16) + std::int32_t((std::int64_t(r) << 16) / b);
}
std::int32_t half(std::int32_t v) { return (v - (v >> 31)) >> 1; } // sar edx,31; sub; sar 1

struct SC {
    sim::Fixed s, c;
};
SC sinCos(int a) {
    SC r{};
    sim::Math_sinCos16(a, &r.s, &r.c);
    return r;
}
// 0x48C028: *b = dist * cos, *c = dist * sin
void polar(int angle, int dist, std::int32_t& b, std::int32_t& c) {
    const SC t = sinCos(angle);
    b = fxmul(dist, t.c);
    c = fxmul(dist, t.s);
}
// 0x48BF6C: a * tan(angle)
std::int32_t tanMul(int a, int angle) {
    const SC t = sinCos(angle);
    return fxmul(a, fxdiv(t.s, t.c));
}
struct Ang {
    std::int32_t yaw, pitch;
};
// 0x48BFB4
Ang anglesTo(glm::ivec3 eye, glm::ivec3 t) {
    const int yaw = (sim::Math_atan2_16(eye.z - t.z, eye.x - t.x) + 0x4000) & 0xFFFF;
    const int len = sim::Math_length(t.z - eye.z, t.x - eye.x);
    return {yaw, sim::Math_atan2_16(t.y - eye.y, len) & 0xFFFF};
}
glm::ivec3 avg3(glm::ivec3 a, glm::ivec3 b) { return {half(a.x + b.x), half(a.y + b.y), half(a.z + b.z)}; }

// Hermite_coeffs 0x4E9974 / Hermite_eval16 0x4E99BC
void coeffs(std::int32_t* h, std::int32_t p0, std::int32_t p1, std::int32_t m0, std::int32_t m1) {
    h[0] = 2 * p0 - 2 * p1 + m0 + m1;
    h[1] = -(3 * p0) + 3 * p1 - 2 * m0 - m1;
    h[2] = m0;
    h[3] = p0;
}
std::int32_t eval(const std::int32_t* h, std::int32_t s) { return fxmul(fxmul(fxmul(h[0], s) + h[1], s) + h[2], s) + h[3]; }

// 0x4E9B88: the target angle's high word is cleared and wrapped to within half a turn of the current.
void wrapAngle(std::int32_t& tgt, std::int32_t& cur) {
    tgt &= 0xFFFF, cur &= 0xFFFF;
    if (tgt - cur > 0x8000) tgt -= 0x10000;
    if (tgt - cur < -0x8000) tgt = std::int32_t((std::uint32_t(tgt) & 0xFFFF) | (((std::uint32_t(tgt) >> 16) + 1) & 0xFFFF) << 16);
}

} // namespace

// ------------------------------------------------------------------------------- glide engine

void MatchCamera::finishPos() { cur_.eye = tgt_.eye, cur_.posAux = tgt_.posAux, active_[0] = 0, elapsed_[0] = dur_[0]; } // 0x4E9820
void MatchCamera::finishAng() { // 0x4E985C
    cur_.yaw = tgt_.yaw, cur_.pitch = tgt_.pitch, cur_.angAux[0] = tgt_.angAux[0], cur_.angAux[1] = tgt_.angAux[1];
    active_[1] = 0, elapsed_[1] = dur_[1];
}
void MatchCamera::finishFov() { active_[2] = 0, cur_.fov = tgt_.fov, cur_.fovAux = tgt_.fovAux, elapsed_[2] = dur_[2]; } // 0x4E9898
void MatchCamera::snapPos(const Block& w) { tgt_.eye = w.eye, tgt_.posAux = w.posAux, finishPos(); } // 0x4E98CC
void MatchCamera::snapAng(const Block& w) { // 0x4E98F4
    tgt_.yaw = w.yaw, tgt_.pitch = w.pitch, tgt_.angAux[0] = w.angAux[0], tgt_.angAux[1] = w.angAux[1];
    finishAng();
}
void MatchCamera::snapFov(const Block& w) { tgt_.fov = w.fov, tgt_.fovAux = w.fovAux, finishFov(); } // 0x4E991C

void MatchCamera::glidePos(const Block& w, int dur) { // 0x4E9A98 (EAX = 0: from the current view)
    tgt_.eye = w.eye, tgt_.posAux = w.posAux;
    for (int i = 0; i < 3; ++i) coeffs(&herm_[i].a, cur_.eye[i], tgt_.eye[i], cur_.posAux[i], tgt_.posAux[i]);
    dur_[0] = dur, elapsed_[0] = 0, inv_[0] = fxdiv(0x10000, dur), active_[0] |= 1;
}
void MatchCamera::glideAng(const Block& w, int dur) { // 0x4E9B88
    tgt_.yaw = w.yaw, tgt_.pitch = w.pitch, tgt_.angAux[0] = w.angAux[0], tgt_.angAux[1] = w.angAux[1];
    wrapAngle(tgt_.yaw, cur_.yaw);
    wrapAngle(tgt_.pitch, cur_.pitch);
    coeffs(&herm_[3].a, cur_.yaw, tgt_.yaw, cur_.angAux[0], tgt_.angAux[0]);
    coeffs(&herm_[4].a, cur_.pitch, tgt_.pitch, cur_.angAux[1], tgt_.angAux[1]);
    dur_[1] = dur, elapsed_[1] = 0, inv_[1] = fxdiv(0x10000, dur), active_[1] |= 1;
}
void MatchCamera::glideFov(const Block& w, int dur) { // 0x4E9CEC
    tgt_.fov = w.fov, tgt_.fovAux = w.fovAux;
    coeffs(&herm_[5].a, cur_.fov, tgt_.fov, cur_.fovAux, tgt_.fovAux);
    elapsed_[2] = 0, dur_[2] = dur, inv_[2] = fxdiv(0x10000, dur), active_[2] |= 1;
}

// 0x4E9DB4 / 0x4E9E20 / 0x4E9E8C: -1 idle, 1 finished this step, 0 still gliding.
int MatchCamera::stepPos(int dt) {
    if (!(active_[0] & 1)) return -1;
    elapsed_[0] += dt;
    if (elapsed_[0] >= dur_[0]) return finishPos(), 1;
    const int s = fxmul(elapsed_[0], inv_[0]);
    for (int i = 0; i < 3; ++i) cur_.eye[i] = eval(&herm_[i].a, s);
    return 0;
}
int MatchCamera::stepAng(int dt) {
    if (!(active_[1] & 1)) return -1;
    elapsed_[1] += dt;
    if (elapsed_[1] >= dur_[1]) return finishAng(), 1;
    const int s = fxmul(elapsed_[1], inv_[1]);
    cur_.yaw = eval(&herm_[3].a, s);
    cur_.pitch = eval(&herm_[4].a, s);
    return 0;
}
int MatchCamera::stepFov(int dt) {
    if (!(active_[2] & 1)) return -1;
    elapsed_[2] += dt;
    if (elapsed_[2] >= dur_[2]) return finishFov(), 1;
    cur_.fov = eval(&herm_[5].a, fxmul(elapsed_[2], inv_[2]));
    return 0;
}

// --------------------------------------------------------------------------- mode switching

MatchCamera::MatchCamera() { // Cam_init 0x45A128 (+ the first queued mode)
    std::memcpy(shotData_.data(), exe::kCamShotData, shotData_.size());
    queue(int(mode_), 0, 0);
}

void MatchCamera::setMode(CameraMode m) { // 0x40A2EC with EDX = 1
    mode_ = m;
    queue(int(m), 0, 0);
}

void MatchCamera::queue(int mode, int glide, int delay) { // 0x45A4C4: single slot
    if (int(mode_) == 0xB && mode != 0xB) return;
    pendCount_ = 1, pendMode_ = mode, pendGlide_ = glide, pendDelay_ = delay;
}

int MatchCamera::takePending() { // 0x45A50C
    if (pendCount_ - 1 < 0) return exeMode_;
    pendCount_ = 0;
    return pendMode_;
}

void MatchCamera::applyPending() { // 0x45A578
    if (!pendCount_) return;
    pendDelay_ -= dt_;
    if (pendDelay_ > 0) return;
    flags_ &= ~0x4u; // 0x45A430(0)
    if (exeMode_ != pendMode_) {
        ringFill(focus_);
        exeMode_ = pendMode_;
        started_ = pendGlide_;
        reset_ = cut_ = true; // 0x589C50 |= 0x400002
    }
    // 0x45A048: aim marker flag 0x40 (its hook 0x580E08 is the no-op 0x4670F8)
    const bool aim = (exeMode_ == 0x14 || (exeMode_ == 0x16 && (flags_ & 0x20))) && !(flags_ & 0x10);
    flags_ = aim ? flags_ | 0x40u : flags_ & ~0x40u;
    initMode();
    pendCount_ = 0; // single slot: the shift loop moves nothing
}

int MatchCamera::modeFov() const { // 0x45A0A8
    const int f = exe::kCamFov[std::size_t(exeMode_)];
    if (f == -5) return replayFov_;
    if (f == -4) return work_.fov;
    if (f != -1) return f;
    switch (rememberedPhase_) {
    case 1: return 0x1280;
    case 2: return dv_.ball.x >= 0 ? 0x1280 : 0xFF8;
    case 3: return 0x1100; // cam+0x10 == 3 never holds (only Cam_init 0x45A1D6 writes it, 0)
    default: return 0x1540;
    }
}

void MatchCamera::userInit() { // 0x45A52C
    work_.fov = modeFov(), work_.fovAux = 0;
    if (cur_.fov == work_.fov || !started_) snapFov(work_);
    else glideFov(work_, 0x18000);
}

void MatchCamera::initMode() { // table 0x57FB20
    switch (exeMode_) {
    case 12: case 14: case 15: case 21: setPieceInit(); break;
    case 13: followUpInit(); break;
    case 16: penaltyInit(); break;
    case 19: kickOffInit(); break;
    case 20: aimInit(); break;
    case 23: panInit(); break;
    case 24: throwInInit(); break;
    case 25: break; // 0x4E7E94: the app's ScriptCam takes the view (saves the FOV)
    default: userInit(); break;
    }
}

void MatchCamera::updateMode(const MatchSnapshot& s, int frames) { // table 0x57FB88
    switch (exeMode_) {
    case 12: case 14: case 15: case 21: setPieceUpdate(); break;
    case 13: followUpUpdate(); break;
    case 16: penaltyUpdate(); break;
    case 19: userUpdate(s, frames); break; // 0x48C3D4: the user camera's update (table 0x583408)
    case 20: aimUpdate(); break;
    case 23: panUpdate(); break;
    case 24: throwInUpdate(); break;
    // 17 / 18 / 22 are never queued by any caller of 0x45A4C4; 25 = ScriptCam_update in the app
    case 17: case 18: case 22: case 25: break;
    default: userUpdate(s, frames); break;
    }
}

void MatchCamera::tick(const MatchSnapshot& s, int frames) { // Cam_tickAll 0x45A64C
    dt_ = int((std::int64_t(frames) << 16) / 60); // 0x41B90D: 0x20000 / 60 for a two-frame tick
    if (s.dir.valid) snapshot(s.dir);
    if (ringReset_) ringReset_ = 0, ringFill(focus_);
    frame_ = s.dir.valid ? s.dir.frameCounter : frame_ + frames;
    applyPending();
    if (!(flags_ & 0x4)) updateMode(s, frames);
}

// ------------------------------------------------------------------------------ director

void MatchCamera::snapshot(const DirectorView& v) { // 0x467A44 (+ 0x4679CC constants)
    const DirectorView old = dv_;
    dv_ = v;
    if (!v.possessorValid) dv_.possessorPos = old.possessorPos, dv_.possessorFacing = old.possessorFacing, dv_.possessorSide = old.possessorSide;
    if (!v.lastToucherValid) dv_.lastToucherSide = old.lastToucherSide;
    if (!v.partner) dv_.partnerPos = old.partnerPos;
    if (!v.takerValid) dv_.takerPos = old.takerPos, dv_.takerFacing = old.takerFacing, dv_.takerSlot = old.takerSlot;
    if (!v.takerValid || v.takerSlot != 0) dv_.takerSide = old.takerSide; // 0x666F14 only for slot 0
    ringAverage(); // 0x467D94 (no replay inside the game camera; see MATCH_CAMERAS.md)
}

void MatchCamera::ringFill(glm::ivec3 p) { // 0x468094
    for (auto& r : ring_) r = p;
    ringIndex_ = 0;
    avg_ = p;
}

void MatchCamera::ringAverage() { // 0x467D3C
    glm::ivec3 sum{};
    for (const auto& r : ring_) sum += r;
    avg_ = sum / 20;
}

void MatchCamera::focusStep() { // 0x467E5C
    focus_ = dv_.focus;
    const int n = dv_.frames ? dv_.frames : 2;
    glm::ivec3 t = focus_;
    // 0x580E18 / 0x580E20 are 0: x and z hold inside a +0x20 dead band
    const int dx = focus_.x - lastFocus_.x, dz = focus_.z - lastFocus_.z;
    if (dx > 0 && dx <= 0x20) t.x = lastFocus_.x;
    if (dz > 0 && dz <= 0x20) t.z = lastFocus_.z;
    const glm::ivec3 d = t - lastFocus_;
    lastFocus_ = t;
    for (int k = n - 1; k >= 0; --k) {
        glm::ivec3 p;
        for (int i = 0; i < 3; ++i) p[i] = (t[i] - d[i] * k / n) & ~7;
        ring_[std::size_t(ringIndex_)] = p;
        if (++ringIndex_ == 20) ringIndex_ = 0;
    }
}

void MatchCamera::onTrigger(int id, const DirectorView& v) { // 0x467268
    snapshot(v);
    int mode = 0, glide = 0, delay = 0;
    bool q = false;
    const int phase = dv_.phase, rt = dv_.restartType, user = int(mode_);
    switch (id) {
    case 0:
        if (exeMode_ < 0x14) {
            if (exeMode_ == 0x10 && (rt == 6 || dv_.gameMode == 1)) {
            } else if (retPending_) {
                q = true, mode = user, delay = retDelay_, glide = retGlide_;
            }
        } else if (exeMode_ == 0x14 || exeMode_ == 0x16) {
            flags_ &= ~0x10u;
            q = true, mode = user;
        } else if (retPending_) {
            q = true, mode = user, delay = retDelay_, glide = retGlide_;
        }
        retPending_ = 1, retGlide_ = 1, retDelay_ = 0;
        break;
    case 0x14:
        flags_ &= ~0x4u;
        switch (rt) {
        case 0:
            retDelay_ = 0, retPending_ = 1, retGlide_ = 1;
            if (exeMode_ != 0x13) q = true, mode = 0x13, glide = 1;
            break;
        case 1: q = true, mode = 0xF, retDelay_ = 0, retPending_ = 1, retGlide_ = 1; break;
        case 2: q = true, mode = 0xE, retGlide_ = 0, retDelay_ = 0, retPending_ = 1; break;
        case 3: q = true, mode = 0xC, retGlide_ = user == 6, retPending_ = 1, retDelay_ = 0x13333; break;
        case 4:
            if (dv_.gameMode == 1) retPending_ = 0, retGlide_ = 1;
            else retPending_ = 1, retGlide_ = user == 6;
            retDelay_ = 0x10000, q = true, mode = 0x10;
            break;
        case 5: retPending_ = 1, retGlide_ = user == 6, retDelay_ = 0x3333, q = true, mode = 0x15, glide = 1; break;
        case 6: retPending_ = 0, retDelay_ = 0, retGlide_ = 1, q = true, mode = 0x10; break;
        default: break;
        }
        break;
    case 0x15:
    case 0x1D: q = true, mode = 0x10; break;
    case 0x16:
        flags_ &= ~0x30u;
        if (phase == 3) {
            retPending_ = 1, rememberedPhase_ = 3, q = true, mode = 0xD;
        } else if (phase == 9) {
        } else if (dv_.phaseTeamHumans > 0 || phase == 2 || phase == 5) {
            retPending_ = 1, rememberedPhase_ = phase;
            if (exeMode_ != 0xD) q = true, mode = 0xD, glide = exeMode_ != 0x14;
        } else {
            retPending_ = 0, q = true, mode = user, glide = user != 6;
        }
        break;
    case 0x17:
        if (phase == 9) break;
        rememberedPhase_ = phase;
        flags_ = (flags_ & ~0x10u) | 0x20u;
        q = true, mode = 0x14;
        break;
    case 0x18:
        if (phase == 9) break;
        rememberedPhase_ = phase;
        flags_ = (flags_ | 0x10u) & ~0x20u;
        if (rt == 1 && dv_.phaseTeamHumans > 0) retPending_ = 1, retGlide_ = 0, retDelay_ = 0;
        q = true;
        if (phase != 1) mode = 0x14;
        else mode = 0x18, glide = exeMode_ == 0xF;
        break;
    case 0x19:
        flags_ &= ~0x40u; // 0x45A048(0)
        if (exeMode_ == 0x14) flags_ |= 0x400u; // 0x48CDE8
        break;
    case 0x1F: focusStep(); break;
    case 0x20:
        ringReset_ = 1;
        flags_ &= ~0x200u; // every camera
        if (phase == 5) rememberedPhase_ = 5, takePending(), q = true, mode = 0xD;
        break;
    case 0x25:
        q = true;
        if (exeMode_ == 0x19 && rt == 0) mode = 0x13, glide = 1;
        else mode = takePending();
        break;
    case 0x26: retGlide_ = 0, retDelay_ = 0, retPending_ = 1, q = true, mode = 0x17, glide = 1; break;
    case 0x2D:
        retPending_ = 1, retGlide_ = 0, retDelay_ = 0;
        ringFill({0, 0, 0}); // 0x4679A0 (0x580E0C..14 = 0); 0x666E30 = 0
        focus_ = avg_;
        q = true, mode = 0x19;
        break;
    case 0x2E: reset_ = cut_ = true; break; // 0x4E8860 (FOV restore by the app) + 0x589C52 |= 0x40
    default: break;
    }
    if (q) queue(mode, glide, delay);
}

// -------------------------------------------------------------------------------- shot engine

// 0x45A734. `table` = offset into shotData_ (kNoTable = null); records are 0x2C bytes.
void MatchCamera::shot(int flags, int table, const glm::ivec3* eo, const glm::ivec3* to) {
    auto u8 = [&](int o) { return int(shotData_[std::size_t(o)]); };
    auto i16 = [&](int o) { return int(std::int16_t(std::uint16_t(u8(o) | u8(o + 1) << 8))); };
    auto u16 = [&](int o) { return u8(o) | u8(o + 1) << 8; };
    auto i32 = [&](int o) { return std::int32_t(std::uint32_t(u16(o)) | std::uint32_t(u16(o + 2)) << 16); };
    if (flags & 0x800) {
        flags_ |= 0x180u, shotIndex_ = 0, flags_ &= ~0x200u;
        if (table == kNoTable) return void(shotWait_ = 0);
        if (u8(table + 9) & 2) flags_ |= 0x200u;
        shotWait_ = i32(table);
    }
    for (;;) {
        if (!(flags_ & 0x80)) return;
        if (!(flags & 0x1000)) {
            if (flags & 0x2000) shotIndex_ = 0, shotWait_ = 0, flags_ &= ~0x380u;
            return;
        }
        const int r = table + shotIndex_ * 0x2C;
        if (flags_ & 0x200) return;
        if (shotWait_ > 0) return void(shotWait_ -= dt_);
        glm::ivec3 tgt{i16(r + 0x16), i16(r + 0x18), i16(r + 0x1A)};
        if (to) tgt.x += to->x, tgt.z += to->z;
        const int f9 = u8(r + 9);
        auto next = [&] { // 0x45A967 / 0x45AB8A
            if (f9 & 0x80) return shotIndex_ = 0, shotWait_ = 0, flags_ &= ~0x380u, false;
            ++shotIndex_;
            if (u8(r + 0x2C + 9) & 2) flags_ |= 0x200u;
            shotWait_ = i32(r + 0x2C);
            return true;
        };
        auto track = [&] { const Ang a = anglesTo(cur_.eye, tgt); work_.yaw = a.yaw, work_.pitch = a.pitch, snapAng(work_); };
        if (flags_ & 0x100) {
            work_.eye = {i16(r + 0xA), i16(r + 0xC), i16(r + 0xE)};
            if (eo) work_.eye.x += eo->x, work_.eye.z += eo->z;
            work_.posAux = {i16(r + 0x10), i16(r + 0x12), i16(r + 0x14)};
            if (f9 & 0x40) {
                work_.yaw = u16(r + 0x1C), work_.angAux[0] = i16(r + 0x1E), work_.pitch = i32(r + 0x20);
            } else {
                const Ang a = anglesTo(work_.eye, tgt);
                work_.yaw = a.yaw, work_.pitch = a.pitch, work_.angAux[0] = i16(r + 0x1E);
            }
            work_.angAux[1] = i16(r + 0x24), work_.fov = u16(r + 0x26), work_.fovAux = i16(r + 0x28);
            const int dur = i32(r + 4);
            if ((shotIndex_ == 0 && started_ == 0) || dur == 0) { // cut (FOV untouched)
                snapPos(work_);
                if (f9 & 4) {
                    const Ang a = anglesTo(cur_.eye, tgt);
                    work_.yaw = a.yaw, work_.pitch = a.pitch;
                }
                snapPos(work_), snapAng(work_);
                next();
                return;
            }
            flags_ &= ~0x100u;
            glidePos(work_, dur);
            if (!(f9 & 4)) glideAng(work_, dur);
            glideFov(work_, dur);
        }
        if (!(active_[0] & 1)) return;
        const int left = (dur_[0] - elapsed_[0]) - dt_;
        if (left > 0) {
            stepPos(dt_), stepFov(dt_);
            if (f9 & 4) track();
            else stepAng(dt_);
            return;
        }
        finishPos();
        if (f9 & 4) track();
        else finishAng();
        finishFov();
        dt_ = -left; // leftover time runs the next record in this tick (0x45AB78)
        if (f9 & 0x80) {
            shotIndex_ = 0, shotWait_ = 0, flags_ &= ~0x380u;
            return;
        }
        flags_ |= 0x100u;
        next();
        if (dt_ <= 0) return;
        ++flags; // recursion 0x45ABCE with EAX + 1
    }
}

// ------------------------------------------------------------------------------ modes 12/14/15/21

void MatchCamera::setPieceInit() { // 0x48C068
    flags_ |= 0x200u;
    if (dv_.phase == 3) return;
    savedRestart_ = dv_.restartPos;
    flags_ |= 0x200u;
    variant_ = variant_ % 3 + 2;
}

void MatchCamera::setPieceUpdate() { // 0x48C0B4
    if (flags_ & 0x200) return; // held until trigger 0x20
    work_.fovAux = 0, work_.angAux[0] = work_.angAux[1] = 0, work_.posAux = {};
    auto u16 = [&](std::uint32_t a) { const auto o = a - kShotBase; return int(shotData_[o] | shotData_[o + 1] << 8); };
    std::uint32_t rec;
    int yaw;
    glm::ivec3 org;
    if (dv_.phase == 3) {
        rec = 0x5833A2;
        yaw = u16(0x5833AA + 2 * (dv_.restartPos.z > 0 ? 1 : 0));
        if (dv_.f258 == 0) org = focus_;
        else org = dv_.restartPos, org.z += org.z >= 0 ? 0x70 : -0x70;
    } else {
        rec = 0x58339A;
        yaw = u16(kShotBase + 2 * std::uint32_t(variant_));
        org = dv_.f258 == 0 ? focus_ : savedRestart_;
        if (variant_ < 2) org.x = savedRestart_.x;
    }
    work_.fov = u16(rec + 4), work_.pitch = u16(rec + 2), work_.yaw = yaw;
    polar(work_.yaw, u16(rec), work_.eye.z, work_.eye.x);
    work_.eye.x += org.x;
    work_.eye.z = org.z - work_.eye.z;
    work_.eye.y = tanMul(u16(rec), 0x10000 - u16(rec + 2)) + u16(rec + 6);
    if (dv_.phase != 3 && variant_ < 2 && dv_.f258 == 0) {
        const Ang a = anglesTo(work_.eye, focus_);
        work_.yaw = a.yaw, work_.pitch = a.pitch;
    }
    snapAll(work_);
}

// --------------------------------------------------------------------------------- mode 13

int MatchCamera::followUpYaw() const { // 0x48C3E4
    switch (rememberedPhase_) {
    case 1: return ((-dv_.takerFacing) & 0x3FF) << 6;
    case 3: return ((-dv_.possessorFacing) & 0x3FF) << 6;
    case 5: {
        const int goalZ = dv_.takerSide == 1 ? -dv_.halfLength : dv_.halfLength;
        return (sim::Math_atan2_16(dv_.restartPos.z - goalZ, dv_.restartPos.x) + 0x4000) & 0xFFFF;
    }
    default: return 0x4000;
    }
}

void MatchCamera::followUpInit() { // 0x48C49C
    work_.fov = modeFov(), work_.fovAux = 0;
    const auto at = [](std::uint32_t a) { return int(a - kShotBase); };
    switch (rememberedPhase_) {
    case 1: shotTable_ = at(dv_.ball.x >= 0 ? 0x5834BC : 0x583490); break;
    case 2: shotTable_ = at(dv_.ball.x >= 0 ? (dv_.ball.z >= 0 ? 0x58356C : 0x583540) : (dv_.ball.z >= 0 ? 0x583514 : 0x5834E8)); break;
    case 3: shotTable_ = at(dv_.ball.z >= 0 ? 0x583464 : 0x583438); break;
    case 5: { // 0x48C58F rewrites the free-kick record 0x583598
        shotTable_ = at(0x583598);
        auto w16 = [&](int o, int v) { shotData_[std::size_t(shotTable_ + o)] = std::uint8_t(v), shotData_[std::size_t(shotTable_ + o + 1)] = std::uint8_t(v >> 8); };
        w16(0x20, 0xF618), w16(0x22, 0);
        const int yaw = followUpYaw() & 0xFFFF;
        w16(0x1C, yaw);
        std::int32_t z, x;
        polar(yaw, 0x3E0, z, x);
        w16(0xA, x), w16(0xC, 0x180), w16(0xE, -z);
        break;
    }
    default: break;
    }
    if (cur_.fov != work_.fov && started_) glideFov(work_, 0x18000);
    else snapFov(work_);
    shot(0x800, shotTable_, nullptr, nullptr);
}

void MatchCamera::followUpUpdate() { // 0x48C62C
    const auto glideOrStart = [&] { return (active_[0] & 1) || (flags_ & 0x100); };
    const int t = shotTable_;
    auto i16 = [&](int o) { return int(std::int16_t(std::uint16_t(shotData_[std::size_t(t + o)] | shotData_[std::size_t(t + o + 1)] << 8))); };
    switch (rememberedPhase_) {
    case 1: { // throw-in
        const glm::ivec3 o = savedRestart_;
        if (glideOrStart()) shot(0x1000, t, &savedRestart_, &savedRestart_);
        if (dv_.f258 == 2) return snapPos(work_), snapAng(work_);
        int yaw = followUpYaw();
        if (savedRestart_.x < 0) yaw = (yaw + 0x7FA6) & 0xFFFF;
        if (yaw > 0x7FA6 && yaw < 0xC000) yaw = 0x7FA6;
        else if (yaw >= 0xC000 && yaw <= 0xFFFF) yaw = 0;
        const int dist = i16(0xA);
        std::int32_t z, x;
        polar(yaw, dist, z, x);
        x += o.x, z = o.z - z;
        if (savedRestart_.x < 0) {
            const int lim = dv_.halfLength + 0x140;
            if (-lim > z) z = -lim;
            else if (lim < z) z = lim;
            const int dz = z - o.z;
            x = o.x + int(sim::Math_isqrt(std::uint32_t(dist * dist - dz * dz)));
            yaw = (sim::Math_atan2_16(dz, x - o.x) + 0x4000) & 0xFFFF;
        }
        work_.eye = {x, i16(0xC), z};
        work_.yaw = yaw;
        work_.pitch = sim::Math_atan2_16(i16(0x18) - work_.eye.y, i16(0xA)) & 0xFFFF;
        snapPos(work_), snapAng(work_);
        return;
    }
    case 2: // corner
        if (glideOrStart()) return shot(0x1000, t, &dv_.restartPos, &dv_.restartPos);
        return snapPos(work_), snapAng(work_);
    case 3: // goal kick (0x48C8B5: the keeper hook 0x580E04 is a no-op)
        if (glideOrStart()) shot(0x1000, t, &dv_.restartPos, nullptr);
        return;
    case 5: { // free kick
        const glm::ivec3 aim{dv_.restartPos.x, 0, 0};
        return shot(0x1000, t, &dv_.restartPos, &aim);
    }
    default: return snapPos(work_), snapAng(work_);
    }
}

// --------------------------------------------------------------------------------- mode 16

void MatchCamera::penaltyInit() { // 0x48C290
    shot(0x800, kNoTable, nullptr, nullptr);
    work_.fov = 0x848, work_.fovAux = 0;
    snapFov(work_);
}

void MatchCamera::penaltyUpdate() { // 0x48C2D0
    if (!(active_[0] & 1) && !(flags_ & 0x100)) return snapPos(work_), snapAng(work_);
    if (dv_.ball.z > 0) shot(0x1000, int(0x5833B0 - kShotBase), &dv_.penSpot[1], &dv_.penSpot[1]);
    else shot(0x1000, int(0x5833DC - kShotBase), &dv_.penSpot[0], &dv_.penSpot[0]);
}

// --------------------------------------------------------------------------------- mode 19

void MatchCamera::kickOffInit() { // 0x48C334
    work_.fov = int(mode_) == 0xB ? work_.fov : exe::kCamFov[std::size_t(mode_)];
    work_.fovAux = 0;
    if (!started_) {
        snapFov(work_);
    } else {
        cur_.fov = work_.fov + 0x5DC;
        ringFill(focus_);
        glideFov(work_, 0x28000);
    }
    leadGate_ = frame_ + 0x3C;
    reset_ = cut_ = true;
}

// --------------------------------------------------------------------------------- mode 20

void MatchCamera::aimInit() { // 0x48CDF0
    flags_ &= ~0x400u;
    aimYaw_ = dv_.phase == 5 ? (dv_.takerSide == 1 ? 0x8000 : 0) : 0x4000;
    work_.fov = modeFov(), work_.fovAux = 0;
    if (cur_.fov != work_.fov && started_) glideFov(work_, 0x18000);
    else snapFov(work_);
}

void MatchCamera::aimUpdate() { // 0x48CE70
    const int limZ = dv_.halfLength - 0x140, limX = dv_.halfWidth - 0x1E0;
    glm::ivec3 p = (flags_ & 0x400) ? dv_.restartPos : (flags_ & 0x10) ? dv_.partnerPos : dv_.setPieceAim;
    if (-limX > p.x) p.x = -limX;
    else if (limX < p.x) p.x = limX;
    if (-limZ > p.z) p.z = -limZ;
    else if (limZ < p.z) p.z = limZ;
    work_.pitch = 0xEB58, work_.yaw = aimYaw_;
    polar(work_.yaw, 0x480, work_.eye.z, work_.eye.x);
    work_.eye.x += p.x;
    work_.eye.z = p.z - work_.eye.z;
    work_.eye.y = tanMul(0x480, 0x14A8);
    snapPos(work_), snapAng(work_);
    stepFov(dt_);
}

// --------------------------------------------------------------------------------- mode 23

void MatchCamera::panInit() { // 0x4E7DA8
    work_.fov = 0x120C, work_.fovAux = 0;
    work_.eye = {0, 0xA0, 0}, work_.posAux = {};
    work_.pitch = 0x4AA, work_.angAux[0] = work_.angAux[1] = 0;
    if (!started_) snapAll(work_);
    else glideAll(work_, 0xA0000);
}

void MatchCamera::panUpdate() { // 0x4E7E3C
    if (active_[0] & 1) {
        stepPos(dt_), stepAng(dt_), stepFov(dt_);
        return;
    }
    work_.yaw = ((fxmul(0x12C0000, dt_) >> 16) + work_.yaw) & 0xFFFF;
    snapAll(work_);
}

// --------------------------------------------------------------------------------- mode 24

void MatchCamera::throwInInit() { // 0x48C8E8
    work_.fov = modeFov(), work_.fovAux = 0;
    if (started_ != 1) return snapFov(work_);
    glm::ivec3 a, b;
    int dist;
    if (dv_.restartPos.x > 0) a = dv_.restartPos, b = dv_.partnerPos, work_.eye.y = 0x170, dist = 0x320;
    else a = dv_.partnerPos, b = dv_.restartPos, dist = 0x3C0, work_.eye.y = 0x140;
    const int ang = sim::Math_atan2_16(b.z - a.z, a.x - b.x);
    polar(ang, dist, work_.eye.x, work_.eye.z);
    work_.eye.x += a.x;
    work_.eye.z = a.z - work_.eye.z;
    b.y = 0;
    const Ang r = anglesTo(work_.eye, b);
    work_.yaw = r.yaw, work_.pitch = r.pitch;
    m24Id_ = 0;
    glideAll(work_, 0x20000);
}

void MatchCamera::throwInUpdate() { // 0x48CA18
    glm::ivec3 t = dv_.restartPos.x > 0 ? dv_.partnerPos : dv_.restartPos - glm::ivec3(0x60, 0, 0);
    t.y = 0;
    if (active_[0] & 1) {
        stepPos(dt_), stepAng(dt_), stepFov(dt_);
        return;
    }
    const bool same = m24Id_ == dv_.partner;
    if (same) m24Partner_ = avg3(m24Partner_, dv_.partnerPos), m24Restart_ = avg3(m24Restart_, dv_.restartPos);
    else m24Partner_ = dv_.partnerPos, m24Restart_ = dv_.restartPos;
    glm::ivec3 a;
    int dist;
    if (dv_.restartPos.x > 0) a = m24Restart_, a.x += 0x40, work_.eye.y = 0x170, dist = 0x320;
    else a = m24Partner_, dist = 0x3C0, work_.eye.y = 0x140;
    std::int32_t px, pz;
    polar(sim::Math_atan2_16(t.z - a.z, a.x - t.x), dist, px, pz);
    if (same) m24Dx_ = half(m24Dx_ + px), m24Dz_ = half(m24Dz_ + pz);
    else m24Dx_ = px, m24Dz_ = pz;
    work_.eye.x = a.x + m24Dx_;
    work_.eye.z = a.z - m24Dz_;
    if (same) m24Tgt_ = avg3(m24Tgt_, t), m24Eye_ = avg3(m24Eye_, work_.eye);
    else m24Tgt_ = t, m24Eye_ = work_.eye;
    const Ang r = anglesTo(m24Eye_, m24Tgt_);
    m24Yaw_ = r.yaw, m24Pitch_ = r.pitch; // 0x48CDB4 averages with 0x4E7D60 but stores the raw angles
    m24Id_ = dv_.partner;
    work_.yaw = m24Yaw_, work_.pitch = m24Pitch_;
    snapPos(work_), snapAng(work_);
}

} // namespace f99::presentation
