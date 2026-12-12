#include "f99/formats/rav.hpp"
#include "f99/bytes.hpp"

#include <cmath>
#include <format>

namespace f99::formats {

namespace {

std::string cStringAt(std::span<const std::uint8_t> d, std::uint32_t at) {
    ByteReader r(d, at);
    return r.cString();
}

float component(ByteReader& r) {
    const auto value = r.f32le();
    if (!std::isfinite(value)) throw FormatError("RAV: non-finite model component");
    return value;
}

Vec3 vec3(ByteReader& r) {
    Vec3 v;
    for (float& x : v) x = component(r);
    return v;
}

RavMesh parseMesh(std::span<const std::uint8_t> d, std::uint32_t at, const std::vector<std::string>& textures, std::size_t bones) {
    RavMesh m;
    ByteReader h(d, at);
    h.skip(4);
    const std::uint32_t geom = h.u32le(), skin = h.u32le(), weights = h.u32le();
    h.skip(4); // unknown byte table (docs/formats/RAV.md)
    const std::uint32_t groupCount = h.u32le(), groups = h.u32le();

    ByteReader g(d, geom);
    const std::uint32_t nv = g.u32le(), pos = g.u32le(), nn = g.u32le(), nrm = g.u32le(), nc = g.u32le();
    g.skip(12);
    const std::uint32_t uvList = g.u32le();
    if (nn != nv) throw FormatError(std::format("RAV: {} normals for {} vertices", nn, nv));
    ByteReader p(d, pos), n(d, nrm);
    for (std::uint32_t v = 0; v < nv; ++v) m.positions.push_back(vec3(p)), m.normals.push_back(vec3(n));
    ByteReader ul(d, uvList);
    if (ul.u32le() != nc) throw FormatError("RAV: texture coordinate count differs from the corner count");
    ByteReader uv(d, ul.u32le());
    for (std::uint32_t c = 0; c < nc; ++c) {
        m.uvs.push_back({component(uv), component(uv)});
    }

    // Skin stream: {influences, sections: {groups, bones, groups: {vertices, corner histogram}}} until 0 influences.
    ByteReader s(d, skin), w(d, weights);
    while (const std::uint8_t inf = s.u8()) {
        if (inf > 4) throw FormatError(std::format("RAV: {} influences per vertex", inf));
        for (std::uint8_t sec = s.u8(); sec; --sec) {
            const std::uint8_t ng = s.u8();
            std::array<std::uint16_t, 4> bone{};
            for (std::uint8_t i = 0; i < inf; ++i)
                if ((bone[i] = s.u8()) >= bones) throw FormatError(std::format("RAV: bone {} of {}", bone[i], bones));
            for (std::uint8_t gi = 0; gi < ng; ++gi) {
                const std::uint8_t count = s.u8();
                std::array<RavMesh::Influence, 4> in{};
                float rest = 1;
                for (std::uint8_t i = 0; i < inf; ++i) {
                    const float wt = i + 1 < inf ? component(w) : rest;
                    rest -= wt;
                    in[i] = {bone[i], wt};
                }
                // count[k] vertices with k + 1 corners each, k = 0, 1, ... until all `count` vertices are placed.
                for (unsigned placed = 0, k = 1; placed < count; ++k) {
                    const std::uint8_t c = s.u8();
                    placed += c;
                    if (placed > count) throw FormatError("RAV: corner histogram exceeds the group");
                    if (c > nv - m.skin.size() || c > (nc - m.cornerVertex.size()) / k)
                        throw FormatError("RAV: corner histogram exceeds the mesh");
                    for (std::uint8_t i = 0; i < c; ++i) {
                        for (unsigned j = 0; j < k; ++j) m.cornerVertex.push_back(std::uint32_t(m.skin.size()));
                        m.skin.push_back(in);
                    }
                }
            }
        }
    }
    if (m.skin.size() != nv || m.cornerVertex.size() != nc)
        throw FormatError(std::format("RAV: skin covers {} vertices / {} corners of {} / {}", m.skin.size(), m.cornerVertex.size(), nv, nc));

    for (std::uint32_t i = 0; i < groupCount; ++i) {
        ByteReader gr(d, groups + 16 * std::size_t(i));
        gr.skip(4);
        const std::uint32_t count = gr.u32le(), idx = gr.u32le(), mat = gr.u32le();
        ByteReader layer(d, std::size_t(ByteReader(d, std::size_t(mat) + 4).u32le()) + 4);
        const std::uint32_t tex = layer.u32le();
        if (tex >= textures.size() || count % 3) throw FormatError("RAV: bad triangle group");
        RavMesh::Group grp{textures[tex], {}};
        ByteReader ix(d, idx);
        for (std::uint32_t k = 0; k < count; ++k)
            if ((grp.corners.emplace_back(ix.u16le())) >= nc) throw FormatError("RAV: corner index out of range");
        m.groups.push_back(std::move(grp));
    }
    return m;
}

} // namespace

RavModel RavModel::parse(std::span<const std::uint8_t> d) {
    ByteReader r(d);
    if (const std::uint32_t fixups = r.u32le(); fixups < 36 || fixups > d.size() || fixups % 4) throw FormatError("not a RAV model");
    const std::uint32_t texCount = r.u32le(), texNames = r.u32le();
    r.skip(16);
    const std::uint32_t chunkCount = r.u32le(), chunks = r.u32le();
    std::vector<std::string> textures;
    ByteReader tn(d, texNames);
    for (std::uint32_t i = 0; i < texCount; ++i) textures.push_back(cStringAt(d, tn.u32le()));

    RavModel m;
    std::vector<std::pair<std::string, std::uint32_t>> meshes;
    ByteReader c(d, chunks);
    for (std::uint32_t i = 0; i < chunkCount; ++i) {
        std::string name = cStringAt(d, c.u32le());
        const std::uint32_t type = c.u32le(), at = c.u32le();
        if (type == 1) {
            meshes.emplace_back(std::move(name), at);
            continue;
        }
        if (type != 0 || !m.parent.empty()) throw FormatError(std::format("RAV: chunk type {}", type));
        // Skeleton: per bone {i32 parent delta (0 = root), inverse bind 3x3 rows + translation}.
        ByteReader s(d, at);
        const std::uint32_t bones = s.u32le(), inv = s.u32le();
        for (std::uint32_t b = 0; b < bones; ++b) {
            ByteReader e(d, inv + 52 * std::size_t(b));
            const std::int32_t delta = e.i32le();
            if (delta > 0 || std::int64_t(b) + delta < 0) throw FormatError("RAV: bad bone parent");
            m.parent.push_back(delta ? int(b) + delta : -1);
            float rot[9];
            for (float& x : rot) x = component(e);
            const Vec3 t = vec3(e);
            // bone = model * R + t (row vectors), so the bone's origin is -R t.
            Vec3 o{};
            for (int a = 0; a < 3; ++a) o[a] = -(rot[3 * a] * t[0] + rot[3 * a + 1] * t[1] + rot[3 * a + 2] * t[2]);
            m.origin.push_back(o);
        }
    }
    if (m.parent.empty()) throw FormatError("RAV: no skeleton");
    for (auto& [name, at] : meshes) {
        m.meshes.push_back(parseMesh(d, at, textures, m.parent.size()));
        m.meshes.back().name = name;
    }
    return m;
}

const RavMesh* RavModel::find(std::string_view mesh) const {
    for (const RavMesh& m : meshes)
        if (m.name == mesh) return &m;
    return nullptr;
}

} // namespace f99::formats
