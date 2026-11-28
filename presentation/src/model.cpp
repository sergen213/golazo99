#include "f99/presentation/model.hpp"

#include "f99/presentation/normals.hpp"
#include "f99/presentation/data.hpp"
#include "f99/sim/skeleton.hpp"

#include <algorithm>
#include <cctype>

#include <cmath>
#include <cstring>
#include <map>
#include <stdexcept>

namespace f99::presentation {

using namespace f99::formats;

namespace {

std::uint32_t cornerRgba(const PcmdPolygon& p, const PcmdCorner& c, CornerColors colors, std::size_t corner) {
    if (!colors.empty()) {
        const auto& k = colors[corner];
        return render::packRgba(k[0], k[1], k[2], 255);
    }
    return p.vertexColors ? render::packRgba(c.color[0], c.color[1], c.color[2], 255) : 0xFFFFFFFFu;
}

// Walks every polygon in file order (the CMAP corner order), emitting corners into per-material parts.
template <class EmitCorner>
std::vector<ModelPart> walk(const PcmdModel& m, const NodeFilter& filter, CornerColors colors, EmitCorner&& emit) {
    if (!colors.empty() && colors.size() != m.cornerCount()) throw std::invalid_argument("corner colour count does not match the model");
    std::vector<ModelPart> parts;
    std::map<std::uint32_t, std::size_t> byMat;
    std::size_t corner = 0;
    for (std::size_t ni = 0; ni < m.nodes.size(); ++ni) {
        const auto& n = m.nodes[ni];
        if (n.type != PcmdNodeType::Mesh) continue;
        bool keep = !filter || filter(ni);
        for (const auto& poly : n.polygons) {
            if (!keep) {
                corner += poly.corners.size();
                continue;
            }
            auto [it, fresh] = byMat.try_emplace(poly.material, parts.size());
            if (fresh) parts.push_back({poly.material, {}});
            render::MeshData& md = parts[it->second].mesh;
            auto base = std::uint32_t(md.vertices.size());
            for (const auto& c : poly.corners) {
                emit(md, ni, poly, c, cornerRgba(poly, c, colors, corner), corner);
                ++corner;
            }
            for (std::uint32_t k = 1; k + 1 < poly.corners.size(); ++k) md.indices.insert(md.indices.end(), {base, base + k, base + k + 1});
        }
    }
    return parts;
}

glm::vec3 v3(const Vec3& v) { return {v[0], v[1], v[2]}; }

constexpr float kLift = 16.0f; // refineSkinnedParts: most an edge end leaves its corner's tangent plane by (model units, 0.25 game units)
constexpr float kWeld = 0.01f; // refineSkinnedParts: one corner within this (model units; the shortest player edge is 2)

// The triangles of all `parts` together (normals do not break at material seams), indexing every vertex,
// part after part.
std::vector<std::uint32_t> partTris(const std::vector<ModelPart>& parts) {
    std::vector<std::uint32_t> tris;
    std::uint32_t base = 0;
    for (const ModelPart& p : parts) {
        for (std::uint32_t i : p.mesh.indices) tris.push_back(base + i);
        base += std::uint32_t(p.mesh.vertices.size());
    }
    return tris;
}

glm::vec3 skinned(const render::SkinVertex& s, std::span<const glm::mat4> palette) {
    glm::vec3 q(0);
    for (std::size_t i = 0; i < 3; ++i) q += s.weight[int(i)] * glm::vec3(palette[(s.joints >> (8 * i)) & 0xFF] * glm::vec4(s.pos[i], 1));
    return q;
}

// Smooth normals of a posed player, pointing out of the body.
std::vector<glm::vec3> bodyNormals(std::span<const glm::vec3> pos, std::span<const std::uint32_t> tris) {
    // Orientation from the signed volume (player parts are closed) rather than trusting the winding, so the
    // normals point out of the body (the player models are counter-clockwise, volume > 0).
    double volume = 0;
    for (std::size_t i = 0; i + 2 < tris.size(); i += 3) volume += glm::dot(pos[tris[i]], glm::cross(pos[tris[i + 1]], pos[tris[i + 2]]));
    // No crease on bodies: the low-poly limbs and kits fold by more than 60 degrees between neighbouring faces, and
    // hard edges there shade single triangles as dark facets; cloth and skin have no intended hard edges.
    return smoothNormals(pos, tris, volume < 0, 180.0f);
}

} // namespace


std::vector<ModelPart> buildStaticParts(const PcmdModel& m, const NodeFilter& filter, CornerColors colors) {
    std::vector<JointPose> world = pcmdNodeWorld(m);
    const bool vUp = m.exporter.starts_with("SOFTIMAGE"); // Softimage UVs have v = 0 at the image bottom
    auto parts = walk(m, filter, colors, [&](render::MeshData& md, std::size_t ni, const PcmdPolygon&, const PcmdCorner& c, std::uint32_t rgba, std::size_t) {
        const auto& n = m.nodes[ni];
        if (c.vertex >= n.vertices.size()) throw std::invalid_argument("static model: skinned mesh node " + n.name);
        Vec3 p = compose(world[ni], JointPose{{0, 0, 0, 1}, n.vertices[c.vertex], 1}).translation;
        md.vertices.push_back({v3(p), {0, 1, 0}, {c.u, vUp ? 1.0f - c.v : c.v}, rgba});
    });
    // PCMD models wind their front faces counter-clockwise in model space (Softimage and STADEX exports alike:
    // the pitch faces up, player bodies have positive signed volume). Mirroring (the stadium's -x scale) is the
    // renderer's business: it transforms normals with the model matrix.
    std::vector<glm::vec3> pos;
    for (const ModelPart& p : parts)
        for (const render::Vertex& v : p.mesh.vertices) pos.push_back(v.pos);
    const std::vector<glm::vec3> nrm = smoothNormals(pos, partTris(parts), false);
    std::size_t k = 0;
    for (ModelPart& p : parts)
        for (render::Vertex& v : p.mesh.vertices) v.normal = nrm[k++];
    return parts;
}

std::vector<ModelPart> buildSkinnedParts(const PcmdModel& m, const PlayerRig& rig, const NodeFilter& filter, CornerColors colors, CornerLights lights) {
    if (!lights.empty() && lights.size() != m.cornerCount()) throw std::invalid_argument("corner light count does not match the model");
    std::map<std::size_t, std::uint32_t> jointOfNode;
    for (std::size_t j = 0; j < PlayerRig::kJoints; ++j) jointOfNode[rig.node[j]] = std::uint32_t(j);
    // Influences per (mesh node, vertex), at most 3 (the maximum in every player model).
    std::map<std::size_t, std::vector<render::SkinVertex>> skins;
    for (std::size_t j = 0; j < m.nodes.size(); ++j)
        for (const auto& w : m.nodes[j].weights) {
            auto& list = skins[w.meshNode];
            if (list.empty()) list.resize(m.vertexCount(w.meshNode));
            render::SkinVertex& s = list[w.vertex];
            int slot = s.weight.x == 0 ? 0 : s.weight.y == 0 ? 1 : s.weight.z == 0 ? 2 : -1;
            if (slot < 0) throw std::invalid_argument("skinned model: more than 3 influences on a vertex");
            auto jt = jointOfNode.find(j);
            if (jt == jointOfNode.end()) throw std::invalid_argument("skinned model: weight on a non-rig node");
            s.pos[std::size_t(slot)] = v3(w.position);
            s.weight[slot] = w.percent / 100.0f;
            s.joints |= jt->second << (8 * slot);
        }
    // Normalise (low.xxx carries two vertices whose weights do not sum to 100 %).
    for (auto& [node, list] : skins)
        for (auto& s : list)
            if (float sum = s.weight.x + s.weight.y + s.weight.z; sum > 0) s.weight /= sum;
    auto parts = walk(m, filter, colors, [&](render::MeshData& md, std::size_t ni, const PcmdPolygon&, const PcmdCorner& c, std::uint32_t rgba, std::size_t corner) {
        auto it = skins.find(ni);
        if (it == skins.end() || c.vertex >= it->second.size()) throw std::invalid_argument("skinned model: corner without skin weights");
        // Player model UVs are v-up like the SOFTIMAGE statics: the torso corners at the shoulders carry v≈1
        // while the jersey collar is texture row 0, and the head's face side (+y of the Head frame, the chin
        // side) carries v≈1 while the face page (Face_composite 0x413F0C) has the face in its top rows.
        // Sampling v unflipped put every face on the back of the head and the collar at the waist.
        md.vertices.push_back({{}, {0, 1, 0}, {c.u, 1.0f - c.v}, rgba});
        md.skin.push_back(it->second[c.vertex]);
        if (!lights.empty()) md.skin.back().light = lights[corner];
    });
    // Smooth normals in the model's bind pose (PCMD node TRS), then stored per influence in that joint's frame
    // so skinning by any palette rotates them with the limbs (SkinVertex::normal).
    const std::vector<JointPose> world = pcmdNodeWorld(m);
    std::array<glm::mat4, PlayerRig::kJoints> ref;
    for (std::size_t j = 0; j < PlayerRig::kJoints; ++j) {
        const JointPose& p = world[rig.node[j]];
        ref[j] = glm::mat4(1.0f);
        for (int a = 0; a < 3; ++a) ref[j][a] = glm::vec4(v3(rotate(p.rotation, Vec3{a == 0 ? 1.0f : 0, a == 1 ? 1.0f : 0, a == 2 ? 1.0f : 0})) * p.scale, 0);
        ref[j][3] = glm::vec4(v3(p.translation), 1);
    }
    std::vector<glm::vec3> pos;
    for (const ModelPart& p : parts)
        for (const render::SkinVertex& s : p.mesh.skin) pos.push_back(skinned(s, ref));
    const std::vector<glm::vec3> nrm = bodyNormals(pos, partTris(parts));
    std::size_t k = 0;
    for (ModelPart& p : parts)
        for (std::size_t v = 0; v < p.mesh.skin.size(); ++v, ++k) {
            render::SkinVertex& s = p.mesh.skin[v];
            p.mesh.vertices[v].normal = nrm[k];
            for (std::size_t i = 0; i < 3; ++i)
                if (s.weight[int(i)] > 0) s.normal[i] = glm::normalize(glm::inverse(glm::mat3(ref[(s.joints >> (8 * i)) & 0xFF])) * nrm[k]);
        }
    return parts;
}

void refineSkinnedParts(std::vector<ModelPart>& parts, std::span<const glm::mat4, PlayerRig::kJoints> pose, int levels) {
    const int n = 1 << levels;
    std::array<glm::mat3, PlayerRig::kJoints> toJoint;
    for (std::size_t j = 0; j < PlayerRig::kJoints; ++j) toJoint[j] = glm::inverse(glm::mat3(pose[j]));
    // The surface is a function of the welded corners alone (never of UVs, materials, mesh nodes or the triangle
    // a corner belongs to), and the points of an edge are made once for all of its sides: no cracks in any pose.
    // Mesh nodes meet in rings of vertices with equal positions but their own influence lists (arm and neck
    // holes of the torso), a few 1e-4 units apart after skinning, so the weld has a tolerance.
    struct Corner {
        render::SkinVertex s;
        glm::vec3 p, n;
    };
    std::vector<Corner> corners;
    std::vector<std::uint32_t> cornerOf; // per vertex, part after part
    for (const ModelPart& p : parts)
        for (const render::SkinVertex& s : p.mesh.skin) {
            const glm::vec3 q = skinned(s, pose);
            auto it = std::ranges::find_if(corners, [&](const Corner& c) { return glm::distance(c.p, q) < kWeld; });
            if (it == corners.end()) it = corners.insert(it, {s, q, {}});
            cornerOf.push_back(std::uint32_t(it - corners.begin()));
        }
    {
        std::vector<glm::vec3> pos;
        for (const Corner& c : corners) pos.push_back(c.p);
        std::vector<std::uint32_t> tris = partTris(parts);
        for (std::uint32_t& i : tris) i = cornerOf[i];
        const std::vector<glm::vec3> nrm = bodyNormals(pos, tris);
        for (std::size_t c = 0; c < corners.size(); ++c) corners[c].n = nrm[c];
    }
    struct Point {
        render::SkinVertex s;
        glm::vec3 n;
    };
    auto jointNormals = [&](render::SkinVertex& s, glm::vec3 normal) {
        for (std::size_t i = 0; i < 3; ++i)
            if (s.weight[int(i)] > 0) s.normal[i] = glm::normalize(toJoint[(s.joints >> (8 * i)) & 0xFF] * normal);
    };
    // The point at barycentric `w` of the curved PN triangle (Vlachos et al. 2001) over three corners.
    auto eval = [&](const Corner& a, const Corner& b, const Corner& c, glm::vec3 w) {
        // Edge control point next to p: a third along the edge, projected onto p's tangent plane.
        // The plain projection makes barrels of the big flat panels (a 94-unit edge of the back or the seat rose by
        // 8 units, a hunch in profile): the lift saturates at kLift, which leaves short edges (heads, limbs) round.
        auto control = [&](const Corner& p, const Corner& q) { return (2.0f * p.p + q.p - kLift * std::tanh(glm::dot(q.p - p.p, p.n) / kLift) * p.n) / 3.0f; };
        const glm::vec3 ab = control(a, b), ba = control(b, a), bc = control(b, c), cb = control(c, b), ca = control(c, a), ac = control(a, c);
        const glm::vec3 mid = (ab + ba + bc + cb + ca + ac) / 4.0f - (a.p + b.p + c.p) / 6.0f;
        const glm::vec3 target = a.p * (w.x * w.x * w.x) + b.p * (w.y * w.y * w.y) + c.p * (w.z * w.z * w.z) +
                                 3.0f * (ab * (w.x * w.x * w.y) + ba * (w.x * w.y * w.y) + bc * (w.y * w.y * w.z) + cb * (w.y * w.z * w.z) +
                                         ca * (w.z * w.z * w.x) + ac * (w.z * w.x * w.x)) +
                                 6.0f * mid * (w.x * w.y * w.z);
        // Influences merged per joint: weight and joint-space position are the barycentric blends, i.e. the point
        // of the flat skinned triangle in every pose.
        struct Influence {
            std::uint32_t joint;
            float weight;
            glm::vec3 pos;
        };
        std::array<Influence, 9> in;
        std::size_t count = 0;
        for (const auto& [corner, share] : {std::pair{&a, w.x}, std::pair{&b, w.y}, std::pair{&c, w.z}})
            for (std::size_t i = 0; i < 3; ++i) {
                const float x = share * corner->s.weight[int(i)];
                if (!(x > 0)) continue;
                const std::uint32_t joint = (corner->s.joints >> (8 * i)) & 0xFF;
                auto it = std::find_if(in.begin(), in.begin() + count, [&](const Influence& f) { return f.joint == joint; });
                if (it == in.begin() + count) in[count++] = {joint, 0, glm::vec3(0)};
                it->weight += x, it->pos += x * corner->s.pos[i];
            }
        // SkinVertex holds three: the largest stay, and the point is put back on the surface in `pose` below.
        std::stable_sort(in.begin(), in.begin() + count, [](const Influence& f, const Influence& g) { return f.weight > g.weight; });
        count = std::min<std::size_t>(count, 3);
        float sum = 0;
        for (std::size_t i = 0; i < count; ++i) sum += in[i].weight;
        Point out;
        for (std::size_t i = 0; i < count; ++i) {
            out.s.pos[i] = in[i].pos / in[i].weight;
            out.s.weight[int(i)] = in[i].weight / sum;
            out.s.joints |= in[i].joint << (8 * i);
        }
        // The curve's offset from the flat point rides every kept joint (it turns with the blended limb).
        const glm::vec3 offset = target - skinned(out.s, pose);
        for (std::size_t i = 0; i < count; ++i) out.s.pos[i] += toJoint[in[i].joint] * offset;
        const glm::vec3 normal = w.x * a.n + w.y * b.n + w.z * c.n;
        out.n = glm::dot(normal, normal) > 0 ? glm::normalize(normal) : a.n;
        jointNormals(out.s, out.n);
        return out;
    };
    std::map<std::array<std::uint32_t, 3>, Point> edges; // (corner, corner, step from the first) -> point
    auto edgePoint = [&](std::uint32_t from, std::uint32_t to, int step) -> const Point& {
        if (from > to) std::swap(from, to), step = n - step;
        auto [it, fresh] = edges.try_emplace({from, to, std::uint32_t(step)});
        if (fresh) it->second = eval(corners[from], corners[to], corners[from], {float(n - step) / float(n), float(step) / float(n), 0});
        return it->second;
    };
    auto mixColour = [](std::uint32_t a, std::uint32_t b, std::uint32_t c, glm::vec3 w) {
        std::uint32_t out = 0;
        for (int s = 0; s < 32; s += 8)
            out |= std::uint32_t(std::lround(w.x * float((a >> s) & 0xFF) + w.y * float((b >> s) & 0xFF) + w.z * float((c >> s) & 0xFF))) << s;
        return out;
    };
    std::size_t base = 0;
    std::vector<std::uint32_t> grid(std::size_t(n + 1) * std::size_t(n + 1));
    for (ModelPart& part : parts) {
        render::MeshData& md = part.mesh;
        const std::size_t original = md.vertices.size();
        for (std::size_t v = 0; v < original; ++v) md.vertices[v].normal = corners[cornerOf[base + v]].n, jointNormals(md.skin[v], md.vertices[v].normal);
        const std::vector<std::uint32_t> tris = std::move(md.indices);
        md.indices.clear();
        for (std::size_t t = 0; t + 2 < tris.size(); t += 3) {
            const std::array<std::uint32_t, 3> v{tris[t], tris[t + 1], tris[t + 2]};
            const std::array<std::uint32_t, 3> g{cornerOf[base + v[0]], cornerOf[base + v[1]], cornerOf[base + v[2]]};
            auto at = [&](int i, int j) -> std::uint32_t& { return grid[std::size_t(i) * std::size_t(n + 1) + std::size_t(j)]; };
            // Grid point (i, j): i steps towards corner 0 and j towards corner 1 from corner 2.
            for (int i = 0; i <= n; ++i)
                for (int j = 0; i + j <= n; ++j) {
                    const int k = n - i - j;
                    if (i == n || j == n || k == n) {
                        at(i, j) = v[i == n ? 0 : j == n ? 1 : 2];
                        continue;
                    }
                    const glm::vec3 w = glm::vec3(i, j, k) / float(n);
                    Point p = k == 0 ? edgePoint(g[0], g[1], j) : i == 0 ? edgePoint(g[1], g[2], k) : j == 0 ? edgePoint(g[2], g[0], i) : eval(corners[g[0]], corners[g[1]], corners[g[2]], w);
                    for (std::size_t l = 0; l < 4; ++l) p.s.light[l] = mixColour(md.skin[v[0]].light[l], md.skin[v[1]].light[l], md.skin[v[2]].light[l], w);
                    at(i, j) = std::uint32_t(md.vertices.size());
                    md.vertices.push_back({{}, p.n, w.x * md.vertices[v[0]].uv + w.y * md.vertices[v[1]].uv + w.z * md.vertices[v[2]].uv,
                                           mixColour(md.vertices[v[0]].rgba, md.vertices[v[1]].rgba, md.vertices[v[2]].rgba, w)});
                    md.skin.push_back(p.s);
                }
            for (int i = 0; i < n; ++i)
                for (int j = 0; i + j < n; ++j) {
                    md.indices.insert(md.indices.end(), {at(i, j), at(i + 1, j), at(i, j + 1)});
                    if (i + j + 1 < n) md.indices.insert(md.indices.end(), {at(i + 1, j), at(i + 1, j + 1), at(i, j + 1)});
                }
        }
        base += original;
    }
}

ExePose toExePose(const sim::AnimPose& p) {
    ExePose e;
    for (std::size_t s = 0; s < 16; ++s) {
        e.pos[s] = {float(p[s].pos.x), float(p[s].pos.y), float(p[s].pos.z)};
        e.rot[s] = {float(p[s].q[0]), float(p[s].q[1]), float(p[s].q[2]), float(p[s].q[3])};
    }
    return e;
}

std::array<glm::mat4, PlayerRig::kJoints> exePalette(const ExePose& pose) {
    // Rig joint -> pose slot (0x57C1C0 names: TorsoChn_2 0, UpperTorso 1, Neck 2, Head 3, LUpperArm 4,
    // LLowArm 5, RUpperArm 7, RLowArm 8, LThigh_1 10, LLowLeg 11, LFoot 12, RThigh_1 13, RLowLeg 14,
    // RFoot 15). Joint 1 (LowerTorso) has no slot: identity under TorsoChn.
    static constexpr std::array<int, PlayerRig::kJoints> kSlot = {0, -1, 1, 2, 3, 4, 5, 7, 8, 13, 14, 15, 10, 11, 12};
    constexpr float kPos = 4.0f / 65536.0f, kQ = 1.0f / 65536.0f;
    std::array<glm::mat4, PlayerRig::kJoints> out;
    for (std::size_t j = 0; j < PlayerRig::kJoints; ++j) {
        const glm::mat4 parent = PlayerRig::kParent[j] < 0 ? glm::mat4(1.0f) : out[std::size_t(PlayerRig::kParent[j])];
        if (kSlot[j] < 0) {
            out[j] = parent;
            continue;
        }
        const glm::vec4 q = pose.rot[std::size_t(kSlot[j])] * kQ;
        const float x = q.x, y = q.y, z = q.z, w = q.w;
        // 0x5032AC rows (row-vector convention: v' = v * M); glm's column j = row j of M.
        glm::mat4 local(1.0f);
        local[0] = {1 - 2 * (y * y + z * z), 2 * (x * y - w * z), 2 * (x * z + w * y), 0};
        local[1] = {2 * (x * y + w * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w * x), 0};
        local[2] = {2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x * x + y * y), 0};
        local[3] = glm::vec4(pose.pos[std::size_t(kSlot[j])] * kPos, 1.0f);
        out[j] = parent * local;
    }
    return out;
}

