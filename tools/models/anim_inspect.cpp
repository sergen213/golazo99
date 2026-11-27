// SPDX-License-Identifier: GPL-3.0-or-later
// f99-anim-inspect: list / describe / dump FIFA 99 player animation clips (MOAI.VIV, ANIM.BIG), print the
// posed 15-joint skeleton, render clips as stick figures (PNG contact sheet or animated GIF, optionally with a
// second clip overlaid) and compare two clips (docs/TOOLS.md). glTF export: f99-model-export --anim.
#include "common/explore.hpp"
#include "model_common.hpp"

#include <cstdio>

using namespace f99::tools;

namespace {

int usage() {
    std::fputs("usage: f99-anim-inspect list ARCHIVE\n"
               "       f99-anim-inspect describe ARCHIVE:CLIP\n"
               "       f99-anim-inspect json ARCHIVE:CLIP\n"
               "       f99-anim-inspect skeleton MODEL ARCHIVE:CLIP [KEY] [--json]\n"
               "       f99-anim-inspect render MODEL ARCHIVE:CLIP --out FILE.png|FILE.gif [--compare ARCHIVE:CLIP2]\n"
               "                        [--size PX] [--fps N] [--frames N]\n"
               "       f99-anim-inspect compare MODEL ARCHIVE:CLIP_A ARCHIVE:CLIP_B [--json]\n"
               "MODEL: a player PCMD, e.g. DATA/PLAYER/MODELS/HMLSH.BIG:hig.xxx\n",
               stderr);
    return 2;
}

std::string channelRole(const AnimClip& c, std::size_t i);

using Skeleton = std::array<Vec3, PlayerRig::kJoints>;

// World joint positions (model units, Y up) of one key.
Skeleton worldJoints(const PlayerRig& rig, const AnimClip& c, std::size_t key) {
    auto local = rig.localPose(c, key);
    std::array<JointPose, PlayerRig::kJoints> world;
    Skeleton out{};
    for (std::size_t j = 0; j < PlayerRig::kJoints; ++j) {
        int p = PlayerRig::kParent[j];
        world[j] = p < 0 ? local[j] : compose(world[std::size_t(p)], local[j]);
        out[j] = world[j].translation;
    }
    return out;
}

// Key of `c` at normalised time t in [0, 1] (nearest key; clips of different length are compared this way).
std::size_t keyAt(const AnimClip& c, double t) { return std::size_t(std::lround(t * double(c.keys.size() - 1))); }

float dist(const Vec3& a, const Vec3& b) { return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2])); }

// Front (x, y) and side (z, y) orthographic stick figures of one or two skeletons; bounds shared by all frames.
struct StickRenderer {
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    std::uint32_t size = 192;
    void include(const Skeleton& s) {
        for (const auto& p : s)
            for (int a = 0; a < 3; ++a) lo[a] = std::min(lo[a], p[std::size_t(a)]), hi[a] = std::max(hi[a], p[std::size_t(a)]);
    }
    void draw(Rgba& img, const Skeleton& s, std::array<std::uint8_t, 4> bone, std::array<std::uint8_t, 4> joint) const {
        const float ext = std::max({hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2], 1e-6f}) * 1.1f;
        for (int view = 0; view < 2; ++view) {
            const int ax = view == 0 ? 0 : 2;
            auto px = [&](const Vec3& p) {
                return std::array<float, 2>{float(view) * size + size / 2.0f + (p[std::size_t(ax)] - (lo[ax] + hi[ax]) / 2) / ext * size,
                                            size * 0.95f - (p[1] - lo[1]) / ext * size};
            };
            for (std::size_t j = 1; j < PlayerRig::kJoints; ++j) {
                auto a = px(s[j]), b = px(s[std::size_t(PlayerRig::kParent[j])]);
                drawLine(img, a[0], a[1], b[0], b[1], bone, 1.2f);
            }
            for (const auto& p : s) {
                auto a = px(p);
                drawLine(img, a[0], a[1], a[0], a[1], joint, 2.2f);
            }
        }
    }
    [[nodiscard]] Rgba canvas() const {
        Rgba img(size * 2, size, {28, 30, 36, 255});
        const float y = size * 0.95f;
        drawLine(img, 0, y, float(size * 2 - 1), y, {70, 110, 70, 255}, 0.5f); // ground (lowest joint)
        drawLine(img, float(size), 0, float(size), float(size - 1), {60, 60, 70, 255}, 0.5f);
        return img;
    }
};

constexpr std::array<std::uint8_t, 4> kBoneA{235, 235, 235, 255}, kJointA{255, 200, 40, 255}, kBoneB{230, 70, 60, 255}, kJointB{120, 190, 255, 255};

