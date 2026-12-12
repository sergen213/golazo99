// Skeleton evaluation (0x460ACC: pose 0x501B58 / 0x502338, normalise 0x5019F4, FK 0x503430)
// against an independent double-precision model fed by the formats/anim MOAI decoder:
//  1. every MOAI clip's channels 9.. decoded by the sim (0x5034F0, codec 0x54CDE4) equal
//     formats::AnimClip::parse exactly;
//  2. world bone positions from Anim_evalSkeleton equal the double model (same slot / parent
//     tables, quaternion -> row-vector matrix, root at (x, 0, z)) within fixed-point rounding, for
//     plain, interpolated, turned, mirrored and cross-faded instances of real clips;
//  3. Anim_poseExtent runs on every anim id in both directions (no hang).
#include <cmath>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <memory>
#include <string>

#include "check.hpp"
#include "f99/file.hpp"
#include "f99/formats/anim.hpp"
#include "f99/formats/big.hpp"
#include "f99/formats/refpack.hpp"
#include "f99/sim/data.hpp"
#include "f99/sim/skeleton.hpp"
#include "f99/sim/world.hpp"

using namespace f99::sim;
namespace fmt = f99::formats;

namespace {

constexpr int kMirrorSlot[16] = {0, 1, 2, 3, 7, 8, 9, 4, 5, 6, 13, 14, 15, 10, 11, 12}; // exe 0x58E4D8
constexpr int kParent[16] = {-1, 0, 1, 2, 1, 4, 5, 1, 7, 8, 0, 10, 11, 0, 13, 14};      // exe 0x58E518

struct DSlot {
    double p[3];
    double q[4];
};
using DPose = std::array<DSlot, 16>;

bool sameName(const std::string& a, std::string b) {
    if (b.size() > 10) b.resize(10);
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (std::toupper(static_cast<unsigned char>(a[i])) != std::toupper(static_cast<unsigned char>(b[i]))) return false;
    return true;
}

// Key channels of a formats clip interpolated like the engine (16 steps), written into the pose.
void sample(DPose& pose, const fmt::AnimClip& c, std::uint32_t tm, std::uint32_t qm, int ka, int kb, int frac,
            bool mirror, int angle, double weight /* < 0: store */) {
    const int last = c.keyCount - 1;
    ka = std::min(std::max(ka, 0), last);
    kb = std::min(std::max(kb, 0), last);
    const double t = (frac >> 12) / 16.0;
    const auto& A = c.keys[static_cast<std::size_t>(ka)];
    const auto& B = c.keys[static_cast<std::size_t>(kb)];
    std::size_t ch = 9;
    auto val = [&](double scale) {
        const double v = (A[ch] + (B[ch] - A[ch]) * t) * scale;
        ++ch;
        return v;
    };
    const SinCos r = sinCos(-angle), h = sinCos((-angle) >> 1);
    const double s = r.s / 65536.0, co = r.c / 65536.0, hs = h.s / 65536.0, hc = h.c / 65536.0;
    auto put = [&](double& d, double v) { d = weight < 0 ? v : d + weight * (v - d); };
    for (int i = 0; i < 16; ++i) {
        if (!(tm >> i & 1)) continue;
        double x = val(1 / 16.0), y = val(1 / 16.0), z = val(1 / 16.0);
        if (mirror) (i == 0 ? x : z) = -(i == 0 ? x : z);
        if (i == 0) {
            const double rx = x * co - z * s, rz = x * s + z * co;
            x = rx;
            z = rz;
        }
        DSlot& d = pose[static_cast<std::size_t>(mirror ? kMirrorSlot[i] : i)];
        put(d.p[0], x);
        put(d.p[1], y);
        put(d.p[2], z);
    }
    for (int i = 0; i < 16; ++i) {
        if (!(qm >> i & 1)) continue;
        const double x = val(1 / 256.0), y = val(1 / 256.0), z = val(1 / 256.0), w = val(1 / 256.0);
        double q[4] = {x, y, z, w};
        if (mirror) {
            if (i == 0) {
                q[0] = -z, q[1] = w, q[2] = -x, q[3] = y;
            } else {
                q[0] = -x, q[1] = -y;
            }
        }
        if (i == 0) {
            const double X = q[0], Y = q[1], Z = q[2], W = q[3];
            q[0] = X * hc - Z * hs, q[1] = W * hs + Y * hc, q[2] = Z * hc + X * hs, q[3] = W * hc - Y * hs;
        }
        DSlot& d = pose[static_cast<std::size_t>(mirror ? kMirrorSlot[i] : i)];
        if (weight >= 0) {
            double dm = 0, dp = 0;
            for (int k = 0; k < 4; ++k) dm += (d.q[k] - q[k]) * (d.q[k] - q[k]), dp += (d.q[k] + q[k]) * (d.q[k] + q[k]);
            if (dm >= dp)
                for (double& v : q) v = -v;
        }
        for (int k = 0; k < 4; ++k) put(d.q[k], q[k]);
    }
}

// 0x5019F4 on 16.16 values: n = sum((q >> 4)^2), skipped within 0x10000 of 0x1000000, else
// scaled by 2^32 / (isqrt(n) << 4) (the integer square root's granularity is part of the model).
void normalize(DPose& pose) {
    for (DSlot& s : pose) {
        double n = 0;
        for (double v : s.q) n += std::floor(v * 4096) * std::floor(v * 4096);
        if (std::fabs(n - 0x1000000) <= 0x10000) continue;
        const double inv = std::floor(4294967296.0 / (std::floor(std::sqrt(n)) * 16)) / 65536.0;
        for (double& v : s.q) v *= inv;
    }
}

struct DBone {
    double m[9];
    double p[3];
};

void forward(DBone out[16], const DPose& pose, double rx, double rz) {
    const DBone base{{1, 0, 0, 0, 1, 0, 0, 0, 1}, {rx, 0, rz}};
    for (int i = 0; i < 16; ++i) {
        const DBone& P = kParent[i] < 0 ? base : out[kParent[i]];
        const auto& s = pose[static_cast<std::size_t>(i)];
        const double x = s.q[0], y = s.q[1], z = s.q[2], w = s.q[3];
        const double m[9] = {1 - 2 * (y * y + z * z), 2 * (x * y - w * z),     2 * (x * z + w * y),
                             2 * (x * y + w * z),     1 - 2 * (x * x + z * z), 2 * (y * z - w * x),
                             2 * (x * z - w * y),     2 * (y * z + w * x),     1 - 2 * (x * x + y * y)};
        DBone& o = out[i];
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c)
                o.m[r * 3 + c] = m[r * 3] * P.m[c] + m[r * 3 + 1] * P.m[3 + c] + m[r * 3 + 2] * P.m[6 + c];
        for (int c = 0; c < 3; ++c)
            o.p[c] = s.p[0] * P.m[c] + s.p[1] * P.m[3 + c] + s.p[2] * P.m[6 + c] + P.p[c];
    }
}