void scaleRefereeBody(std::array<glm::mat4, PlayerRig::kJoints>& palette) {
    // Table 0x57BA70 (12-byte {x, y, z} floats per model node index, PCMD node order = rig joints).
    static constexpr std::array<glm::vec3, PlayerRig::kJoints> kScale{{
        {1.00f, 1.00f, 1.00f}, {1.00f, 1.24f, 1.15f}, {1.00f, 1.00f, 0.95f}, {1.00f, 1.00f, 1.10f}, {0.97f, 1.00f, 1.02f},
        {1.00f, 1.00f, 1.00f}, {1.00f, 0.90f, 1.10f}, {1.00f, 1.00f, 1.00f}, {1.00f, 0.90f, 1.10f}, {1.00f, 1.00f, 1.10f},
        {1.10f, 1.00f, 1.05f}, {1.05f, 1.00f, 1.10f}, {1.00f, 1.00f, 1.10f}, {1.10f, 1.00f, 1.05f}, {1.05f, 1.00f, 1.10f},
    }};
    // 0x410040 multiplies world-matrix row i (the node's local axis i, row-vector convention) by
    // component i, after 0x417FF8 composed the hierarchy: a per-node scale, children do not inherit it.
    for (std::size_t j = 0; j < PlayerRig::kJoints; ++j)
        for (int i = 0; i < 3; ++i) palette[j][i] *= kScale[j][i];
}