int render(int argc, char** argv) {
    auto rig = PlayerRig::fromModel(PcmdModel::parse(loadInput(argv[2])));
    auto a = AnimClip::parse(loadInput(argv[3]));
    std::string out;
    std::optional<AnimClip> b;
    std::uint32_t size = 192, fps = 15, maxFrames = 24;
    for (int i = 4; i + 1 < argc; i += 2) {
        std::string k = argv[i];
        if (k == "--out") out = argv[i + 1];
        else if (k == "--compare") b = AnimClip::parse(loadInput(argv[i + 1]));
        else if (k == "--size") size = std::uint32_t(std::stoul(argv[i + 1]));
        else if (k == "--fps") fps = std::max<std::uint32_t>(1, std::uint32_t(std::stoul(argv[i + 1])));
        else if (k == "--frames") maxFrames = std::max<std::uint32_t>(1, std::uint32_t(std::stoul(argv[i + 1])));
        else return usage();
    }
    if (out.empty()) return usage();
    const bool gif = out.size() > 4 && out.substr(out.size() - 4) == ".gif";
    const std::size_t n = std::max(a.keys.size(), b ? b->keys.size() : 0);
    StickRenderer r;
    r.size = size;
    std::vector<std::pair<Skeleton, std::optional<Skeleton>>> poses;
    for (std::size_t i = 0; i < n; ++i) {
        const double t = n > 1 ? double(i) / double(n - 1) : 0;
        Skeleton sa = worldJoints(rig, a, keyAt(a, t));
        r.include(sa);
        std::optional<Skeleton> sb;
        if (b) r.include(*(sb = worldJoints(rig, *b, keyAt(*b, t))));
        poses.emplace_back(sa, sb);
    }
    std::vector<std::size_t> pick;
    const std::size_t want = gif ? n : std::min<std::size_t>(n, maxFrames);
    for (std::size_t i = 0; i < want; ++i) pick.push_back(want > 1 ? i * (n - 1) / (want - 1) : 0);
    std::vector<Rgba> frames;
    for (auto i : pick) {
        Rgba img = r.canvas();
        if (poses[i].second) r.draw(img, *poses[i].second, kBoneB, kJointB);
        r.draw(img, poses[i].first, kBoneA, kJointA);
        frames.push_back(std::move(img));
    }
    if (gif) {
        GifWriter g(std::uint16_t(size * 2), std::uint16_t(size),
                    {{28, 30, 36}, {70, 110, 70}, {60, 60, 70}, {235, 235, 235}, {255, 200, 40}, {230, 70, 60}, {120, 190, 255}});
        for (const auto& f : frames) g.frame(f, std::uint16_t(std::max<std::uint32_t>(2, 100 / fps)));
        f99::writeFile(out, g.finish());
    } else {
        Rgba sheet = contactSheet(frames, frames.size() > 8 ? 6 : std::uint32_t(frames.size()));
        f99::writeFile(out, encodePng(sheet.w, sheet.h, sheet.px));
    }
    std::printf("wrote %s: %zu frame(s) of %zu key(s)%s\n", out.c_str(), frames.size(), n, b ? " (compare clip in red/blue)" : "");
    return 0;
}

