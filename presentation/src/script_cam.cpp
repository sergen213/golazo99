// Cut-scene camera, transcribed from FIFA99.EXE v1.1: event writer Script_execCameraEvent 0x46312C,
// update ScriptCam_update 0x4E821C with its starters 0x4E7EAC / 0x4E8018 / 0x4E80A4 / 0x4E812C /
// 0x4E818C / 0x4E81DC, angle average 0x4E7D60 and Cam_anglesTo 0x4C2F04. Block offsets are the exe
// addresses (0x6632EC + n); tracked-object pointers keep the exe encoding of aiscript.hpp.
// The exe hands the result (cam+0xF4) to the camera smoother 0x4E9954 (call 0x4E8483, ECX = 0): its parts
// 0x4E98CC / 0x4E98F4 / 0x4E991C copy eye, yaw/pitch and FOV into the smoother's from/to slots (cam+0xCC/0xE4,
// +0xC4/0xDC, +0xD8/0xF0) and 0x4E9820 / 0x4E985C / 0x4E9898 copy them on into the current view (cam+0x9C,
// +0x94, +0xA8) and mark the glide finished (+0x190 = +0x184), so the per-frame step (0x4E9DDF: timer >=
// duration -> 0x4E9820 again, never the spline 0x4E9A08) keeps the result unsmoothed — used directly here.
#include "f99/presentation/script_cam.hpp"

#include "f99/presentation/camera.hpp"

#include <cmath>
#include <cstring>

