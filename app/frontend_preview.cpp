#include "frontend_preview.hpp"

#include "f99/formats/big.hpp"
#include "f99/formats/fcdb.hpp"
#include "f99/formats/pcmd.hpp"
#include "f99/presentation/camera.hpp"
#include "f99/presentation/data.hpp"
#include "f99/presentation/kits.hpp"
#include "f99/presentation/model.hpp"
#include "f99/sim/skeleton.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <map>
#include <numbers>

namespace f99::app {

namespace {

std::string trimTag(std::string t) {
    while (!t.empty() && (t.back() == ' ' || t.back() == '\0')) t.pop_back();
    return t;
}
// Model_normalizeNodeName 0x40FBDC: lowercase, strip trailing digits and underscores.
std::string nodeKey(std::string s) {
    for (char& c : s) c = char(std::tolower(std::uint8_t(c)));
    while (!s.empty() && (std::isdigit(std::uint8_t(s.back())) || s.back() == '_')) s.pop_back();
    return s;
}

} // namespace

struct PlayerPreviewRenderer::Impl {
    presentation::GameData data;
    presentation::KitTextures kits{data};
    formats::PcmdModel model;
    formats::PlayerRig rig;
    std::vector<std::array<std::uint8_t, 4>> lm;
    std::map<std::string, std::size_t> nodes;
    std::array<presentation::SkinCurve, 4> curves{};
    sim::AnimPose base{};
    std::array<sim::AnimClip, 2> clips; // 0x579F7C ULSLGC5 (team editor), 0x579F94 GLJOGA1 (player editor)

    bool open = false;
    std::uint32_t lastCs = 0;  // 0x57A354
    std::uint32_t yaw = 0;     // 0x57A350 (16-bit angle)
    std::int64_t time = 0;     // instance 8.8 frame time
    render::TextureId white = 0, dark = 0;
    std::array<int, 16> textureKey{};
    std::map<std::string, render::TextureId> tex;
    std::vector<render::TextureId> pages;
    void releasePages(render::Renderer& r) {
        if (pages.empty()) return;
        r.releaseResources(pages, {});
        pages.clear();
        tex.clear();
    }
    std::map<std::string, std::vector<std::pair<std::uint32_t, render::MeshId>>> meshes; // skin:node -> parts

    explicit Impl(const std::filesystem::path& root) : data(root) {
        constexpr std::string_view models = "DATA/PLAYER/MODELS/HMLSH.BIG", cmap = "DATA/PLAYER/MODELS/CMAP.BIG";
        // 0x41621C(1): the 3D high model "shi" (Player_loadModels).
        model = formats::PcmdModel::parse(data.member(models, "shi.xxx"));
        rig = formats::PlayerRig::fromModel(model);
        lm = formats::CmapFile::parse(data.member(cmap, "shi.lm")).colors;
        for (auto& c : lm) std::swap(c[0], c[2]); // D3DCOLOR B,G,R,A -> R,G,B,A (0x40DF60)
        for (std::size_t n = 0; n < model.nodes.size(); ++n)
            if (model.nodes[n].type == formats::PcmdNodeType::Mesh) nodes.try_emplace(nodeKey(model.nodes[n].name), n);
        curves = presentation::loadSkinCurves(data);
        // 0x405672: moai.viv entries AAAAAA (base pose, 0x45F960), ULSLGC5, GLJOGA1.
        auto viv = data.file("DATA/CMN/AI/MOAI.VIV");
        auto dir = formats::BigArchive::parse(viv);
        static constexpr std::array<std::string_view, 2> kNames = {"ULSLGC5", "GLJOGA1"};
        auto same = [](std::string_view a, std::string_view b) {
            return std::ranges::equal(a, b, [](char x, char y) { return std::toupper(std::uint8_t(x)) == std::toupper(std::uint8_t(y)); });
        };
        for (const auto& e : dir.entries) {
            auto bytes = formats::BigArchive::payload(viv, e);
            auto decode = [&](sim::AnimClip& c) {
                auto fc = formats::AnimClip::parse(bytes);
                c.name = e.name, c.keyCount = fc.keyCount, c.flags = fc.flags;
                c.loaded = sim::Skel_decodeClip(c, bytes);
            };
            if (same(e.name, "AAAAAA")) {
                sim::AnimClip c;
                decode(c);
                sim::Pose_sample(base, c, 0, 0, 0, false, 0, nullptr);
            }
            for (std::size_t i = 0; i < 2; ++i)
                if (same(e.name, kNames[i])) decode(clips[i]);
        }
    }