int compareClips(int argc, char** argv) {
    auto rig = PlayerRig::fromModel(PcmdModel::parse(loadInput(argv[2])));
    auto a = AnimClip::parse(loadInput(argv[3])), b = AnimClip::parse(loadInput(argv[4]));
    const bool json = argc > 5 && std::string(argv[5]) == "--json";
    const std::size_t n = std::max(a.keys.size(), b.keys.size());
    // Pose difference: world joint distance at each normalised time step.
    std::array<double, PlayerRig::kJoints> jointMax{}, jointSum{};
    double maxErr = 0, sumErr = 0;
    std::size_t worstKey = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const double t = n > 1 ? double(i) / double(n - 1) : 0;
        auto sa = worldJoints(rig, a, keyAt(a, t)), sb = worldJoints(rig, b, keyAt(b, t));
        for (std::size_t j = 0; j < PlayerRig::kJoints; ++j) {
            const double d = dist(sa[j], sb[j]);
            jointMax[j] = std::max(jointMax[j], d), jointSum[j] += d, sumErr += d;
            if (d > maxErr) maxErr = d, worstKey = i;
        }
    }
    const std::size_t worstJoint = std::size_t(std::ranges::max_element(jointMax) - jointMax.begin());
    // Channel difference (same layout only): max |a - b| per channel at the same normalised time.
    const bool sameLayout = a.channelCount == b.channelCount && a.tripletCount == b.tripletCount && a.quatCount == b.quatCount;
    std::vector<int> chanMax(sameLayout ? a.channelCount : 0, 0);
    for (std::size_t i = 0; sameLayout && i < n; ++i) {
        const double t = n > 1 ? double(i) / double(n - 1) : 0;
        const auto &ka = a.keys[keyAt(a, t)], &kb = b.keys[keyAt(b, t)];
        for (std::size_t c = 0; c < chanMax.size(); ++c) chanMax[c] = std::max(chanMax[c], std::abs(ka[c] - kb[c]));
    }
    const bool identical = a.keys == b.keys && a.ticks == b.ticks && a.flags == b.flags;
    const double meanErr = sumErr / double(n * PlayerRig::kJoints);
    if (json) {
        std::string o = std::format(R"({{"identical":{},"keysA":{},"keysB":{},"ticksA":{},"ticksB":{},"flagsA":{},"flagsB":{},"samples":{},)"
                                    R"("meanJointError":{},"maxJointError":{},"worstJoint":{},"worstSample":{},"joints":[)",
                                    identical, a.keys.size(), b.keys.size(), a.ticks, b.ticks, a.flags, b.flags, n, std::format("{}", float(meanErr)),
                                    std::format("{}", float(maxErr)), jstr(PlayerRig::kNames[worstJoint]), worstKey);
        for (std::size_t j = 0; j < PlayerRig::kJoints; ++j)
            o += std::format(R"({}{{"joint":{},"max":{},"mean":{}}})", j ? "," : "", jstr(PlayerRig::kNames[j]), std::format("{}", float(jointMax[j])),
                             std::format("{}", float(jointSum[j] / double(n))));
        o += R"(],"channelMaxDiff":)";
        if (!sameLayout) o += "null";
        else {
            o += "[";
            for (std::size_t c = 0; c < chanMax.size(); ++c) o += std::format("{}{}", c ? "," : "", chanMax[c]);
            o += "]";
        }
        std::puts((o + "}").c_str());
        return 0;
    }
    std::printf("A: %zu keys, %u ticks, flags 0x%04x, %u channels\nB: %zu keys, %u ticks, flags 0x%04x, %u channels\n", a.keys.size(), a.ticks,
                a.flags, a.channelCount, b.keys.size(), b.ticks, b.flags, b.channelCount);
    std::printf("%s; %zu samples at equal normalised time (nearest key)\n", identical ? "identical keys" : "different", n);
    std::printf("joint position error (model units): mean %.3f, max %.3f (%s at sample %zu)\n", meanErr, maxErr,
                std::string(PlayerRig::kNames[worstJoint]).c_str(), worstKey);
    for (std::size_t j = 0; j < PlayerRig::kJoints; ++j)
        std::printf("  %-12s max %8.3f  mean %8.3f\n", std::string(PlayerRig::kNames[j]).c_str(), jointMax[j], jointSum[j] / double(n));
    if (!sameLayout) std::puts("channel layouts differ: no per-channel comparison");
    else
        for (std::size_t c = 0; c < chanMax.size(); ++c)
            if (chanMax[c]) std::printf("  channel %3zu max |A-B| %6d  %s\n", c, chanMax[c], channelRole(a, c).c_str());
    return 0;
}

std::string channelRole(const AnimClip& c, std::size_t i) {
    static const char* scalar[9] = {"flags (bit1 R foot down, bit2 L foot down)", "facing yaw (1024 = 360 deg)", "unknown", "root x (x4)",
                                    "pelvis height (x4, = triplet0.y)", "root z (x4)", "unknown (constant per clip)", "unknown (constant per clip)",
                                    "unknown (constant per clip)"};
    static const char* trip5[5] = {"pelvis", "L shoulder", "R shoulder", "L hip", "R hip"};
    static const char* axis = "xyzw";
    if (i < AnimClip::kFirstTriplet) return scalar[i];
    std::size_t t = (i - AnimClip::kFirstTriplet) / 3;
    if (t < c.tripletCount) {
        std::string who = c.tripletCount == 5 ? trip5[t] : std::format("triplet {}", t);
        return std::format("{} pos.{} (x4)", who, axis[(i - AnimClip::kFirstTriplet) % 3]);
    }
    std::size_t q = (i - c.quatChannel(0)) / 4;
    std::string who = c.quatCount == 14 ? std::string(PlayerRig::kNames[q + 1]) : std::format("quat {}", q);
    return std::format("{} rot.{} (x256)", who, axis[(i - c.quatChannel(0)) % 4]);
}

void header(const AnimClip& c) {
    std::printf("header %u  ticks %u  keys %u  marks %d %d %d  flags 0x%04x (%s)  channels %u = 9 + 3*%u + 4*%u  field18 %u\n", c.headerSize,
                c.ticks, c.keyCount, c.marks[0], c.marks[1], c.marks[2], c.flags, c.compressed() ? "delta-compressed" : "raw keys",
                c.channelCount, c.tripletCount, c.quatCount, c.field18);
}

} // namespace