sim::AnimPose basePose(const sim::AnimData& anim) {
    sim::AnimPose p{};
    for (const sim::AnimClip& c : anim.clips)
        if (c.name.size() == 6 && std::equal(c.name.begin(), c.name.end(), "AAAAAA", [](char a, char b) { return std::toupper(static_cast<unsigned char>(a)) == b; })) {
            sim::Pose_sample(p, c, 0, 0, 0, false, 0, nullptr);
            break;
        }
    return p;
}

sim::AnimPose clipPose(const sim::AnimPose& base, const sim::AnimClip& c, std::int32_t time, bool mirror, std::int32_t angle, sim::Fixed scale) {
    sim::AnimPose p = base;
    const std::int32_t kp = (time >> ((c.flags & 1) + 1)) << 8; // 0x45FC30
    sim::Pose_sample(p, c, kp >> 16, (kp >> 16) + 1, kp & 0xffff, mirror, angle, nullptr);
    sim::Pose_bodyScale(p, base, scale);
    return p;
}

std::array<SkinCurve, 4> loadSkinCurves(const GameData& data) {
    std::array<SkinCurve, 4> out{};
    auto shd = data.file("DATA/PLAYER/MODELS/SKIN.SHD");
    if (shd.size() < 1 + 28 * 4) throw std::runtime_error("SKIN.SHD too short");
    for (int k = 0; k < 4; ++k)
        for (int i = 0; i < 7; ++i) std::memcpy(&out[std::size_t(k)][std::size_t(i)], shd.data() + 1 + (k * 7 + i) * 4, 4);
    return out;
}

