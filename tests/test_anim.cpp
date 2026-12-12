// Player animation clips + rig: synthetic bitstream decode, every MOAI.VIV/ANIM.BIG clip, and pose
// sanity of the 15-joint rig on hig.xxx (ground contact, neck offset recovered from skin data).
#include "check.hpp"
#include "f99/file.hpp"
#include "f99/formats/anim.hpp"
#include "f99/formats/big.hpp"
#include "f99/formats/refpack.hpp"

#include <cmath>
#include <map>
#include <vector>

using namespace f99::formats;

namespace {

struct Out {
    std::vector<std::uint8_t> b;
    void u16(unsigned v) { b.push_back(std::uint8_t(v)); b.push_back(std::uint8_t(v >> 8)); }
    void pad4(std::size_t start) { while ((b.size() - start) % 4) b.push_back(0xFE); }
};

// 9 scalar + 1 triplet + 1 quaternion = 16 channels.
std::vector<std::uint8_t> syntheticClip(bool compressed) {
    const std::uint8_t widths[16] = {16, 16, 16, 16, 16, 16, 16, 16, 16, 3, 0, 5, 2, 4, 1, 6};
    const int base[16] = {6, 0, -13, 0, 1151, 0, -28, -981, 590, 9, 1151, -21, 10, -20, 30, 250};
    const int delta[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, -4, 0, 15, 1, -8, -1, 31};
    Out o;
    o.u16(0x0B01); o.u16(compressed ? 52 : 36); o.u16(8); o.u16(2);
    o.u16(0xFFFF); o.u16(0xFFFF); o.u16(0xFFFF); o.u16(compressed ? 3 : 0x8003);
    o.u16(16); o.u16(5); o.u16(1); o.u16(1);
    while (o.b.size() < 36) o.b.push_back(0);
    if (compressed) o.b.insert(o.b.end(), widths, widths + 16);
    for (int key = 0; key < 2; ++key) {
        std::size_t start = o.b.size();
        o.u16(0); // size, patched below
        if (key == 0 || !compressed) {
            for (int c = 0; c < 16; ++c) o.u16(unsigned(base[c] + (key ? delta[c] : 0)) & 0xFFFF);
        } else {
            o.u16(0x8000 | base[0]);
            for (int c = 1; c < 9; ++c) o.u16(unsigned(base[c]) & 0xFFFF);
            std::vector<int> bits; // MSB-first per value
            for (int c = 9; c < 16; ++c)
                for (int i = widths[c] - 1; i >= 0; --i) bits.push_back((delta[c] >> i) & 1);
            while (bits.size() % 16) bits.push_back(0);
            for (std::size_t w = 0; w < bits.size(); w += 16) {
                unsigned word = 0;
                for (int i = 0; i < 16; ++i) word = (word << 1) | unsigned(bits[w + i]);
                o.u16(word); // little-endian word, MSB first inside it
            }
        }
        o.pad4(start);
        o.b[start] = std::uint8_t(o.b.size() - start);
    }
    return o.b;
}

void syntheticTests() {
    for (bool comp : {true, false}) {
        auto c = AnimClip::parse(syntheticClip(comp));
        CHECK(c.keyCount == 2 && c.keys.size() == 2 && c.compressed() == comp && c.channelCount == 16);
        CHECK(c.tripletChannel(0) == 9 && c.quatChannel(0) == 12);
        CHECK(c.keys[0][0] == 6 && c.keys[1][0] == 6); // delta marker bit stripped
        CHECK(c.keys[0][2] == -13 && c.keys[1][7] == -981);
        CHECK(c.keys[1][9] == 5 && c.keys[1][10] == 1151 && c.keys[1][11] == -6 && c.keys[1][12] == 11);
        CHECK(c.keys[1][13] == -28 && c.keys[1][14] == 29 && c.keys[1][15] == 281);
    }
    auto bad = syntheticClip(true);
    bad[6] = 3; // header claims 3 keys
    CHECK_THROWS(AnimClip::parse(bad));
    bad = syntheticClip(true);
    bad[0] = 0;
    CHECK_THROWS(AnimClip::parse(bad));
    bad = syntheticClip(false);
    bad.resize(36);
    bad[6] = 0; // no pose to sample
    CHECK_THROWS(AnimClip::parse(bad));
    bad = syntheticClip(false);
    bad.erase(bad.begin() + 32, bad.begin() + 36);
    bad[2] = 32; // keys overlap the fixed header
    CHECK_THROWS(AnimClip::parse(bad));
    bad = syntheticClip(true);
    bad[36 + 10] = 17;
    CHECK_THROWS(AnimClip::parse(bad));
    bad = syntheticClip(false);
    bad[20] = 33, bad[16] = 112; // one triplet more than the joint mask can address
    bad[6] = 1, bad[36] = 228;
    bad.resize(36 + 228);
    CHECK_THROWS(AnimClip::parse(bad));
}

using V = std::array<double, 3>;

// Horn's closed-form absolute orientation: rotation R (as quaternion w,x,y,z) with P ~ R Q + t.
std::array<double, 4> fitRotation(const std::vector<V>& P, const std::vector<V>& Q) {
    V cp{}, cq{};
    for (std::size_t i = 0; i < P.size(); ++i)
        for (int a = 0; a < 3; ++a) cp[a] += P[i][a] / double(P.size()), cq[a] += Q[i][a] / double(P.size());
    double S[3][3] = {};
    for (std::size_t i = 0; i < P.size(); ++i)
        for (int a = 0; a < 3; ++a)
            for (int b = 0; b < 3; ++b) S[a][b] += (Q[i][a] - cq[a]) * (P[i][b] - cp[b]);
    double N[4][4] = {{S[0][0] + S[1][1] + S[2][2], S[1][2] - S[2][1], S[2][0] - S[0][2], S[0][1] - S[1][0]},
                      {S[1][2] - S[2][1], S[0][0] - S[1][1] - S[2][2], S[0][1] + S[1][0], S[2][0] + S[0][2]},
                      {S[2][0] - S[0][2], S[0][1] + S[1][0], -S[0][0] + S[1][1] - S[2][2], S[1][2] + S[2][1]},
                      {S[0][1] - S[1][0], S[2][0] + S[0][2], S[1][2] + S[2][1], -S[0][0] - S[1][1] + S[2][2]}};
    // dominant eigenvector by power iteration, shifted by a Gershgorin bound so all eigenvalues are >= 0
    double shift = 0;
    for (auto& row : N) shift = std::max(shift, std::abs(row[0]) + std::abs(row[1]) + std::abs(row[2]) + std::abs(row[3]));
    std::array<double, 4> q{1, 0.1, 0.1, 0.1};
    for (int it = 0; it < 20000; ++it) {
        std::array<double, 4> n{};
        for (int a = 0; a < 4; ++a)
            for (int b = 0; b < 4; ++b) n[a] += (N[a][b] + (a == b ? shift : 0)) * q[b];
        double l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2] + n[3] * n[3]);
        for (int a = 0; a < 4; ++a) q[a] = n[a] / l;
    }
    return q;
}