    const std::vector<std::pair<std::uint32_t, render::MeshId>>& node(render::Renderer& r, int skin, std::size_t n) {
        auto key = std::format("{}:{}", skin, n);
        if (auto it = meshes.find(key); it != meshes.end()) return it->second;
        std::vector<std::array<std::uint32_t, 4>> light(model.cornerCount());
        for (std::size_t c = 0; c < light.size(); ++c)
            for (std::size_t s = 0; s < 4; ++s) {
                auto v = presentation::adjustLm(lm[c * 4 + s], curves[std::size_t(skin)], 235);
                light[c][s] = render::packRgba(v[0], v[1], v[2]);
            }
        std::vector<std::pair<std::uint32_t, render::MeshId>> out;
        for (auto& p : presentation::buildSkinnedParts(model, rig, [&](std::size_t k) { return k == n; }, {}, light))
            out.emplace_back(p.material, r.createMesh(p.mesh, std::format("preview:{}:{}", key, p.material)));
        return meshes.emplace(key, std::move(out)).first->second;
    }
};

PlayerPreviewRenderer::PlayerPreviewRenderer(const std::filesystem::path& gameDir) : impl_(std::make_unique<Impl>(gameDir)) {}
PlayerPreviewRenderer::~PlayerPreviewRenderer() = default;
void PlayerPreviewRenderer::close(render::Renderer& r) {
    impl_->releasePages(r);
    impl_->open = false;
}

void PlayerPreviewRenderer::draw(render::Renderer& r, const ui::PlayerPreview& p, std::uint32_t clockCs, render::Image& ui) {
    Impl& m = *impl_;
    if (!m.white) {
        m.white = r.createTexture(render::Image{1, 1, {255, 255, 255, 255}}, render::Wrap::Clamp, "white");
        m.dark = r.createTexture(render::Image{1, 1, {0x20, 0x20, 0x20, 255}}, render::Wrap::Clamp, "player:z4");
    }
    if (!m.open) m.open = true, m.lastCs = clockCs, m.yaw = 0xA21C, m.time = 0; // 0x405615 / 0x460604
    // 0x405814: elapsed FE ticks (100 Hz, clamped to 0x32); the team editor turns the player 100 units per tick,
    // the clip advances dt * 0x3C00 / ticks-per-second (0x57F3E4) 8.8 frames.
    const std::uint32_t dt = std::min<std::uint32_t>(clockCs - m.lastCs, 0x32);
    m.lastCs = clockCs;
    if (p.mode == 0 && dt) m.yaw = (m.yaw + dt * 100) & 0xFFFF;
    m.time += std::int64_t(dt) * 0x3C00 / 100;

    // 0x4059F0: kit from the edited team words (0x413508), goalkeeper kit file = player id % 10 (0x405A45).
    formats::FcdbTeam team;
    team.raw = p.team;
    presentation::Kit kit = presentation::kitFromTeam(team, p.away);
    presentation::KitKind kind = presentation::KitKind::Outfield;
    if (p.keeper) kit = presentation::goalkeeperKit(p.player % 10, kit), kind = presentation::KitKind::Goalkeeper;
    presentation::Look look{.skin = p.looks[0] & 3, .hairColour = p.looks[3] & 3, .hairStyle = std::min<int>(p.looks[4], 13),
                            .facialHair = std::min<int>(p.looks[2], 6), .face = std::min<int>(p.looks[1], 8), .number = 0};
    const std::array key{int(kind), kit.file, kit.col[2], kit.col[3], kit.col[4], kit.col[5], kit.col[6], kit.col[7], kit.col[8],
                         kit.shortsPattern, kit.sockPattern, look.skin, look.hairColour, look.hairStyle, look.facialHair, look.face};
    auto& tex = m.tex;
    if (tex.empty() || key != m.textureKey) {
        m.releasePages(r);
        auto imgs = m.kits.build(kind, kit, look);
        // 0x405A93: the preview's jersey back slot (0x2D) holds "hjfr" mirrored (0x407F7C); no number is composed.
        if (auto f = imgs.find("hjfr"); f != imgs.end()) {
            render::Image b = f->second;
            for (std::uint32_t y = 0; y < b.height; ++y)
                for (std::uint32_t x = 0; x < b.width / 2; ++x)
                    for (int c = 0; c < 4; ++c)
                        std::swap(b.rgba[(y * b.width + x) * 4 + std::size_t(c)], b.rgba[(y * b.width + b.width - 1 - x) * 4 + std::size_t(c)]);
            imgs["hjbx"] = std::move(b);
        }
        for (const auto& mat : m.model.materials) {
            if (!mat.type) continue;
            auto tag = trimTag(mat.texture);
            auto img = imgs.find(tag);
            if (img == imgs.end() || tex.contains(tag)) continue;
            auto& page = m.pages.emplace_back();
            page = r.createTexture(img->second, render::Wrap::Repeat);
            tex.emplace(std::move(tag), page);
        }
        m.textureKey = key;
    }

    // 0x4609B4 + 0x416F38: looping clip (flags 4) sampled into the pose, rig palette.
    const sim::AnimClip& c = m.clips[std::size_t(p.mode == 0 ? 0 : 1)];
    const std::int32_t dur = (std::int32_t(c.keyCount) - 1) << (9 + (c.flags & 1));
    std::int32_t t = dur > 0 ? std::int32_t(m.time % dur) : 0;
    auto pal = presentation::exePalette(presentation::toExePose(presentation::clipPose(m.base, c, t, false, 0, 0x10000)));

    // 0x40ACA4 + 0x405534: player matrix turned by the yaw at (-240, -250, 1990) render units (team editor) or
    // (-250, -260, 1990) (player editor) in front of an identity view; full-screen projection, focal half-angle
    // 0xC80 (0x41A6F8).
    const glm::vec3 pos = p.mode == 0 ? glm::vec3(-240, -250, 1990) : glm::vec3(-250, -260, 1990);
    const float yawRad = float(m.yaw) * 2.0f * std::numbers::pi_v<float> / 65536.0f;
    glm::mat4 world = glm::translate(glm::mat4(1.0f), pos) * glm::rotate(glm::mat4(1.0f), yawRad, glm::vec3(0, 1, 0));
    // .lm blend by heading (0x411918) as for match players.
    float h = std::fmod(float(m.yaw) / 65536.0f + 1.0f, 1.0f);
    int a16 = int(std::lround((h - 0.25f) * 65536.0f + 0.5f));
    int a = ((a16 >> 6) + 0x22A) & 0x3FF, q = a >> 8, f = a & 0xFF;
    glm::vec4 blend(0.0f);
    blend[3 - q] += std::sin(float(256 - f) * std::numbers::pi_v<float> / 512.0f);
    blend[3 - ((q + 1) & 3)] += std::sin(float(f) * std::numbers::pi_v<float> / 512.0f);

    // Player_selectParts 0x416D54 for the high model: torso, hair group variant, hands.
    std::vector<std::size_t> parts;
    auto want = [&](std::string_view n) {
        if (auto it = m.nodes.find(std::string(n.substr(0, 19))); it != m.nodes.end()) parts.push_back(it->second);
    };
    static constexpr std::array<const char*, 4> kHair = {"shaved", "long", "hair", "dread"}; // 0x4158B8 column 0
    want("torso"), want(kHair[std::size_t(presentation::hairGroup(look.hairStyle))]);
    if (p.keeper) want("gk_open_right_hand"), want("gk_open_left_hand");
    else want("closed_right_hand"), want("closed_left_hand");

    std::vector<render::DrawItem> draws;
    for (std::size_t n : parts)
        for (auto [mat, mesh] : m.node(r, look.skin, n)) {
            const auto& pm = m.model.materials[mat];
            auto it = tex.find(trimTag(pm.texture));
            render::Material mm{pm.type == 0 ? m.dark : it != tex.end() ? it->second : m.white};
            mm.alphaCutoff = 0.5f / 255.0f;
            render::DrawItem d{.mesh = mesh, .material = mm, .model = world};
            d.lightBlend = blend;
            draws.push_back(d);
        }
    render::Camera cam;
    cam.eye = {0, 0, 0}, cam.target = {0, 0, 1}, cam.up = {0, 1, 0};
    cam.leftHanded = true;
    cam.verticalFovDeg = presentation::verticalFovDeg4x3(0xC80);
    cam.nearZ = 8.0f, cam.farZ = 15000.0f;
    render::Frame fr{cam, draws, nullptr, {0, 0, 0, 0}, pal, nullptr, {}, nullptr, {}};
    render::Image shot = r.renderOffscreen(fr, ui.width, ui.height);

    // Composite inside PLY1 (the 3D pass draws over the front end; the object rect is its clip, 0x449278).
    // The enhanced hi-res composite is (640 * s) wide: the virtual rect scales with it.
    const int s = std::max(1, int(ui.width) / ui::kVirtualWidth);
    const int x0 = std::max(0, p.rect.x * s), y0 = std::max(0, p.rect.y * s);
    const int x1 = std::min<int>(int(ui.width), (p.rect.x + p.rect.w) * s), y1 = std::min<int>(int(ui.height), (p.rect.y + p.rect.h) * s);
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) {
            const std::size_t i = (std::size_t(y) * ui.width + std::size_t(x)) * 4;
            const unsigned al = shot.rgba[i + 3];
            if (!al) continue;
            // Straight alpha: the editor controls can now sit on a separate background texture.
            const unsigned front = al * 255, back = ui.rgba[i + 3] * (255 - al);
            for (std::size_t k = i; k < i + 3; ++k)
                ui.rgba[k] = std::uint8_t((shot.rgba[k] * front + ui.rgba[k] * back) / (front + back));
            ui.rgba[i + 3] = std::uint8_t((front + back + 127) / 255);
        }
}

} // namespace f99::app