void checkClipBounds() {
    // Two keys, one root triplet: a full key then three positive 2-bit deltas.
    std::vector<std::uint8_t> data(48 + 28 + 24);
    data[0] = 1, data[1] = 0x0b, data[2] = 48, data[6] = 2;
    data[16] = 12, data[20] = 1, data[28] = 1;
    data[45] = data[46] = data[47] = 2;
    data[48] = 28, data[68] = 3, data[76] = 24, data[97] = 0x54;
    AnimClip clip;
    clip.keyCount = 2;
    CHECK(Skel_decodeClip(clip, data));
    CHECK(clip.pose == std::vector<std::int16_t>({3, 0, 0, 4, 1, 1}));
    AnimPose p{};
    Pose_sample(p, clip, -1, 5, 0x8000, false, 0, nullptr);
    CHECK(p[0].pos.x == (3 << 12) + (1 << 11) && p[0].pos.y == (1 << 11));

    auto rejects = [&](std::size_t offset, std::uint8_t value) {
        auto corrupt = data;
        corrupt[offset] = value;
        CHECK(!Skel_decodeClip(clip, corrupt));
        CHECK(clip.pose.empty()); // no stale or partially decoded pose for the renderer to sample
    };
    rejects(28, 3);  // mask requests two triplets, storage only has one
    rejects(45, 33); // invalid bit shift
    rejects(16, 9);  // no pose channels
    data.resize(96);
    rejects(76, 20); // truncated 2-bit delta stream
    data[79] = 0x20;
    rejects(76, 20); // truncated ADPCM delta stream
    data.resize(72);
    data[48] = 24, data[6] = 1, clip.keyCount = 1; // full key short one component
    CHECK(!Skel_decodeClip(clip, data));
}

