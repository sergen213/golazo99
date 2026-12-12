// Skeleton pose evaluation and forward kinematics of FIFA99.EXE v1.1, ported from the disassembly:
// key decode 0x5034F0 (codecs 0x54CDE4 / 0x54CEB4), pose sampling 0x500BB0 / 0x501178 / 0x501B58 /
// 0x502338 (+ quaternion hemisphere 0x5010C4), normalise 0x5019F4, head yaw 0x502EDC, head pitch
// 0x503084 and FK 0x503430 / 0x5032AC / 0x46DF80 / 0x54CBC4. All arithmetic is the exe's 32-bit
// integer math (wrapping imul, `sar`, rounding fx).
#include "f99/sim/skeleton.hpp"

#include "f99/sim/ball.hpp" // Math_isqrt 0x485800

#include <bit>
#include <utility>

namespace f99::sim {

namespace {

using u32 = std::uint32_t;

// exe 0x58e4d8, 16 x i32 (tools/sim-tables/dump.py): mirrored pose slot (left/right limbs swapped).
constexpr std::int32_t kMirrorSlot[16] = {0, 1, 2, 3, 7, 8, 9, 4, 5, 6, 13, 14, 15, 10, 11, 12};
// exe 0x58e518, 16 x i32 (tools/sim-tables/dump.py): parent pose slot, -1 = root.
constexpr std::int32_t kParent[16] = {-1, 0, 1, 2, 1, 4, 5, 1, 7, 8, 0, 10, 11, 0, 13, 14};
// exe 0x54cc40, 89 x i32 (tools/sim-tables/dump.py): codec 0x54CEB4 step sizes.
constexpr std::int32_t kAdpcmStep[89] = {
    7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,    25,    28,
    31,    34,    37,    41,    45,    50,    55,    60,    66,    73,    80,    88,    97,    107,   118,
    130,   143,   157,   173,   190,   209,   230,   253,   279,   307,   337,   371,   408,   449,   494,
    544,   598,   658,   724,   796,   876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,
    2272,  2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845,  8630,
    9493,  10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767,
};
// exe 0x54cda4, 16 x i32 (tools/sim-tables/dump.py): codec 0x54CEB4 step index change per nibble.
constexpr std::int32_t kAdpcmIndex[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};

std::int32_t wrap(std::int64_t v) { return static_cast<std::int32_t>(static_cast<u32>(v)); }

// `sub; imul reg,t; sar 4; add`: a + ((b - a) * t >> 4), all 32-bit.
std::int32_t lerp16(std::int32_t a, std::int32_t b, std::int32_t t) {
    const std::int32_t d = wrap(static_cast<std::int64_t>(wrap(static_cast<std::int64_t>(b) - a)) * t);
    return wrap(static_cast<std::int64_t>(a) + (d >> 4));
}

// 0x5010C4 (EAX current, EDX new): flip the new quaternion into the current one's hemisphere.
void hemisphere(const std::int32_t a[4], std::int32_t b[4]) {
    const auto sq = [](std::int64_t v) {
        const std::int32_t s = wrap(v) >> 4;
        return static_cast<u32>(s) * static_cast<u32>(s);
    };
    u32 d = 0, s = 0;
    for (int i = 0; i < 4; ++i) {
        d += sq(static_cast<std::int64_t>(a[i]) - b[i]);
        s += sq(static_cast<std::int64_t>(a[i]) + b[i]);
    }
    if (static_cast<std::int32_t>(d << 4) < static_cast<std::int32_t>(s << 4)) return;
    for (int i = 0; i < 4; ++i) b[i] = -b[i];
}

std::uint16_t u16at(std::span<const std::uint8_t> d, std::size_t o) {
    return o + 1 < d.size() ? static_cast<std::uint16_t>(d[o] | (d[o + 1] << 8)) : 0;
}

} // namespace

bool Skel_decodeClip(AnimClip& c, std::span<const std::uint8_t> d) {
    c.pose.clear();
    if (d.size() < 0x24 || u16at(d, 0) != 0x0b01 || !c.keyCount || c.keyCount != u16at(d, 6) || c.flags != u16at(d, 0xe)) return false;
    const std::size_t header = u16at(d, 2);
    if (header < 0x24 || header > d.size() || c.keyCount > (d.size() - header) / 0x14) return false;
    c.channels = u16at(d, 0x10);
    c.tripletMask = u16at(d, 0x1c) | (static_cast<u32>(u16at(d, 0x1e)) << 16);
    c.quatMask = u16at(d, 0x20) | (static_cast<u32>(u16at(d, 0x22)) << 16);
    // Pose_sample consumes one triplet or quaternion for each set slot, not for each declared channel.
    const int triplets = std::popcount(c.tripletMask), rotations = std::popcount(c.quatMask);
    if ((c.tripletMask | c.quatMask) > 0xffff || triplets != u16at(d, 0x14) || rotations != u16at(d, 0x16) ||
        c.channels <= 9 || c.channels != 9 + 3 * triplets + 4 * rotations) return false;
    const std::size_t n = c.channels - 9u;
    std::vector<std::int16_t> pose(static_cast<std::size_t>(c.keyCount) * n);
    // 0x54CEB4 step indices (instance +0x2E4): 0x5034F0 sets them to 0xF when it restarts at key 0
    // only if the clip has flag 0x4000. untraced: without it the exe keeps the instance's stale
    // indices; 0 here. No MOAI.VIV key uses this codec (all 623 compressed clips use 0x54CDE4).
    std::vector<std::int16_t> state(n, (c.flags & 0x4000) ? 0xf : 0);
    std::size_t o = header;
    std::size_t deltaBytes = 0;
    for (std::size_t k = 0; k < c.keyCount; ++k) {
        const std::size_t size = u16at(d, o);
        if (size < 0x14 || size > d.size() - o) return false;
        std::int16_t* row = &pose[k * n];
        const std::int16_t* prev = k ? row - n : nullptr;
        const auto payload = d.subspan(o + 0x14, size - 0x14); // channel 9 / delta stream
        if (k == 0 || (c.flags & 0x8000)) { // 0x5006B0 / 0x5006FC raw blocks
            if (payload.size() < 2 * n) return false;
            for (std::size_t i = 0; i < n; ++i) row[i] = static_cast<std::int16_t>(u16at(payload, 2 * i));
        } else if (u16at(d, o + 2) & 0x2000) { // 0x54CEB4: 4-bit ADPCM per channel, low nibble first
            if (payload.size() < 2 * ((n + 3) / 4)) return false;
            u32 bits = 0;
            for (std::size_t i = 0, p = 0; i < n; ++i) {
                if (!(i & 3)) {
                    bits = static_cast<u32>(static_cast<std::int16_t>(u16at(payload, p))); // movsx
                    p += 2;
                }
                const std::int32_t step = kAdpcmStep[state[i]];
                const u32 nib = bits & 0xf;
                bits >>= 4;
                std::int32_t v = step >> 3;
                if (nib & 1) v += step >> 2;
                if (nib & 2) v += step >> 1;
                if (nib & 4) v += step;
                if (nib & 8) v = -v;
                row[i] = static_cast<std::int16_t>(prev[i] + v);
                std::int16_t s = static_cast<std::int16_t>(state[i] + kAdpcmIndex[nib]);
                state[i] = s < 0 ? 0 : (s > 0x58 ? 0x58 : s);
            }
        } else { // 0x54CDE4: per-channel bit widths (header +0x24 + 9), MSB-first over LE words
            if (!deltaBytes) {
                if (header < 0x24u + c.channels) return false;
                std::size_t bits = 0;
                for (auto width : d.subspan(0x24 + 9, n)) {
                    if (width > 16) return false;
                    bits += width;
                }
                deltaBytes = 2 * ((bits + 15) / 16);
            }
            if (payload.size() < deltaBytes) return false;
            u32 buf = (static_cast<u32>(u16at(payload, 0)) << 16) | u16at(payload, 2);
            std::size_t p = 4;
            u32 pos = 0;
            for (std::size_t i = 0; i < n; ++i) {
                const u32 width = d[0x24 + 9 + i];
                std::int32_t v = prev[i];
                if (width) {
                    v += static_cast<std::int32_t>(buf << pos) >> (32 - width);
                    pos += width;
                    if (pos >= 16) {
                        buf = (buf << 16) | u16at(payload, p);
                        p += 2;
                        pos -= 16;
                    }
                }
                row[i] = static_cast<std::int16_t>(v);
            }
        }
        o += size;
    }
    if (o != d.size()) return false;
    c.pose = std::move(pose);
    return true;
}

void Pose_sample(AnimPose& pose, const AnimClip& c, std::int32_t keyA, std::int32_t keyB, std::int32_t frac,
                 bool mirror, std::int32_t angle, const Fixed* weight) {
    if (c.pose.empty() || c.keyCount == 0) return;
    const std::int32_t n = c.channels - 9, last = c.keyCount - 1;
    keyA = keyA < 0 ? 0 : (keyA > last ? last : keyA);
    keyB = keyB < 0 ? 0 : (keyB > last ? last : keyB);
    const std::int16_t* A = &c.pose[static_cast<std::size_t>(keyA * n)];
    const std::int16_t* B = &c.pose[static_cast<std::size_t>(keyB * n)];
    const std::int32_t t = frac >> 12;
    const SinCos r = sinCos(-angle), h = sinCos((-angle) >> 1); // [esp+8]/[esp+0xC], half angle
    std::int32_t ch = 0;
    const auto val = [&](int sh) {
        const std::int32_t v = lerp16(static_cast<std::int32_t>(A[ch]) << sh, static_cast<std::int32_t>(B[ch]) << sh, t);
        ++ch;
        return v;
    };
    const auto put = [&](std::int32_t& dst, std::int32_t v) { dst = weight ? dst + fx(*weight, v - dst) : v; };
    // shortcut: the exe loops while the mask is non-zero; MOAI masks are 16-bit (0x2491 / 0xFDBF / 0xFFFF).
    std::int32_t i = 0;
    for (u32 m = c.tripletMask; m && i < 16; m >>= 1, ++i) {
        if (!(m & 1)) continue;
        std::int32_t x = val(12), y = val(12), z = val(12);
        if (mirror) (i == 0 ? x : z) = -(i == 0 ? x : z);
        if (i == 0) {
            const std::int32_t rx = fx(x, r.c) + fx(z, -r.s), rz = fx(x, r.s) + fx(z, r.c);
            x = rx;
            z = rz;
        }
        PoseSlot& s = pose[static_cast<std::size_t>(mirror ? kMirrorSlot[i] : i)];
        put(s.pos.x, x);
        put(s.pos.y, y);
        put(s.pos.z, z);
    }
    i = 0;
    for (u32 m = c.quatMask; m && i < 16; m >>= 1, ++i) {
        if (!(m & 1)) continue;
        const std::int32_t x = val(8), y = val(8), z = val(8), w = val(8);
        std::int32_t q[4] = {x, y, z, w};
        if (mirror) {
            if (i == 0) { // 0x500FEA / 0x5021FE: the turn below then reads (-z, w, -x, y)
                q[0] = -z;
                q[1] = w;
                q[2] = -x;
                q[3] = y;
            } else {
                q[0] = -x;
                q[1] = -y;
            }
        }
        if (i == 0) { // pre-multiplied by the half-angle yaw
            const std::int32_t X = q[0], Y = q[1], Z = q[2], W = q[3];
            q[0] = fx(X, h.c) - fx(Z, h.s);
            q[1] = fx(W, h.s) + fx(Y, h.c);
            q[2] = fx(Z, h.c) + fx(X, h.s);
            q[3] = fx(W, h.c) - fx(Y, h.s);
        }
        PoseSlot& s = pose[static_cast<std::size_t>(mirror ? kMirrorSlot[i] : i)];
        if (weight) hemisphere(s.q, q);
        for (int k = 0; k < 4; ++k) put(s.q[k], q[k]);
    }
}

void Pose_normalize(AnimPose& pose) {
    for (PoseSlot& s : pose) {
        std::int32_t* q = s.q;
        const u32 l1 = static_cast<u32>(iabs(q[0])) + static_cast<u32>(iabs(q[1])) + static_cast<u32>(iabs(q[2])) +
                       static_cast<u32>(iabs(q[3]));
        if (l1 == 0) {
            q[0] = q[1] = q[2] = 0;
            q[3] = 0x10000;
            continue;
        }
        u32 n = 0;
        for (int k = 0; k < 4; ++k) {
            const std::int32_t v = q[k] >> 4;
            n += static_cast<u32>(v) * static_cast<u32>(v);
        }
        std::int32_t e = static_cast<std::int32_t>(n - 0x1000000u);
        if (e <= 0) e = -e;
        if (e <= 0x10000) continue;
        const std::int32_t len = static_cast<std::int32_t>(Math_isqrt(n) << 4);
        const std::int32_t inv = static_cast<std::int32_t>((std::int64_t{1} << 32) / len); // edx:eax = 1:0, idiv
        for (int k = 0; k < 4; ++k) q[k] = fx(q[k], inv);
    }
}

void Pose_headYaw(AnimPose& pose, std::int32_t yaw) {
    const std::int32_t a = -yaw;
    for (const auto& [slot, sc] : {std::pair{1, sinCos(a >> 2)}, std::pair{3, sinCos(a >> 1)}}) {
        std::int32_t* q = pose[slot].q;
        const std::int32_t x = q[0], y = q[1], z = q[2], w = q[3];
        q[3] = fx(sc.c, w) - fx(sc.s, x);
        q[0] = fx(sc.c, x) + fx(sc.s, w);
        q[1] = fx(sc.c, y) - fx(sc.s, z);
        q[2] = fx(sc.c, z) + fx(sc.s, y);
    }
}

void Pose_headPitch(AnimPose& pose, std::int32_t pitch) {
    const SinCos sc = sinCos((-pitch) >> 2); // the same angle for both slots
    for (int slot : {1, 3}) {
        std::int32_t* q = pose[static_cast<std::size_t>(slot)].q;
        const std::int32_t x = q[0], y = q[1], z = q[2], w = q[3];
        q[3] = fx(sc.c, w) - fx(sc.s, z);
        q[0] = fx(sc.c, x) - fx(sc.s, y);
        q[1] = fx(sc.c, y) + fx(sc.s, x);
        q[2] = fx(sc.c, z) + fx(sc.s, w);
    }
}

void Pose_bodyScale(AnimPose& pose, const AnimPose& ref, Fixed scale) {
    pose[1].pos.x = fx(ref[1].pos.x, scale);
    pose[11].pos.x = fx(ref[11].pos.x, scale);
    pose[14].pos.x = fx(ref[14].pos.x, scale);
    const std::int32_t y = pose[0].pos.y;
    pose[0].pos.y = fx(y, 0x999a) + fx(y, fx(scale, 0x6666));
}

void Skel_forward(SkelBone out[16], const AnimPose& pose, const Vec3& root) {
    const SkelBone base{{0x10000, 0, 0, 0, 0x10000, 0, 0, 0, 0x10000}, root};
    for (int i = 0; i < 16; ++i) { // 0x5032AC(EAX out, EDX parent, EBX pose slot)
        const SkelBone& P = kParent[i] < 0 ? base : out[kParent[i]];
        const PoseSlot& s = pose[static_cast<std::size_t>(i)];
        const std::int32_t x = s.q[0], y = s.q[1], z = s.q[2], w = s.q[3];
        const std::int32_t x2 = wrap(std::int64_t{x} * 2), y2 = wrap(std::int64_t{y} * 2), z2 = wrap(std::int64_t{z} * 2);
        const std::int32_t xx = fx(x, x2), xy = fx(x, y2), xz = fx(x, z2), yy = fx(y, y2), yz = fx(y, z2), zz = fx(z, z2);
        const std::int32_t wx = fx(w, x2), wy = fx(w, y2), wz = fx(w, z2);
        const std::int32_t m[9] = {0x10000 - yy - zz, xy - wz, xz + wy, xy + wz, 0x10000 - xx - zz,
                                   yz - wx,           xz - wy, yz + wx, 0x10000 - xx - yy};
        SkelBone& o = out[i];
        for (int row = 0; row < 3; ++row) // 0x46DF80: local * parent
            for (int col = 0; col < 3; ++col)
                o.m[row * 3 + col] = fx(m[row * 3], P.m[col]) + fx(m[row * 3 + 1], P.m[3 + col]) +
                                     fx(m[row * 3 + 2], P.m[6 + col]);
        const std::int32_t t[3] = {s.pos.x, s.pos.y, s.pos.z};
        std::int32_t* op[3] = {&o.pos.x, &o.pos.y, &o.pos.z};
        const std::int32_t pp[3] = {P.pos.x, P.pos.y, P.pos.z};
        for (int col = 0; col < 3; ++col) // 0x54CBC4: 64-bit sum, shrd 16 (no rounding)
            *op[col] = wrap((std::int64_t{t[0]} * P.m[col] + std::int64_t{t[1]} * P.m[3 + col] +
                             std::int64_t{t[2]} * P.m[6 + col]) >> 16) + pp[col];
    }
}

} // namespace f99::sim