namespace {
std::array<std::uint8_t, 256> curve(int g, int lo, int hi) { // Lm_buildCurve 0x40D8D4
    std::array<std::uint8_t, 256> c{};
    for (int i = 0; i < 256; ++i)
        c[std::size_t(i)] = std::uint8_t(std::clamp(int(std::lround(std::pow(i / 255.0, g / 255.0) * (hi - lo) + lo)), 0, 255));
    return c;
}
} // namespace

std::array<std::uint8_t, 4> adjustLm(std::array<std::uint8_t, 4> c, const SkinCurve& k, int gamma) {
    int r = c[0], g = c[1], b = c[2];
    int mx = std::max({r, g, b}), mn = std::min({r, g, b});
    int v = mx, s = mx ? 255 * (mx - mn) / mx : 0, h = 0;
    if (mx != mn) {
        int d = mx - mn;
        if (mx == r) h = (0x55 * (g - b) / d) / 2;
        else if (mx == g) h = 0x55 + (0x55 * (b - r) / d) / 2;
        else h = 0xAA + (0x55 * (r - g) / d) / 2;
        h &= 255;
    }
    if (((h - 220) & 255) < ((h - 50) & 255) && s >= 40) {
        h = (h + k[0]) & 255;
        s = curve(k[4], k[5], k[6])[std::size_t(s)];
        v = curve(k[1], k[2], k[3])[std::size_t(v)];
    }
    v = curve(gamma, 0, 255)[std::size_t(v)];
    // HSV -> RGB with hue 0..255 split into six sectors of 42.5.
    double hf = h / 256.0 * 6.0, sf = s / 255.0, vf = v;
    int sector = int(hf) % 6;
    double f = hf - std::floor(hf), p = vf * (1 - sf), q = vf * (1 - sf * f), t = vf * (1 - sf * (1 - f));
    double rr, gg, bb;
    switch (sector) {
    case 0: rr = vf, gg = t, bb = p; break;
    case 1: rr = q, gg = vf, bb = p; break;
    case 2: rr = p, gg = vf, bb = t; break;
    case 3: rr = p, gg = q, bb = vf; break;
    case 4: rr = t, gg = p, bb = vf; break;
    default: rr = vf, gg = p, bb = q; break;
    }
    return {std::uint8_t(std::lround(rr)), std::uint8_t(std::lround(gg)), std::uint8_t(std::lround(bb)), 255};
}

} // namespace f99::presentation
