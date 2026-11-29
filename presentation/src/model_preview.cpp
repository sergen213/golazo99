#include "f99/presentation/model_preview.hpp"
#include "f99/formats/big.hpp"
#include "f99/formats/pcmd.hpp"
#include "f99/presentation/kits.hpp"
#include "f99/presentation/model.hpp"
#include "f99/presentation/model_pack.hpp"
#include "f99/sim/skeleton.hpp"

#include <algorithm>
#include <cctype>
#include <glm/gtc/matrix_transform.hpp>
#include <optional>
#include <stdexcept>

namespace f99::presentation {

namespace {

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(std::uint8_t(c)));
    return s;
}

// Skins `parts` by `pal` into posed preview parts; `tex(material)` gives each part's texture.
template <class Tex> std::vector<PreviewPart> pose(const std::vector<ModelPart>& parts, std::span<const glm::mat4> pal, Tex tex) {
    std::vector<PreviewPart> out;
    for (const ModelPart& p : parts) {
        PreviewPart& o = out.emplace_back();
        o.indices = p.mesh.indices;
        o.texture = tex(p.material);
        for (std::size_t v = 0; v < p.mesh.vertices.size(); ++v) {
            const render::SkinVertex& s = p.mesh.skin[v];
            render::Vertex pv = p.mesh.vertices[v];
            glm::vec3 pos(0.0f), n(0.0f);
            for (int i = 0; i < 3; ++i) {
                const glm::mat4& m = pal[(s.joints >> (8 * i)) & 0xFF];
                pos += s.weight[i] * glm::vec3(m * glm::vec4(s.pos[std::size_t(i)], 1));
                n += s.weight[i] * (glm::mat3(m) * s.normal[std::size_t(i)]);
            }
            pv.pos = pos;
            pv.normal = glm::length(n) > 0 ? glm::normalize(n) : glm::vec3(0, 1, 0);
            o.vertices.push_back(pv);
        }
    }
    return out;
}

} // namespace

std::array<glm::mat4, formats::PlayerRig::kJoints> stancePalette(const GameData& data) {
    const auto viv = data.file("DATA/CMN/AI/MOAI.VIV");
    sim::AnimPose base{};
    std::optional<sim::AnimClip> stand;
    for (const auto& e : formats::BigArchive::parse(viv).entries) {
        const std::string name = lower(e.name);
        if (name != "aaaaaa" && name != "fstnda1") continue;
        const auto bytes = formats::BigArchive::payload(viv, e);
        const formats::AnimClip fc = formats::AnimClip::parse(bytes);
        sim::AnimClip c;
        c.name = e.name, c.keyCount = fc.keyCount, c.flags = fc.flags;
        c.loaded = sim::Skel_decodeClip(c, bytes);
        if (name == "aaaaaa") sim::Pose_sample(base, c, 0, 0, 0, false, 0, nullptr);
        else stand = std::move(c);
    }
    if (!stand) throw std::runtime_error("MOAI.VIV has no clip FSTNDA1");
    return exePalette(toExePose(clipPose(base, *stand, 0, false, 0, 0x10000)));
}

Preview refereePreview(const GameData& data, const std::filesystem::path& pack, std::size_t variant) {
    const auto stance = stancePalette(data);
    auto pal = stance; // the match's referee palette
    scaleRefereeBody(pal);
    pal[4] = pal[4] * glm::scale(glm::mat4(1.0f), glm::vec3(1.03f)); // Player_setHeadScale 0x416CA8
    if (!pack.empty()) {
        const ModelPack ref = ModelPack::load(pack, stance);
        Preview out;
        for (const auto& v : ref.variants) out.variants.push_back(v.name);
        out.parts = pose(ref.model.parts, pal, [&](std::uint32_t mat) {
            const render::Image* img = ref.image(ref.model.textures[mat], variant);
            return img ? *img : render::Image{};
        });
        return out;
    }
    const formats::PcmdModel m = formats::PcmdModel::parse(data.member("DATA/PLAYER/MODELS/HMLSH.BIG", "shi.xxx"));
    const formats::PlayerRig rig = formats::PlayerRig::fromModel(m);
    // Player_selectParts 0x416D54 for a referee with the usual hair: the first node of each part.
    std::vector<std::size_t> nodes;
    for (std::string_view want : {"torso", "hair", "closed_right_hand", "closed_left_hand"})
        for (std::size_t n = 0; n < m.nodes.size(); ++n) {
            std::string k = lower(m.nodes[n].name);
            while (!k.empty() && (std::isdigit(std::uint8_t(k.back())) || k.back() == '_')) k.pop_back();
            if (m.nodes[n].type == formats::PcmdNodeType::Mesh && k == want.substr(0, 19)) {
                nodes.push_back(n);
                break;
            }
        }
    const auto pages = KitTextures(data).build(KitKind::Referee, refereeKit(0), Look{});
    const auto parts = buildSkinnedParts(m, rig, [&](std::size_t n) { return std::ranges::find(nodes, n) != nodes.end(); });
    return {pose(parts, pal, [&](std::uint32_t mat) {
        const formats::PcmdMaterial& pm = m.materials[mat];
        std::string tag = pm.texture;
        while (!tag.empty() && (tag.back() == ' ' || tag.back() == '\0')) tag.pop_back();
        const auto it = pages.find(tag);
        return pm.type == 0 || it == pages.end() ? render::Image{} : it->second;
    }), {}};
}

} // namespace f99::presentation
