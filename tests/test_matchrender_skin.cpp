// GPU skinning correctness: hig.xxx posed by MOAI.VIV clips.
// 1. CPU evaluation of the SkinVertex/palette formula the shader uses == formats::skinMesh (the
//    reference used by the glTF exporter, checked against Blender) for every corner.
// 2. The GPU-skinned mesh renders the same image as the CPU-skinned rigid mesh.
// 3. refineSkinnedParts (the rounded shi.xxx bodies of lit frames), every hair / hand set the match draws:
//    the source vertices survive, every new vertex is the PN-triangle point of its welded corners in the
//    reference stance, the surface is as closed as its source and stays closed in animation poses.
#include "check.hpp"
#include "rigged_fixture.hpp"
#include "vk_test.hpp"

#include "f99/formats/anim.hpp"
#include "f99/formats/big.hpp"
#include "f99/presentation/data.hpp"
#include "f99/presentation/model.hpp"
#include "f99/presentation/model_pack.hpp"
#include "f99/presentation/model_preview.hpp"
#include "f99/sim/data.hpp"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <cstdio>
#include <memory>
#include <numeric>
#include <strings.h>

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

// Closest point of triangle abc to p (Ericson, Real-Time Collision Detection 5.1.5).
glm::vec3 closest(glm::vec3 p, glm::vec3 a, glm::vec3 b, glm::vec3 c) {
    const glm::vec3 ab = b - a, ac = c - a, ap = p - a;
    const float d1 = glm::dot(ab, ap), d2 = glm::dot(ac, ap);
    if (d1 <= 0 && d2 <= 0) return a;
    const glm::vec3 bp = p - b;
    const float d3 = glm::dot(ab, bp), d4 = glm::dot(ac, bp);
    if (d3 >= 0 && d4 <= d3) return b;
    if (const float vc = d1 * d4 - d3 * d2; vc <= 0 && d1 >= 0 && d3 <= 0) return a + ab * (d1 / (d1 - d3));
    const glm::vec3 cp = p - c;
    const float d5 = glm::dot(ab, cp), d6 = glm::dot(ac, cp);
    if (d6 >= 0 && d5 <= d6) return c;
    if (const float vb = d5 * d2 - d1 * d6; vb <= 0 && d2 >= 0 && d6 <= 0) return a + ac * (d2 / (d2 - d6));
    const float va = d3 * d6 - d5 * d4, vb = d5 * d2 - d1 * d6, vc = d1 * d4 - d3 * d2;
    if (va <= 0 && d4 - d3 >= 0 && d5 - d6 >= 0) return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
    return a + (ab * vb + ac * vc) / (va + vb + vc);
}

// One id per group of positions within `eps` of each other.
std::vector<std::uint32_t> weld(const std::vector<glm::vec3>& pos, float eps) {
    std::vector<std::uint32_t> order(pos.size()), id(pos.size());
    std::iota(order.begin(), order.end(), 0u);
    std::ranges::sort(order, [&](std::uint32_t a, std::uint32_t b) { return pos[a].x < pos[b].x; });
    for (std::size_t i = 0; i < order.size(); ++i) {
        id[order[i]] = order[i];
        for (std::size_t k = i; k-- > 0 && pos[order[i]].x - pos[order[k]].x < eps;)
            if (glm::distance(pos[order[i]], pos[order[k]]) < eps) {
                id[order[i]] = id[order[k]];
                break;
            }
    }
    return id;
}

// Edges of the welded surface with a single triangle on them (zero-area triangles do not count).
std::size_t boundaryEdges(const std::vector<std::uint32_t>& id, const std::vector<std::uint32_t>& tris) {
    std::map<std::pair<std::uint32_t, std::uint32_t>, int> faces;
    for (std::size_t t = 0; t + 2 < tris.size(); t += 3) {
        const std::array<std::uint32_t, 3> g{id[tris[t]], id[tris[t + 1]], id[tris[t + 2]]};
        if (g[0] == g[1] || g[1] == g[2] || g[2] == g[0]) continue;
        for (std::size_t k = 0; k < 3; ++k) ++faces[std::minmax(g[k], g[(k + 1) % 3])];
    }
    return std::size_t(std::ranges::count_if(faces, [](const auto& f) { return f.second == 1; }));
}