int main(int argc, char** argv) try {
    if (argc < 3) return usage();
    std::string cmd = argv[1];
    if (cmd == "list") {
        Archive a(argv[2]);
        std::printf("%-10s %6s %5s %5s %6s %4s %s\n", "name", "bytes", "keys", "ticks", "flags", "chan", "foot flags per key (R/L down)");
        for (const auto& e : a.dir.entries) {
            auto d = a.member(e);
            if (!AnimClip::isAnim(d)) continue;
            auto c = AnimClip::parse(d);
            std::string feet;
            for (const auto& k : c.keys) feet += "_RLB"[(k[0] >> 1) & 3];
            if (feet.size() > 40) feet = feet.substr(0, 40) + "...";
            std::printf("%-10s %6u %5u %5u 0x%04x %4u %s\n", e.name.c_str(), e.size, c.keyCount, c.ticks, c.flags, c.channelCount, feet.c_str());
        }
        return 0;
    }
    if (cmd == "describe" || cmd == "json") {
        auto c = AnimClip::parse(loadInput(argv[2]));
        if (cmd == "describe") {
            header(c);
            std::printf("%4s %5s %7s %7s  %s\n", "ch", "bits", "min", "max", "role");
            for (std::size_t i = 0; i < c.channelCount; ++i) {
                int lo = 1 << 30, hi = -(1 << 30);
                for (const auto& k : c.keys) lo = std::min(lo, k[i]), hi = std::max(hi, k[i]);
                std::printf("%4zu %5s %7d %7d  %s\n", i, c.compressed() ? std::to_string(c.bitWidths[i]).c_str() : "-", lo, hi, channelRole(c, i).c_str());
            }
        } else {
            std::string o = std::format(R"({{"ticks":{},"keyCount":{},"flags":{},"marks":[{},{},{}],"triplets":{},"quaternions":{},"bitWidths":[)", c.ticks,
                                        c.keyCount, c.flags, c.marks[0], c.marks[1], c.marks[2], c.tripletCount, c.quatCount);
            for (std::size_t i = 0; i < c.bitWidths.size(); ++i) o += std::format("{}{}", i ? "," : "", c.bitWidths[i]);
            o += R"(],"keys":[)";
            for (std::size_t k = 0; k < c.keys.size(); ++k) {
                o += k ? ",[" : "[";
                for (std::size_t i = 0; i < c.keys[k].size(); ++i) o += std::format("{}{}", i ? "," : "", c.keys[k][i]);
                o += "]";
            }
            std::puts((o + "]}").c_str());
        }
        return 0;
    }
    if (cmd == "render" && argc >= 4) return render(argc, argv);
    if (cmd == "compare" && argc >= 5) return compareClips(argc, argv);
    if (cmd == "skeleton" && argc >= 4) {
        auto m = PcmdModel::parse(loadInput(argv[2]));
        auto c = AnimClip::parse(loadInput(argv[3]));
        std::size_t key = 0;
        bool json = false;
        for (int i = 4; i < argc; ++i) {
            if (std::string(argv[i]) == "--json") json = true;
            else key = std::stoul(argv[i]);
        }
        auto rig = PlayerRig::fromModel(m);
        auto local = rig.localPose(c, key);
        std::array<JointPose, PlayerRig::kJoints> world;
        for (std::size_t j = 0; j < PlayerRig::kJoints; ++j) {
            int p = PlayerRig::kParent[j];
            world[j] = p < 0 ? local[j] : compose(world[std::size_t(p)], local[j]);
        }
        if (json) {
            std::string o = "[";
            for (std::size_t j = 0; j < PlayerRig::kJoints; ++j) {
                const auto& w = world[j];
                o += std::format(R"({}{{"joint":{},"parent":{},"position":[{},{},{}],"rotation":[{},{},{},{}]}})", j ? "," : "", jstr(PlayerRig::kNames[j]),
                                 PlayerRig::kParent[j], w.translation[0], w.translation[1], w.translation[2], w.rotation[0], w.rotation[1],
                                 w.rotation[2], w.rotation[3]);
            }
            std::puts((o + "]").c_str());
            return 0;
        }
        std::printf("key %zu/%zu  flags 0x%x  (positions in model units, Y up)\n", key, c.keys.size(), c.keys[key][0]);
        auto print = [&](auto&& self, int j, int depth) -> void {
            const auto& t = world[std::size_t(j)].translation;
            std::printf("%*s%-12s (%8.2f %8.2f %8.2f)\n", depth * 2, "", std::string(PlayerRig::kNames[std::size_t(j)]).c_str(), t[0], t[1], t[2]);
            for (std::size_t c2 = 0; c2 < PlayerRig::kJoints; ++c2)
                if (PlayerRig::kParent[c2] == j) self(self, int(c2), depth + 1);
        };
        print(print, 0, 0);
        return 0;
    }
    return usage();
} catch (const std::exception& e) {
    std::fprintf(stderr, "f99-anim-inspect: %s\n", e.what());
    return 1;
}