namespace f99::presentation {

namespace {

using u32 = std::uint32_t;
using i32 = std::int32_t;

constexpr u32 B = 0x6632EC;                          // block base (target point +0)
constexpr u32 kOff = 0x6632F8;                       // +0x0C look-at offset
constexpr u32 kFlags = 0x663304, kHi = 0x663305;     // +0x18 flags (word)
constexpr u32 kClock = 0x663308;                     // +0x1C
constexpr u32 kEye = 0x66330C;                       // +0x20 current eye
constexpr u32 kEyeTrack = 0x663318, kEyeOff = 0x66331C;
constexpr u32 kTgtTrack = 0x663328;
constexpr u32 kEyeT0 = 0x66332C, kEyeStart = 0x663330, kEyeDelta = 0x66333C;
constexpr u32 kTgtT0 = 0x663348, kTgtDYaw = 0x66334C, kTgtDPitch = 0x663350;
constexpr u32 kYaw0 = 0x663354, kPitch0 = 0x663358;
constexpr u32 kEyeFrom = 0x66335C, kEyeTo = 0x663368, kTgtFrom = 0x663374, kTgtTo = 0x663380;
constexpr u32 kTgtRate = 0x66338C, kEyeRate = 0x663390;
constexpr u32 kFov = 0x663394, kFovFrom = 0x663398, kFovTo = 0x66339C, kFovDelta = 0x6633A0, kFovRate = 0x6633A4,
              kFovT0 = 0x6633A8;
constexpr u32 kReferee = 0x667668, kPlayer = 0x20000000 + 0xD4;

i32 fdiv16(i32 a, i32 b) { // cdq; idiv; shrd; idiv
    if (b == 0) return 0x10000; // shortcut: the exe faults on a zero glide; treat as finished
    const i32 q = a / b, r = a % b;
    return static_cast<i32>((static_cast<u32>(q) << 16) + static_cast<u32>(static_cast<i32>((std::int64_t(r) << 16) / b)));
}
i32 fmul(i32 a, i32 b) { // imul; shl edx,16; shr eax,16; adc
    const std::int64_t p = std::int64_t(a) * b;
    return static_cast<i32>((p >> 16) + ((p >> 15) & 1));
}
i32 half(i32 v) { return v / 2; } // sar 31; sub; sar 1
i32 progress(i32 now, i32 t0, i32 rate) {
    const i32 t = fdiv16(now - t0, rate);
    return t > 0x10000 ? 0x10000 : t;
}
// 0x4C2F04 (A, B): yaw / pitch of A seen from... d = A - B.
void anglesTo(glm::ivec3 a, glm::ivec3 b, i32& yaw, i32& pitch) {
    const glm::ivec3 d = a - b;
    const int hd = int(std::sqrt(double(d.x) * d.x + double(d.z) * d.z)); // 0x479570
    pitch = (0x10000 - atan2_16(d.y, hd)) & 0xFFFF;
    yaw = (0x10000 - atan2_16(d.x, d.z) + 0x8000) & 0xFFFF;
}
// 0x4E7D60 (EAX old, EDX new): average across the wrap, not re-wrapped.
i32 avgAngle(i32 a, i32 b) {
    i32 s = a + b;
    if (a < 0x4000) {
        if (b > 0xC000) s += 0x10000;
    } else if (a > 0xC000 && b < 0x4000) {
        s += 0x10000;
    }
    return half(s);
}
i32 s16(const std::uint8_t* p) { return std::int16_t(p[0] | p[1] << 8); }

} // namespace

std::int32_t ScriptCam::r32(std::uint32_t a) const {
    i32 v;
    std::memcpy(&v, &blk_[a - B], 4);
    return v;
}
void ScriptCam::w32(std::uint32_t a, std::int32_t v) { std::memcpy(&blk_[a - B], &v, 4); }

glm::ivec3 ScriptCam::tracked(std::uint32_t p, std::span<const glm::ivec3, 23> pos) const {
    if (p == B) return vec(B);
    if (p == kReferee) return pos[22];
    if (p >= kPlayer && (p - kPlayer) % 0x400 == 0 && (p - kPlayer) / 0x400 < 22) return pos[(p - kPlayer) / 0x400];
    return {};
}

void ScriptCam::begin(int yaw16, int pitch16, glm::ivec3 eye, int fovHalf16) {
    blk_.fill(0); // Script_reset 0x462B94
    savedFov_ = fovHalf16; // 0x4E7E94
    smooth_ = 0;
    cut_ = false;
    out_[0] = yaw16, out_[1] = pitch16, out_[2] = eye.x, out_[3] = eye.y, out_[4] = eye.z, out_[5] = fovHalf16;
    tmp_[0] = pitch16, tmp_[1] = yaw16, tmp_[2] = eye.x, tmp_[3] = eye.y, tmp_[4] = eye.z;
    fovI_ = fovHalf16;
    active_ = true;
}

void ScriptCam::apply(const ScriptCamEvent& e) { // 0x46312C
    const std::uint8_t* ev = e.raw;
    const u32 op = u32(ev[0xC] | ev[0xD] << 8);
    const i32 glide = s16(ev + 0xA);
    const glm::ivec3 pos{e.anchor[0] + s16(ev) * e.mirX, e.anchor[1] + s16(ev + 2), e.anchor[2] + s16(ev + 4) * e.mirZ};
    const i32 rate = fdiv16(glide << 16, 0xF0000);
    auto flags = [&](u32 orW, u32 andW) {
        const u32 f = u32(blk_[kFlags - B] | blk_[kFlags - B + 1] << 8);
        const u32 v = ((f | orW) & andW) & 0xFFFF;
        blk_[kFlags - B] = std::uint8_t(v), blk_[kFlags - B + 1] = std::uint8_t(v >> 8);
    };
    auto fovOf = [&] { return ((i32(u32(ev[0] | ev[1] << 8)) << 16) + 0xB4) / 0x168; };
    switch (op) {
    case 4: case 5: case 0xB: // eye
        *at(kHi) |= 8;
        if (glide == 0) { // 0x463451
            cut_ = true;
            wvec(kEye, pos);
            wvec(kEyeTo, vec(kEye));
            wvec(kEyeFrom, vec(kEyeTo));
            *at(kHi) |= 2;
            *at(kFlags) &= 0x36;
            smooth_ |= 1;
        } else {
            wvec(kEyeFrom, vec(kEye));
            wvec(kEyeTo, pos);
            flags(0x288, 0xFFBE);
        }
        w32(kEyeRate, rate);
        break;
    case 9: case 0xA: // look-at point
        *at(kHi) |= 8;
        if (glide == 0) { // 0x4634C1
            cut_ = true;
            wvec(B, pos);
            wvec(kOff, {});
            wvec(kTgtTo, vec(B));
            wvec(kTgtFrom, vec(kTgtTo));
            flags(0x604, ~0x110u);
        } else {
            wvec(kTgtFrom, vec(B));
            wvec(kTgtTo, pos);
            flags(0x310, ~0x404u);
        }
        w32(kTgtRate, rate);
        break;
    case 0xC: case 0xD: // FOV
        *at(kHi) |= 8;
        if (glide == 0) {
            cut_ = true;
            const i32 v = fovOf();
            w32(kFovRate, 0);
            w32(kFov, v);
            w32(kFovTo, v);
            flags(0x220, 0xFFFF);
            w32(kFovFrom, v);
            *at(kHi) &= 0xCF;
        } else { // 0x463559
            w32(kFovFrom, r32(kFov));
            w32(kFovTo, fovOf());
            w32(kFovRate, rate);
            *at(kHi) |= 0x32;
            *at(kFlags) &= 0xDF;
        }
        break;
    case 0x19: case 0x1B: { // track a player / the referee
        const u32 p = e.track == 22 ? kReferee : e.track >= 0 ? kPlayer + u32(e.track) * 0x400 : 0;
        if (e.trackFallback) {
            w32(op == 0x19 ? kEyeTrack : kTgtTrack, i32(kReferee));
        } else if (op == 0x19) {
            flags(0x241, 0xFFFF);
            w32(kEyeTrack, i32(p));
            *at(kFlags) &= 0x77;
        } else {
            w32(kTgtTrack, i32(p));
            flags(0, 0xFAEB);
            smooth_ |= 2;
        }
        break;
    }
    case 0x1A: // 0x463785
        *at(kFlags) &= 0xBE;
        w32(kEyeTrack, 0);
        break;
    case 0x1C: // 0x4635C4
        wvec(B, pos);
        flags(0, 0xFAEB);
        w32(kTgtTrack, i32(B));
        break;
    case 0x1E: // 0x463303
        wvec(kOff, {s16(ev) * e.mirX, s16(ev + 2), s16(ev + 4) * e.mirZ});
        if (r32(kTgtTrack) == 0) w32(kTgtTrack, i32(B));
        *at(kHi) |= 0x42;
        flags(0, 0xFAEB);
        break;
    default: break;
    }
}

void ScriptCam::update(std::int32_t clock, std::span<const glm::ivec3, 23> pos) { // 0x4E821C
    w32(kClock, clock);
    auto lo = [&]() -> std::uint8_t& { return *at(kFlags); };
    auto hi = [&]() -> std::uint8_t& { return *at(kHi); };
    auto eyeTrackPoint = [&] {
        const glm::ivec3 t = tracked(u32(r32(kEyeTrack)), pos);
        return glm::ivec3{t.x + r32(kEyeOff), r32(kEyeOff + 4), t.z + r32(kEyeOff + 8)};
    };
    auto targetPoint = [&] {
        const glm::ivec3 t = tracked(u32(r32(kTgtTrack)), pos);
        return glm::ivec3{t.x + r32(kOff), r32(kOff + 4), t.z + r32(kOff + 8)};
    };
    if (hi() & 2) {
        if (lo() & 0x20) {
            out_[5] = r32(kFov);
            lo() &= 0xDF;
        } else if (hi() & 0x10) { // 0x4E81DC
            w32(kFovT0, r32(kClock));
            w32(kFovDelta, (r32(kFovTo) - r32(kFovFrom)) << 16);
            smooth_ |= 4;
            hi() &= 0xEF;
        }
        if (lo() & 0x80) { // 0x4E8018
            wvec(kEyeStart, vec(kEyeFrom));
            const glm::ivec3 d = vec(kEyeTo) - vec(kEyeFrom);
            wvec(kEyeDelta, {d.x << 16, d.y << 16, d.z << 16});
            w32(kEyeT0, r32(kClock));
            smooth_ |= 3;
            lo() &= 0x7F;
        } else if (lo() & 0x40) { // 0x4E812C
            wvec(kEyeOff, vec(kEye) - tracked(u32(r32(kEyeTrack)), pos));
            smooth_ = 3;
            lo() &= 0xBF;
        }
        if (hi() & 1) { // 0x4E7EAC
            glm::ivec3 a, b;
            const bool tr = lo() & 1;
            if (tr) a = eyeTrackPoint(), b = targetPoint();
            else a = vec((lo() & 8) ? kEyeFrom : kEye), b = vec(kTgtFrom);
            i32 y0, p0;
            anglesTo(a, b, y0, p0);
            w32(kYaw0, y0);
            w32(kPitch0, p0);
            if (!tr) a = vec((lo() & 8) ? kEyeTo : kEye), b = vec(kTgtTo);
            i32 y1, p1;
            anglesTo(a, b, y1, p1);
            w32(kTgtDYaw, (y1 - r32(kYaw0)) << 16);
            w32(kTgtDPitch, (p1 - r32(kPitch0)) << 16);
            hi() &= 0xFE;
            smooth_ |= 2;
            w32(kTgtT0, r32(kClock));
        } else if (hi() & 4) { // 0x4E80A4
            i32 y, p;
            anglesTo(vec(kEye), vec(B) + vec(kOff), y, p);
            w32(kYaw0, y);
            w32(kPitch0, p);
            smooth_ |= 2;
            hi() &= 0xFB;
        } else if (hi() & 0x40) { // 0x4E818C (copies the offset onto itself)
            smooth_ |= 2;
            hi() &= 0xBF;
        }
        hi() &= 0xFD;
    }
    if (!(hi() & 8)) return;
    if (hi() & 0x20) { // FOV glide (0x4E8292, 0x4E84E5)
        const i32 t = progress(r32(kClock), r32(kFovT0), r32(kFovRate));
        const i32 v = r32(kFovFrom) + (fmul(r32(kFovDelta), t) >> 16);
        fovI_ = (smooth_ & 4) ? v : half(fovI_ + v);
        out_[5] = fovI_;
        w32(kFov, fovI_);
    }
    // Eye.
    if (lo() & 8) {
        const i32 t = progress(r32(kClock), r32(kEyeT0), r32(kEyeRate));
        for (int k = 0; k < 3; ++k) {
            const i32 v = r32(kEyeStart + 4 * k) + (fmul(r32(kEyeDelta + 4 * k), t) >> 16);
            tmp_[2 + k] = smooth_ ? v : half(tmp_[2 + k] + v);
        }
        out_[2] = tmp_[2], out_[3] = tmp_[3], out_[4] = tmp_[4];
    } else if (lo() & 1) {
        const glm::ivec3 p = eyeTrackPoint();
        for (int k = 0; k < 3; ++k) tmp_[2 + k] = smooth_ ? p[k] : half(tmp_[2 + k] + p[k]);
        out_[2] = tmp_[2], out_[3] = tmp_[3], out_[4] = tmp_[4];
    } else { // 0x4E8653: straight into the view, 0x67948C.. untouched
        const glm::ivec3 p = vec(kEye);
        out_[2] = p.x, out_[3] = p.y, out_[4] = p.z;
    }
    wvec(kEye, {out_[2], out_[3], out_[4]});
    // Angles.
    const glm::ivec3 eye{out_[2], out_[3], out_[4]};
    i32 yaw = 0, pitch = 0;
    if (lo() & 4) {
        if (lo() & 9) anglesTo(eye, vec(B) + vec(kOff), yaw, pitch);
        else yaw = r32(kYaw0), pitch = r32(kPitch0); // 0x4E8676
    } else if (lo() & 0x10) { // look-at glide
        const i32 t = progress(r32(kClock), r32(kTgtT0), r32(kTgtRate));
        glm::ivec3 tp;
        if (lo() & 1) {
            tp = targetPoint();
        } else {
            for (int k = 0; k < 3; ++k) {
                const i32 f = r32(kTgtFrom + 4 * k);
                tp[k] = f + (fmul((r32(kTgtTo + 4 * k) - f) << 16, t) >> 16);
            }
        }
        anglesTo(eye, tp, yaw, pitch);
    } else {
        anglesTo(eye, targetPoint(), yaw, pitch);
    }
    if (smooth_ & 2) {
        tmp_[1] = yaw;
        tmp_[0] = pitch;
    } else {
        tmp_[1] = avgAngle(tmp_[1], yaw);
        tmp_[0] = avgAngle(tmp_[0], pitch);
    }
    out_[0] = tmp_[1];
    out_[1] = tmp_[0];
    smooth_ = 0;
}

} // namespace f99::presentation