// The launcher poses the imported referee on the CPU. Both GPU profiles must put the same triangles on screen.
void checkCustomReferee(VkTest& t, const GameData& data) {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / "f99-test-skin-referee";
    fs::create_directories(dir);
    test::writeRiggedFixture(dir / "model.gltf");
    std::ofstream(dir / "model.ini") << "[model]\nslot = referee\nsource = model.gltf\n";
    auto palette = stancePalette(data);
    const auto pack = ModelPack::load(dir, palette);
    const auto preview = refereePreview(data, dir);
    fs::remove(dir / "model.ini");
    fs::remove(dir / "model.gltf");
    fs::remove(dir);
    CHECK(pack.model.parts.size() == 1 && preview.parts.size() == 1);
    scaleRefereeBody(palette);
    for (int i = 0; i < 3; ++i) palette[4][i] *= 1.03f;
    const auto& cpu = preview.parts.front();
    const auto& gpu = pack.model.parts.front().mesh;
    CHECK(gpu.skin.size() == cpu.vertices.size());
    for (std::size_t i = 0; i < gpu.skin.size(); ++i)
        CHECK(glm::distance(skinCpu(gpu.skin[i], palette), cpu.vertices[i].pos) < 1e-3f);
    Material material;
    material.doubleSided = true;
    const DrawItem skinned{t.r->createMesh(gpu), material};
    const DrawItem rigid{t.r->createMesh({cpu.vertices, cpu.indices, {}}), material};
    Frame frame{};
    frame.camera.eye = {0, 650, 720};
    frame.camera.target = {0, 220, 0};
    frame.camera.verticalFovDeg = 35;
    frame.camera.nearZ = 10, frame.camera.farZ = 5000;
    for (auto mode : {PresentMode::Original, PresentMode::Enhanced}) {
        t.r->setSettings({mode, Aspect::Pillarbox4x3, false});
        frame.draws = {&skinned, 1};
        frame.joints = palette;
        const auto actual = t.r->renderOffscreen(frame, 640, 480);
        frame.draws = {&rigid, 1};
        frame.joints = {};
        const auto expected = t.r->renderOffscreen(frame, 640, 480);
        std::size_t visible = 0, different = 0;
        for (std::size_t p = 0; p < actual.rgba.size(); p += 4) {
            visible += expected.rgba[p] > 127;
            different += (actual.rgba[p] > 127) != (expected.rgba[p] > 127);
        }
        CHECK(visible > 30 && different <= 2 + visible / 100);
    }
    t.r->destroyMesh(skinned.mesh);
    t.r->destroyMesh(rigid.mesh);
}