AnimInstance plainInstance(int clip, std::int32_t time, std::int32_t angle, std::uint32_t flags, Vec3 root) {
    AnimInstance a{};
    a.clip = clip;
    a.time = time;
    a.angle = angle;
    a.flags = flags;
    a.root = root;
    a.key = -1;
    a.cache = 1; // root valid: Anim_evalSkeleton keeps root as set
    a.weight = 0x10000;
    a.rate = 0x10000;
    return a;
}

} // namespace

int main() {
    checkClipBounds();
    const auto dir = gameDirOrSkip();
    auto table = f99::readFile(f99::findCaseInsensitive(dir, "DATA/CMN/AI/AISEQS.TBI"));
    AnimData malformed;
    CHECK(table.size() >= 8 + 0x14);
    table[8 + 4] = table[8 + 5] = 0xff; // invalid fallback sequence
    CHECK(!parseAnimSeqTable(malformed, table));
    auto data = std::make_unique<MatchData>();
    CHECK(loadMatchAnimData(*data, dir));
    const AnimData& ad = data->anim;

    // 1. Channels 9.. of every loaded clip equal the formats decoder.
    std::vector<fmt::AnimClip> ref(ad.clips.size());
    const auto viv = f99::readFile(f99::findCaseInsensitive(dir, "DATA/CMN/AI/MOAI.VIV"));
    const auto big = fmt::BigArchive::parse(viv);
    int compared = 0;
    for (const auto& e : big.entries) {
        std::string n = e.name;
        if (const auto p = n.find_last_of("\\/"); p != std::string::npos) n = n.substr(p + 1);
        if (const auto p = n.find('.'); p != std::string::npos) n = n.substr(0, p);
        for (std::size_t ci = 0; ci < ad.clips.size(); ++ci) {
            const AnimClip& c = ad.clips[ci];
            if (!c.loaded || !sameName(c.name, n) || ref[ci].keyCount) continue;
            ref[ci] = fmt::AnimClip::parse(fmt::refpack::decompressIfNeeded(fmt::BigArchive::payload(viv, e)));
            const fmt::AnimClip& f = ref[ci];
            CHECK(f.keyCount == c.keyCount && f.channelCount == c.channels);
            const std::size_t m = c.channels - 9u;
            for (std::size_t k = 0; k < c.keyCount; ++k)
                for (std::size_t i = 0; i < m; ++i) CHECK(c.pose[k * m + i] == f.keys[k][9 + i]);
            ++compared;
            break;
        }
    }
    CHECK(compared > 600);

    // 2. Skeleton of real clips vs the double model.
    auto w = std::make_unique<World>();
    w->data = data.get();
    Anim_initEngine(*w);
    int aaaa = -1;
    for (std::size_t ci = 0; ci < ad.clips.size(); ++ci)
        if (sameName(ad.clips[ci].name, "AAAAAA")) aaaa = static_cast<int>(ci);
    CHECK(aaaa >= 0 && ref[static_cast<std::size_t>(aaaa)].keyCount);
    DPose bind{};
    sample(bind, ref[static_cast<std::size_t>(aaaa)], 0xffff, 0xffff, 0, 0, 0, false, 0, -1);
    for (int i = 0; i < 16; ++i) // the 0x6757FC scratch starts as AAAAAA key 0
        CHECK(std::lround(bind[static_cast<std::size_t>(i)].p[0] * 65536) == w->anim.pose[static_cast<std::size_t>(i)].pos.x);

    struct Case {
        const char* clip;
        int key, frac, angle;
        bool mirror;
        const char* fadeClip; // older instance blended at 1 - weight (nullptr: none)
        int fadeKey;
        Fixed weight;
    };
    const Case cases[] = {
        {"FSTNDA1", 0, 0, 0, false, nullptr, 0, 0x10000},     {"LLRUNA3", 3, 0, 0, false, nullptr, 0, 0x10000},
        {"LLRUNA3", 5, 0x9000, 0x95, false, nullptr, 0, 0x10000}, {"LLRUNA3", 2, 0x4321, -0x1c3, true, nullptr, 0, 0x10000},
        {"RLWLKA2", 4, 0xf000, 0x200, true, nullptr, 0, 0x10000}, {"LLRUNA3", 6, 0x8000, 0x40, false, "FSTNDA1", 0, 0x5000},
        {"LLSPRA3", 1, 0x2000, -0x80, true, "LLJOGA3", 7, 0xb000},
    };
    double worst = 0;
    PlayerState& pl = w->players[0];
    for (const Case& cs : cases) {
        const auto find = [&](const char* name) {
            for (std::size_t ci = 0; ci < ad.clips.size(); ++ci)
                if (ad.clips[ci].loaded && sameName(ad.clips[ci].name, name)) return static_cast<int>(ci);
            return -1;
        };
        const int ci = find(cs.clip);
        CHECK(ci >= 0);
        const AnimClip& c = ad.clips[static_cast<std::size_t>(ci)];
        const int span = 0x200 << (c.flags & 1);
        const Vec3 root{0x123456, 0, -0x2345678};
        Anim_initEngine(*w);
        w->anim.inst[0] = plainInstance(ci, cs.key * span + ((cs.frac * span) >> 16), cs.angle, cs.mirror ? 1u : 0u, root);
        w->anim.inst[0].weight = cs.weight;
        DPose dp = bind;
        int fi = -1;
        if (cs.fadeClip) {
            fi = find(cs.fadeClip);
            CHECK(fi >= 0);
            const int fspan = 0x200 << (ad.clips[static_cast<std::size_t>(fi)].flags & 1);
            w->anim.inst[1] = plainInstance(fi, cs.fadeKey * fspan, 0x10, 0, root);
            w->anim.inst[0].prev = 2;
        }
        pl.anim.inst = 1;
        Vec3 bones[16];
        Anim_evalSkeleton(*w, 0, bones);

        const fmt::AnimClip& f = ref[static_cast<std::size_t>(ci)];
        sample(dp, f, c.tripletMask, c.quatMask, cs.key, cs.key + 1, cs.frac, cs.mirror, cs.angle, -1);
        if (fi >= 0) {
            const AnimClip& fc = ad.clips[static_cast<std::size_t>(fi)];
            sample(dp, ref[static_cast<std::size_t>(fi)], fc.tripletMask, fc.quatMask, cs.fadeKey, cs.fadeKey + 1, 0,
                   false, 0x10, (0x10000 - cs.weight) / 65536.0);
            normalize(dp);
        }
        DBone db[16];
        forward(db, dp, root.x / 65536.0, root.z / 65536.0);
        for (int i = 0; i < 16; ++i) {
            const std::int32_t got[3] = {bones[i].x, bones[i].y, bones[i].z};
            for (int k = 0; k < 3; ++k) {
                const double d = std::fabs(got[k] / 65536.0 - db[i].p[k]);
                worst = std::max(worst, d);
                if (d > 0.01) std::fprintf(stderr, "%s bone %d axis %d: %f vs %f\n", cs.clip, i, k, got[k] / 65536.0, db[i].p[k]);
                CHECK(d <= 0.01); // gu (= 655 in 16.16); measured worst 0.0022 from fx rounding over 4 FK levels
            }
        }
        if (std::string(cs.clip) == "FSTNDA1") { // standing: head slot 3 ~107 gu up, feet slots 12/15 ~8.5 gu
            CHECK(bones[3].y > 100 * 65536 && bones[3].y < 115 * 65536);
            CHECK(bones[12].y > 0 && bones[12].y < 15 * 65536 && bones[15].y > 0 && bones[15].y < 15 * 65536);
        }
    }
    std::printf("skeleton: %d clips' channels match; worst bone deviation %.5f gu\n", compared, worst);

    // 3. 0x4CDD54 terminates for every anim id and direction.
    int moved = 0;
    for (int id = 0; id < static_cast<int>(ad.seqs.size()); ++id)
        for (int d = 0; d < 2; ++d) {
            std::int8_t x = 0, y = 0, z = 0;
            Anim_poseExtent(*w, id, d, &x, &y, &z);
            moved += (x | y | z) != 0;
        }
    std::printf("poseExtent: %d of %zu (anim, dir) pairs moved\n", moved, ad.seqs.size() * 2);
    CHECK(moved > 0);
    return 0;
}