V rot(const std::array<double, 4>& q, const V& v) {
    Vec3 r = rotate(Quat{float(q[1]), float(q[2]), float(q[3]), float(q[0])}, Vec3{float(v[0]), float(v[1]), float(v[2])});
    return {r[0], r[1], r[2]};
}

// Rigid transform of joint b's frame in joint a's frame from vertices weighted to both.
std::pair<std::array<double, 4>, V> relative(const PcmdModel& m, std::size_t a, std::size_t b) {
    std::map<std::pair<unsigned, unsigned>, V> pa;
    for (const auto& w : m.nodes[a].weights) pa[{w.meshNode, w.vertex}] = {w.position[0], w.position[1], w.position[2]};
    std::vector<V> P, Q;
    for (const auto& w : m.nodes[b].weights)
        if (auto it = pa.find({w.meshNode, w.vertex}); it != pa.end()) P.push_back(it->second), Q.push_back({w.position[0], w.position[1], w.position[2]});
    CHECK(P.size() >= 3);
    auto q = fitRotation(P, Q);
    V t{};
    for (std::size_t i = 0; i < P.size(); ++i) {
        V r = rot(q, Q[i]);
        for (int k = 0; k < 3; ++k) t[k] += (P[i][k] - r[k]) / double(P.size());
    }
    return {q, t};
}

} // namespace

