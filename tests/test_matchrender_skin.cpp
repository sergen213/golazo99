// GPU skinning correctness: hig.xxx posed by MOAI.VIV clips.
// 1. CPU evaluation of the SkinVertex/palette formula the shader uses == formats::skinMesh (the
//    reference used by the glTF exporter, checked against Blender) for every corner.
// 2. The GPU-skinned mesh renders the same image as the CPU-skinned rigid mesh.
#include "check.hpp"
#include "vk_test.hpp"

#include "f99/formats/anim.hpp"
#include "f99/formats/big.hpp"
#include "f99/presentation/data.hpp"
#include "f99/presentation/model.hpp"

#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <map>
#include <cstdio>

using namespace f99;
using namespace f99::formats;
using namespace f99::presentation;
using namespace f99::render;

namespace {

glm::vec3 skinCpu(const SkinVertex& s, std::span<const glm::mat4> pal) {
    glm::vec3 p{};
    for (int i = 0; i < 3; ++i) p += s.weight[i] * glm::vec3(pal[(s.joints >> (8 * i)) & 0xFF] * glm::vec4(s.pos[std::size_t(i)], 1));
    return p;
}

glm::mat4 toMat4(const JointPose& p) {
    glm::mat4 m = glm::mat4_cast(glm::quat(p.rotation[3], p.rotation[0], p.rotation[1], p.rotation[2])) * p.scale;
    m[3] = glm::vec4(p.translation[0], p.translation[1], p.translation[2], 1.0f);
    return m;
}

} // namespace

int main() {
    GameData gd(gameDirOrSkip());
    PcmdModel model = PcmdModel::parse(gd.member("DATA/PLAYER/MODELS/HMLSH.BIG", "hig.xxx"));
    PlayerRig rig = PlayerRig::fromModel(model);
    auto viv = gd.file("DATA/CMN/AI/MOAI.VIV");
    auto dir = BigArchive::parse(viv);

    VkTest t;
    std::size_t clips = 0;
    for (const char* name : {"FSTNDA1", "LLRUNA3", "ARCRYA3"}) {
        const BigEntry* e = dir.find(name);
        CHECK(e);
        AnimClip clip = AnimClip::parse(BigArchive::payload(viv, *e));
        // Any rig pose works here (this checks the SkinVertex layout, not the pose): formats' key pose.
        auto local = rig.localPose(clip, std::size_t(float(clip.keyCount) * 0.37f));
        std::array<glm::mat4, PlayerRig::kJoints> palette;

        // Reference: node world poses -> skinMesh per mesh node.
        std::vector<JointPose> world(model.nodes.size());
        for (std::size_t j = 0; j < PlayerRig::kJoints; ++j) {
            int p = PlayerRig::kParent[j];
            world[rig.node[j]] = p < 0 ? local[j] : compose(world[rig.node[std::size_t(p)]], local[j]);
            palette[j] = toMat4(world[rig.node[j]]);
        }
        auto parts = buildSkinnedParts(model, rig);
        double maxErr = 0;
        std::size_t corner = 0;
        // Compare per part, corner by corner (parts keep file order within a material).
        std::vector<std::vector<Vec3>> refs(model.nodes.size());
        for (std::size_t ni = 0; ni < model.nodes.size(); ++ni)
            if (model.nodes[ni].type == PcmdNodeType::Mesh && model.nodes[ni].vertices.empty() && !model.nodes[ni].polygons.empty())
                refs[ni] = skinMesh(model, ni, world);
        std::vector<std::size_t> cursor(parts.size(), 0);
        std::map<std::uint32_t, std::size_t> partOf;
        for (std::size_t i = 0; i < parts.size(); ++i) partOf[parts[i].material] = i;
        for (std::size_t ni = 0; ni < model.nodes.size(); ++ni) {
            const auto& n = model.nodes[ni];
            if (n.type != PcmdNodeType::Mesh) continue;
            for (const auto& poly : n.polygons) {
                std::size_t pi = partOf.at(poly.material);
                for (const auto& c : poly.corners) {
                    glm::vec3 g = skinCpu(parts[pi].mesh.skin[cursor[pi]++], palette);
                    ++corner;
                    const Vec3& r = refs[ni][c.vertex];
                    maxErr = std::max<double>(maxErr, glm::length(g - glm::vec3(r[0], r[1], r[2])));
                }
            }
        }
        std::fprintf(stderr, "%s: %zu corners, max |shader formula - skinMesh| = %g units\n", name, corner, maxErr);
        CHECK(maxErr < 1e-3);

        // GPU vs CPU image: every part flat-coloured by part index.
        Camera cam;
        cam.eye = {0, 220, 900};
        cam.target = {0, 200, 0};
        cam.verticalFovDeg = 35;
        cam.nearZ = 10, cam.farZ = 5000;
        std::vector<DrawItem> gpuDraws, cpuDraws;
        for (std::size_t i = 0; i < parts.size(); ++i) {
            MeshData g = parts[i].mesh, c = parts[i].mesh;
            auto rgba = packRgba(std::uint8_t(60 + 40 * (i % 5)), std::uint8_t(255 - 30 * (i % 7)), std::uint8_t(90 * (i % 3)));
            for (auto& v : g.vertices) v.rgba = rgba;
            for (std::size_t k = 0; k < c.vertices.size(); ++k) c.vertices[k].rgba = rgba, c.vertices[k].pos = skinCpu(c.skin[k], palette);
            c.skin.clear();
            Material m;
            m.doubleSided = true;
            gpuDraws.push_back({t.r->createMesh(g), m, glm::mat4(1), 0});
            cpuDraws.push_back({t.r->createMesh(c), m, glm::mat4(1), 0});
        }
        t.r->setSettings({PresentMode::Enhanced, Aspect::Pillarbox4x3, false});
        Frame fg{cam, gpuDraws, nullptr, {0, 0, 0, 1}, palette, nullptr, {}};
        Frame fc{cam, cpuDraws, nullptr, {0, 0, 0, 1}, {}, nullptr, {}};
        Image a = t.r->renderOffscreen(fg, 320, 240), b = t.r->renderOffscreen(fc, 320, 240);
        std::size_t lit = 0, diff = 0;
        for (std::size_t p = 0; p < a.rgba.size(); p += 4) {
            bool la = a.rgba[p] | a.rgba[p + 1] | a.rgba[p + 2];
            lit += la;
            diff += std::abs(int(a.rgba[p]) - b.rgba[p]) + std::abs(int(a.rgba[p + 1]) - b.rgba[p + 1]) > 6;
        }
        std::fprintf(stderr, "  image: %zu figure pixels, %zu differ\n", lit, diff);
        CHECK(lit > 2000);
        CHECK(diff * 200 < lit); // < 0.5 %: only rasterisation ties on coincident edges
        for (const auto& d : gpuDraws) t.r->destroyMesh(d.mesh);
        for (const auto& d : cpuDraws) t.r->destroyMesh(d.mesh);
        ++clips;
    }
    CHECK(clips == 3);
    t.finish();
    return 0;
}
