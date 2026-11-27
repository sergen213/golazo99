#include "f99/presentation/normals.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace f99::presentation {

namespace {
struct PosKey {
    std::uint32_t x, y, z;
    bool operator==(const PosKey&) const = default;
};
struct PosHash {
    std::size_t operator()(const PosKey& k) const { return (std::size_t(k.x) * 73856093u) ^ (std::size_t(k.y) * 19349663u) ^ (std::size_t(k.z) * 83492791u); }
};
PosKey keyOf(glm::vec3 p) {
    p += glm::vec3(0.0f); // -0 == +0
    PosKey k;
    std::memcpy(&k.x, &p.x, 4), std::memcpy(&k.y, &p.y, 4), std::memcpy(&k.z, &p.z, 4);
    return k;
}
} // namespace

std::vector<glm::vec3> smoothNormals(std::span<const glm::vec3> pos, std::span<const std::uint32_t> tris, bool clockwise, float creaseDeg) {
    const std::size_t nt = tris.size() / 3;
    // Unit face normals and the corner angles (weights).
    std::vector<glm::vec3> fn(nt, glm::vec3(0));
    std::vector<glm::vec3> angle(nt, glm::vec3(0));
    for (std::size_t t = 0; t < nt; ++t) {
        const glm::vec3 a = pos[tris[3 * t]], b = pos[tris[3 * t + 1]], c = pos[tris[3 * t + 2]];
        glm::vec3 n = glm::cross(b - a, c - a);
        const float len = glm::length(n);
        if (!(len > 0)) continue;
        fn[t] = (clockwise ? -n : n) / len;
        auto ang = [](glm::vec3 u, glm::vec3 v) {
            const float lu = glm::length(u), lv = glm::length(v);
            return lu > 0 && lv > 0 ? std::acos(std::clamp(glm::dot(u, v) / (lu * lv), -1.0f, 1.0f)) : 0.0f;
        };
        angle[t] = {ang(b - a, c - a), ang(c - b, a - b), ang(a - c, b - c)};
    }
    // Welded position groups -> incident (triangle, corner) pairs; each vertex's own face normal.
    std::unordered_map<PosKey, std::uint32_t, PosHash> groupOf;
    std::vector<std::uint32_t> group(pos.size());
    for (std::size_t v = 0; v < pos.size(); ++v) group[v] = groupOf.try_emplace(keyOf(pos[v]), std::uint32_t(groupOf.size())).first->second;
    // Consistent orientation: the 1998 meshes (drawn without culling) mix the winding of single triangles, whose
    // flipped normals would stay alone past the crease test and shade as dark facets. Walk each edge-connected
    // component so neighbours cross their shared edge in opposite directions, then keep the orientation most of the
    // component's area already had (the `clockwise` convention decides the outside, as before).
    {
        std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> edgeTris; // undirected welded edge -> faces
        auto edgeKey = [](std::uint32_t a, std::uint32_t b) { return a < b ? std::uint64_t(a) << 32 | b : std::uint64_t(b) << 32 | a; };
        auto g = [&](std::size_t t, int k) { return group[tris[3 * t + k]]; };
        for (std::size_t t = 0; t < nt; ++t)
            if (glm::dot(fn[t], fn[t]) > 0)
                for (int k = 0; k < 3; ++k) edgeTris[edgeKey(g(t, k), g(t, (k + 1) % 3))].push_back(std::uint32_t(t));
        // Does face t traverse edge (a, b) from a to b?
        auto forward = [&](std::size_t t, std::uint32_t a, std::uint32_t b) {
            for (int k = 0; k < 3; ++k)
                if (g(t, k) == a && g(t, (k + 1) % 3) == b) return true;
            return false;
        };
        std::vector<std::int8_t> flip(nt, -1); // -1 unvisited, 0 keep, 1 flip
        std::vector<std::uint32_t> component, stack;
        for (std::size_t seed = 0; seed < nt; ++seed) {
            if (flip[seed] >= 0 || !(glm::dot(fn[seed], fn[seed]) > 0)) continue;
            component.clear(), stack.assign(1, std::uint32_t(seed)), flip[seed] = 0;
            while (!stack.empty()) {
                const std::uint32_t t = stack.back();
                stack.pop_back(), component.push_back(t);
                for (int k = 0; k < 3; ++k) {
                    const std::uint32_t a = g(t, k), b = g(t, (k + 1) % 3);
                    // Only across manifold edges: at junctions of 3+ faces (double-sided cards, parts touching)
                    // the faces need not continue each other's surface.
                    const auto& es = edgeTris[edgeKey(a, b)];
                    if (es.size() != 2) continue;
                    const std::uint32_t u = es[0] == t ? es[1] : es[0];
                    if (flip[u] >= 0) continue;
                    const std::uint32_t c = g(t, (k + 2) % 3);
                    if (g(u, 0) == c || g(u, 1) == c || g(u, 2) == c) continue; // the same triangle twice (double-sided)
                    const bool tf = forward(t, a, b) != bool(flip[t]); // direction after t's flip
                    flip[u] = forward(u, a, b) == tf ? 1 : 0;          // same direction = opposite winding
                    stack.push_back(u);
                }
            }
            float kept = 0, flipped = 0;
            for (std::uint32_t t : component) {
                const glm::vec3 a = pos[tris[3 * t]], b = pos[tris[3 * t + 1]], c = pos[tris[3 * t + 2]];
                (flip[t] ? flipped : kept) += glm::length(glm::cross(b - a, c - a));
            }
            const bool invert = flipped > kept;
            for (std::uint32_t t : component)
                if (bool(flip[t]) != invert) fn[t] = -fn[t];
        }
    }
    std::vector<std::uint32_t> start(groupOf.size() + 1, 0), inc(tris.size());
    for (std::size_t i = 0; i < tris.size(); ++i) ++start[group[tris[i]] + 1];
    for (std::size_t g = 0; g < groupOf.size(); ++g) start[g + 1] += start[g];
    std::vector<std::uint32_t> fill(start.begin(), start.end() - 1);
    std::vector<glm::vec3> own(pos.size(), glm::vec3(0));
    for (std::size_t i = 0; i < tris.size(); ++i) {
        inc[fill[group[tris[i]]]++] = std::uint32_t(i);
        own[tris[i]] += angle[i / 3][i % 3] * fn[i / 3];
    }
    const float cosCrease = std::cos(glm::radians(creaseDeg));
    std::vector<glm::vec3> out(pos.size(), glm::vec3(0, 1, 0));
    for (std::size_t v = 0; v < pos.size(); ++v) {
        if (glm::dot(own[v], own[v]) <= 0) continue;
        const glm::vec3 ref = glm::normalize(own[v]);
        glm::vec3 n(0);
        for (std::uint32_t k = start[group[v]]; k < start[group[v] + 1]; ++k) {
            const std::uint32_t i = inc[k];
            if (glm::dot(fn[i / 3], ref) >= cosCrease) n += angle[i / 3][i % 3] * fn[i / 3];
        }
        out[v] = glm::dot(n, n) > 0 ? glm::normalize(n) : ref;
    }
    return out;
}

} // namespace f99::presentation