void checkRefinement(const GameData& gd, const std::filesystem::path& dir) {
    const PcmdModel model = PcmdModel::parse(gd.member("DATA/PLAYER/MODELS/HMLSH.BIG", "shi.xxx"));
    const PlayerRig rig = PlayerRig::fromModel(model);
    auto data = std::make_unique<sim::MatchData>();
    CHECK(sim::loadMatchAnimData(*data, dir));
    const sim::AnimPose base = basePose(data->anim);
    using Palette = std::array<glm::mat4, PlayerRig::kJoints>;
    Palette stance{};
    std::vector<Palette> poses; // one of every clip, a third of the way in
    for (const sim::AnimClip& c : data->anim.clips) {
        if (!c.loaded || c.keyCount < 2) continue;
        if (strcasecmp(c.name.c_str(), "FSTNDA1") == 0) stance = exePalette(toExePose(clipPose(base, c, 0, false, 0, 0x10000)));
        poses.push_back(exePalette(toExePose(clipPose(base, c, ((std::int32_t(c.keyCount) - 1) << (9 + (c.flags & 1))) / 3, poses.size() & 1, 0, 0x10000))));
    }
    CHECK(stance[0][3][3] == 1.0f && poses.size() > 500);
    auto node = [&](std::string_view prefix) {
        for (std::size_t n = 0; n < model.nodes.size(); ++n)
            if (model.nodes[n].type == PcmdNodeType::Mesh && model.nodes[n].name.starts_with(prefix)) return n;
        CHECK(!"shi.xxx node");
        return std::size_t(0);
    };
    // Bounds (model units; a player is 490 tall): a new vertex leaves its flat triangle by at most kBulge of the
    // triangle's longest edge and kRise units, and vertices welded in the stance stay within kGap of each other in every pose.
    constexpr float kOnSurface = 1e-3f, kWeldEps = 2e-3f, kBulge = 0.15f, kRise = 5.0f, kGap = 2e-3f;
    constexpr float kLift = 16.0f; // model.cpp
    float worstSurface = 0, worstBulge = 0, worstRise = 0, worstGap = 0, worstSourceGap = 0;
    std::size_t sets = 0, triangles = 0;
    for (const char* hair : {"shaved", "long", "hair", "dread"})
        for (const char* hands : {"closed", "gk_open"}) {
            const std::array<std::size_t, 4> nodes{node("torso"), node(hair), node(std::string(hands) + "_right_hand"), node(std::string(hands) + "_left_hand")};
            const std::vector<ModelPart> source = buildSkinnedParts(model, rig, [&](std::size_t n) { return std::ranges::find(nodes, n) != nodes.end(); });
            for (int levels : {1, 2}) {
                const std::size_t n = std::size_t(1) << levels;
                std::vector<ModelPart> round = source;
                refineSkinnedParts(round, stance, levels);
                CHECK(round.size() == source.size());
                std::vector<glm::vec3> flat, pos;        // stance positions, all parts
                std::vector<std::uint32_t> flatTris, tris;
                for (std::size_t p = 0; p < source.size(); ++p) {
                    const MeshData& a = source[p].mesh;
                    const MeshData& b = round[p].mesh;
                    const std::size_t count = a.indices.size() / 3;
                    CHECK(round[p].material == source[p].material && b.skin.size() == b.vertices.size());
                    CHECK(b.vertices.size() == a.vertices.size() + count * ((n + 1) * (n + 2) / 2 - 3) && b.indices.size() == a.indices.size() * n * n);
                    CHECK(b.vertices.size() < 65536); // 16-bit indices
                    // The source vertices keep their place, skin, light and texture coordinates (normals are the stance's).
                    for (std::size_t v = 0; v < a.vertices.size(); ++v) {
                        CHECK(b.vertices[v].uv == a.vertices[v].uv && b.vertices[v].rgba == a.vertices[v].rgba);
                        CHECK(b.skin[v].pos == a.skin[v].pos && b.skin[v].weight == a.skin[v].weight && b.skin[v].joints == a.skin[v].joints && b.skin[v].light == a.skin[v].light);
                    }
                    for (std::size_t v = 0; v < b.vertices.size(); ++v) {
                        const SkinVertex& s = b.skin[v];
                        CHECK(std::abs(s.weight.x + s.weight.y + s.weight.z - 1) < 1e-5f && s.weight.x >= 0 && s.weight.y >= 0 && s.weight.z >= 0);
                        glm::vec3 normal(0);
                        for (int i = 0; i < 3; ++i) {
                            CHECK(((s.joints >> (8 * i)) & 0xFF) < PlayerRig::kJoints);
                            normal += s.weight[i] * (glm::mat3(stance[(s.joints >> (8 * i)) & 0xFF]) * s.normal[std::size_t(i)]);
                        }
                        CHECK(std::abs(glm::length(b.vertices[v].normal) - 1) < 1e-3f && glm::distance(glm::normalize(normal), b.vertices[v].normal) < 2e-3f);
                    }
                    const auto flatBase = std::uint32_t(flat.size()), base = std::uint32_t(pos.size());
                    for (const SkinVertex& s : a.skin) flat.push_back(skinCpu(s, stance));
                    for (const SkinVertex& s : b.skin) pos.push_back(skinCpu(s, stance));
                    for (std::uint32_t i : a.indices) flatTris.push_back(flatBase + i);
                    for (std::uint32_t i : b.indices) tris.push_back(base + i);
                    // Triangle t became triangles t * n^2 .. of the same part: its grid holds the PN-triangle points
                    // (Vlachos et al. 2001) of the corners and their normals, with the corners' blend of texture coordinates.
                    for (std::size_t t = 0; t < count; ++t) {
                        std::array<glm::vec3, 3> c, cn;
                        std::array<glm::vec2, 3> uv;
                        for (std::size_t k = 0; k < 3; ++k) {
                            const std::uint32_t v = a.indices[3 * t + k];
                            c[k] = pos[base + v], cn[k] = b.vertices[v].normal, uv[k] = a.vertices[v].uv;
                        }
                        auto control = [&](std::size_t i, std::size_t j) { return (2.0f * c[i] + c[j] - kLift * std::tanh(glm::dot(c[j] - c[i], cn[i]) / kLift) * cn[i]) / 3.0f; };
                        const glm::vec3 e01 = control(0, 1), e10 = control(1, 0), e12 = control(1, 2), e21 = control(2, 1), e20 = control(2, 0), e02 = control(0, 2);
                        const glm::vec3 mid = (e01 + e10 + e12 + e21 + e20 + e02) / 4.0f - (c[0] + c[1] + c[2]) / 6.0f;
                        const float longest = std::max({glm::distance(c[0], c[1]), glm::distance(c[1], c[2]), glm::distance(c[2], c[0])});
                        std::vector<std::uint32_t> block(b.indices.begin() + std::ptrdiff_t(3 * t * n * n), b.indices.begin() + std::ptrdiff_t(3 * (t + 1) * n * n));
                        std::ranges::sort(block);
                        block.erase(std::unique(block.begin(), block.end()), block.end());
                        CHECK(block.size() == (n + 1) * (n + 2) / 2);
                        for (std::size_t i = 0; i <= n; ++i)
                            for (std::size_t j = 0; i + j <= n; ++j) {
                                const glm::vec3 w = glm::vec3(i, j, n - i - j) / float(n);
                                const glm::vec3 want = c[0] * (w.x * w.x * w.x) + c[1] * (w.y * w.y * w.y) + c[2] * (w.z * w.z * w.z) +
                                                       3.0f * (e01 * (w.x * w.x * w.y) + e10 * (w.x * w.y * w.y) + e12 * (w.y * w.y * w.z) + e21 * (w.y * w.z * w.z) +
                                                               e20 * (w.z * w.z * w.x) + e02 * (w.z * w.x * w.x)) +
                                                       6.0f * mid * (w.x * w.y * w.z);
                                const glm::vec2 wantUv = w.x * uv[0] + w.y * uv[1] + w.z * uv[2];
                                float best = 1e9f;
                                for (std::uint32_t v : block)
                                    if (glm::distance(b.vertices[v].uv, wantUv) < 1e-5f) best = std::min(best, glm::distance(pos[base + v], want));
                                worstSurface = std::max(worstSurface, best);
                                const float bulge = glm::distance(want, closest(want, c[0], c[1], c[2]));
                                worstRise = std::max(worstRise, bulge);
                                if (longest > 0) worstBulge = std::max(worstBulge, bulge / longest);
                            }
                    }
                    triangles += b.indices.size() / 3;
                }
                // As closed as the source: every open edge (sleeves, hems, neck) became n open edges, no new ones.
                const std::vector<std::uint32_t> id = weld(pos, kWeldEps);
                const std::size_t open = boundaryEdges(weld(flat, kWeldEps), flatTris);
                CHECK(open > 0 && boundaryEdges(id, tris) == open * n);
                // ... and in motion: what the stance welds stays together.
                std::vector<glm::vec3> first(pos.size()), posed(pos.size());
                for (const Palette& pal : poses) {
                    std::size_t k = 0;
                    for (const ModelPart& part : round)
                        for (const SkinVertex& s : part.mesh.skin) posed[k++] = skinCpu(s, pal);
                    for (std::size_t v = 0; v < posed.size(); ++v) worstGap = std::max(worstGap, glm::distance(posed[v], posed[id[v]]));
                }
                if (levels == 1) { // the source's own gaps, for the report
                    const std::vector<std::uint32_t> flatId = weld(flat, kWeldEps);
                    for (const Palette& pal : poses) {
                        std::size_t k = 0;
                        for (const ModelPart& part : source)
                            for (const SkinVertex& s : part.mesh.skin) posed[k++] = skinCpu(s, pal);
                        for (std::size_t v = 0; v < flat.size(); ++v) worstSourceGap = std::max(worstSourceGap, glm::distance(posed[v], posed[flatId[v]]));
                    }
                }
            }
            ++sets;
        }
    std::fprintf(stderr, "refined bodies: %zu sets x 2 levels, %zu triangles, %zu poses: off the PN surface %g units, bulge %.3f of the longest edge and %.2f units, "
                         "welded gap in motion %g units (source mesh %g)\n",
                 sets, triangles, poses.size(), worstSurface, worstBulge, worstRise, worstGap, worstSourceGap);
    CHECK(sets == 8);
    CHECK(worstSurface < kOnSurface);
    CHECK(worstBulge < kBulge && worstRise < kRise);
    CHECK(worstGap < kGap && worstGap <= worstSourceGap + 1e-5f); // only the node seams the source has, no wider
}

} // namespace

int main() {
    const auto root = gameDirOrSkip();
    GameData gd(root);
    checkRefinement(gd, root);
    PcmdModel model = PcmdModel::parse(gd.member("DATA/PLAYER/MODELS/HMLSH.BIG", "hig.xxx"));
    PlayerRig rig = PlayerRig::fromModel(model);
    auto viv = gd.file("DATA/CMN/AI/MOAI.VIV");
    auto dir = BigArchive::parse(viv);

    VkTest t;
    checkCustomReferee(t, gd);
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