int main() {
    syntheticTests();
    auto root = gameDirOrSkip();
    auto load = [&](const char* rel) { return refpack::decompressIfNeeded(f99::readFile(f99::findCaseInsensitive(root, rel))); };

    std::map<std::string, AnimClip> moai;
    auto viv = load("DATA/CMN/AI/MOAI.VIV");
    auto big = BigArchive::parse(viv);
    std::size_t keys = 0;
    for (const auto& e : big.entries) {
        auto c = AnimClip::parse(BigArchive::payload(viv, e));
        keys += c.keys.size();
        // Every decoded quaternion must stay unit length (x256); wrong bit order/sign breaks this at once.
        for (const auto& k : c.keys)
            for (std::size_t q = 0; q < c.quatCount; ++q) {
                double n = 0;
                for (int i = 0; i < 4; ++i) n += double(k[c.quatChannel(q) + i]) * k[c.quatChannel(q) + i];
                CHECK(std::abs(std::sqrt(n) - 256) < 4);
            }
        moai.emplace(e.name, std::move(c));
    }
    std::printf("MOAI.VIV: %zu clips, %zu keys decoded\n", moai.size(), keys);
    CHECK(moai.size() == 637);
    auto animBig = load("DATA/BE/ANIM.BIG");
    auto ab = BigArchive::parse(animBig);
    CHECK(ab.entries.size() == 3);
    for (const auto& e : ab.entries) CHECK(!AnimClip::parse(BigArchive::payload(animBig, e)).keys.empty());

    // Rig on the high-detail player model.
    auto hmlsh = load("DATA/PLAYER/MODELS/HMLSH.BIG");
    auto hb = BigArchive::parse(hmlsh);
    auto model = PcmdModel::parse(BigArchive::payload(hmlsh, *hb.find("hig.xxx")));
    auto rig = PlayerRig::fromModel(model);

    // Neck offset: Head in UpperTorso frame (fit 2<-4) minus Neck->Head rotated into UpperTorso.
    auto [qUH, tUH] = relative(model, 2, 4);
    auto [qNH, tNH] = relative(model, 3, 4);
    std::array<double, 4> qNHc{qNH[0], -qNH[1], -qNH[2], -qNH[3]};
    auto mul = [](const std::array<double, 4>& a, const std::array<double, 4>& b) {
        return std::array<double, 4>{a[0] * b[0] - a[1] * b[1] - a[2] * b[2] - a[3] * b[3], a[0] * b[1] + a[1] * b[0] + a[2] * b[3] - a[3] * b[2],
                                     a[0] * b[2] - a[1] * b[3] + a[2] * b[0] + a[3] * b[1], a[0] * b[3] + a[1] * b[2] - a[2] * b[1] + a[3] * b[0]};
    };
    V rn = rot(mul(qUH, qNHc), tNH);
    V neck{tUH[0] - rn[0], tUH[1] - rn[1], tUH[2] - rn[2]};
    std::printf("neck offset from skin fit: %.3f %.3f %.3f\n", neck[0], neck[1], neck[2]);
    CHECK(std::abs(neck[0] - rig.offset[3][0]) < 0.05 && std::abs(neck[1]) < 0.05 && std::abs(neck[2]) < 0.05);
    CHECK(std::abs(tNH[0] - model.nodes[4].translation[0]) < 0.05); // Neck->Head fit reproduces the stored bone length

    // Standing clip: skinned body touches the ground (y ~ 0) and the head is the highest point.
    for (const char* name : {"FSTNDA1", "LLRUNA3", "ALWLKF2"}) {
        const auto& clip = moai.at(name);
        for (std::size_t k = 0; k < clip.keys.size(); k += 4) {
            auto local = rig.localPose(clip, k);
            std::vector<JointPose> world(model.nodes.size());
            for (std::size_t j = 0; j < PlayerRig::kJoints; ++j) {
                int p = PlayerRig::kParent[j];
                world[j] = p < 0 ? local[j] : compose(world[std::size_t(p)], local[j]);
            }
            auto verts = skinMesh(model, 15, world); // torso_1_2_4: the body mesh
            float lo = 1e9f, hi = -1e9f;
            for (const auto& v : verts) lo = std::min(lo, v[1]), hi = std::max(hi, v[1]);
            CHECK(lo > -20 && lo < 20); // feet on the ground plane y = 0 (walk cycles dip to -15)
            if (std::string(name) == "FSTNDA1") {
                CHECK(hi > 400 && hi < 440);
                CHECK(world[4].translation[1] > world[2].translation[1] && world[11].translation[1] < world[10].translation[1]);
            }
        }
    }
    return 0;
}
