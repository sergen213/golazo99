// MatchScene: the original match presentation rebuilt on the backend-neutral renderer.
// Coordinates are FIFA 99 game units (the exe's render space is game units x 4; every value from
// the exe below is converted). Addresses: docs/MATCH_RENDERING.md.
#include "f99/presentation/match_scene.hpp"

#include "f99/bytes.hpp"
#include "f99/file.hpp"
#include "f99/formats/big.hpp"
#include "f99/formats/fcdb.hpp"
#include "f99/formats/png.hpp"
#include "f99/log.hpp"
#include "f99/platform/paths.hpp"
#include "f99/presentation/kits.hpp"
#include "f99/presentation/model.hpp"
#include "f99/presentation/model_pack.hpp"
#include "f99/presentation/upscale.hpp"
#include "f99/sim/ball.hpp"
#include "f99/sim/fixed.hpp"
#include "f99/sim/skeleton.hpp"
#include "f99/presentation/weather.hpp"
#include "f99/presentation/lighting.hpp"
#include "physics_world.hpp"
#include "weather_physics.hpp"

#include "exe_tables.inc"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <format>
#include <functional>
#include <numbers>
#include <numeric>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace f99::presentation {

using namespace f99::formats;
using render::Image;
using render::Material;
using render::MeshId;
using render::TextureId;

namespace {

constexpr float kStadiumScale = 415.0f / 4.0f; // stadium table 0x57C688 +4/+8 (render) -> game units
// SOFTIMAGE-exported models (bowl, pitch, boards, nets) are right-handed with v pointing up: in the
// game's left-handed view (Cameras: x right, y up, z forward) every text texture (boards, stadium
// sign) only reads correctly with x mirrored and v flipped, which also puts the main stand and its TV
// camera on +x. Mirror placement: hypothesis from the assets; the exe code doing it was not located.
constexpr float kPlayerScale = 0.25f;          // FUN_0040FB98(1.0) in render units
constexpr float kAlphaTest = 0.5f / 255.0f;    // D3DA default ALPHATEST GREATER 0
constexpr std::array<const char*, 11> kStadiums = {"GEN1", "GEN2", "GEN3", "GEN4", "GEN5", "GEN6", "MANC", "MILA", "MUNI", "PARI", "PRAC"};

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(std::uint8_t(c)));
    return s;
}
std::string trimTag(std::string t) {
    while (!t.empty() && (t.back() == ' ' || t.back() == '\0')) t.pop_back();
    return t;
}
// Model_normalizeNodeName 0x40FBDC: lowercase, strip trailing digits and underscores.
std::string nodeKey(const std::string& n) {
    std::string s = lower(n);
    while (!s.empty() && (std::isdigit(std::uint8_t(s.back())) || s.back() == '_')) s.pop_back();
    return s;
}
std::uint32_t argbToRgba(std::uint32_t c) {
    return render::packRgba(std::uint8_t(c >> 16), std::uint8_t(c >> 8), std::uint8_t(c), std::uint8_t(c >> 24));
}
glm::vec4 argbVec(std::uint32_t c) { return {float((c >> 16) & 255) / 255, float((c >> 8) & 255) / 255, float(c & 255) / 255, float(c >> 24) / 255}; }

enum class Alpha { None, Binary, Blend };
Alpha alphaKind(const Image& img) {
    Alpha k = Alpha::None;
    for (std::size_t i = 3; i < img.rgba.size(); i += 4) {
        std::uint8_t a = img.rgba[i];
        if (a != 255 && a != 0) return Alpha::Blend;
        if (a == 0) k = Alpha::Binary;
    }
    return k;
}

// RPARMS.DAT record (RenderParams_getRecord 0x41A474): base + a*0x49C + b*0xEC.
struct Rparms {
    std::vector<std::uint8_t> rec;
    std::uint32_t u32(std::size_t off) const {
        std::uint32_t v;
        std::memcpy(&v, rec.data() + off, 4);
        return v;
    }
    // RenderParams_lerpColor 0x41A49C: {k0, k1, c0, c1} at off; per-byte lerp (alpha included).
    std::uint32_t lerp(std::size_t off, int b) const {
        int k0 = int(u32(off)), k1 = int(u32(off + 4));
        std::uint32_t c0 = u32(off + 8), c1 = u32(off + 12);
        if (b <= k0) return c0;
        if (b >= k1) return c1;
        std::uint32_t r = 0;
        for (int s = 0; s < 32; s += 8) {
            int a = int((c0 >> s) & 255), z = int((c1 >> s) & 255);
            r |= std::uint32_t(a + (z - a) * (b - k0) / (k1 - k0)) << s;
        }
        return r;
    }
};

struct Light {
    glm::vec3 pos; // game units
};

// Planar shadow shear onto y = 0 (Shadow_buildProjMatrix 0x4147F0): k = |obj - light|_xz / Ly <= 2.
glm::mat4 shadowMatrix(glm::vec3 obj, const Light& l, float lift) {
    glm::vec2 d{obj.x - l.pos.x, obj.z - l.pos.z};
    float len = glm::length(d);
    float k = std::min(len / l.pos.y, 2.0f);
    glm::vec2 dir = len > 0 ? d / len : glm::vec2(0);
    glm::mat4 m(1.0f);
    m[1] = glm::vec4(k * dir.x, 0, k * dir.y, 0);
    m[3] = glm::vec4(0, lift, 0, 1);
    return m;
}

constexpr int kRoundLevels = 2; // lit frames: 16 triangles per shi.xxx triangle (refineSkinnedParts)

// One player model LOD: per mesh node, per material skinned meshes, built per skin tone on demand.
struct PlayerLod {
    PcmdModel model;
    PlayerRig rig;
    std::vector<std::array<std::uint8_t, 4>> lm; // corner-major, 4 light directions per corner
    std::map<int, std::map<std::size_t, std::vector<std::pair<std::uint32_t, MeshId>>>> meshes; // skin -> node -> parts
    std::map<int, std::vector<std::pair<std::uint32_t, MeshId>>> round; // roundBody() cache: (skin, hair group, gk) -> parts
    std::map<std::string, std::size_t> nodes; // normalized name -> node index (first)
    std::map<int, std::vector<std::array<std::uint32_t, 4>>> light; // skin -> lodNode() corner colours (shared by all nodes)
};

// Enhanced cloth: the 1998 net texture (64 x 64, 8-texel cells, 2-texel strands at alpha ~80..119, holes ~0..20)
// magnifies into wide, faint, blurred bands as the camera comes close, so a near net looked transparent. An 8x copy
// with the strands cut out of the interpolated alpha (clear holes, crisp strands at kStrand) stays sharp up close;
// its mips give about the old density from afar.
Image sharpNet(const Image& src) {
    constexpr std::uint32_t k = 8;
    constexpr float kStrand = 0.7f;
    const std::uint32_t w = src.width, h = src.height;
    Image out{w * k, h * k, std::vector<std::uint8_t>(std::size_t(w) * h * k * k * 4)};
    auto at = [&](std::uint32_t x, std::uint32_t y, int c) { return float(src.rgba[(std::size_t(y % h) * w + x % w) * 4 + std::size_t(c)]); };
    for (std::uint32_t y = 0; y < h * k; ++y)
        for (std::uint32_t x = 0; x < w * k; ++x) {
            const float fx = (float(x) + 0.5f) / k - 0.5f + float(w), fy = (float(y) + 0.5f) / k - 0.5f + float(h); // texel centres, wrapped
            const auto x0 = std::uint32_t(fx), y0 = std::uint32_t(fy);
            const float tx = fx - float(x0), ty = fy - float(y0);
            std::uint8_t* o = &out.rgba[(std::size_t(y) * w * k + x) * 4];
            for (int c = 0; c < 4; ++c) {
                const float v = glm::mix(glm::mix(at(x0, y0, c), at(x0 + 1, y0, c), tx), glm::mix(at(x0, y0 + 1, c), at(x0 + 1, y0 + 1, c), tx), ty);
                o[c] = std::uint8_t(std::lround(c < 3 ? v : 255 * kStrand * glm::smoothstep(45.0f, 75.0f, v)));
            }
        }
    return out;
}

} // namespace

struct MatchScene::Impl {
    render::Renderer& r;
    const GameData& data;
    MatchSetup setup;
    Rparms rp;
    std::vector<Light> lights;
    glm::vec2 dims;
    int weather = 0;
    bool night = false;

    // static scene
    std::vector<render::DrawItem> statics, glows;
    TextureId netShadowTex = 0;
    std::map<std::string, TextureId> misc; // MISC16.FSH
    std::map<std::string, glm::vec2> miscSize;
    std::array<TextureId, 12> ball{};
    TextureId white = 0, dark = 0;
    std::vector<glm::vec3> linePts;
    std::vector<std::pair<int, int>> lineRuns; // [first, last] point indices of each polyline
    std::vector<std::vector<glm::vec3>> fineLines; // enhanced: smooth, subdivided polylines (buildLines)

    // brightness grid (FUN_004060C0)
    std::array<std::array<std::uint32_t, 65>, 33> grid{};

    // players
    std::array<PlayerLod, 4> lods; // 0 slo, 1 low, 2 med, 3 shi
    PcmdModel shmed, shhig;
    std::vector<std::pair<std::uint32_t, MeshId>> shmedParts, shhigBody, shhigArms;
    PlayerRig shRigMed, shRigHig;
    std::array<SkinCurve, 4> skinCurves{};
    std::unique_ptr<KitTextures> kits;
    std::array<Kit, 2> teamKits{};
    std::array<Kit, 2> gkKits{};
    Kit refKit;
    // Replacement referee model (setup.refereeModel, docs/MODELS.md): parts, texture and lit look per material.
    // Empty = the FIFA 99 referee.
    std::vector<std::pair<std::uint32_t, MeshId>> refModelParts;
    std::vector<TextureId> refModelTex;
    std::vector<Material> refModelLook;
    std::array<std::map<std::string, std::map<std::string, TextureId>>, 2> playerTex; // [sharp] key -> tag -> texture
    std::array<std::unordered_set<std::string>, 2> playerTags; // Original: all LODs, sharp: shi only
    std::array<std::unordered_map<std::uint64_t, TextureId>, 2> playerPages; // [sharp] page content (FNV-1a) -> texture
    // texturesFor() result per draw slot with the key inputs it was looked up with (no per-frame key string).
    std::array<std::array<std::pair<std::array<int, 10>, const std::map<std::string, TextureId>*>, 26>, 2> slotTex{}; // [sharp]
    std::map<int, std::vector<std::size_t>> partNodes; // partsFor() cache: (lod, hair group, gk) -> node indices
    struct Item {
        const PlayerView* p;
        int slot;
        float metric;
    };
    std::vector<Item> items; // build(): players ordered by LOD metric (reused between frames)
    std::array<std::array<Look, 11>, 2> looks{};
    Look refLook;
    std::array<int, 26> lodState{};
    std::array<int, 26> shadowState{};
    std::array<int, 5> shadowUsed{}; // per frame, shadow level budgets

    // animation
    std::vector<AnimClip> clips;
    std::vector<std::string> clipNames;
    std::vector<sim::AnimClip> simClips; // the same entries decoded by the exe code (0x5034F0), for poses
    sim::AnimPose basePoseScratch{};     // 0x6757FC after 0x45F960: AAAAAA key 0
    std::array<glm::mat4, PlayerRig::kJoints> roundPose{}; // FSTNDA1 key 0: the stance refineSkinnedParts rounds the players in

    // HUD
    FfnFont font;
    TextureId fontTex = 0, hdFont = 0;
    std::array<std::string, 2> names;
    std::string halfLabel[2];
    std::array<TextureId, 2> radarDot{}, hdRadarDot{};
    TextureId friendlyPanel = 0, friendlyBadge = 0, hdBadge = 0, hdClock = 0;
    std::array<std::filesystem::path, 2> artRoots;
    std::map<std::string, TextureId> hdHud, hdBoards;
    TextureId loadArt(std::string name, unsigned width, unsigned height, render::Wrap wrap = render::Wrap::Clamp);
    void loadEnhancedArt();

    // Set-piece aiming arrow (SetPiece_loadAimArrow 0x402070): 3darrow.pc / arroshad.pc from MODELS2.PAK
    // scaled 100x; node = the skeleton root (model+0xC) and its 5 chained joints (+0x1C).
    struct AimModel {
        PcmdModel m;
        int root = -1;
        std::array<int, 5> chain{};
    };
    std::array<AimModel, 2> aim; // 0 = 3darrow (0x5A30AC), 1 = arroshad (0x5A30B0)
    void loadAim();
    void drawAim(const AimView& a, glm::vec2 ball, int which);
    // Marker blinks (0x413071 / 0x412E87): 100 Hz time of the last flip and on state.
    std::uint32_t keyBlinkTime = 0; // DAT_005B2E14
    bool keyBlinkOn = false;        // DAT_005B2E18
    std::array<std::uint32_t, 22> ringBlinkTime{}; // render record +0x46C
    std::array<bool, 22> ringBlinkOn{};            // +0x470
    std::uint32_t cutEndsSeen = 0; // HudView::cutEnds last seen
    int cutDelay = 0;              // DAT_005B3400: frames left in the post-cut-scene marker blackout
    float viewAspect = 4.0f / 3.0f; // output width / height (setViewAspect)
    bool redrawing = false;         // build(redraw): a captured picture shown again, no HUD pass in the exe
    // weather particles (0x421F70 / 0x4221A4), drawn after the players and foreground goals, before the HUD
    Weather weatherFx;
    bool weatherStarted = false;
    std::array<TextureId, 5> flakeTex{};
    std::array<glm::vec2, 5> flakeSize{};
    std::vector<Weather::Line> weatherLines;
    std::vector<Weather::Flake> weatherFlakes;
    void loadWeather();
    void drawWeather(const MatchSnapshot& s, const render::Camera& cam, int camYaw16, bool redraw);
    // Enhanced lit frames: 3D rain / snow colliding through Jolt (weather_physics.hpp) instead of the screen-space
    // particles; snow cover map, puddles and the pitch's wetness. Created on the first lit frame of the match.
    std::unique_ptr<WeatherPhysics> weather3d;
    float weatherT = -1;              // game time of the last advance (tracks are stamped once per time step)
    TextureId snowMap = 0, puddleTex = 0, rippleTex = 0, flake3d = 0, dropTex = 0, beadTex = 0;
    render::Image snowImage;
    std::vector<std::size_t> pitchDraws; // statics of the pitch mesh: darker and glossier as it gets wet
    void drawWeather3d(const MatchSnapshot& s, const render::Camera& cam, bool redraw);

    // per frame
    std::vector<render::DrawItem> draws;
    std::vector<glm::mat4> joints;
    render::WorldBatch world, background;
    render::SpriteBatch ui;
    render::Frame frame;
    // Enhanced shadow maps (RenderSettings::shadows): one per light, players and a ball sphere cast.
    std::array<render::ShadowLight, render::ShadowLight::kMax> shadowLights{};
    std::size_t shadowCount = 0;
    MeshId ballSphere = 0;
    void setupShadows(); // load time: the ball's shadow-caster sphere
    // Enhanced lit matches: a real 3D ball (truncated icosahedron panels in the B08_90 colours) turned by its Jolt
    // body (PhysicsWorld::trackBall) instead of the 1998 billboard frames.
    MeshId ball3d = 0;
    TextureId ballPanels = 0;
    glm::mat4 lastBallModel{1.0f};
    void setupBall3d();
    // Enhanced lit matches: Jolt world for presentation-only physics (ball spin, nets, flags, player limbs,
    // weather); driven by snapshot time, including the fractional replay position. A camera cut invalidates
    // render history but does not take the ball out of a moving net.
    std::unique_ptr<PhysicsWorld> physics;
    std::array<PlayerPose, 26> limbPose{}; // per draw slot: this build's limb axes (drawPlayer), for stepPhysics
    std::array<bool, 26> limbShown{};
    double physicsTime = 0;
    bool physicsReset = true;
    bool physicsReplay = false, rewinding = false;
    bool clothJump = false;        // this frame reset the cloth: no motion history
    // Cloth (nets, flags) replaces these net.pc / cflag.pc parts in lit frames; the posts and poles then cast shadow
    // maps and the planar net / flag shadow decals give way to them.
    enum class LitRole : std::uint8_t { None, Cloth, Decal, Caster, Pole };
    std::vector<LitRole> litRole; // per static (shorter: None)
    NetShape netShape;
    FlagShape flagShape;
    std::array<glm::mat4, 2> goalXf{};
    std::array<glm::vec3, 4> flagBase{};
    struct ClothLook {
        std::size_t staticIndex; // the replaced part: its material as restyled
        TextureId texture;
        std::uint32_t rgba;
        std::string tag;
        bool repeat; // net: texture tiled over the cloth
    };
    std::vector<ClothLook> clothLooks; // goal 0, goal 1, flags 0..3 = PhysicsWorld cloth order
    // Cloth renders on the skinning path, one joint per vertex (translation to it, rotation onto its normal): shadows,
    // RT and motion vectors as for the players. Chunks of <= 256 vertices (SkinVertex joint indices are bytes).
    struct ClothChunk {
        MeshId mesh;
        std::vector<std::uint32_t> verts; // cloth vertex of each chunk joint
    };
    std::vector<std::vector<ClothChunk>> clothChunks;
    std::vector<std::vector<glm::mat4>> clothLast; // per cloth vertex: last frame's joint
    std::vector<glm::mat4> clothJoint; // per frame scratch: each cloth vertex's joint
    std::uint64_t clothSeen = 0;
    // Corner flag poles lean with their sprung bodies in lit frames (LitRole::Pole): static index and flag, and each
    // flag's last drawn lean (motion vectors).
    std::vector<std::pair<std::size_t, std::size_t>> poleStatics;
    std::array<glm::mat4, 4> poleLast{};
    void setupPhysics();
    void stepPhysics(const MatchSnapshot& s);
    void drawCloth();
    void fitShadows(const render::Camera& cam); // per frame: shadowLights fitted to the visible pitch
    std::array<glm::vec3, render::ShadowLight::kMax> shadowEyes{}; // per frame: where each shadow map looks from

    // Enhanced lit pipeline (Frame::lighting, docs/LIGHTING.md): the weather x time-of-day rig, materials as
    // built (before the rig's overrides) with their texture tag / mesh name, and last frame's state for the
    // motion vectors (DrawItem::prevModel, Frame::prevJoints).
    std::optional<RigSource> rig;
    std::vector<Material> staticBase, glowBase;
    std::vector<std::array<std::string, 2>> staticTag, glowTag;
    std::array<std::vector<Material>, 4> playerLook; // per LOD, per model material: the rig's look of player parts
    Material ballLook, linesLook;
    std::vector<render::LocalLight> litLights;
    bool litFrame = false;   // this build() fills Frame::lighting
    bool cut = true;         // history invalid (first frame, MatchScene::markCut, camera jump)
    std::uint64_t frameNo = 0, lastLitFrame = 0;
    render::Camera lastCam;
    float dofNear = 0, dofFar = 0; // replay / cut-scene depth of field: smoothed eye-depth span kept sharp (0 = none)
    std::array<std::array<glm::mat4, PlayerRig::kJoints>, 26> lastPal{};
    std::array<glm::vec3, 26> lastPos{};
    std::array<std::uint64_t, 26> lastSeen{}; // frameNo a slot was last drawn in
    std::uint64_t lastBallSeen = 0;
    std::vector<glm::mat4> prevJoints;
    void addStatic(const render::DrawItem& d, std::string tex, std::string mesh, bool glow = false) {
        (glow ? glows : statics).push_back(d);
        (glow ? glowTag : staticTag).push_back({std::move(tex), lower(std::move(mesh))});
    }
    void restyle();                     // the rig (re)loaded: material overrides
    void setupLighting();               // per lit frame: lights from the rig, shadow-map eyes
    // A slot last drawn in frame `seen` has valid last-frame state (motion history) only if that was the previous frame.
    [[nodiscard]] bool keepHistory(std::uint64_t seen) const { return !cut && seen + 1 == frameNo; }

    Impl(render::Renderer& rr, const GameData& d, const MatchSetup& s) : r(rr), data(d), setup(s) {}

    // Only the scene shares these IDs. In particular the front-end preview and a replacement weather scene
    // can coexist with this one. Claim a slot before uploading so a failed load unwinds through ~Impl too.
    std::vector<TextureId> ownedTextures;
    std::vector<MeshId> ownedMeshes;
    std::unordered_map<std::string, TextureId> textureIds;
    ~Impl() { r.releaseResources(ownedTextures, ownedMeshes); }

    TextureId uploadTexture(const Image& img, render::Wrap wrap) {
        auto& id = ownedTextures.emplace_back();
        return id = r.createTexture(img, wrap);
    }
    TextureId texture(const Image& img, render::Wrap wrap, const std::string& key) {
        auto& id = textureIds[key];
        if (!id) id = uploadTexture(img, wrap);
        return id;
    }
    MeshId uploadMesh(const render::MeshData& mesh) {
        auto& id = ownedMeshes.emplace_back();
        return id = r.createMesh(mesh);
    }
    // Lit frames draw these alpha-blended textures alpha-tested and opaque instead (restyle): their alpha is a cutout
    // with soft edges (crowds, stand structure), and opaque surfaces get AO, RT shadows and GI from the G-buffer.
    std::unordered_set<TextureId> litCutout;
    Material materialFor(TextureId t, const Image* img) {
        Material m{t};
        m.alphaCutoff = kAlphaTest;
        if (img && alphaKind(*img) == Alpha::Blend) {
            m.blend = render::Blend::Alpha;
            std::size_t partial = 0;
            for (std::size_t i = 3; i < img->rgba.size(); i += 4) partial += img->rgba[i] != 0 && img->rgba[i] != 255;
            if (partial * 10 < img->rgba.size() / 4) litCutout.insert(t); // under 10 % translucent texels
        }
        return m;
    }

    void loadRparms();
    void loadStadium();
    void loadProps();
    void buildLines();
    void loadPlayers();
    void loadRefereeModel();
    void loadHud();
    std::uint32_t brightnessColour(glm::vec2 xz) const;
    int brightness(glm::vec2 xz) const;
    const std::map<std::string, TextureId>& texturesFor(KitKind kind, int team, const Kit& kit, const Look& look, bool sharp = false);
    const std::vector<std::array<std::uint32_t, 4>>& lodLight(int lod, int skin);
    const std::vector<std::pair<std::uint32_t, MeshId>>& lodNode(int lod, int skin, std::size_t node);
    const std::vector<std::pair<std::uint32_t, MeshId>>& roundBody(int skin, int hairGroupIndex, bool gk);
    struct Dress {
        KitKind kind;
        int team;
        const Kit* kit;
        Look look;
    };
    Dress dressOf(const PlayerView& p, int slot) const;
    const std::vector<std::size_t>& partsFor(int lod, int hairGroupIndex, bool gk);
    float lodMetric(const PlayerView& p, const render::Camera& cam, float focal) const;
    void drawPlayer(const PlayerView& p, int slot, int lod, float metric, int card);
    void drawBall(const BallView& b, const render::Camera& cam, int camYaw16);
    void drawLines(const render::Camera& cam, float focal);
    void drawLinesEnhanced(const render::Camera& cam);
    void drawHud(const MatchSnapshot& s, const render::Camera& cam);
    void drawText(const std::string& text, float x, float y, std::uint32_t rgba, float boxW = -1);
};

// ------------------------------------------------------------------------------------------- load

void MatchScene::Impl::loadRparms() {
    auto f = data.file("DATA/BE/RPARMS.DAT");
    std::size_t off = std::size_t(night ? 2 : 0) * 0x49C + std::size_t(weather) * 0xEC; // FUN_00402ED4
    if (off + 0xEC > f.size()) throw std::runtime_error("RPARMS.DAT too small");
    rp.rec.assign(f.begin() + std::ptrdiff_t(off), f.begin() + std::ptrdiff_t(off + 0xEC));
    // Shadow lights (Shadow_init 0x4145B4), render units / 4.
    if (setup.time == TimeOfDay::Night) {
        for (int sx : {-1, 1})
            for (int sz : {-1, 1}) lights.push_back({{sx * 8640.0f / 4, 9600.0f / 4, sz * 6400.0f / 4}});
    } else {
        static constexpr int kSunY[5] = {1440, 1840, 750, 1440, 750}; // 0x41459C, << 6
        lights.push_back({{43200.0f / 4, float(kSunY[weather] << 6) / 4, 32000.0f / 4}});
    }
}

// Enhanced shadow maps: a perspective frustum from each shadow light (the sun or the four floodlights of
// Shadow_init) fitted every frame around the part of the pitch slab (y 0..250, pitch plus run-off) the camera
// sees, so close-ups get the whole map's resolution instead of a pitch-wide map's few texels per leg. Every
// caster whose shadow lands in that region lies inside the light's cone over it, so nothing is lost.
// Colour/strength = the planar shadow colour rparms +0x1C, so the look matches the original.
void MatchScene::Impl::fitShadows(const render::Camera& cam) {
    const glm::vec2 half = dims / 2.0f + 400.0f;
    constexpr float kTop = 250.0f;
    const render::RenderSettings& rs = r.settings();
    const float aspect = rs.aspect == render::Aspect::Widescreen ? std::max(viewAspect, 4.0f / 3.0f) : 4.0f / 3.0f;
    const glm::mat4 inv = glm::inverse(cam.projection(aspect) * cam.view());
    std::array<glm::vec3, 8> c;
    for (int i = 0; i < 8; ++i) {
        glm::vec4 p = inv * glm::vec4(i & 1 ? 1 : -1, i & 2 ? 1 : -1, i & 4 ? 1 : 0, 1);
        c[std::size_t(i)] = glm::vec3(p) / p.w;
    }
    // xz bounds of frustum ∩ slab: the 12 frustum edges clipped to 0 <= y <= kTop.
    glm::vec2 lo(1e30f), hi(-1e30f);
    static constexpr int kEdges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (const auto& [ia, ib] : kEdges) {
        glm::vec3 a = c[std::size_t(ia)], b = c[std::size_t(ib)];
        float t0 = 0, t1 = 1;
        const float dy = b.y - a.y;
        for (float plane : {0.0f, kTop}) {
            if (std::abs(dy) < 1e-6f) {
                if (plane == 0 ? a.y < 0 : a.y > kTop) t0 = 1, t1 = 0;
                continue;
            }
            const float t = (plane - a.y) / dy;
            if ((plane == 0) == (dy > 0)) t0 = std::max(t0, t); // entering the slab
            else t1 = std::min(t1, t);
        }
        if (t0 > t1) continue;
        for (float t : {t0, t1}) {
            const glm::vec3 p = a + (b - a) * t;
            lo = glm::min(lo, glm::vec2(p.x, p.z)), hi = glm::max(hi, glm::vec2(p.x, p.z));
        }
    }
    lo = glm::max(lo - 32.0f, -half), hi = glm::min(hi + 32.0f, half);
    if (lo.x >= hi.x || lo.y >= hi.y) lo = -half, hi = half;
    // Snap outwards to a 64-unit grid: a slowly panning camera keeps the same frustum for many frames (less crawl).
    lo = glm::max(glm::floor(lo / 64.0f) * 64.0f, -half), hi = glm::min(glm::ceil(hi / 64.0f) * 64.0f, half);

    const std::uint32_t sc = rp.u32(0x1C);
    // The planar shadows blend each body part separately, so overlaps (arms over torso, both legs) darken twice;
    // a single-layer map uses that typical double-coverage strength 1 - (1 - a)^2 to keep the same weight.
    glm::vec4 colour = argbVec(sc);
    colour.a = 1.0f - (1.0f - colour.a) * (1.0f - colour.a);
    const glm::vec3 centre((lo.x + hi.x) / 2, 0, (lo.y + hi.y) / 2);
    for (std::size_t i = 0; i < shadowCount; ++i) {
        const glm::vec3 eye = shadowEyes[i];
        const glm::mat4 view = glm::lookAtRH(eye, centre, glm::vec3(0, 1, 0));
        float tanMax = 0, zMin = 1e30f, zMax = 0;
        for (float x : {lo.x, hi.x})
            for (float z : {lo.y, hi.y})
                for (float y : {0.0f, kTop}) {
                    glm::vec4 v = view * glm::vec4(x, y, z, 1);
                    const float d = -v.z;
                    tanMax = std::max({tanMax, std::abs(v.x) / d, std::abs(v.y) / d});
                    zMin = std::min(zMin, d), zMax = std::max(zMax, d);
                }
        const float tanHalf = tanMax * 1.02f;
        const glm::mat4 proj = glm::perspectiveRH_ZO(2.0f * std::atan(tanHalf), 1.0f, zMin * 0.9f, zMax * 1.1f);
        // PCF radius: ~2 game units (5 cm) on the ground, at least 1.5 texels, so softness does not change with the fit.
        const float uvPerUnit = 1.0f / (2.0f * tanHalf * glm::length(centre - eye));
        const float softness = std::max(2.0f * uvPerUnit, 1.5f / float(std::max(rs.shadowMapSize, 1u)));
        shadowLights[i] = {proj * view, (sc >> 24) ? colour : glm::vec4(0), softness};
    }
}

void MatchScene::Impl::restyle() {
    const LightingRig& R = rig->rig();
    for (std::size_t i = 0; i < statics.size(); ++i) {
        statics[i].material = staticBase[i];
        if (auto board = hdBoards.find(staticTag[i][0]); board != hdBoards.end()) statics[i].material.texture = board->second;
        if (Material& m = statics[i].material; m.blend == render::Blend::Alpha && litCutout.contains(m.texture))
            m.blend = render::Blend::Opaque, m.alphaCutoff = 0.5f;
        applyMaterial(R, staticTag[i][0], staticTag[i][1], statics[i].material);
    }
    for (std::size_t i = 0; i < glows.size(); ++i) {
        glows[i].material = glowBase[i];
        applyMaterial(R, glowTag[i][0], glowTag[i][1], glows[i].material);
    }
    for (std::size_t l = 0; l < lods.size(); ++l) {
        const auto& mats = lods[l].model.materials;
        playerLook[l].assign(mats.size(), Material{});
        for (std::size_t k = 0; k < mats.size(); ++k) {
            // Skin with its sheen, boot leather, satin polyester kits (the keeper's gloves and the slo hair stay matte);
            // the tag's first letter is the LOD. The rig's [material.*] sections apply over these.
            const std::string tag = trimTag(mats[k].texture);
            const std::string_view part = std::string_view(tag).substr(std::min<std::size_t>(tag.size(), 1));
            Material& look = playerLook[l][k];
            if (part == "arm" || part == "leg" || part == "hdc" || part == "hdo" || part == "ifa" || part == "dfa") look.roughness = 0.55f, look.specular = 0.028f;
            else if (part == "clt") look.roughness = 0.45f, look.specular = 0.05f;
            else if (part != "gvc" && part != "gvo" && part != "air") look.roughness = 0.65f;
            applyMaterial(R, tag, "player", look);
        }
    }
    ballLook = Material{};
    ballLook.roughness = 0.45f, ballLook.specular = 0.05f; // the 3D ball's leather
    applyMaterial(R, "ball", "ball", ballLook);
    linesLook = Material{};
    applyMaterial(R, "lines", "lines", linesLook);
}

// Frame::lighting lights from the rig. Shadow-casting lights take the shadow maps in order (at most
// ShadowLight::kMax), each map looking from its light's position (the sun: its rig position, by default the
// Shadow_init point) so LocalLight::shadowMap indexes the matching Frame::shadowLights entry.
void MatchScene::Impl::setupLighting() {
    const LightingRig& R = rig->rig();
    const bool maps = r.settings().shadows;
    litLights.clear();
    shadowCount = 0;
    auto slot = [&](bool wants, glm::vec3 eye) {
        if (!wants || !maps || shadowCount >= shadowLights.size()) return -1;
        shadowEyes[shadowCount] = eye;
        return int(shadowCount++);
    };
    if (R.sun.enabled && glm::length(R.sun.position) > 0) {
        render::LocalLight l;
        l.type = render::LocalLight::Type::Directional;
        l.direction = -glm::normalize(R.sun.position);
        l.color = R.sun.light.linear();
        l.sourceRadius = glm::radians(R.sun.angularRadiusDeg);
        l.castsRtShadow = R.sun.shadow;
        l.shadowMap = slot(R.sun.shadow, R.sun.position);
        litLights.push_back(l);
    }
    for (const RigSpot& s : R.floodlights) {
        if (!s.enabled || litLights.size() >= render::Lighting::kMaxLights) continue;
        render::LocalLight l;
        l.type = render::LocalLight::Type::Spot;
        l.position = s.position;
        const glm::vec3 axis = s.aim - s.position;
        l.direction = glm::length(axis) > 0 ? glm::normalize(axis) : glm::vec3(0, -1, 0);
        l.color = s.light.linear();
        l.range = s.range;
        l.outerCos = std::cos(glm::radians(s.coneDeg));
        l.innerCos = std::cos(glm::radians(std::min(s.innerDeg, s.coneDeg)));
        l.sourceRadius = s.radius;
        l.castsRtShadow = s.shadow;
        l.shadowMap = slot(s.shadow, s.position);
        litLights.push_back(l);
    }
}

void MatchScene::Impl::setupShadows() {
    // Unit icosphere (subdivided once): the ball's shadow caster.
    std::vector<glm::vec3> v;
    std::vector<std::uint32_t> idx;
    const float t = (1.0f + std::sqrt(5.0f)) / 2.0f;
    for (glm::vec3 p : {glm::vec3(-1, t, 0), {1, t, 0}, {-1, -t, 0}, {1, -t, 0}, {0, -1, t}, {0, 1, t}, {0, -1, -t}, {0, 1, -t}, {t, 0, -1}, {t, 0, 1},
                        {-t, 0, -1}, {-t, 0, 1}})
        v.push_back(glm::normalize(p));
    idx = {0, 11, 5, 0, 5, 1, 0, 1, 7, 0, 7, 10, 0, 10, 11, 1, 5, 9, 5, 11, 4, 11, 10, 2, 10, 7, 6, 7, 1, 8,
           3, 9, 4, 3, 4, 2, 3, 2, 6, 3, 6, 8, 3, 8, 9, 4, 9, 5, 2, 4, 11, 6, 2, 10, 8, 6, 7, 9, 8, 1};
    std::vector<std::uint32_t> sub;
    for (std::size_t f = 0; f < idx.size(); f += 3) {
        std::uint32_t a = idx[f], b = idx[f + 1], c = idx[f + 2];
        auto mid = [&](std::uint32_t p, std::uint32_t q) { v.push_back(glm::normalize(v[p] + v[q])); return std::uint32_t(v.size() - 1); };
        std::uint32_t ab = mid(a, b), bc = mid(b, c), ca = mid(c, a);
        sub.insert(sub.end(), {a, ab, ca, b, bc, ab, c, ca, bc, ab, bc, ca});
    }
    render::MeshData mesh;
    for (glm::vec3 p : v) mesh.vertices.push_back({p, p});
    mesh.indices = std::move(sub);
    ballSphere = uploadMesh(mesh);
}

void MatchScene::Impl::setupBall3d() {
    // Panel colours: navy pentagons (#1C1A6E, the sprite's dominant colour) and white hexagons, as two texel
    // halves so the lit path's vertex-colour baked-light mix doesn't wash them out.
    Image tex{16, 8, std::vector<std::uint8_t>(16 * 8 * 4)};
    for (std::uint32_t y = 0; y < 8; ++y)
        for (std::uint32_t x = 0; x < 16; ++x) {
            std::uint8_t* p = &tex.rgba[(y * 16 + x) * 4];
            const bool navy = x >= 8;
            p[0] = navy ? 0x1C : 0xEE, p[1] = navy ? 0x1A : 0xEE, p[2] = navy ? 0x6E : 0xEE, p[3] = 255;
        }
    ballPanels = texture(tex, render::Wrap::Clamp, "enhanced:ball-panels");

    // Truncated icosahedron: points at 1/3 and 2/3 of every icosahedron edge; a pentagon around each
    // icosahedron vertex, a hexagon per icosahedron face. Each face is fanned from its centre and subdivided
    // on the sphere, with its own vertices (crisp panel borders) and the sphere normal (smooth shading).
    const float t = (1.0f + std::sqrt(5.0f)) / 2.0f;
    std::vector<glm::vec3> ico;
    for (glm::vec3 p : {glm::vec3(-1, t, 0), {1, t, 0}, {-1, -t, 0}, {1, -t, 0}, {0, -1, t}, {0, 1, t}, {0, -1, -t}, {0, 1, -t}, {t, 0, -1}, {t, 0, 1},
                        {-t, 0, -1}, {-t, 0, 1}})
        ico.push_back(glm::normalize(p));
    const std::array<std::uint32_t, 60> faces{0, 11, 5, 0, 5, 1, 0, 1, 7, 0, 7, 10, 0, 10, 11, 1, 5, 9, 5, 11, 4, 11, 10, 2, 10, 7, 6, 7, 1, 8,
                                              3, 9, 4, 3, 4, 2, 3, 2, 6, 3, 6, 8, 3, 8, 9, 4, 9, 5, 2, 4, 11, 6, 2, 10, 8, 6, 7, 9, 8, 1};
    auto third = [&](std::uint32_t a, std::uint32_t b) { return glm::mix(ico[a], ico[b], 1.0f / 3.0f); };
    render::MeshData mesh;
    auto addFace = [&](std::vector<glm::vec3> poly, glm::vec2 uv) {
        const glm::vec3 c = glm::normalize(std::accumulate(poly.begin(), poly.end(), glm::vec3(0)));
        // Order the polygon counter-clockwise seen from outside.
        const glm::vec3 ax = glm::normalize(poly[0] - c * glm::dot(poly[0], c)), ay = glm::cross(c, ax);
        std::ranges::sort(poly, {}, [&](glm::vec3 p) { return std::atan2(glm::dot(p, ay), glm::dot(p, ax)); });
        constexpr int kN = 6; // subdivisions per fan triangle edge
        for (std::size_t e = 0; e < poly.size(); ++e) {
            const glm::vec3 a = c, b = poly[e], d = poly[(e + 1) % poly.size()];
            const auto base = std::uint32_t(mesh.vertices.size());
            for (int i = 0; i <= kN; ++i)
                for (int j = 0; j <= kN - i; ++j) {
                    const glm::vec3 n = glm::normalize(a + (b - a) * (float(i) / kN) + (d - a) * (float(j) / kN));
                    mesh.vertices.push_back({n, n, uv});
                }
            auto at = [&](int i, int j) { return base + std::uint32_t(i * (kN + 1) - i * (i - 1) / 2 + j); };
            for (int i = 0; i < kN; ++i)
                for (int j = 0; j < kN - i; ++j) {
                    mesh.indices.insert(mesh.indices.end(), {at(i, j), at(i + 1, j), at(i, j + 1)});
                    if (j + 1 < kN - i) mesh.indices.insert(mesh.indices.end(), {at(i + 1, j), at(i + 1, j + 1), at(i, j + 1)});
                }
        }
    };
    for (std::uint32_t v = 0; v < 12; ++v) {
        std::vector<glm::vec3> poly;
        for (std::size_t f = 0; f < faces.size(); f += 3)
            for (int k = 0; k < 3; ++k)
                if (faces[f + k] == v) poly.push_back(third(v, faces[f + (k + 1) % 3]));
        addFace(std::move(poly), {0.75f, 0.5f});
    }
    for (std::size_t f = 0; f < faces.size(); f += 3) {
        const std::uint32_t a = faces[f], b = faces[f + 1], c = faces[f + 2];
        addFace({third(a, b), third(b, a), third(b, c), third(c, b), third(c, a), third(a, c)}, {0.25f, 0.5f});
    }
    ball3d = uploadMesh(mesh);
}

void MatchScene::Impl::loadStadium() {
    const std::string stad = setup.stadium;
    const char t = night ? 'N' : 'D';
    // Texture pool: the stadium's own __HF.FSH first, then every other stadium's (shared tags,
    // docs/formats/STADIUM.md), then the pitch grass for the sw_grid surround.
    std::vector<std::pair<std::string, FshFile>> pool;
    auto addFsh = [&](const std::string& rel) {
        if (data.exists(rel)) pool.emplace_back(rel, FshFile::parse(data.file(rel)));
    };
    addFsh(std::format("DATA/STADIUM/{0}/{0}__HF.FSH", stad));
    for (const char* s : kStadiums)
        if (s != stad) addFsh(std::format("DATA/STADIUM/{0}/{0}__HF.FSH", s));
    const std::string pitchFsh = std::format("DATA/STADIUM/PITCH_{}{}.FSH", "CHRSW"[weather], t); // Stadium_selectFiles 0x41C3C8
    addFsh(pitchFsh);
    addFsh("DATA/STADIUM/ADBOARDH.FSH");
    auto lookup = [&](const std::string& tag) -> std::pair<TextureId, std::optional<Image>> {
        for (const auto& [rel, f] : pool)
            if (auto img = fshImage(f, tag)) return {texture(*img, render::Wrap::Repeat, rel + ":" + tag), img};
        return {0, std::nullopt};
    };
    auto addModel = [&](const std::string& rel, std::vector<render::DrawItem>* glowOut) {
        PcmdModel m = PcmdModel::parse(data.file(rel));
        glm::mat4 xf = glm::scale(glm::mat4(1.0f), glm::vec3(-kStadiumScale, kStadiumScale, kStadiumScale)); // see kSoftimageMirror
        for (std::size_t ni = 0; ni < m.nodes.size(); ++ni) {
            if (m.nodes[ni].type != PcmdNodeType::Mesh || m.nodes[ni].polygons.empty()) continue;
            bool glow = lower(m.nodes[ni].name).find("drawl") != std::string::npos; // drawn last (FUN_0041BDA0)
            for (auto& part : buildStaticParts(m, [&](std::size_t n) { return n == ni; })) {
                const PcmdMaterial& mat = m.materials[part.material];
                auto [tex, img] = lookup(trimTag(mat.texture));
                if (!tex) log::warn("{}: texture '{}' not found", rel, mat.texture);
                MeshId mesh = uploadMesh(part.mesh);
                Material mm = materialFor(tex, img ? &*img : nullptr);
                mm.doubleSided = true; // the THRASH cull state (setstate 2) is not enabled for the bowl
                addStatic({mesh, mm, xf, 0}, trimTag(mat.texture), m.nodes[ni].name, glow && glowOut);
            }
        }
        return m;
    };
    // Pitch first (drawn before everything, FUN_004039B0), then boards and bowl.
    {
        std::string tex = pitchFsh;
        const std::size_t pitchFirst = statics.size();
        PcmdModel pm = addModel(std::format("DATA/STADIUM/PITCH__{}.PC", t), nullptr);
        for (std::size_t i = pitchFirst; i < statics.size(); ++i) {
            statics[i].material.receiveShadow = true; // enhanced shadow maps
            statics[i].material.depthWrite = false;   // FUN_004039B0 step 3: setstate(4, 0), z buffer off
        }
        // Brightness grid: 33 x 65 samples, each the colour of the nearest pitch-mesh vertex (FUN_004060C0).
        const auto& node = *std::ranges::find_if(pm.nodes, [](const PcmdNode& n) { return !n.polygons.empty(); });
        std::vector<std::uint32_t> vcol(node.vertices.size(), 0xFFFFFFFFu);
        for (const auto& p : node.polygons)
            for (const auto& c : p.corners) vcol[c.vertex] = 0xFF000000u | std::uint32_t(c.color[0]) << 16 | std::uint32_t(c.color[1]) << 8 | c.color[2];
        for (int ix = 0; ix < 33; ++ix)
            for (int iz = 0; iz < 65; ++iz) {
                glm::vec2 p{-dims.x / 2 + float(ix) * dims.x / 32, -dims.y / 2 + float(iz) * dims.y / 64};
                float best = 1e30f;
                for (std::size_t v = 0; v < node.vertices.size(); ++v) {
                    glm::vec2 q = glm::vec2(-node.vertices[v][0], node.vertices[v][2]) * kStadiumScale;
                    float d = glm::dot(q - p, q - p);
                    if (d < best) best = d, grid[std::size_t(ix)][std::size_t(iz)] = vcol[v];
                }
            }
    }
    const char board = setup.sideTunnel() ? 'S' : '_';
    addModel(std::format("DATA/STADIUM/ADBD__{}{}.PC", board, t), nullptr);
    addModel(std::format("DATA/STADIUM/{0}/{0}___{1}.PC", stad, t), &glows);
    for (auto& g : glows) g.material.blend = render::Blend::Alpha;
}

std::uint32_t MatchScene::Impl::brightnessColour(glm::vec2 p) const {
    float fx = std::clamp((p.x + dims.x / 2) / (dims.x / 32), 0.0f, 32.0f), fz = std::clamp((p.y + dims.y / 2) / (dims.y / 64), 0.0f, 64.0f);
    int x0 = std::min(int(fx), 31), z0 = std::min(int(fz), 63);
    float tx = fx - float(x0), tz = fz - float(z0);
    std::uint32_t out = 0xFF000000u;
    for (int s = 0; s < 24; s += 8) {
        auto c = [&](int x, int z) { return float((grid[std::size_t(x)][std::size_t(z)] >> s) & 255); };
        float v = (c(x0, z0) * (1 - tx) + c(x0 + 1, z0) * tx) * (1 - tz) + (c(x0, z0 + 1) * (1 - tx) + c(x0 + 1, z0 + 1) * tx) * tz;
        out |= std::uint32_t(v) << s;
    }
    return out;
}

int MatchScene::Impl::brightness(glm::vec2 p) const {
    std::uint32_t c = brightnessColour(p);
    return int(std::max({(c >> 16) & 255, (c >> 8) & 255, c & 255}));
}

void MatchScene::Impl::loadProps() {
    std::unordered_map<std::string, MeshId> sharedMeshes;
    auto propMesh = [&](const render::MeshData& mesh, const std::string& key) {
        auto& id = sharedMeshes[key];
        if (!id) id = uploadMesh(mesh);
        return id;
    };
    // MISC16.FSH: props, ball discs, radar, markers (3D-card path, FUN_0040336C).
    FshFile m16 = FshFile::parse(data.file("DATA/BE/MISC16.FSH"));
    for (const auto& e : m16.entries)
        if (e.bitmap) {
            std::string t = trimTag(e.tag);
            if (!misc.contains(t)) {
                const Image img = toImage(*e.bitmap);
                misc[t] = texture(img, render::Wrap::Clamp, "be/misc16:" + t);
                miscSize[t] = {float(img.width), float(img.height)};
            }
        }
    // Ball pattern: B08_90.FSH (FUN_004023D0, '9' by default).
    FshFile b08 = FshFile::parse(data.file("DATA/BE/B08_90.FSH"));
    for (int i = 0; i < 12; ++i) {
        auto img = fshImage(b08, std::format("bl{:02}", i));
        if (!img) throw std::runtime_error("B08_90.FSH: frame missing");
        ball[std::size_t(i)] = texture(*img, render::Wrap::Clamp, std::format("be/b08_90:{}", i));
    }
    white = texture(Image{1, 1, {255, 255, 255, 255}}, render::Wrap::Clamp, "white");
    dark = texture(Image{1, 1, {0x20, 0x20, 0x20, 255}}, render::Wrap::Clamp, "player:z4"); // 0xFF202020 (Kit_buildPlayerClut)

    // Goals, net shadows and corner flags never move: build them once with their colours baked.
    constexpr std::string_view pak = "DATA/BE/MODELS2.PAK";
    auto yRange = [](const PcmdModel& m) {
        float lo = 1e30f, hi = -1e30f;
        for (const auto& n : m.nodes)
            for (const auto& v : n.vertices) lo = std::min(lo, v[1]), hi = std::max(hi, v[1]);
        return std::pair{lo, hi};
    };
    // Lit frames: `role` marks what the scene physics takes over (litRole); `behind` picks those parts by shape.
    auto place = [&](const PcmdModel& m, const glm::mat4& xf, std::uint32_t rgba, bool shadowTex, const std::string& key,
                     const std::function<bool(const render::MeshData&)>& behind = {}, LitRole role = LitRole::None) {
        bool looked = false; // one look per cloth (PhysicsWorld cloth order)
        for (auto& part : buildStaticParts(m)) {
            for (auto& v : part.mesh.vertices) v.rgba = rgba;
            const std::string tag = trimTag(m.materials[part.material].texture);
            Material mm{shadowTex ? netShadowTex : misc.contains(tag) ? misc.at(tag) : white, render::Blend::Alpha};
            mm.alphaCutoff = kAlphaTest;
            mm.doubleSided = true;
            mm.lit = !shadowTex; // planar shadow decal: its colour is final
            const bool cloth = behind && behind(part.mesh);
            if (cloth && !std::exchange(looked, true)) clothLooks.push_back({statics.size(), mm.texture, rgba, tag, key == "net.pc"});
            litRole.resize(statics.size() + 1);
            litRole.back() = cloth ? LitRole::Cloth : behind ? LitRole::Caster : role;
            addStatic({propMesh(part.mesh, std::format("{}#{}#{:08x}", key, part.material, rgba)), mm, xf, 0}, tag, key.substr(0, key.find('.')));
        }
    };
    auto maxOf = [](const render::MeshData& m, int axis) {
        float hi = -1e30f;
        for (const auto& v : m.vertices) hi = std::max(hi, v.pos[axis]);
        return hi;
    };
    const std::uint32_t shadowCol = argbToRgba(rp.u32(0x1C));
    // Goals (FUN_0040B88C): net.pc scaled to the goal height 152 (DAT_0065F340); end 0 at +L/2, end 1 at
    // -L/2 turned 180 degrees; vertex colour from the brightness grid through rparms +0x9C.
    PcmdModel net = PcmdModel::parse(data.member(pak, "net.pc"));
    auto [nlo, nhi] = yRange(net);
    PcmdModel netShadow = PcmdModel::parse(data.member(pak, "netshado.pc"));
    auto [slo, shi] = yRange(netShadow);
    netShadowTex = texture(toImage(*FshFile::parse(data.file("DATA/BE/NETSHADO.FSH")).entries.at(0).bitmap), render::Wrap::Clamp, "be/netshado");
    const float ns = 152.0f / (nhi - nlo);
    {
        // Cloth profile from net.pc's corners: the net part is the one reaching behind the goal line (z > 0).
        netShape = {.halfWidth = 0, .height = 0, .roofDepth = 0, .midY = 0, .midZ = 0, .baseZ = 0, .tile = ns};
        for (const auto& n : net.nodes)
            for (const auto& v : n.vertices) netShape.halfWidth = std::max(netShape.halfWidth, std::abs(v[0]) * ns), netShape.height = std::max(netShape.height, (v[1] - nlo) * ns);
        for (const auto& n : net.nodes)
            for (const auto& v : n.vertices) {
                const float y = (v[1] - nlo) * ns, z = v[2] * ns;
                if (y > netShape.height - 1) netShape.roofDepth = std::max(netShape.roofDepth, z);
                else if (y < 1) netShape.baseZ = std::max(netShape.baseZ, z);
                else if (z > netShape.midZ) netShape.midZ = z, netShape.midY = y;
            }
    }
    for (int end = 0; end < 2; ++end) {
        float z = (end ? -1.0f : 1.0f) * dims.y / 2;
        glm::mat4 xf = glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, z)) * glm::rotate(glm::mat4(1.0f), end ? std::numbers::pi_v<float> : 0.0f, glm::vec3(0, 1, 0));
        goalXf[std::size_t(end)] = xf;
        place(net, xf * glm::scale(glm::mat4(1.0f), glm::vec3(ns)), argbToRgba(rp.lerp(0x9C, brightness({0, z}))), false, "net.pc",
              [&](const render::MeshData& m) { return maxOf(m, 2) > 0.01f; });
        // Net shadow (FUN_0040CA70): netshado.pc with NETSHADO.FSH, sheared onto the ground per light.
        for (const Light& l : lights)
            place(netShadow, shadowMatrix(glm::vec3(0, 0, z), l, 0.3f) * xf * glm::scale(glm::mat4(1.0f), glm::vec3(152.0f / (shi - slo))), 0xFFFFFFFFu, true,
                  "netshado.pc", {}, LitRole::Decal);
    }
    // Corner flags (FUN_00406F70): 384 render units tall at (+-W/2, +-L/2), colour rparms +0xC0; planar
    // shadows (FUN_00407344) in the flat colour +0x1C.
    PcmdModel flag = PcmdModel::parse(data.member(pak, "cflag.pc"));
    auto [flo, fhi] = yRange(flag);
    const float fs = 96.0f / (fhi - flo);
    {
        // Cloth over the flag part's extent (the part reaching away from the pole), pole axis from the pole part.
        flagShape = {.x0 = 1e30f, .x1 = -1e30f, .y0 = 1e30f, .y1 = -1e30f, .poleX = 0, .poleRadius = 0, .poleHeight = 96};
        float px0 = 1e30f, px1 = -1e30f;
        for (const auto& part : buildStaticParts(flag)) {
            const bool cloth = maxOf(part.mesh, 0) > 10;
            for (const auto& v : part.mesh.vertices) {
                if (!cloth) px0 = std::min(px0, v.pos.x * fs), px1 = std::max(px1, v.pos.x * fs);
                else flagShape.x0 = std::min(flagShape.x0, v.pos.x * fs), flagShape.x1 = std::max(flagShape.x1, v.pos.x * fs),
                     flagShape.y1 = std::max(flagShape.y1, (v.pos.y - flo) * fs);
            }
            if (cloth)
                for (const auto& v : part.mesh.vertices)
                    if (v.pos.x * fs < flagShape.x0 + 1) flagShape.y0 = std::min(flagShape.y0, (v.pos.y - flo) * fs);
        }
        flagShape.poleX = (px0 + px1) / 2, flagShape.poleRadius = (px1 - px0) / 2 * 0.75f; // inside the pole quads
    }
    for (int i = 0; i < 4; ++i) {
        glm::vec3 pos{(i & 1 ? -1.0f : 1.0f) * dims.x / 2, -flo * fs, (i & 2 ? -1.0f : 1.0f) * dims.y / 2};
        flagBase[std::size_t(i)] = {pos.x, 0, pos.z};
        glm::mat4 xf = glm::translate(glm::mat4(1.0f), pos) * glm::scale(glm::mat4(1.0f), glm::vec3(fs));
        const std::size_t first = statics.size();
        place(flag, xf, argbToRgba(rp.lerp(0xC0, brightness({pos.x, pos.z}))), false, "cflag.pc", [&](const render::MeshData& m) { return maxOf(m, 0) > 10; });
        for (std::size_t k = first; k < statics.size(); ++k)
            if (litRole[k] == LitRole::Caster) litRole[k] = LitRole::Pole, poleStatics.emplace_back(k, std::size_t(i));
        if (shadowCol >> 24)
            for (const Light& l : lights) {
                for (auto& part : buildStaticParts(flag)) {
                    for (auto& v : part.mesh.vertices) v.rgba = shadowCol;
                    Material sm{white, render::Blend::Alpha};
                    sm.doubleSided = true;
                    sm.lit = false; // planar shadow decal
                    litRole.resize(statics.size() + 1);
                    litRole.back() = LitRole::Decal;
                    addStatic({propMesh(part.mesh, std::format("cflag.shadow#{}#{:08x}", part.material, shadowCol)), sm,
                               shadowMatrix(glm::vec3(pos.x, 0, pos.z), l, 0.3f) * xf, 0},
                              "", "shadow");
                }
            }
    }
    // The cloth samples the net texture repeated (net.pc maps it once per panel); clamped copies stay for the statics.
    for (ClothLook& c : clothLooks)
        if (const auto it = std::ranges::find_if(m16.entries, [&](const auto& e) { return e.bitmap && trimTag(e.tag) == c.tag; }); c.repeat && it != m16.entries.end())
            c.texture = texture(sharpNet(toImage(*it->bitmap)), render::Wrap::Repeat, "be/misc16:" + c.tag + ":sharp");
}

void MatchScene::Impl::loadAim() {
    constexpr std::string_view pak = "DATA/BE/MODELS2.PAK";
    constexpr std::array<const char*, 2> files = {"3darrow.pc", "arroshad.pc"}; // model file entries 11 / 12 (0x40A16C)
    for (std::size_t i = 0; i < 2; ++i) {
        AimModel& a = aim[i];
        a.m = PcmdModel::parse(data.member(pak, files[i]));
        // model+0xC: the skeleton root (chain node chn*), the parent of the first joint.
        const auto j = std::ranges::find_if(a.m.nodes, [](const PcmdNode& n) { return n.type == PcmdNodeType::Joint; });
        if (j == a.m.nodes.end() || j->parent < 0) throw std::runtime_error(std::string(files[i]) + ": no joint chain");
        a.root = j->parent;
        int n = a.m.nodes[std::size_t(a.root)].child;
        for (int& c : a.chain) {
            if (n < 0) throw std::runtime_error(std::string(files[i]) + ": joint chain shorter than 5");
            c = n, n = a.m.nodes[std::size_t(n)].child;
        }
    }
}

// SetPiece_drawAimArrow 0x4021E8 poses both models from the aim block, then draws arroshad (which 1,
// ball pass 0x412A6D); 0x402348 draws 3darrow (which 0, after the players 0x412CCC). Node matrices are
// 0x40ACA4's 16.16 products (Rz * (Ry * Rx), Rz only when its angle is set) for row vectors, composed
// child * parent (0x40AC1C); a skinned vertex is sum(percent / 100 * (pos * R + t)) over its joints.
void MatchScene::Impl::drawAim(const AimView& av, glm::vec2 ball, int which) {
    using M3 = std::array<std::array<sim::Fixed, 3>, 3>;
    auto mul = [](const M3& A, const M3& B) {
        M3 r{};
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) r[i][j] = sim::fx(A[i][0], B[0][j]) + sim::fx(A[i][1], B[1][j]) + sim::fx(A[i][2], B[2][j]);
        return r;
    };
    struct Xf {
        glm::mat3 R; // R[i][j] = exe m[i][j], so R * v = v * m (row vector)
        glm::vec3 t;
    };
    auto local = [&](int ax, int ay, int az, glm::vec3 t) {
        sim::Fixed sx, cx, sy, cy, sz, cz;
        sim::Math_sinCos16(ax, &sx, &cx), sim::Math_sinCos16(ay, &sy, &cy), sim::Math_sinCos16(az, &sz, &cz);
        const M3 Rx{{{0x10000, 0, 0}, {0, cx, sx}, {0, -sx, cx}}};
        const M3 Ry{{{cy, 0, -sy}, {0, 0x10000, 0}, {sy, 0, cy}}};
        const M3 Rz{{{cz, sz, 0}, {-sz, cz, 0}, {0, 0, 0x10000}}};
        const M3 m = az ? mul(Rz, mul(Ry, Rx)) : mul(Ry, Rx);
        Xf x{glm::mat3(1.0f), t};
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) x.R[i][j] = float(m[i][j]) / 65536.0f;
        return x;
    };
    auto apply = [](glm::vec3 v, const Xf& x) { return x.R * v + x.t; };
    auto compose = [&](const Xf& l, const Xf& p) { return Xf{p.R * l.R, apply(l.t, p)}; }; // v * Rl * Rp

    const AimModel& A = aim[std::size_t(which)];
    const auto& nodes = A.m.nodes;
    auto fileT = [&](int n) { const auto& t = nodes[std::size_t(n)].translation; return glm::vec3(t[0], t[1], t[2]) * 100.0f; };
    // Root: ball render position, y 10.0 (0x402113), Rx -0x4000 (0x402128), yaw from the aim angle and spin.
    Xf w = local(-0x4000, 0, ((av.angle - (av.spin >> 1)) << 6) - 0x4000, {ball.x * 4.0f, 10.0f, ball.y * 4.0f});
    const int bend = (av.spin << 6) / 5, len = (av.power / 15) / 5;
    std::array<Xf, 5> jw;
    for (std::size_t k = 0; k < 5; ++k) {
        glm::vec3 t = fileT(A.chain[k]);
        if (k) t.x = float(len); // joints 2..5 (0x402292)
        w = compose(local(0, which == 0 && k == 0 ? -(av.loft << 6) : 0, bend, t), w);
        jw[k] = w;
    }
    // Skin the mesh node's vertices from the chain joints' weights.
    const auto meshIt = std::ranges::find_if(nodes, [](const PcmdNode& n) { return !n.polygons.empty(); });
    if (meshIt == nodes.end()) return;
    std::vector<glm::vec3> pos(A.m.vertexCount(std::size_t(meshIt - nodes.begin())), glm::vec3(0));
    for (std::size_t k = 0; k < 5; ++k)
        for (const PcmdWeight& wt : nodes[std::size_t(A.chain[k])].weights)
            if (wt.vertex < pos.size())
                pos[wt.vertex] += wt.percent / 100.0f * apply(glm::vec3(wt.position[0], wt.position[1], wt.position[2]) * 100.0f, jw[k]);
    Material m{white, render::Blend::Alpha};
    m.lit = false; // HUD aid
    m.doubleSided = true;
    m.alphaCutoff = kAlphaTest;
    std::uint32_t rgba = 0xFFFFFFFFu; // 3darrow: white material (0x420560) x texture arro
    if (which == 1) rgba = argbToRgba(0x55000000u); // arroshad: material / tint 0x55000000 (0x402158)
    for (const PcmdPolygon& p : meshIt->polygons) {
        if (which == 0 && p.textured) {
            const std::string tag = trimTag(A.m.materials[p.material].texture);
            m.texture = misc.contains(tag) ? misc.at(tag) : white;
        }
        auto corner = [&](std::size_t i) { return pos[std::min<std::size_t>(p.corners[i].vertex, pos.size() - 1)] / 4.0f; };
        auto uv = [&](std::size_t i) { return glm::vec2(p.corners[i].u, 1.0f - p.corners[i].v); };
        for (std::size_t i = 2; i < p.corners.size(); ++i) world.tri(m, {corner(0), corner(i - 1), corner(i)}, {uv(0), uv(i - 1), uv(i)}, rgba);
    }
}

void MatchScene::Impl::buildLines() {
    // FUN_0040803C point list (game units, y = 0); R = 384 (0x5A3DAC), arc centre L/2 - 572. Points are
    // integers: fx(r, Math_sin16(a)) / fx(r, Math_cos16(a)) (sine table 0x582EB4).
    const float W = dims.x / 2, L = dims.y / 2;
    const int R = 384;
    auto sn = [](int r, int a16) { return float(sim::fx(r, sim::Math_sin16(a16))); };
    auto cs = [](int r, int a16) { return float(sim::fx(r, sim::Math_cos16(a16))); };
    auto pt = [](float x, float z) { return glm::vec3(x, 0, z); };
    auto& p = linePts;
    for (int k = 0; k <= 32; ++k) p.push_back(pt(sn(R, (k % 32) * 0x800), cs(R, (k % 32) * 0x800)));
    for (int k = 0; k <= 10; ++k) {
        const int a = 0x63B0 + k * 0x5AA;
        p.push_back(pt(sn(R, a), L - 572 + cs(R, a)));
    }
    for (int k = 0; k <= 10; ++k) p.push_back(-p[std::size_t(33 + k)]);
    const glm::vec2 corners[4] = {{-W, -L}, {-W, L}, {W, L}, {W, -L}};
    for (int c = 0; c < 4; ++c)
        for (int k = 0; k < 4; ++k) {
            const int a = c * 0x4000 + k * 0x1555;
            p.push_back(pt(corners[c].x + sn(48, a), corners[c].y + cs(48, a)));
        }
    for (glm::vec2 q : {glm::vec2{W, L}, {W, 0}, {W, -L}, {-W, -L}, {-W, 0}, {-W, L}, {W, L}}) p.push_back(pt(q.x, q.y));
    for (float s : {1.0f, -1.0f}) { // boxes, +z then -z
        for (glm::vec2 q : {glm::vec2{1056, L}, {1056, L - 864}, {-1056, L - 864}, {-1056, L}}) p.push_back(pt(q.x, s * q.y));
        for (glm::vec2 q : {glm::vec2{480, L}, {480, L - 288}, {-480, L - 288}, {-480, L}}) p.push_back(pt(q.x, s * q.y));
    }
    // Reorder to the exe's index layout: boxes at +z 78..85, -z 86..93.
    for (glm::vec2 q : {glm::vec2{W, 0}, {0, 0}, {-W, 0}}) p.push_back(pt(q.x, q.y));
    for (float sx : {1.0f, -1.0f})
        for (float sz : {1.0f, -1.0f}) p.push_back(pt(sx * (W - 480), sz * (L + 48))), p.push_back(pt(sx * (W - 480), sz * L));
    // Polylines: curves {0,33,44,55,59,63,67,71} (0x57A65C), straights from 71 (0x57A61C).
    static constexpr int kCurves[] = {0, 33, 44, 55, 59, 63, 67, 71};
    for (int i = 0; i + 1 < 8; ++i) lineRuns.push_back({kCurves[i], kCurves[i + 1] - 1});
    static constexpr int kStraight[] = {0, 7, 11, 15, 19, 23, 26, 26, 28, 28, 30, 30, 32, 32, 34};
    for (int i = 0; i + 1 < 15; i += 2) lineRuns.push_back({71 + kStraight[i], 71 + kStraight[i + 1] - 1});
    // The 7-point boundary, the 4-point boxes and the halfway line follow from the pairs above;
    // the exe's pair list is {0,7},{11,15},{19,23},{26,26},{28,28},{30,30},{32,32}: rebuild explicitly.
    lineRuns.resize(7);
    lineRuns.push_back({71, 77});                                // boundary
    lineRuns.push_back({78, 81}), lineRuns.push_back({82, 85});  // +z boxes
    lineRuns.push_back({86, 89}), lineRuns.push_back({90, 93});  // -z boxes
    lineRuns.push_back({94, 96});                                // halfway line
    for (int i = 0; i < 4; ++i) lineRuns.push_back({97 + 2 * i, 98 + 2 * i}); // corner-distance marks
    // Enhanced: the same markings as smooth curves (float trig, fine steps) and straights split every 64 units,
    // so the per-vertex width/fade of drawLinesEnhanced follows the depth along long lines.
    auto arc = [&](glm::vec2 c, float r, int a0, int a1, int steps) {
        std::vector<glm::vec3> v;
        for (int k = 0; k <= steps; ++k) {
            const float a = (float(a0) + float(a1 - a0) * float(k) / float(steps)) * (2.0f * std::numbers::pi_v<float> / 65536.0f);
            v.push_back(pt(c.x + r * std::sin(a), c.y + r * std::cos(a)));
        }
        return v;
    };
    fineLines.push_back(arc({0, 0}, float(R), 0, 0x10000, 128));
    fineLines.push_back(arc({0, L - 572}, float(R), 0x63B0, 0x63B0 + 10 * 0x5AA, 48));
    fineLines.push_back(fineLines.back());
    for (glm::vec3& q : fineLines.back()) q = -q;
    for (int c = 0; c < 4; ++c) fineLines.push_back(arc(corners[c], 48, c * 0x4000, c * 0x4000 + 3 * 0x1555, 12));
    for (std::size_t run = 7; run < lineRuns.size(); ++run) {
        std::vector<glm::vec3> v{p[std::size_t(lineRuns[run].first)]};
        for (int i = lineRuns[run].first; i < lineRuns[run].second; ++i) {
            const glm::vec3 a = p[std::size_t(i)], b = p[std::size_t(i + 1)];
            const int n = std::max(1, int(std::ceil(glm::length(b - a) / 64.0f)));
            for (int k = 1; k <= n; ++k) v.push_back(a + (b - a) * (float(k) / float(n)));
        }
        fineLines.push_back(std::move(v));
    }
}

void MatchScene::Impl::loadPlayers() {
    constexpr std::string_view models = "DATA/PLAYER/MODELS/HMLSH.BIG", cmap = "DATA/PLAYER/MODELS/CMAP.BIG";
    static constexpr std::array<const char*, 4> kNames = {"slo", "low", "med", "shi"}; // Player_loadModels 0x41621C (3D: hig -> shi)
    skinCurves = loadSkinCurves(data);
    for (std::size_t l = 0; l < 4; ++l) {
        PlayerLod& lod = lods[l];
        lod.model = PcmdModel::parse(data.member(models, std::string(kNames[l]) + ".xxx"));
        for (const auto& mat : lod.model.materials) {
            if (!mat.type) continue;
            playerTags[0].insert(trimTag(mat.texture));
            if (l == 3) playerTags[1].insert(trimTag(mat.texture));
        }
        lod.rig = PlayerRig::fromModel(lod.model);
        CmapFile cm = CmapFile::parse(data.member(cmap, std::string(kNames[l]) + ".lm"));
        if (cm.colors.size() != lod.model.cornerCount() * 4) throw std::runtime_error("lm/model corner mismatch");
        lod.lm = cm.colors; // corner-major (Model_blendCornerColours 0x40E0C8)
        // Stored as D3DCOLOR bytes B,G,R,A: Lm_convertColours 0x40DF60 passes byte 2 as the hue-0 (red)
        // channel to Rgb_toHsv 0x40D9E0 and packs the result as A<<24|R<<16|G<<8|B (0x40DD2E).
        for (auto& c : lod.lm) std::swap(c[0], c[2]);
        for (std::size_t n = 0; n < lod.model.nodes.size(); ++n)
            if (lod.model.nodes[n].type == PcmdNodeType::Mesh) lod.nodes.try_emplace(nodeKey(lod.model.nodes[n].name), n);
    }
    auto shadowModel = [&](const char* name, PcmdModel& m, PlayerRig& rig) {
        m = PcmdModel::parse(data.member(models, name));
        rig = PlayerRig::fromModel(m);
    };
    shadowModel("shmed.xxx", shmed, shRigMed);
    shadowModel("shhig.xxx", shhig, shRigHig);
    auto parts = [&](const PcmdModel& m, const PlayerRig& rig, const NodeFilter& f) {
        std::vector<std::pair<std::uint32_t, MeshId>> out;
        const std::uint32_t sc = argbToRgba(rp.u32(0x1C)); // flat shadow colour (FUN_004157E0)
        for (auto& p : buildSkinnedParts(m, rig, f)) {
            for (auto& v : p.mesh.vertices) v.rgba = sc;
            out.emplace_back(p.material, uploadMesh(p.mesh));
        }
        return out;
    };
    shmedParts = parts(shmed, shRigMed, {});
    shhigBody = parts(shhig, shRigHig, [&](std::size_t n) { return nodeKey(shhig.nodes[n].name) == "obj"; });
    shhigArms = parts(shhig, shRigHig, [&](std::size_t n) { return nodeKey(shhig.nodes[n].name) == "arms"; });

    // Teams: FCDB (patch 1.1 file when installed) -> kits, looks, names.
    auto db = FcdbDatabase::parse(data.file("DATA/CMN/FE/FCDB.DBI"));
    auto teamNames = FcdbNames::parse(data.file("DATA/CMN/FE/FCDB_ENG.DBI"));
    std::array<const FcdbTeam*, 2> teams{};
    for (int t = 0; t < 2; ++t) {
        int idx = setup.teamIndex[std::size_t(t)];
        if (idx < 0 || std::size_t(idx) >= db.teams.size()) throw std::invalid_argument("team index out of range");
        teams[std::size_t(t)] = &db.teams[std::size_t(idx)];
        names[std::size_t(t)] = std::size_t(idx) < teamNames.teams.size() ? teamNames.teams[std::size_t(idx)].shortName : "";
    }
    teamKits = selectMatchKits(*teams[0], *teams[1]);
    gkKits = {goalkeeperKit(0, teamKits[0]), goalkeeperKit(1, teamKits[1])}; // Kit_selectGoalkeepers 0x474788, first fixture
    int ref = coloursClash(exe::kRefereeColours[0][2], teamKits[0].col[2]) || coloursClash(exe::kRefereeColours[0][2], teamKits[1].col[2]) ? 1 : 0;
    refKit = refereeKit(ref); // Kit_selectReferee 0x474880 (deterministic first try instead of rand()&1)
    for (int t = 0; t < 2; ++t) {
        // Starting eleven: the squad's first goalkeeper, then outfield players in squad order.
        std::vector<const FcdbPlayer*> squad;
        for (auto id : teams[std::size_t(t)]->roster) {
            auto it = std::ranges::lower_bound(db.players, id, {}, &FcdbPlayer::id);
            if (it != db.players.end() && it->id == id) squad.push_back(&*it);
        }
        auto gk = std::ranges::find_if(squad, [](const FcdbPlayer* p) { return p->position == 0; });
        std::vector<const FcdbPlayer*> eleven;
        if (gk != squad.end()) eleven.push_back(*gk);
        for (const auto* p : squad)
            if (eleven.size() < 11 && (gk == squad.end() || p != *gk)) eleven.push_back(p);
        if (!eleven.empty()) std::stable_sort(eleven.begin() + 1, eleven.end(), [](auto* a, auto* b) { return a->position < b->position; });
        for (std::size_t i = 0; i < 11 && i < eleven.size(); ++i) looks[std::size_t(t)][i] = lookOf(*eleven[i]);
    }
    refLook = looks[0][0]; // Referee_selectLookSource 0x4179F0: copies render slot 0 or 11
    refLook.number = 0;
    kits = std::make_unique<KitTextures>(data);

    // MOAI.VIV clips.
    auto viv = data.file("DATA/CMN/AI/MOAI.VIV");
    auto dir = BigArchive::parse(viv);
    for (const auto& e : dir.entries) {
        clipNames.push_back(e.name);
        auto bytes = BigArchive::payload(viv, e);
        clips.push_back(AnimClip::parse(bytes));
        sim::AnimClip& sc = simClips.emplace_back();
        sc.name = e.name;
        sc.keyCount = clips.back().keyCount; // clip +6
        sc.flags = clips.back().flags;       // clip +0xE
        sc.loaded = sim::Skel_decodeClip(sc, bytes);
        if (sc.name.size() == 6 && std::ranges::all_of(sc.name, [](char ch) { return ch == 'A' || ch == 'a'; }))
            sim::Pose_sample(basePoseScratch, sc, 0, 0, 0, false, 0, nullptr);
    }
    // The PCMD node transforms stack every limb along x, which is no body to take a surface from.
    const auto stand = std::ranges::find_if(simClips, [](const sim::AnimClip& c) { return lower(c.name) == "fstnda1"; });
    if (stand == simClips.end()) throw std::runtime_error("MOAI.VIV has no clip FSTNDA1");
    roundPose = exePalette(toExePose(clipPose(basePoseScratch, *stand, 0, false, 0, 0x10000)));
    if (!setup.refereeModel.empty()) loadRefereeModel();
}

// Replacement referee model (docs/MODELS.md): skipped with a warning when the pack is missing or does not load.
void MatchScene::Impl::loadRefereeModel() {
    const auto info = findModelPack(setup.refereeModel);
    if (!info) {
        log::warn("referee model {}: no such model pack, using the FIFA 99 referee", setup.refereeModel);
        return;
    }
    ModelPack ref;
    try {
        ref = ModelPack::load(info->dir, roundPose);
    } catch (const std::exception& e) {
        log::error("referee model {}: {}; using the FIFA 99 referee", info->id, e.what());
        return;
    }
    // Variant (kit): the one furthest in colour from both jerseys; without colours the first.
    std::size_t kit = 0;
    float best = -1;
    for (std::size_t k = 0; k < ref.variants.size(); ++k) {
        if (!ref.variants[k].colour) continue;
        float d = 1e9f;
        for (const Kit& t : teamKits) {
            const auto c = kits->rampColour(t.col[2], 8);
            d = std::min(d, glm::length(glm::vec3(c[0], c[1], c[2]) - *ref.variants[k].colour));
        }
        if (d > best) best = d, kit = k;
    }
    for (const std::string& tag : ref.model.textures) {
        const render::Image* img = ref.image(tag, kit);
        refModelTex.push_back(img ? texture(*img, render::Wrap::Repeat, std::format("model:{}:{}:{}", info->id, kit, tag)) : white);
        Material look; // as the FIFA 99 players: skin with its sheen, boot leather, satin polyester kit
        if (ref.skin.contains(tag)) look.roughness = 0.55f, look.specular = 0.028f;
        else if (ref.leather.contains(tag)) look.roughness = 0.45f, look.specular = 0.05f;
        else look.roughness = 0.65f;
        refModelLook.push_back(look);
    }
    // Original presentation: each vertex takes the 1998 .lm prelight (4 headings) of the nearest top-LOD player vertex
    // facing the same way, both in the stance.
    struct Lit {
        glm::vec3 p, n;
        std::array<std::uint32_t, 4> light;
    };
    std::vector<Lit> donors;
    auto stanceOf = [&](const render::SkinVertex& s) {
        Lit l{};
        for (int i = 0; i < 3; ++i) {
            const glm::mat4& m = roundPose[(s.joints >> (8 * i)) & 0xFF];
            l.p += s.weight[i] * glm::vec3(m * glm::vec4(s.pos[std::size_t(i)], 1));
            l.n += s.weight[i] * (glm::mat3(m) * s.normal[std::size_t(i)]);
        }
        l.n = glm::normalize(l.n);
        l.light = s.light;
        return l;
    };
    const std::vector<std::size_t>& shiNodes = partsFor(3, 2, false); // torso, hair, closed hands
    for (const ModelPart& part : buildSkinnedParts(lods[3].model, lods[3].rig, [&](std::size_t n) { return std::ranges::find(shiNodes, n) != shiNodes.end(); }, {}, lodLight(3, 0)))
        for (const render::SkinVertex& s : part.mesh.skin) donors.push_back(stanceOf(s));
    for (ModelPart& part : ref.model.parts) {
        for (render::SkinVertex& s : part.mesh.skin) {
            const Lit me = stanceOf(s);
            float bestCost = 1e30f;
            for (const Lit& d : donors)
                if (const float cost = glm::dot(d.p - me.p, d.p - me.p) * (glm::dot(d.n, me.n) > 0.3f ? 1.0f : 16.0f); cost < bestCost)
                    bestCost = cost, s.light = d.light;
        }
        refModelParts.emplace_back(part.material, uploadMesh(part.mesh));
    }
    log::info("referee model {}: {} meshes{}", info->id, refModelParts.size(), ref.variants.empty() ? "" : ", variant " + ref.variants[kit].name);
}

TextureId MatchScene::Impl::loadArt(std::string name, unsigned width, unsigned height, render::Wrap wrap) {
    for (char& c : name) c = char(std::toupper(std::uint8_t(c)));
    name += ".png";
    for (const auto& root : artRoots) {
        if (root.empty()) continue;
        const auto path = root / name;
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec)) continue;
        PngImage png;
        try {
            if (std::filesystem::file_size(path) > (8u << 20)) throw FormatError("oversized PNG");
            const auto bytes = readFile(path);
            // The pack is 8x. Bound the decoded image before libpng allocates it, including for personal overrides.
            ByteReader header(bytes, 12);
            if (width > 256 || height > 120 || header.fixedString(4) != "IHDR" ||
                header.u32be() != width * 8 || header.u32be() != height * 8)
                throw FormatError("unexpected PNG dimensions");
            png = decodePng(bytes);
        } catch (const std::runtime_error& e) {
            log::warn("Ignoring match art {}: {}", name, e.what());
            continue;
        }
        return uploadTexture({png.width, png.height, std::move(png.rgba)}, wrap);
    }
    return 0;
}

void MatchScene::Impl::loadEnhancedArt() {
    artRoots[1] = platform::bundledDir("ui");
    try {
        artRoots[0] = platform::userDirs("fifa99-native").data / "ui";
    } catch (const std::runtime_error& e) {
        log::warn("No personal match art directory: {}", e.what());
    }
    for (char suffix = 'a'; suffix <= 'm'; ++suffix) {
        const auto tag = std::format("add{}", suffix);
        if (auto id = loadArt("STADIUM/" + tag, 128, 16, render::Wrap::Repeat)) hdBoards.emplace(tag, id);
    }
    hdClock = loadArt("HUD/CLOCK", 81, 23);
    hdFont = loadArt("HUD/TRIP8B", font.atlas.width, font.atlas.height);
    if (friendlyPanel) hdBadge = loadArt("HUD/FRND", 52, 66);
    // MISC16's five targets share one bitmap, as do the two non-indexed radar dots.
    const auto target = loadArt("HUD/TGT0", 64, 64);
    const auto dot = loadArt("HUD/RPL0", 8, 8);
    hdRadarDot = radarDot;
    for (std::size_t t = 0; t < radarDot.size(); ++t) {
        auto src = misc.find(std::format("rpl{}", t));
        if (dot && src != misc.end() && src->second == radarDot[t]) hdRadarDot[t] = dot; // keep recoloured dots
    }
    for (const std::string tag : {"rpit", "rsp0", "rsp1", "rbal", "al00", "al01", "aul0", "aul1", "spt3", "spb0",
                                  "sa00", "sb00", "tgt0", "tgt1", "tgt2", "tgt3", "tgt4"}) {
        auto src = misc.find(tag);
        if (src == misc.end()) continue;
        const auto size = miscSize.at(tag);
        const auto id = tag.starts_with("tgt") ? target : loadArt("HUD/" + tag, unsigned(size.x), unsigned(size.y));
        hdHud.emplace(tag, id ? id : src->second);
    }
}

void MatchScene::Impl::loadHud() {
    font = FfnFont::parse(data.file("DATA/FE/TRIP8B.FFN")); // popup font slot 0 (0x57EB78)
    fontTex = texture(toImage(font.atlas), render::Wrap::Clamp, "fe/trip8b");
    auto strings = FclgStrings::parse(data.file("DATA/CMN/FE/FCENG.BIN"));
    for (int h = 0; h < 2; ++h) halfLabel[h] = std::size_t(0x309 + h) < strings.strings.size() ? strings.strings[std::size_t(0x309 + h)] : "";
    // Radar team dots rpl0/rpl1 recoloured to the jersey colour ramp (Radar_load 0x4173B0, 0x413724).
    FshFile m16 = FshFile::parse(data.file("DATA/BE/MISC16.FSH"));
    for (int t = 0; t < 2; ++t) {
        auto dot = std::ranges::find_if(m16.entries, [&](const FshEntry& e) { return trimTag(e.tag) == std::format("rpl{}", t); });
        if (dot == m16.entries.end() || !dot->bitmap) continue;
        if (dot->bitmap->indices.empty()) {
            radarDot[std::size_t(t)] = misc.at(trimTag(dot->tag));
            continue;
        }
        Image img = toImage(*dot->bitmap);
        for (std::size_t i = 0; i < dot->bitmap->indices.size(); ++i) {
            std::uint8_t ix = dot->bitmap->indices[i];
            if (img.rgba[i * 4 + 3] == 0) continue;
            auto c = kits->rampColour(teamKits[std::size_t(t)].col[2], ix & 15);
            std::copy(c.begin(), c.begin() + 3, img.rgba.begin() + std::ptrdiff_t(i * 4));
        }
        radarDot[std::size_t(t)] = texture(img, render::Wrap::Clamp, std::format("radar:dot{}:{}", t, teamKits[std::size_t(t)].col[2]));
    }
}

// `sharp`: the shi.xxx pages of lit frames, magnified 4x (upscale4x). Team-mates share most pages (skin, shorts,
// socks, boots), so a page is magnified and uploaded once per content.
const std::map<std::string, TextureId>& MatchScene::Impl::texturesFor(KitKind kind, int team, const Kit& kit, const Look& look, bool sharp) {
    std::string key = std::format("{}:{}:{}:{}:{}:{}:{}:{}:{}:{}", int(kind), team, kit.file, kit.col[2], kit.col[5], look.skin, look.hairColour,
                                  look.hairStyle, look.facialHair * 16 + look.face, look.number);
    auto it = playerTex[sharp].find(key);
    if (it != playerTex[sharp].end()) return it->second;
    std::map<std::string, TextureId> out;
    for (auto& [tag, img] : kits->build(kind, kit, look)) {
        if (!playerTags[sharp].contains(tag)) continue;
        std::uint64_t hash = 0xcbf29ce484222325ull ^ (std::uint64_t(img.height) << 32) ^ img.width;
        for (std::uint8_t b : img.rgba) hash = (hash ^ b) * 0x100000001b3ull;
        auto& page = playerPages[sharp][hash];
        if (!page) page = sharp ? uploadTexture(upscale4x(img), render::Wrap::Repeat) : uploadTexture(img, render::Wrap::Repeat);
        out[tag] = page;
    }
    return playerTex[sharp].emplace(key, std::move(out)).first->second;
}

// Skin-tone variant of the .lm colours (Lm_convertColours 0x40DF3C), 4 directions per corner; the same for every
// node of this LOD and skin, so computed once.
const std::vector<std::array<std::uint32_t, 4>>& MatchScene::Impl::lodLight(int l, int skin) {
    PlayerLod& lod = lods[std::size_t(l)];
    auto [lit, fresh] = lod.light.try_emplace(skin);
    std::vector<std::array<std::uint32_t, 4>>& light = lit->second;
    if (fresh) {
        light.resize(lod.model.cornerCount());
        // Player_loadModels 0x4163B5..D6, 0x416514..53C: night, rain and sleet use the brighter value curve.
        const int gamma = night || setup.pitch == Pitch::R || setup.pitch == Pitch::S ? 205 : 235;
        std::unordered_map<std::uint32_t, std::uint32_t> memo; // adjustLm rebuilds its curve tables per call; colours repeat
        for (std::size_t c = 0; c < light.size(); ++c)
            for (std::size_t s = 0; s < 4; ++s) {
                const auto& in = lod.lm[c * 4 + s];
                const std::uint32_t key = render::packRgba(in[0], in[1], in[2], in[3]);
                auto [m, add] = memo.try_emplace(key);
                if (add) {
                    auto v = adjustLm(in, skinCurves[std::size_t(skin)], gamma);
                    m->second = render::packRgba(v[0], v[1], v[2]);
                }
                light[c][s] = m->second;
            }
    }
    return light;
}

const std::vector<std::pair<std::uint32_t, MeshId>>& MatchScene::Impl::lodNode(int l, int skin, std::size_t node) {
    PlayerLod& lod = lods[std::size_t(l)];
    auto& perSkin = lod.meshes[skin];
    auto it = perSkin.find(node);
    if (it != perSkin.end()) return it->second;
    std::vector<std::pair<std::uint32_t, MeshId>> out;
    for (auto& p : buildSkinnedParts(lod.model, lod.rig, [&](std::size_t n) { return n == node; }, {}, lodLight(l, skin)))
        out.emplace_back(p.material, uploadMesh(p.mesh));
    return perSkin.emplace(node, std::move(out)).first->second;
}

// Lit frames: the shi.xxx nodes of one player (partsFor) as one rounded surface, welded where the nodes meet.
const std::vector<std::pair<std::uint32_t, MeshId>>& MatchScene::Impl::roundBody(int skin, int group, bool gk) {
    PlayerLod& lod = lods[3];
    auto [it, fresh] = lod.round.try_emplace(skin * 8 + group * 2 + int(gk));
    if (!fresh) return it->second;
    const std::vector<std::size_t>& nodes = partsFor(3, group, gk);
    auto parts = buildSkinnedParts(lod.model, lod.rig, [&](std::size_t n) { return std::ranges::find(nodes, n) != nodes.end(); }, {}, lodLight(3, skin));
    refineSkinnedParts(parts, roundPose, kRoundLevels);
    for (auto& p : parts) it->second.emplace_back(p.material, uploadMesh(p.mesh));
    return it->second;
}

MatchScene::Impl::Dress MatchScene::Impl::dressOf(const PlayerView& p, int slot) const {
    const bool gk = p.role == Role::Goalkeeper, refe = p.role == Role::Referee || p.role == Role::Linesman;
    const int team = p.team & 1;
    Dress d{refe ? KitKind::Referee : gk ? KitKind::Goalkeeper : KitKind::Outfield, team,
            refe ? &refKit : gk ? &gkKits[std::size_t(team)] : &teamKits[std::size_t(team)],
            refe ? refLook : looks[std::size_t(team)][std::size_t(std::clamp(slot % 11, 0, 10))]};
    if (!refe && p.shirtNumber) d.look.number = p.shirtNumber;
    if (p.skinTone >= 0) d.look.skin = p.skinTone & 3;
    return d;
}

// Parts (Player_selectParts 0x416D54): torso, hair group variant, hands.
const std::vector<std::size_t>& MatchScene::Impl::partsFor(int lod, int group, bool gk) {
    auto [it, fresh] = partNodes.try_emplace(lod * 8 + group * 2 + int(gk));
    std::vector<std::size_t>& nodes = it->second;
    if (!fresh) return nodes;
    const PlayerLod& L = lods[std::size_t(lod)];
    auto want = [&](std::string_view name) {
        auto f = L.nodes.find(std::string(name.substr(0, 19))); // PCMD names are cut at 19 characters
        if (f != L.nodes.end()) nodes.push_back(f->second);
    };
    if (lod == 0) want("obj");
    else {
        want("torso");
        static constexpr std::array<std::array<const char*, 3>, 4> kHair = {
            {{"shaved", "hair", "hair"}, {"long", "long", "hair"}, {"hair", "hair", "hair"}, {"dread", "dread", "hair"}}}; // 0x4158B8
        int col = lod == 3 ? 0 : lod == 2 ? 1 : 2;
        want(kHair[std::size_t(group)][std::size_t(col)]);
        if (gk) want(lod == 1 ? "gk_closed_right_hand" : "gk_open_right_hand"), want(lod == 1 ? "gk_closed_left_hand" : "gk_open_left_hand");
        else want("closed_right_hand"), want("closed_left_hand");
    }
    return nodes;
}

// ------------------------------------------------------------------------------------------- frame

// Projected pixel height of a 448 render-unit (112 gu) object at the player (Proj_screenHeight 0x40B0EC).
float MatchScene::Impl::lodMetric(const PlayerView& p, const render::Camera& cam, float focal) const {
    glm::vec4 v = cam.view() * glm::vec4(p.pos.x, 56, p.pos.z, 1);
    return v.z > 1 ? 112.0f * focal / v.z : 0;
}

void MatchScene::Impl::drawPlayer(const PlayerView& p, int slot, int lod, float metric, int card) {
    if (!p.visible || (!p.hasPose && p.clip >= simClips.size())) return;
    ExePose own;
    const ExePose* pose = &own;
    if (p.hasPose) pose = &p.pose[lod == 0 ? 1 : 0]; // 0x416FBC: LOD 0 draws the newest clip only
    else {
        const sim::AnimClip& c = simClips[p.clip];
        const std::int32_t dur = (std::int32_t(c.keyCount) - 1) << (9 + (c.flags & 1));
        std::int32_t t = std::int32_t(std::lround(p.clipTime * 256.0f));
        if (dur > 0) t = (t % dur + dur) % dur; // looped playback
        own = toExePose(clipPose(basePoseScratch, c, t, p.mirror, std::int32_t(std::lround(p.facing)), p.bodyScale));
    }
    auto pal = exePalette(*pose);
    if (p.role == Role::Referee) scaleRefereeBody(pal); // 0x41287F -> 0x410040, table 0x57BA70
    pal[4] = pal[4] * glm::scale(glm::mat4(1.0f), glm::vec3(1.03f)); // Player_setHeadScale 0x416CA8
    const auto jointBase = std::uint32_t(joints.size());
    joints.insert(joints.end(), pal.begin(), pal.end());

    // The pose carries the placement yaw (Pose_sample turns slot 0 by the instance angle).
    glm::mat4 model = glm::translate(glm::mat4(1.0f), glm::vec3(p.pos.x, 0, p.pos.z)) * glm::scale(glm::mat4(1.0f), glm::vec3(kPlayerScale));
    if (litFrame) {
        // Limb capsule axes for the scene physics (PhysicsWorld::trackPlayer), in the joint's frame (model units, bones
        // run along +x): rig joint, both ends. Measured on the top model (hig.xxx); in Limb order.
        struct Bone {
            int joint;
            glm::vec3 a, b;
        };
        static constexpr std::array<Bone, std::size_t(Limb::Count)> kBones{{
            {4, {8, 2, 0}, {26, 2, 0}},        // head: the skull above the neck
            {2, {6, 12, 0}, {54, 12, 0}},      // chest: UpperTorso up to the neck
            {1, {-14, 14, 0}, {34, 14, 0}},    // hips: LowerTorso; the thigh tops fill in below
            {5, {0, -4, 0}, {80, -4, 0}},      // shoulder to elbow
            {6, {0, -4, 0}, {116, -2, 8}},     // elbow to the hand
            {7, {0, -4, 0}, {80, -4, 0}},
            {8, {0, -4, 0}, {116, -2, -8}},
            {12, {0, -10, -3}, {115, -8, 0}},  // hip to knee
            {13, {0, -8, 0}, {112, -10, 0}},   // knee to ankle
            {14, {-6, -20, -8}, {56, 10, -8}}, // heel to toes, a capsule radius above the sole
            {9, {0, -10, 3}, {115, -8, 0}},
            {10, {0, -8, 0}, {112, -10, 0}},
            {11, {-6, -20, 8}, {56, 10, 8}},
        }};
        PlayerPose& limbs = limbPose[std::size_t(slot)];
        for (std::size_t l = 0; l < kBones.size(); ++l) {
            const glm::mat4 joint = model * pal[std::size_t(kBones[l].joint)];
            limbs[l] = {glm::vec3(joint * glm::vec4(kBones[l].a, 1)), glm::vec3(joint * glm::vec4(kBones[l].b, 1))};
        }
        limbShown[std::size_t(slot)] = true;
    }
    glm::mat4 prevModel(0.0f); // lit frames: last frame's placement and palette (motion vectors)
    if (litFrame) {
        const auto s = std::size_t(slot);
        const bool keep = keepHistory(lastSeen[s]);
        prevJoints.insert(prevJoints.end(), keep ? lastPal[s].begin() : pal.begin(), keep ? lastPal[s].end() : pal.end());
        prevModel = keep ? glm::translate(glm::mat4(1.0f), glm::vec3(lastPos[s].x, 0, lastPos[s].z)) * glm::scale(glm::mat4(1.0f), glm::vec3(kPlayerScale)) : model;
        lastPal[s] = pal, lastPos[s] = p.pos, lastSeen[s] = frameNo;
    }

    // Textures.
    const Dress dress = dressOf(p, slot);
    const bool gk = dress.kind == KitKind::Goalkeeper;
    const Look& look = dress.look;
    const bool round = litFrame && lod == 3; // the close-up body and its magnified pages
    const bool replaced = !refModelParts.empty() && dress.kind == KitKind::Referee; // docs/MODELS.md

    PlayerLod& L3 = lods[std::size_t(lod)];
    // .lm blend by heading (0x411918): two of the four light directions weighted by the sine table
    // (0x46DDB0 on the 1024-per-turn index, each weight >> 8 before Model_blendLights 0x40E0C8).
    float h = std::fmod(p.facing / 1024.0f + 1.0f, 1.0f);
    int a16 = int(std::lround((h - 0.25f) * 65536.0f + 0.5f));
    int a = ((a16 >> 6) + 0x22A) & 0x3FF, q = a >> 8, f = a & 0xFF;
    const sim::SinCos sc16 = sim::sinCos(f);
    const float wSin = float(sc16.s >> 8) / 256.0f, wCos = float(sc16.c >> 8) / 256.0f;
    glm::vec4 blend(0.0f);
    blend[3 - q] += wCos;
    blend[3 - ((q + 1) & 3)] += wSin;
    // Model_setTint 0x40E04C (0x411940..0x411983): RPARMS colour lerp at +0 by the pitch brightness under the player.
    const std::uint32_t tint = argbToRgba(rp.lerp(0x00, brightness(glm::vec2(p.pos.x, p.pos.z))));
    auto draw = [&](TextureId t, const std::vector<Material>& looksByMaterial, std::uint32_t mat, MeshId mesh) {
        Material m{t};
        m.alphaCutoff = kAlphaTest;
        if (litFrame) {
            const Material& style = looksByMaterial[mat];
            m.roughness = style.roughness, m.specular = style.specular, m.emissive = style.emissive, m.lit = style.lit;
        }
        render::DrawItem d{.mesh = mesh, .material = m, .model = model, .prevModel = prevModel, .jointOffset = jointBase};
        // The .lm prelight is the 1998 lighting, baked for four headings: lit frames light the bare texture.
        if (!litFrame) d.lightBlend = blend, d.tint = tint | 0xFF000000u; // never 0 (0 = no tint)
        d.shadow = shadowCount ? render::DrawItem::kCastShadow : 0;
        draws.push_back(d);
    };
    if (replaced)
        for (auto [mat, mesh] : refModelParts) draw(refModelTex[mat], refModelLook, mat, mesh);
    else {
        const std::array<int, 10> texKey{int(dress.kind), dress.team,     dress.kit->file, dress.kit->col[2],  dress.kit->col[5],
                                         look.skin,       look.hairColour, look.hairStyle,  look.facialHair * 16 + look.face, look.number};
        auto& cached = slotTex[round][std::size_t(slot)];
        if (!cached.second || cached.first != texKey) cached = {texKey, &texturesFor(dress.kind, dress.team, *dress.kit, look, round)};
        const auto& tex = *cached.second;
        auto pcmd = [&](std::uint32_t mat, MeshId mesh) {
            const PcmdMaterial& pm = L3.model.materials[mat];
            auto it = tex.find(trimTag(pm.texture));
            draw(pm.type == 0 ? dark : it != tex.end() ? it->second : white, playerLook[std::size_t(lod)], mat, mesh);
        };
        if (round)
            for (auto [mat, mesh] : roundBody(look.skin, hairGroup(look.hairStyle), gk)) pcmd(mat, mesh);
        else
            for (std::size_t n : partsFor(lod, hairGroup(look.hairStyle), gk))
                for (auto [mat, mesh] : lodNode(lod, look.skin, n)) pcmd(mat, mesh);
    }
    // Referee card (0x411824 -> 0x417C14 -> 0x41858C): when the clip's hand shape is 4 (render +0x304 bits
    // 3..5, else bits 6..8) a flat quad x 0..30, y 10..50 moved by (98, 0, 8) (left) or (98, 0, -8) (right,
    // models 0x57C46C / 0x57C4B0 built by 0x417A40) rides the LLowArm / RLowArm matrix; colour 0xFFC80000
    // when 0x65E01C == 2, else 0xFFC8C800 (3D path; the software path converts the same bytes).
    if (p.role == Role::Referee && (((p.handFlags >> 3) & 7) == 4 || ((p.handFlags >> 6) & 7) == 4)) {
        const bool left = ((p.handFlags >> 3) & 7) == 4;
        const glm::mat4 arm = model * pal[left ? 6 : 8]; // rig joints LLowArm / RLowArm
        const float z = left ? 8.0f : -8.0f;
        auto at = [&](float x, float y) { return glm::vec3(arm * glm::vec4(98.0f + x, y, z, 1.0f)); };
        Material cm{white};
        cm.doubleSided = true;
        world.quad(cm, {at(0, 10), at(0, 50), at(30, 50), at(30, 10)}, {0, 0, 1, 1}, argbToRgba(card == 2 ? 0xFFC80000u : 0xFFC8C800u));
    }
    if (shadowCount) return; // enhanced: the visible mesh casts into the shadow maps instead of the planar shadows

    // Planar shadows per light (Player_drawShadow 0x415024), colour rparms +0x1C. Levels by the metric with
    // the detail-3 budgets (Lod_assignLevels 0x42596C, table 0x57D5D0: 23, 8, 6, 4, 3), players in metric order.
    static constexpr float sLo[5] = {0, 30, 50, 70, 120}, sHi[5] = {40, 60, 80, 130, 1000};
    static constexpr int sBudget[5] = {23, 8, 6, 4, 3};
    int& S = shadowState[std::size_t(slot)];
    while (S > 0 && metric < sLo[S]) --S;
    while (S < 4 && metric > sHi[S]) ++S;
    while (S > 0 && shadowUsed[std::size_t(S)] >= sBudget[S]) --S;
    ++shadowUsed[std::size_t(S)];
    std::uint32_t sc = rp.u32(0x1C);
    if ((sc >> 24) == 0) return;
    Material sm{white, render::Blend::Alpha};
    sm.doubleSided = true;
    sm.lit = false; // planar shadow decals
    if (S <= 1) {
        // Level 0 (Shadow_drawQuad 0x414EF8): the upright world-aligned rectangle x +-80, y -10..600 (render
        // units) sheared onto the ground by the light (Shadow_buildProjMatrix 0x4147F0), texture lshd, white.
        // Level 1 (Shadow_drawFeet 0x414958): the rectangle x +-60, y 300..560 with mshd, then flat triangles
        // (bottom right, bottom left, centre) (bottom right, centre, RFoot) (bottom left, LFoot, centre); the
        // centre averages the four. When the lines bottom left - LFoot and bottom right - RFoot meet inside
        // the four points' bounds (and neither foot lies in the other's triangle), the feet swap, for the
        // remaining lights too (the feet block is shared).
        const float hw = S == 0 ? 20.0f : 15.0f, y0 = S == 0 ? -2.5f : 75.0f, y1 = S == 0 ? 150.0f : 140.0f;
        const std::string tag = S == 0 ? "lshd" : "mshd";
        Material qm{misc.at(tag), render::Blend::Alpha};
        qm.doubleSided = true;
        qm.lit = false;
        const glm::vec2 sz = miscSize.at(tag);
        const glm::vec4 uv{0.5f / sz.x, 0.5f / sz.y, (sz.x - 0.5f) / sz.x, (sz.y - 0.5f) / sz.y}; // shape record 0x41F4A0
        std::array<glm::vec2, 2> feet{}; // xz, LFoot (0x57C0FC) and RFoot (0x57C100) of the pose (0x415149..0x4151E5)
        if (S == 1)
            for (std::size_t f = 0; f < 2; ++f) {
                const auto it = L3.nodes.find(f ? "rfoot" : "lfoot");
                const glm::vec4 w = it == L3.nodes.end() ? glm::vec4(p.pos, 1) : model * pal[it->second] * glm::vec4(0, 0, 0, 1);
                feet[f] = {w.x, w.z};
            }
        const std::uint32_t flat = argbToRgba(sc);
        for (const Light& l : lights) {
            const glm::mat4 sh = shadowMatrix(p.pos, l, 0.4f);
            auto at = [&](float x, float y) { return glm::vec3(sh * glm::vec4(p.pos.x + x, y, p.pos.z, 1)); };
            const glm::vec3 v0 = at(hw, y1), v1 = at(-hw, y1), v2 = at(-hw, y0), v3 = at(hw, y0);
            world.quad(qm, {v0, v3, v2, v1}, uv, 0xFFFFFFFFu); // corners 0..3 take the record's uv corners
            if (S == 0) continue;
            const glm::vec2 a(v2.x, v2.z), b(v3.x, v3.z);
            auto side = [](glm::vec2 p0, glm::vec2 p1, glm::vec2 q) { return (p1.x - p0.x) * (q.y - p0.y) - (p1.y - p0.y) * (q.x - p0.x); };
            auto inTri = [&](glm::vec2 t0, glm::vec2 t1, glm::vec2 t2, glm::vec2 q) { // 0x41534c
                const float d0 = side(t0, t1, q), d1 = side(t1, t2, q), d2 = side(t2, t0, q);
                return (d0 >= 0 && d1 >= 0 && d2 >= 0) || (d0 <= 0 && d1 <= 0 && d2 <= 0);
            };
            glm::vec2& f0 = feet[0];
            glm::vec2& f1 = feet[1];
            if (!inTri(a, b, f1, f0) && !inTri(a, b, f0, f1)) {
                // 0x415668: intersection of the lines a-f0 and b-f1 (slope form), then 0x4156B8 / 0x415728 bounds.
                const float mB = (f1.y - b.y) / (f1.x - b.x), mA = (f0.y - a.y) / (f0.x - a.x);
                const float cB = f1.y - f1.x * mB, cA = a.y - a.x * mA;
                const float xx = (cA - cB) / (mB - mA), xz = cA + mA * xx;
                const float lo[2] = {std::min({a.x, b.x, f0.x, f1.x}), std::min({a.y, b.y, f0.y, f1.y})};
                const float hi[2] = {std::max({a.x, b.x, f0.x, f1.x}), std::max({a.y, b.y, f0.y, f1.y})};
                if (xx >= lo[0] && xx <= hi[0] && xz >= lo[1] && xz <= hi[1]) std::swap(f0, f1);
            }
            const glm::vec2 c = (a + b + f0 + f1) * 0.25f;
            const float y = v2.y;
            auto P = [&](glm::vec2 q) { return glm::vec3(q.x, y, q.y); };
            auto tri = [&](glm::vec2 t0, glm::vec2 t1, glm::vec2 t2) { world.quad(sm, {P(t0), P(t1), P(t2), P(t2)}, {0, 0, 1, 1}, flat); };
            tri(b, a, c);
            tri(b, c, f1);
            tri(a, f0, c);
        }
        return;
    }
    const auto& body = S >= 3 ? shhigBody : shmedParts;
    for (const Light& l : lights) {
        glm::mat4 sh = shadowMatrix(p.pos, l, 0.4f) * model;
        auto add = [&](const std::vector<std::pair<std::uint32_t, MeshId>>& ps) {
            for (auto [mat, mesh] : ps) {
                render::DrawItem d{.mesh = mesh, .material = sm, .model = sh, .jointOffset = jointBase};
                draws.push_back(d);
            }
        };
        add(body);
        if (S == 4) add(shhigArms);
    }
}

void MatchScene::Impl::drawBall(const BallView& b, const render::Camera& cam, int camYaw16) {
    if (!b.visible) return;
    auto [right, up] = cam.axes();
    float dist4 = glm::length(b.pos - cam.eye) * 4.0f; // FUN_0040265C in render units
    float rr = dist4 > 10000 ? 44.0f : dist4 > 7000 ? 40.0f : 36.0f;
    float half = (rr - 4) / 4.0f, lift = rr / 4.0f;
    // Frame (0x468370): oct from ball heading vs camera yaw, mirror flag 0x80 in octants 1/5.
    int oct = ((int(b.heading) + (camYaw16 >> 6) + 0x40) & 0x3FF) >> 7;
    std::uint8_t fr = exe::kBallFrame[std::clamp(b.rollPhase, 0, 3)][oct];
    glm::vec4 uv = (fr & 0x80) ? glm::vec4{1, 0, 0, 1} : glm::vec4{0, 0, 1, 1};
    std::uint32_t col = argbToRgba(rp.lerp(0x24, brightness({b.pos.x, b.pos.z})));
    if (litFrame) {
        // 3D ball, sized like the 1998 sprite (which grows with distance to stay readable); oriented by its Jolt body:
        // rolling on the turf, spin kept in flight and changed by contacts, still in a keeper's hands.
        const float radius = half * 0.75f;
        const glm::vec3 c = b.pos + glm::vec3(0, radius, 0);
        const bool keep = keepHistory(lastBallSeen) && !clothJump;
        const glm::mat4 spin = physics ? glm::mat4_cast(physics->ballRotation()) : glm::mat4(1.0f);
        Material bm{ballPanels};
        bm.roughness = ballLook.roughness, bm.specular = ballLook.specular, bm.emissive = ballLook.emissive, bm.lit = ballLook.lit;
        bm.receiveShadow = true;
        render::DrawItem d{.mesh = ball3d, .material = bm, .model = glm::scale(glm::translate(glm::mat4(1.0f), c), glm::vec3(radius)) * spin};
        d.prevModel = keep ? lastBallModel : d.model;
        d.shadow = render::DrawItem::kCastShadow;
        lastBallSeen = frameNo, lastBallModel = d.model;
        draws.push_back(d);
        return;
    }
    if (shadowCount) { // enhanced: an invisible sphere casts a real shadow (follows the ball's height and the lights)
        Material sm{white};
        const glm::vec3 c = b.pos + glm::vec3(0, lift, 0);
        render::DrawItem d{.mesh = ballSphere, .material = sm, .model = glm::scale(glm::translate(glm::mat4(1.0f), c), glm::vec3(half * 0.8f))};
        d.shadow = render::DrawItem::kCastShadow | render::DrawItem::kShadowOnly;
        draws.push_back(d);
    } else {
        // Shadow first (FUN_00402948): ground square from the first light, texture bsha, colour +0x40.
        const Light& l = lights.front();
        glm::vec3 c = b.pos;
        if (b.pos.y != 0) {
            float k = -b.pos.y / (b.pos.y - l.pos.y);
            c = b.pos + (b.pos - l.pos) * k;
        }
        c.y = 0.5f;
        Material shm{misc.at("bsha"), render::Blend::Alpha};
        shm.doubleSided = true;
        shm.lit = false; // planar shadow decal
        world.quad(shm, {c + glm::vec3(-half, 0, half), c + glm::vec3(-half, 0, -half), c + glm::vec3(half, 0, -half), c + glm::vec3(half, 0, half)},
                   {0, 0, 1, 1}, argbToRgba(rp.u32(0x40)));
    }
    Material bm{ball[fr & 0x0F], render::Blend::Alpha};
    bm.alphaCutoff = kAlphaTest;
    bm.doubleSided = true;
    world.billboard(bm, b.pos + glm::vec3(0, lift, 0), {half, half}, right, up, uv, col);
}

void MatchScene::Impl::setupPhysics() {
    physics = std::make_unique<PhysicsWorld>();
    for (const glm::mat4& xf : goalXf) physics->addGoal(netShape, xf);
    for (const glm::vec3& b : flagBase) physics->addCornerFlag(flagShape, b);
    // Light air on a dry day, stronger with rain (R) and snow (S); along the pitch's width, slightly skewed.
    const float wind = setup.pitch == Pitch::R ? 5.5f : setup.pitch == Pitch::S ? 3.5f : 2.5f;
    physics->setWind(glm::normalize(glm::vec3(0.8f, 0, 0.6f)) * wind);
    physicsReset = true;
    clothChunks.assign(physics->cloths().size(), {});
    clothLast.assign(physics->cloths().size(), {});
    for (std::size_t ci = 0; ci < physics->cloths().size(); ++ci) {
        const ClothMesh& cm = physics->cloths()[ci].rest;
        const std::uint32_t rgba = ci < clothLooks.size() ? clothLooks[ci].rgba : 0xFFFFFFFFu;
        std::vector<int> local(cm.pos.size(), -1);
        render::MeshData md;
        ClothChunk chunk;
        auto flush = [&] {
            if (md.indices.empty()) return;
            chunk.mesh = uploadMesh(md);
            for (std::uint32_t v : chunk.verts) local[v] = -1;
            clothChunks[ci].push_back(std::move(chunk));
            md = {}, chunk = {};
        };
        for (std::size_t t = 0; t + 2 < cm.tris.size(); t += 3) {
            int fresh = 0;
            for (std::size_t k = 0; k < 3; ++k) fresh += local[cm.tris[t + k]] < 0;
            if (chunk.verts.size() + std::size_t(fresh) > 256) flush();
            for (std::size_t k = 0; k < 3; ++k) {
                const std::uint32_t v = cm.tris[t + k];
                if (local[v] < 0) {
                    local[v] = int(chunk.verts.size());
                    chunk.verts.push_back(v);
                    md.vertices.push_back({.uv = cm.uv[v], .rgba = rgba});
                    render::SkinVertex sv;
                    sv.weight = {1, 0, 0};
                    sv.joints = std::uint32_t(local[v]);
                    sv.normal[0] = {0, 1, 0}; // the joint turns +y onto the cloth normal
                    md.skin.push_back(sv);
                }
                md.indices.push_back(std::uint32_t(local[v]));
            }
        }
        flush();
    }
}

void MatchScene::Impl::stepPhysics(const MatchSnapshot& s) {
    // Replay can run backwards: the bodies follow the reversed targets, but Jolt always steps
    // forward. Only a seek needs a new settled net, not every sample during rewind.
    const float elapsed = float(std::abs(s.effectsSeconds - physicsTime));
    const bool reset = physicsReset;
    clothJump = reset;
    if (!reset && elapsed == 0) return;
    const float dt = reset ? 0 : physics->stepTime(elapsed);
    for (std::size_t i = 0; i < limbPose.size(); ++i) physics->trackPlayer(i, limbShown[i] ? &limbPose[i] : nullptr, dt, reset);
    if (s.ball.visible) {
        float yaw = 0, best = 1e30f; // the holder: the goalkeeper nearest the ball
        for (const PlayerView& p : s.players)
            if (const float d = glm::length(glm::vec2(p.pos.x - s.ball.pos.x, p.pos.z - s.ball.pos.z)); p.visible && p.role == Role::Goalkeeper && d < best)
                best = d, yaw = p.facing * (2 * std::numbers::pi_v<float> / 1024);
        // The simulation's ball is 5 units, the drawn one kBallRadius: its spin scaled so a rolling ball's skin keeps
        // pace with the ground.
        const glm::vec3 spin = s.ball.spin * ((rewinding ? -5.0f : 5.0f) / PhysicsWorld::kBallRadius);
        physics->trackBall(s.ball.pos + glm::vec3(0, PhysicsWorld::kBallRadius, 0), s.ball.held, yaw, dt, reset, s.ball.spun ? &spin : nullptr);
    }
    physics->setClock(float(s.effectsSeconds));
    if (reset) physics->reset(90); // 1.5 s: the nets sag and the flags fall into the wind
    else physics->step(elapsed);
    physicsTime = s.effectsSeconds, physicsReset = false;
}

void MatchScene::Impl::drawCloth() {
    const bool keep = keepHistory(clothSeen) && !clothJump;
    clothSeen = frameNo;
    std::array<glm::mat4, 4> lean;
    for (std::size_t f = 0; f < lean.size(); ++f) lean[f] = physics->flagPole(f);
    for (const auto& [index, f] : poleStatics) {
        render::DrawItem d = statics[index];
        d.prevModel = (keep ? poleLast[f] : lean[f]) * d.model;
        d.model = lean[f] * d.model;
        d.shadow = render::DrawItem::kCastShadow;
        draws.push_back(d);
    }
    poleLast = lean;
    for (std::size_t ci = 0; ci < physics->cloths().size() && ci < clothLooks.size(); ++ci) {
        const PhysicsWorld::Cloth& c = physics->cloths()[ci];
        const ClothLook& look = clothLooks[ci];
        Material m = statics[look.staticIndex].material; // the replaced part as the rig styled it
        m.texture = look.texture;
        // The net texture is all translucent (alpha 17..102): blended as in 1998, its faint holes cut away so the
        // strands alone cast (shadow maps and RT shadows alpha-test against the cutoff). Flags are opaque: G-buffer.
        m.blend = look.repeat ? render::Blend::Alpha : render::Blend::Opaque;
        m.alphaCutoff = look.repeat ? 64.0f / 255.0f * float(look.rgba >> 24) / 255.0f : kAlphaTest; // test runs on texture * vertex alpha
        m.doubleSided = true;
        m.receiveShadow = true;
        clothJoint.resize(c.pos.size());
        for (std::size_t v = 0; v < c.pos.size(); ++v) {
            const glm::vec3 n = c.normal[v];
            const glm::vec3 t = glm::normalize(glm::cross(n, std::abs(n.y) < 0.9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0)));
            clothJoint[v] = glm::mat4(glm::vec4(t, 0), glm::vec4(n, 0), glm::vec4(glm::cross(t, n), 0), glm::vec4(c.pos[v], 1));
        }
        std::vector<glm::mat4>& last = clothLast[ci];
        const std::vector<glm::mat4>& prev = keep && last.size() == clothJoint.size() ? last : clothJoint;
        for (const ClothChunk& ch : clothChunks[ci]) {
            render::DrawItem d{.mesh = ch.mesh, .material = m, .jointOffset = std::uint32_t(joints.size())};
            d.shadow = shadowCount ? render::DrawItem::kCastShadow : 0;
            for (std::uint32_t v : ch.verts) joints.push_back(clothJoint[v]), prevJoints.push_back(prev[v]);
            draws.push_back(d);
        }
        last = clothJoint;
    }
}

void MatchScene::Impl::drawLines(const render::Camera& cam, float focal) {
    // Lines (FUN_004097E0, PitchLines_drawSegment3D 0x409ACC): screen-space quads per segment, half-width
    // hw = focal * f / z px with f = c + (1 - c) |sin theta|, c = camY(render) / z(game) (the exe's unit mix),
    // theta the on-screen angle; both below 0.6 px -> 0.6 and colour rparms +0x6C with alpha halved, else each
    // at least 0.6 px in the full colour. Widened in x when the segment runs more up the screen than across,
    // else in y. Built here in view space (a pixel at depth z is z / focal units) at y = 0 over the depth-less pitch.
    const std::uint32_t c = rp.u32(0x6C);
    const std::uint32_t full = argbToRgba(c), thin = argbToRgba((c & 0x00FFFFFFu) | ((c >> 25) << 24));
    Material m{white, render::Blend::Alpha};
    m.doubleSided = true;
    m.receiveShadow = true;
    const glm::mat4 view = cam.view(), inv = glm::inverse(view);
    const float camY = cam.eye.y * 4.0f, nearZ = 0.25f; // near plane 1 render unit
    for (std::size_t run = 0; run < lineRuns.size(); ++run) {
        const auto [a, z] = lineRuns[run];
        for (int i = a; i < z; ++i) {
            glm::vec3 A = glm::vec3(view * glm::vec4(linePts[std::size_t(i)], 1)), B = glm::vec3(view * glm::vec4(linePts[std::size_t(i + 1)], 1));
            if (A.z <= nearZ && B.z <= nearZ) continue;
            if (run >= 7 && std::max(A.z, B.z) <= 100.0f) continue; // straights (FUN_004093B8): one end beyond z 100
            if (A.z < nearZ) A += (B - A) * ((nearZ - A.z) / (B.z - A.z)); // near clip (0x409548 / 0x4093B8)
            if (B.z < nearZ) B += (A - B) * ((nearZ - B.z) / (A.z - B.z));
            const glm::vec2 sa = glm::vec2(A) * (focal / A.z), sb = glm::vec2(B) * (focal / B.z);
            if (std::max({std::abs(sa.x), std::abs(sa.y), std::abs(sb.x), std::abs(sb.y)}) > 3000.0f) continue; // 0xBB80000
            const glm::vec2 d = sb - sa;
            if (d.x == 0 && d.y == 0) continue;
            const float sinT = std::abs(d.y) / glm::length(d);
            auto halfWidth = [&](float zz) { const float cc = camY / zz; return focal * (cc + (1 - cc) * sinT) / zz; };
            float h0 = halfWidth(A.z), h1 = halfWidth(B.z);
            const bool minimal = h0 < 0.6f && h1 < 0.6f;
            h0 = std::max(h0, 0.6f), h1 = std::max(h1, 0.6f);
            const glm::vec3 axis = std::abs(d.y) > std::abs(d.x) ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0);
            const glm::vec3 o0 = axis * (h0 * A.z / focal), o1 = axis * (h1 * B.z / focal);
            auto w = [&](glm::vec3 v) { return glm::vec3(inv * glm::vec4(v, 1)); };
            world.quad(m, {w(A - o0), w(A + o0), w(B + o1), w(B - o1)}, {0, 0, 1, 1}, minimal ? thin : full);
        }
    }
}

void MatchScene::Impl::drawLinesEnhanced(const render::Camera& cam) {
    // Enhanced lines: world-space strips of the real 12 cm width (half-width 2.5 game units) on smooth curves,
    // with a 1 px feather each side for anti-aliasing. Where the line would be thinner than 1 px (1080p
    // reference) it is widened to that and its alpha scaled by the lost coverage, so distant lines fade
    // evenly instead of breaking up; segments are near-clipped instead of dropped (no screen-size culls).
    constexpr float kHalf = 2.5f, kRefHalfH = 540.0f;
    const std::uint32_t argb = rp.u32(0x6C);
    auto col = [&](float a) { return argbToRgba((argb & 0x00FFFFFFu) | (std::uint32_t(std::lround(float(argb >> 24) * std::clamp(a, 0.0f, 1.0f))) << 24)); };
    Material m{white, render::Blend::Alpha};
    m.doubleSided = true;
    m.receiveShadow = true;
    m.depthWrite =
        false; // ground layer: under the nets, and under the snow cover drawn after it (Material::depthWrite)
    if (litFrame)
        m.roughness = linesLook.roughness, m.specular = linesLook.specular, m.emissive = linesLook.emissive,
        m.lit = linesLook.lit;
    const render::RenderSettings& rs = r.settings();
    const float aspect = rs.aspect == render::Aspect::Widescreen ? std::max(viewAspect, 4.0f / 3.0f) : 4.0f / 3.0f;
    const glm::mat4 vp = cam.projection(aspect) * cam.view();
    const float nearW = cam.nearZ * 1.5f;
    auto clipW = [&](glm::vec3 q) { return (vp * glm::vec4(q, 1)).w; };
    auto px = [&](glm::vec3 q) {
        const glm::vec4 c = vp * glm::vec4(q, 1);
        return glm::vec2(c.x * aspect, c.y) * (kRefHalfH / c.w);
    };
    std::vector<glm::vec3> normals;
    for (const std::vector<glm::vec3>& pts : fineLines) {
        const std::size_t n = pts.size();
        const bool closed = glm::length(pts.front() - pts.back()) < 0.01f;
        auto perp = [&](std::size_t i) { // ground normal of segment i -> i + 1
            const glm::vec3 d = glm::normalize(pts[i + 1] - pts[i]);
            return glm::vec3(-d.z, 0, d.x);
        };
        normals.assign(n, {});
        for (std::size_t i = 0; i < n; ++i) {
            const bool hasPrev = i > 0 || closed, hasNext = i + 1 < n || closed;
            const glm::vec3 pp = hasPrev ? perp(i > 0 ? i - 1 : n - 2) : perp(i), pn = hasNext ? perp(i + 1 < n ? i : 0) : perp(i - 1);
            const glm::vec3 avg = glm::normalize(pp + pn);
            normals[i] = avg / std::max(glm::dot(avg, pn), 0.5f); // miter, capped at 2x for sharp corners
        }
        for (std::size_t i = 0; i + 1 < n; ++i) {
            glm::vec3 a = pts[i], b = pts[i + 1], na = normals[i], nb = normals[i + 1];
            const float wa = clipW(a), wb = clipW(b);
            if (wa < nearW && wb < nearW) continue;
            if (wa < nearW) { const float t = (nearW - wa) / (wb - wa); a += (b - a) * t, na += (nb - na) * t; }
            if (wb < nearW) { const float t = (nearW - wb) / (wa - wb); b += (a - b) * t, nb += (na - nb) * t; }
            struct Edge { glm::vec3 outL, inL, inR, outR; std::uint32_t c; };
            auto edge = [&](glm::vec3 q, glm::vec3 nq) {
                const float unitPx = std::max(glm::length(px(q + nq) - px(q)), 1e-4f); // pixels per unit along the normal
                const float pixel = 1.0f / unitPx, core = std::max(kHalf, 0.5f * pixel);
                return Edge{q - nq * (core + pixel), q - nq * core, q + nq * core, q + nq * (core + pixel), col(kHalf / core)};
            };
            const Edge A = edge(a, na), B = edge(b, nb);
            const std::uint32_t z = col(0);
            world.quad(m, {A.outL, A.inL, B.inL, B.outL}, {0, 0, 1, 1}, {z, A.c, B.c, z});
            world.quad(m, {A.inL, A.inR, B.inR, B.inL}, {0, 0, 1, 1}, {A.c, A.c, B.c, B.c});
            world.quad(m, {A.inR, A.outR, B.outR, B.inR}, {0, 0, 1, 1}, {A.c, z, z, B.c});
        }
    }
}

void MatchScene::Impl::drawText(const std::string& text, float x, float y, std::uint32_t rgba, float boxW) {
    auto glyph = [&](char ch) -> const FfnGlyph* {
        for (const auto& g : font.glyphs)
            if (g.code == std::uint8_t(ch)) return &g;
        return nullptr;
    };
    float w = 0;
    for (char ch : text)
        if (auto g = glyph(ch)) w += g->advance;
    if (boxW >= 0) x += std::floor((boxW - w) / 2); // centred in the layout box
    const float aw = font.atlas.width, ah = font.atlas.height;
    const TextureId atlas = litFrame && hdFont ? hdFont : fontTex;
    for (char ch : text) {
        const FfnGlyph* g = glyph(ch);
        if (!g) continue;
        ui.draw(atlas, {x + g->xOffset, y + g->yOffset, g->width, g->height},
                {g->x / aw, g->y / ah, (g->x + g->width) / aw, (g->y + g->height) / ah}, rgba);
        x += g->advance;
    }
}

void MatchScene::Impl::drawHud(const MatchSnapshot& s, const render::Camera& cam) {
    const HudView& hud = s.hud;
    const auto& sprites = litFrame ? hdHud : misc; // retain the original logical sizes and texel-centre UVs
    auto rect = [&](float x, float y, float w, float h, std::uint32_t argb) { ui.draw(white, {x, y, w, h}, {0, 0, 1, 1}, argbToRgba(argb)); };
    const std::uint32_t kWhite = argbToRgba(exe::kPopupTextColour[1]), kOlive = argbToRgba(exe::kPopupTextColour[6]);
    // Enhanced widescreen: the scoreboard and radar stay in their screen corners and follow the HUD scale.
    ui.setAnchor(render::SpriteBatch::Anchor::Left, {0, 0}, true);
    if (hud.scoreboard) { // PUCONSCR.LAY objects (HUD_drawScoreClock 0x4379FC)
        rect(81, 3, 230, 21, 0x80000000);
        if (litFrame && hdClock) ui.draw(hdClock, {0, 2, 81, 23});
        else {
            rect(0, 2, 81, 23, 0xFF000000);
            rect(1, 3, 79, 21, 0xFFA4A187);
            rect(37, 6, 1, 15, 0xFF3B3D2E);
            rect(1, 3, 78, 1, 0xFFD4D3C7), rect(1, 3, 1, 20, 0xFFD4D3C7);
            rect(2, 23, 78, 1, 0xFF3B3D2E), rect(79, 4, 1, 19, 0xFF3B3D2E);
        }
        int secs = int(hud.clockSeconds);
        // Popup texts print at the layout x/y (Popup_draw 0x42D3A5): the popup loader 0x42DF60 stores
        // xposition/yposition at obj+0x2C/+0x30 and zeroes obj+0x24 for `align`, discarding its value, so
        // the VIS align=1 of HALF/TIM1 has no effect and every text is left-aligned.
        // HUD_scoreClockText 0x4376DC: periods 0/1 print "%d" (0x56DEB8) of period + 1, extra time ET (1)/(2).
        drawText(hud.period >= 2 ? halfLabel[std::min(hud.period, 3) - 2] : std::to_string(hud.period + 1), 3, 6, kOlive);
        drawText(std::format("{:02}:{:02}", secs / 60, secs % 60), 39, 6, kOlive);
        auto name = [&](int t) { return hud.teamNames[std::size_t(t)].empty() ? names[std::size_t(t)] : hud.teamNames[std::size_t(t)]; };
        drawText(name(0), 84, 6, kWhite);
        drawText(std::to_string(hud.score[0]), 165, 6, kWhite);
        drawText(name(1), 201, 6, kWhite);
        drawText(std::to_string(hud.score[1]), 282, 6, kWhite);
    }
    if (friendlyPanel && hud.openingTick >= 0 && !hud.replay) {
        // 0x438174: +3 timer units per tick. Rise, uncover the names, hold, then reverse.
        const int tick = hud.openingTick;
        const auto cube = [](float x) { return x * x * x; };
        const auto offset = [&](int start, int end) {
            if (tick < start + 17) return cube(std::clamp(1.0f - (tick - start) * 0.06f, 0.0f, 1.0f));
            return cube(std::clamp((tick - end) * 0.06f, 0.0f, 1.0f));
        };
        const float y = 375 + std::round(105 * offset(0, 152));
        const float badgeX = tick < 17 ? float(tick * 3 * 52 / 50 - 52) : -float(std::max(0, tick - 152) * 3 * 52 / 50);
        ui.setAnchor(render::SpriteBatch::Anchor::Left, {0, 480}, true);
        ui.draw(litFrame && hdBadge ? hdBadge : friendlyBadge, {badgeX, 343, 52, 66});
        // 0x43812D / 0x438BC4: the DARK region slides behind the fixed flag column.
        ui.draw(friendlyPanel, {39, y, 330, 37}, {0, 0, 1, 37.f / 92});
        ui.draw(friendlyPanel, {39, y + 37, 52, 55}, {0, 37.f / 92, 52.f / 330, 1});
        const float shift = std::round(276 * offset(17, 135));
        if (shift < 276)
            ui.draw(friendlyPanel, {91, y + 37, 276 - shift, 50}, {(52 + shift) / 330, 37.f / 92, 328.f / 330, 87.f / 92});
    }
    ui.setAnchor(render::SpriteBatch::Anchor::Right, {640, 0}, true);
    // 0x4172F0(1) for this frame's player pass (markers), read before Radar_draw runs the countdown down.
    if (hud.cutEnds != cutEndsSeen) cutEndsSeen = hud.cutEnds, cutDelay = 2; // 0x4172D8
    const bool markersOn = hud.markers && !hud.cutScene && cutDelay == 0;
    // A redraw (transition 0x4051B4 shows the captured picture) runs no HUD pass, so it does not count down.
    if (cutDelay) cutDelay -= !redrawing;                  // Radar_draw 0x4177B4: count down, no radar this frame
    else if (hud.radar && !hud.cutScene && !hud.radarBlocked) { // Radar_draw 0x417720..0x4177A8
        const float W = 640, sx = 180.0f / dims.y, sy = 120.0f / dims.x;
        ui.draw(sprites.at("rpit"), {W - 193, 11, 180, 120});
        for (std::size_t i = 0; i < s.players.size(); ++i) {
            const PlayerView& p = s.players[i];
            if (!p.visible) continue;
            glm::vec2 at{W - 107 + p.pos.z * sx - 4, 67 + p.pos.x * sy - 4};
            for (int c = 0; c < 2; ++c)
                if (hud.controlled[std::size_t(c)] == int(i)) ui.draw(sprites.at(std::format("rsp{}", c)), {at.x, at.y, 8, 8});
            ui.draw((litFrame ? hdRadarDot : radarDot)[p.team & 1], {at.x, at.y, 8, 8});
        }
        if (s.ball.visible) ui.draw(sprites.at("rbal"), {W - 107 + s.ball.pos.z * sx - 4, 67 + s.ball.pos.x * sy - 4, 8, 8});
    }
    ui.setAnchor(render::SpriteBatch::Anchor::Center);
    // Ground sprites of Indicator_drawGroundMarker 0x412D34 (3D path) and the aim crosshair 0x4133D4: y = 0
    // over the depth-less pitch; corners v0..v3 take the texture's bottom-right, bottom-left, top-left and
    // top-right (0x42132C), given here as offsets (gu) of the quad's top-left, bottom-left, bottom-right,
    // top-right corners; uvs from the shape record (texel centres, 0x41F4A0).
    auto ground = [&](const std::string& tag, glm::vec3 p, const std::array<glm::vec2, 4>& o, std::uint32_t argb) {
        Material m{sprites.at(tag), render::Blend::Alpha};
        m.doubleSided = true;
        m.receiveShadow = true;
        m.lit = false; // HUD marker
        const glm::vec2 sz = miscSize.at(tag);
        auto at = [&](glm::vec2 d) { return glm::vec3(p.x + d.x, 0, p.z + d.y); };
        world.quad(m, {at(o[0]), at(o[1]), at(o[2]), at(o[3])}, {0.5f / sz.x, 0.5f / sz.y, (sz.x - 0.5f) / sz.x, (sz.y - 0.5f) / sz.y}, argbToRgba(argb));
    };
    // Blink: flips when more than 20 counts of the 100 Hz timer passed since the last flip (signed, 0x41307B).
    auto blink = [&](std::uint32_t& last, bool& on) {
        if (std::int32_t(hud.timer100 - last) > 20) last = hud.timer100, on = !on;
        return on;
    };
    if (markersOn) // DAT_0057BA64
        for (std::size_t i = 0; i < s.players.size(); ++i) {
            const PlayerView& P = s.players[i];
            if (!P.visible) continue;
            const int id = int(i);
            if (hud.indicators && id == hud.highlight) ground("spt3", P.pos, {{{0, 50}, {50, 0}, {0, -50}, {-50, 0}}}, 0xFFFFFFFFu); // flag 0x80
            if (P.ring && blink(ringBlinkTime[i], ringBlinkOn[i])) // flag 0x200
                ground("spb0", P.pos, {{{30, 30}, {30, -30}, {-30, -30}, {-30, 30}}}, 0xFFFFFFFFu);
            int ctrl = -1; // render flag low nibble (0x10 = none)
            for (int c = 0; c < 2; ++c)
                if (hud.controlled[std::size_t(c)] == id) ctrl = c;
            if (ctrl < 0 || (id == hud.keyPlayer && !blink(keyBlinkTime, keyBlinkOn))) continue; // flag 0x100 blinks
            // Tint 0x57BA4C[controller], each channel * shade / 100 (0x4130CF..0x41315F); sa00 under the ball holder.
            const std::uint32_t t = exe::kControllerTint[ctrl];
            auto ch = [&](int sh) { return (((t >> sh) & 255u) * P.markerShade / 100u) << sh; };
            ground(id == s.possessor ? "sa00" : "sb00", P.pos, {{{0, 40}, {40, 0}, {0, -40}, {-40, 0}}}, 0xFF000000u | ch(16) | ch(8) | ch(0));
        }
    // Set-piece target crosshair (0x4133D4, set-piece mode 3): tgt<controller of the taker>, skipped when a
    // corner is behind the near plane (view z < 1 render unit).
    if (s.aim.target && !hud.replay) { // 0x4133D4 checks only the replay flag 0x44D734
        const glm::vec3 p(float(s.aim.targetPos.x), 0, float(s.aim.targetPos.z));
        const std::array<glm::vec2, 4> o{{{-48, -48}, {48, -48}, {48, 48}, {-48, 48}}};
        if (std::ranges::all_of(o, [&](glm::vec2 d) { return (cam.view() * glm::vec4(p.x + d.x, 0, p.z + d.y, 1)).z >= 0.25f; }))
            ground(std::format("tgt{}", s.aim.targetSprite), p, o, 0xFFFFFFFFu);
    }
    // Off-screen arrows (Indicator_drawOffscreen 0x4131C8 from the HUD 0x403B68) for controlled players the cull test
    // 0x4124A3..0x412526 dropped (view z outside 44..65535 render units, feet at x or z >= 19200, or the box
    // 0x411EA8 outside the viewport 0x5B36FC..0x5B3708 = 0..640 x 0..480 of 0x41A854). 0x411EA8 takes the
    // projected player position 0x5B2B84 (the feet, 0x5B295C) and half extents fx * 400 / z, -fy * 500 / z
    // (0x57F448 / 0x57F44C, EBX = 0x190, ECX = 0x1F4 from 0x4124DB): the box is centred on the feet.
    // Enhanced widescreen (Hor+) uses the wider visible area 320 -+ 240 * aspect instead of 0..640.
    if (markersOn) { // 0x4131D1
        const render::RenderSettings& rs = r.settings();
        const float aspect = rs.mode == render::PresentMode::Enhanced && rs.aspect == render::Aspect::Widescreen ? std::max(viewAspect, 4.0f / 3.0f) : 4.0f / 3.0f;
        const float xMin = 320 - 240 * aspect, xMax = 320 + 240 * aspect;
        const float focal = 240.0f / std::tan(cam.verticalFovDeg * std::numbers::pi_v<float> / 360.0f);
        const glm::mat4 view = cam.view(), proj = cam.projection(aspect);
        auto screen = [&](glm::vec4 v) {
            const glm::vec4 c = proj * v;
            return glm::vec2(320 + c.x / c.w * 240 * aspect, (0.5f - c.y / c.w * 0.5f) * 480);
        };
        for (int c = 0; c < 2; ++c) {
            const int i = hud.controlled[std::size_t(c)];
            if (i < 0 || i >= int(s.players.size()) || !s.players[std::size_t(i)].visible) continue;
            const glm::vec3 p = s.players[std::size_t(i)].pos;
            const glm::vec4 v = view * glm::vec4(p, 1); // 0x5B295C: the player position, feet (y = 0 standing)
            bool drawn = v.z >= 11.0f && v.z <= 65535.0f / 4 && p.x < 4800 && p.z < 4800;
            if (drawn) {
                const glm::vec2 q = screen(v);
                const float rx = focal * 100 / v.z, ry = focal * 125 / v.z;
                drawn = q.x + rx >= xMin && q.x - rx <= xMax && q.y + ry >= 0 && q.y - ry <= 480;
            }
            if (drawn) continue;
            int h = 0, vt = 0, X = (640 - 32) >> 1, Y = 480 - 32;
            const int left = int(xMin), right = int(xMax);
            if (v.z <= 0) vt = 2; // behind the camera: bottom centre, pointing down
            else {
                const glm::vec2 q = screen(v);
                X = int(q.x), Y = int(q.y);
                if (Y < 0) Y = 0, vt = 1;
                else if (Y > 480) Y = 480 - 32, vt = 2;
                if (X < left) X = left, h = 1;
                else if (X > right) X = right - 32, h = 2;
                if (!h && !vt) continue;
            }
            const std::string tag = exe::kOffscreenShape[h][vt] ? std::format("aul{}", c) : std::format("al0{}", c);
            const int turn = exe::kOffscreenTurn[h][vt]; // clockwise quarter turns: screen corner k takes uv corner k - turn
            const glm::vec2 sz = miscSize.at(tag);
            const float u0 = 0.5f / sz.x, v0 = 0.5f / sz.y, u1 = (sz.x - 0.5f) / sz.x, v1 = (sz.y - 0.5f) / sz.y;
            const std::array<glm::vec2, 4> uv{{{u0, v0}, {u1, v0}, {u1, v1}, {u0, v1}}}; // TL, TR, BR, BL
            auto at = [&](int k) { return uv[std::size_t((k - turn) & 3)]; };
            const float x = float(X), y = float(Y);
            ui.quad(sprites.at(tag), {glm::vec2(x, y), {x + sz.x, y}, {x + sz.x, y + sz.y}, {x, y + sz.y}}, {at(0), at(1), at(2), at(3)},
                    {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu});
        }
    }
    // Shirt number above the ball holder (0x411B06, option Player Numbers 0x633015): shadow at +1,+1 in colour 5, then white.
    if (hud.numbers && s.possessor >= 0 && s.possessor < int(s.players.size())) {
        const PlayerView& p = s.players[std::size_t(s.possessor)];
        glm::vec4 v = cam.view() * glm::vec4(p.pos.x, 125, p.pos.z, 1);
        if (v.z > 1) {
            float aspect = 4.0f / 3.0f;
            glm::vec4 clip = cam.projection(aspect) * v;
            float x = (clip.x / clip.w * 0.5f + 0.5f) * 640, y = (0.5f - clip.y / clip.w * 0.5f) * 480;
            int number = p.shirtNumber ? p.shirtNumber : looks[p.team & 1][std::size_t(s.possessor % 11)].number;
            std::string t = std::to_string(number);
            drawText(t, x - 20 + 1, y + 1, kOlive, 40);
            drawText(t, x - 20, y, kWhite, 40);
        }
    }
}

// WEATHER.FSH shapes "0000".."0004" (0x4201B4 "3dwthr" in the D3D path): the flake of each depth layer.
void MatchScene::Impl::loadWeather() {
    FshFile f = FshFile::parse(data.file("DATA/BE/WEATHER.FSH"));
    for (const FshEntry& e : f.entries) {
        const std::string t = trimTag(e.tag);
        if (!e.bitmap || t.size() != 4 || t.compare(0, 3, "000") != 0 || t[3] < '0' || t[3] > '4') continue;
        const std::size_t L = std::size_t(t[3] - '0');
        const Image img = toImage(*e.bitmap);
        flakeTex[L] = texture(img, render::Wrap::Clamp, "be/weather:" + t);
        flakeSize[L] = {float(img.width), float(img.height)};
    }
    weatherFx.init(weather, {}); // 0x421F70 at match load (0x403541); the camera is taken from the first frame
    // Enhanced: the pitch mesh is the only opaque static drawn without depth writes (loadStadium).
    for (std::size_t i = 0; i < statics.size(); ++i)
        if (!statics[i].material.depthWrite && statics[i].material.blend == render::Blend::Opaque) pitchDraws.push_back(i);
    // Radial alpha sprites for the 3D weather: a ripple ring (rain) or a soft round flake (snow).
    auto radial = [&](auto alpha, const char* key) {
        Image img{64, 64, std::vector<std::uint8_t>(64 * 64 * 4, 255)};
        for (std::uint32_t y = 0; y < 64; ++y)
            for (std::uint32_t x = 0; x < 64; ++x)
                img.rgba[(y * 64 + x) * 4 + 3] = std::uint8_t(std::lround(255 * alpha(glm::length(glm::vec2(float(x) + 0.5f, float(y) + 0.5f) / 32.0f - 1.0f))));
        return texture(img, render::Wrap::Clamp, key);
    };
    if (weather == 2 || weather == 3) {
        rippleTex = radial([](float r) { const float d = (r - 0.8f) / 0.12f; return r < 1 ? std::exp(-d * d) : 0.0f; }, "weather3d:ripple");
        puddleTex = texture(WeatherPhysics::puddles(dims), render::Wrap::Clamp, "weather3d:puddles");
        // Water drops: clear in the middle, a darker refracting rim and a bright glint (u across, v along: 0 top).
        // halfWidth(v) gives the outline, 0..1 of the card's half-width.
        auto drop = [&](auto halfWidth, glm::vec2 glint, const char* key) {
            Image img{64, 64, std::vector<std::uint8_t>(64 * 64 * 4, 0)};
            for (std::uint32_t y = 0; y < 64; ++y)
                for (std::uint32_t x = 0; x < 64; ++x) {
                    const float u = (float(x) + 0.5f) / 32.0f - 1.0f, v = (float(y) + 0.5f) / 64.0f, w = halfWidth(v);
                    const float cover = glm::clamp((w - std::abs(u)) / 0.15f, 0.0f, 1.0f), rim = std::abs(u) / std::max(w, 0.05f);
                    const glm::vec2 g = (glm::vec2(u, v * 2 - 1) - glint) / 0.22f;
                    const float shine = std::exp(-glm::dot(g, g));
                    const glm::vec3 c = glm::mix(glm::mix(glm::vec3(235, 240, 245), glm::vec3(165, 180, 198), rim * rim), glm::vec3(255), shine);
                    std::uint8_t* px = &img.rgba[(y * 64 + x) * 4];
                    px[0] = std::uint8_t(c.r), px[1] = std::uint8_t(c.g), px[2] = std::uint8_t(c.b);
                    px[3] = std::uint8_t(std::lround(255 * cover * std::min(1.0f, 0.4f + 0.6f * rim * rim + shine)));
                }
            return texture(img, render::Wrap::Clamp, key);
        };
        // Falling: tapered tail (v = 0) to a round head (v = 1). Sitting on a player: a round bead.
        dropTex = drop([](float v) { return v > 0.6f ? std::sqrt(std::max(0.0f, 1 - (v - 0.6f) * (v - 0.6f) / 0.16f)) : std::pow(v / 0.6f, 1.5f); },
                       glm::vec2(-0.35f, 0.65f), "weather3d:drop");
        beadTex = drop([](float v) { return std::sqrt(std::max(0.0f, 1 - (2 * v - 1) * (2 * v - 1))); }, glm::vec2(-0.35f, -0.4f), "weather3d:bead");
    } else if (weather == 4)
        flake3d = radial([](float r) { return glm::smoothstep(1.0f, 0.35f, r); }, "weather3d:flake");
}

void MatchScene::Impl::drawWeather3d(const MatchSnapshot& s, const render::Camera& cam, bool redraw) {
    const bool snow = weather == 4;
    if (!weather3d) {
        WeatherPhysics::Config c;
        c.kind = snow ? WeatherPhysics::Kind::Snow : WeatherPhysics::Kind::Rain;
        c.pitch = dims;
        c.count = snow ? 16000 : 24000; // wide views get thinner rather than costlier (each drop is a quad a frame)
        if (snow) c.density = 0.004f;   // per square unit: the 1000-unit box of a close view holds 4000
        else c.groundRate = WeatherPhysics::kRippleRate; // drops land as often as the ground's ripples ring
        c.seed ^= std::uint32_t(weather); // fixed: the same match time looks the same in every render
        weather3d = std::make_unique<WeatherPhysics>(c);
        weather3d->keepVisible(fineLines);
    }
    WeatherPhysics& W = *weather3d;
    // Game time (constant while paused or a still is rendered again): nothing advances unless it moves.
    const float t = float(physicsTime);
    const glm::vec2 eye(cam.eye.x, cam.eye.z);
    constexpr float kReach = 2500; // ground distance from the eye that gets rain (about 60 m); beyond it drops are a pixel
    const render::RenderSettings& rs = r.settings();
    const float aspect = rs.aspect == render::Aspect::Widescreen ? std::max(viewAspect, 4.0f / 3.0f) : 4.0f / 3.0f;
    const glm::mat4 vp = cam.projection(aspect) * cam.view();
    if (!redraw && t != weatherT) {
        // The volume covers the ground the view shows out to kReach and the air between it and the eye: the xz bounds
        // of the eye and of the frustum's corner rays where they meet the pitch.
        const glm::mat4 inv = glm::inverse(vp);
        glm::vec2 lo = eye, hi = eye, rlo = eye, rhi = eye; // drop volume (out to kReach), ripples (all the ground in view)
        for (int i = 0; i < 4; ++i) {
            const glm::vec4 n = inv * glm::vec4(i & 1 ? 1 : -1, i & 2 ? 1 : -1, 0, 1);
            const glm::vec3 d = glm::vec3(n) / n.w - cam.eye;
            const glm::vec2 dxz(d.x, d.z);
            const float len = glm::length(dxz);
            if (len < 1e-3f) continue; // straight down: the eye's own point
            const float ground = d.y < 0 ? cam.eye.y * len / -d.y : 1e9f; // xz distance to where the ray meets the pitch
            const glm::vec2 g = eye + dxz * (std::min(kReach, ground) / len), gr = eye + dxz * (std::min(20000.0f, ground) / len);
            lo = glm::min(lo, g), hi = glm::max(hi, g), rlo = glm::min(rlo, gr), rhi = glm::max(rhi, gr);
        }
        W.setRippleArea(glm::clamp(rlo, W.mapMin(), W.mapMax()), glm::clamp(rhi, W.mapMin(), W.mapMax())); // the pitch and its surround
        W.advance(t, (lo + hi) / 2.0f, std::max(std::max(hi.x - lo.x, hi.y - lo.y) / 2.0f, 500.0f), std::max(cam.eye.y, 300.0f) + 150.0f,
                  physics.get());
        for (const PlayerView& p : s.players)
            if (p.visible && p.pos.y < 20) W.stamp({p.pos.x, p.pos.z}, 9);
        for (std::size_t i = 0; i < s.officialCount && i < s.officials.size(); ++i)
            if (s.officials[i].visible && s.officials[i].pos.y < 20) W.stamp({s.officials[i].pos.x, s.officials[i].pos.z}, 9);
        if (s.ball.visible && s.ball.pos.y < 8) W.stamp({s.ball.pos.x, s.ball.pos.z}, 6);
        weatherT = t;
    }
    if (snow && W.map(snowImage)) {
        if (!snowMap) snowMap = uploadTexture(snowImage, render::Wrap::Clamp);
        else r.updateTexture(snowMap, snowImage);
    }

    const glm::vec2 lo = W.mapMin(), hi = W.mapMax();
    auto ground = [&](float y) { return std::array<glm::vec3, 4>{glm::vec3(lo.x, y, lo.y), {lo.x, y, hi.y}, {hi.x, y, hi.y}, {hi.x, y, lo.y}}; };
    const auto [right, up] = cam.axes();
    // On screen, with a margin for a streak's tail and a ripple's ring (the box is square, the view a wedge of it).
    auto visible = [&](glm::vec3 p) {
        const glm::vec4 c = vp * glm::vec4(p, 1);
        return c.w > cam.nearZ * 2 && std::abs(c.x) < 1.2f * c.w && std::abs(c.y) < 1.3f * c.w;
    };
    // Particles right at the lens would be huge smears: they fade in over the first few metres, and stay thin.
    auto nearFade = [&](glm::vec3 p) { return glm::smoothstep(60.0f, 250.0f, glm::length(p - cam.eye)); };
    // ... and fade out towards kReach, so the volume's edge is no line on the pitch.
    auto farFade = [&](glm::vec3 p) { return 1 - glm::smoothstep(0.7f * kReach, kReach, glm::length(glm::vec2(p.x, p.z) - eye)); };
    auto thin = [&](glm::vec3 p, float size) { return std::min(size, glm::length(p - cam.eye) * 0.0015f); };
    // Drops, splashes and flakes are lit from above like the ground, not as cards facing the eye. Their cards are
    // single-sided: a double-sided material's normal is turned to the viewer's side (lit_surface.glsl), which would
    // light every particle above the eye from below.
    world.setNormal({0, 1, 0});
    const glm::vec3 across = cam.leftHanded ? -right : right; // the billboard winding that faces this camera
    if (!snow) {
        // Soaking pitch: darker grass with a wetter, sharper highlight; standing water in the low spots. Blades of
        // grass are no mirror: the film on them reflects with a fraction of water's F0 (0.02).
        const float w = W.wetness();
        for (std::size_t i : pitchDraws) {
            Material& mt = draws[i].material;
            mt.roughness = glm::mix(mt.roughness, 0.3f, w), mt.specular = glm::mix(mt.specular, 0.007f, w), mt.colorScale *= 1 - 0.28f * w;
        }
        const float pool = glm::smoothstep(0.25f, 0.9f, w);
        if (pool > 0) {
            Material pm{puddleTex, render::Blend::Alpha};
            pm.doubleSided = true, pm.receiveShadow = true, pm.roughness = 0.1f, pm.specular = 0.02f; // water's F0
            pm.depthWrite = false; // ground layer: under the nets (Material::depthWrite)
            world.quad(pm, ground(0.3f), {0, 0, 1, 1},
                       render::packRgba(255, 255, 255, std::uint8_t(std::lround(150 * pool))));
        }
        Material rm{rippleTex, render::Blend::Alpha};
        rm.doubleSided = true, rm.roughness = 0.1f, rm.specular = 0.3f, rm.depthWrite = false;
        Material bm{beadTex, render::Blend::Alpha};
        bm.roughness = 0.1f, bm.specular = 0.3f, bm.emissive = 0.05f;
        Material dm = bm;
        dm.texture = dropTex;
        for (const WeatherPhysics::Splash& sp : W.splashes()) {
            if (!visible(sp.pos)) continue;
            const float a = sp.age / WeatherPhysics::kSplashLife;
            const bool ripple = sp.surface == Surface::Ground; // ripples cover all the ground in view: no far fade
            const std::uint8_t alpha = std::uint8_t(std::lround((ripple ? 110 : 170) * (1 - a) * (ripple ? 1 : farFade(sp.pos))));
            if (ripple) { // ring spreading on the wet grass
                const float rr = 1.5f + 7 * a;
                const glm::vec3 c(sp.pos.x, 0.6f, sp.pos.z);
                world.quad(rm, {c + glm::vec3(-rr, 0, -rr), c + glm::vec3(-rr, 0, rr), c + glm::vec3(rr, 0, rr), c + glm::vec3(rr, 0, -rr)}, {0, 0, 1, 1},
                           render::packRgba(220, 228, 235, alpha));
            } else // a bead on whatever it hit (player, ball, frame, flag), sliding off as it fades
                world.billboard(bm, sp.pos - glm::vec3(0, 3 * a, 0), glm::vec2(0.7f + 0.4f * a), across, up, {0, 0, 1, 1}, render::packRgba(235, 240, 248, alpha));
        }
        // Streaks along each drop's velocity over a film exposure: motion-blurred rain.
        constexpr float kExposure = 1.0f / 25.0f;
        for (auto span : {W.particles(), W.secondaries()})
            for (const WeatherPhysics::Particle& p : span) {
                if (!visible(p.pos)) continue;
                glm::vec3 d = p.vel * kExposure;
                const float w = thin(p.pos, p.size), len = glm::length(d);
                if (len > 30) d *= 30 / len;
                else if (len < 4 * w) d = (len > 1e-4f ? d / len : glm::vec3(0, -1, 0)) * (4 * w); // slow droplets: still drop-shaped, never a dot
                const glm::vec3 side = glm::cross(d, p.pos - cam.eye);
                if (glm::dot(side, side) <= 0) continue;
                const glm::vec3 sw = glm::normalize(side) * w;
                const float a = (p.life < 0 ? 28.0f : 60.0f) * nearFade(p.pos) * farFade(p.pos);
                if (a < 1) continue;
                const std::uint32_t head = render::packRgba(255, 255, 255, std::uint8_t(a)), tail = render::packRgba(200, 210, 225, 0);
                world.quad(dm, {p.pos - d - sw, p.pos - sw, p.pos + sw, p.pos - d + sw}, {0, 0, 1, 1}, {tail, head, head, tail});
            }
        world.setNormal({});
        return;
    }
    if (snowMap) {
        Material sm{snowMap, render::Blend::Alpha};
        sm.doubleSided = true, sm.receiveShadow = true, sm.roughness = 0.8f, sm.specular = 0.03f;
        sm.depthWrite = false; // ground layer: drawn before the nets, which it would otherwise paint over
        world.quad(sm, ground(0.4f), {0, 0, 1, 1});
    }
    Material fm{flake3d, render::Blend::Alpha};
    fm.roughness = 0.9f, fm.emissive = 0.05f;
    for (const WeatherPhysics::Settled& st : W.settled())
        if (visible(st.pos)) world.billboard(fm, st.pos, glm::vec2(st.size * 1.3f), across, up, {0, 0, 1, 1}, render::packRgba(245, 248, 255, 255));
    for (auto span : {W.particles(), W.secondaries()})
        for (const WeatherPhysics::Particle& p : span)
            if (visible(p.pos)) world.billboard(fm, p.pos, glm::vec2(p.size), across, up, {0, 0, 1, 1}, render::packRgba(245, 248, 255, std::uint8_t(225 * nearFade(p.pos) * farFade(p.pos))));
    world.setNormal({});
}

// 0x4221A4 with the frame's camera globals (yaw 0x5A3E50, eye 0x5A3E64 / 0x5A3E6C, game units); the first
// frame only records them (no camera exists at load time). `redraw` (a captured frame shown again by the
// screen transition 0x4051B4) repeats the last particles without stepping them.
void MatchScene::Impl::drawWeather(const MatchSnapshot& s, const render::Camera& cam, int camYaw16, bool redraw) {
    if (litFrame && weather >= 2) {
        if (physics) drawWeather3d(s, cam, redraw);
        return;
    }
    const Weather::View view{camYaw16, 0, int(cam.eye.x), int(cam.eye.z)};
    if (!weatherStarted) {
        weatherFx.setView(view);
        weatherStarted = true;
    }
    if (!redraw) {
        weatherLines.clear();
        weatherFlakes.clear();
        weatherFx.update(view, weatherLines, weatherFlakes);
    }
    ui.setAnchor(render::SpriteBatch::Anchor::Center);
    // D3D lines (0x423030, no texture): one pixel wide; D3D 5 pixel centres sit on integer coordinates.
    for (const Weather::Line& l : weatherLines) {
        const glm::vec2 a(float(l.x0) + 0.5f, float(l.y0) + 0.5f), b(float(l.x1) + 0.5f, float(l.y1) + 0.5f);
        const glm::vec2 d = b - a;
        const float len = glm::length(d);
        if (len <= 0) continue;
        const glm::vec2 n = glm::vec2(-d.y, d.x) / len * 0.5f;
        const std::uint32_t c0 = argbToRgba(l.colour), c1 = argbToRgba(l.colour | std::uint32_t(l.alpha) << 24);
        ui.quad(white, {a - n, b - n, b + n, a + n}, {glm::vec2(0), glm::vec2(0), glm::vec2(0), glm::vec2(0)}, {c0, c1, c1, c0});
    }
    // Flakes (0x422934): (x, y) .. (x + w, y + h) with the shape record's texel-centre uvs (0x41F4A0).
    for (const Weather::Flake& f : weatherFlakes) {
        const glm::vec2 sz = flakeSize[std::size_t(f.layer)];
        if (sz.x <= 0) continue;
        const float x0 = float(f.x), y0 = float(f.y), x1 = float(f.x) + sz.x, y1 = float(f.y) + sz.y;
        const float u0 = 0.5f / sz.x, u1 = (sz.x - 0.5f) / sz.x, v0 = 0.5f / sz.y, v1 = (sz.y - 0.5f) / sz.y;
        const std::uint32_t c = argbToRgba(0x00FFFFFFu | std::uint32_t(f.alpha) << 24);
        ui.quad(flakeTex[std::size_t(f.layer)], {glm::vec2(x0, y0), {x1, y0}, {x1, y1}, {x0, y1}}, {glm::vec2(u0, v0), {u1, v0}, {u1, v1}, {u0, v1}}, {c, c, c, c});
    }
}

// ------------------------------------------------------------------------------------------- public

MatchScene::MatchScene(render::Renderer& r, const GameData& data, const MatchSetup& setup) : impl_(std::make_unique<Impl>(r, data, setup)), setup_(setup) {
    Impl& m = *impl_;
    if (std::ranges::find(kStadiums, setup.stadium) == kStadiums.end()) throw std::invalid_argument("unknown stadium " + setup.stadium);
    m.weather = int(setup.pitch);
    m.night = setup.time == TimeOfDay::Night && setup.stadium != "PRAC"; // practice ground forces day models
    m.dims = pitchDimensions(setup.pitchSize);
    m.loadRparms();
    m.loadStadium();
    m.loadProps();
    m.loadAim();
    m.buildLines();
    m.loadPlayers();
    m.loadHud();
    if (r.settings().mode == render::PresentMode::Enhanced) m.loadEnhancedArt();
    m.loadWeather();
    m.setupShadows();
    m.setupBall3d();
    m.staticBase.clear(), m.glowBase.clear();
    for (const auto& d : m.statics) m.staticBase.push_back(d.material);
    for (const auto& d : m.glows) m.glowBase.push_back(d.material);
}

MatchScene::~MatchScene() = default;

std::uint16_t MatchScene::clipIndex(std::string_view name) const {
    for (std::size_t i = 0; i < impl_->clipNames.size(); ++i)
        if (lower(impl_->clipNames[i]) == lower(std::string(name))) return std::uint16_t(i);
    throw std::invalid_argument("MOAI.VIV has no clip " + std::string(name));
}
const AnimClip& MatchScene::clip(std::uint16_t i) const { return impl_->clips.at(i); }
std::size_t MatchScene::clipCount() const { return impl_->clips.size(); }
const std::array<std::string, 2>& MatchScene::teamNames() const { return impl_->names; }

void MatchScene::prewarm(const MatchSnapshot& s, bool litOnly) {
    Impl& m = *impl_;
    auto warm = [&](const PlayerView& p, int slot) {
        if (!p.visible) return;
        const Impl::Dress d = m.dressOf(p, slot);
        // One set per presentation: lit frames draw only the magnified pages on the round bodies, every other frame
        // the 1998 pages on the LOD meshes (changing the presentation during a match builds the other set on first
        // use). All pages and meshes are shared only within this scene.
        if (m.r.settings().mode == render::PresentMode::Enhanced) {
            (void)m.texturesFor(d.kind, d.team, *d.kit, d.look, true);
            (void)m.roundBody(d.look.skin, hairGroup(d.look.hairStyle), d.kind == KitKind::Goalkeeper);
        } else if (!litOnly) {
            (void)m.texturesFor(d.kind, d.team, *d.kit, d.look);
            for (int lod = 0; lod < 4; ++lod)
                for (std::size_t n : m.partsFor(lod, hairGroup(d.look.hairStyle), d.kind == KitKind::Goalkeeper)) (void)m.lodNode(lod, d.look.skin, n);
        }
    };
    for (std::size_t i = 0; i < s.players.size(); ++i) warm(s.players[i], int(i));
    for (std::size_t i = 0; i < s.officialCount && i < s.officials.size(); ++i) warm(s.officials[i], int(22 + i));
}

void MatchScene::setFriendlyPanel(const Image& panel) {
    const auto badge = fshImage(FshFile::parse(impl_->data.file("DATA/BE/MODES.FSH")), "FRND");
    if (!badge) throw std::runtime_error("MODES.FSH: missing FRND badge");
    impl_->friendlyBadge = impl_->uploadTexture(*badge, render::Wrap::Clamp);
    if (!impl_->hdHud.empty()) impl_->hdBadge = impl_->loadArt("HUD/FRND", 52, 66);
    impl_->friendlyPanel = impl_->uploadTexture(panel, render::Wrap::Clamp);
}

void MatchScene::setFrameMs(int ms) { impl_->weatherFx.setFrameMs(ms); }
void MatchScene::setViewAspect(float aspect) { impl_->viewAspect = aspect; }
void MatchScene::markCut() { impl_->cut = true; }

const render::Frame& MatchScene::build(const MatchSnapshot& s, const render::Camera& cam, bool enhanced, int camYaw16, bool redraw,
                                       double* physicsMs) {
    Impl& m = *impl_;
    ++m.frameNo;
    const bool wasLit = m.litFrame;
    bool holdPhysics = redraw;
    m.litFrame = enhanced && m.r.settings().mode == render::PresentMode::Enhanced;
    m.prevJoints.clear();
    if (m.litFrame) {
        if (!m.rig) {
            if (m.hdHud.empty()) m.loadEnhancedArt(); // match started in Original
            m.rig.emplace(m.setup.pitch, m.night);
            m.restyle();
        } else if (m.rig->poll() || !wasLit) m.restyle(), m.cut = true; // hot reload or returning from Original
        if (!redraw) {
            const double delta = s.effectsSeconds - m.physicsTime;
            const bool switchReplay = s.hud.replay != m.physicsReplay;
            m.physicsReset |= std::abs(delta) > 0.25;
            // The pause menu presents alpha=1. On resume a fractional live frame can briefly
            // trail that sample. This is not a rewind: keep the snow tracks and the ball's spin.
            holdPhysics = delta < 0 && !s.hud.replay && !switchReplay && !m.physicsReset;
            const bool reverse = s.hud.replay && delta < 0 && !switchReplay && !m.physicsReset;
            if (switchReplay || m.physicsReset || (delta != 0 && reverse != m.rewinding)) m.cut = true;
            if (delta != 0 || switchReplay) m.rewinding = reverse;
            m.physicsReplay = s.hud.replay;
        }
        // A camera jump (cut-scene shot change, replay switch the caller did not mark) invalidates history too.
        const glm::vec3 f0 = glm::normalize(m.lastCam.target - m.lastCam.eye), f1 = glm::normalize(cam.target - cam.eye);
        if (m.lastLitFrame + 1 != m.frameNo || glm::length(cam.eye - m.lastCam.eye) > 400.0f || !(glm::dot(f0, f1) > std::cos(glm::radians(30.0f))))
            m.cut = true;
    } else if (wasLit) {
        // The rig turns translucent crowds into opaque cutouts. Restore the authored blend modes and colours.
        for (std::size_t i = 0; i < m.statics.size(); ++i) m.statics[i].material = m.staticBase[i];
        for (std::size_t i = 0; i < m.glows.size(); ++i) m.glows[i].material = m.glowBase[i];
    }
    m.joints.clear();
    m.world.clear();
    m.background.clear();
    m.ui.clear();
    if (m.litFrame) m.setupLighting(); // shadow maps (enhanced only) follow the rig's lights
    else m.shadowCount = 0;
    if (m.shadowCount) m.fitShadows(cam);
    if (m.litFrame && !m.physics) m.setupPhysics();
    // Lit frames: the cloth replaces the static net / flag parts, the posts cast, the flag poles are drawn where their
    // bodies lean (drawCloth), and with shadow maps the planar net / flag shadows give way to the real ones. Other
    // frames draw the statics as built.
    m.draws.clear();
    for (std::size_t i = 0; i < m.statics.size(); ++i) {
        const Impl::LitRole role = m.litFrame && i < m.litRole.size() ? m.litRole[i] : Impl::LitRole::None;
        if (role == Impl::LitRole::Cloth || role == Impl::LitRole::Pole || (role == Impl::LitRole::Decal && m.shadowCount)) continue;
        m.draws.push_back(m.statics[i]);
        if (role == Impl::LitRole::Caster) m.draws.back().shadow = render::DrawItem::kCastShadow;
    }
    const float focal = 240.0f / std::tan(cam.verticalFovDeg * std::numbers::pi_v<float> / 360.0f); // 640x480 reference

    // Sky (FUN_0041DCA4): gradient rparms +0xE0 at the viewport top to +0xE4 at the horizon row (ground
    // point 21000 render units ahead); below the horizon the clear colour +0xE8. Lit frames show the rig's sky.
    if (!m.litFrame) {
        glm::vec3 fwd = cam.target - cam.eye;
        glm::vec3 flat = glm::normalize(glm::vec3(fwd.x, 0, fwd.z));
        glm::vec3 side = glm::normalize(glm::cross(glm::vec3(0, 1, 0), flat));
        const float dist = 21000.0f / 4, wide = 4 * dist;
        float pitch = std::atan2(fwd.y, glm::length(glm::vec2(fwd.x, fwd.z)));
        float topAngle = pitch + cam.verticalFovDeg * std::numbers::pi_v<float> / 360.0f;
        float topY = cam.eye.y + dist * std::tan(std::clamp(topAngle, 0.02f, 1.45f));
        glm::vec3 base = glm::vec3(cam.eye.x, 0, cam.eye.z) + flat * dist;
        Material sky{m.white};
        sky.doubleSided = true;
        sky.lit = false;
        std::uint32_t top = argbToRgba(m.rp.u32(0xE0)), hor = argbToRgba(m.rp.u32(0xE4));
        glm::vec3 up(0, topY, 0);
        m.background.quad(sky, {base - side * wide + up, base - side * wide, base + side * wide, base + side * wide + up}, {0, 0, 1, 1}, {top, hor, hor, top});
    }
    if (enhanced && m.r.settings().mode == render::PresentMode::Enhanced) m.drawLinesEnhanced(cam);
    else m.drawLines(cam, focal);
    if (s.aim.on) m.drawAim(s.aim, {s.ball.pos.x, s.ball.pos.z}, 1); // arroshad in the ball pass (0x412A6D), before the players

    // Players: 22 + officials, LOD levels with the detail-3 budgets (<= 4 shi, <= 8 med; Lod_init 0x4256D0). Enhanced
    // draws every player with the top model (shi): the 640x480-tuned levels pop visibly at high resolution.
    const bool fullDetail = enhanced && m.r.settings().mode == render::PresentMode::Enhanced;
    std::vector<Impl::Item>& items = m.items;
    items.clear();
    for (std::size_t i = 0; i < s.players.size(); ++i) items.push_back({&s.players[i], int(i), m.lodMetric(s.players[i], cam, focal)});
    for (std::size_t i = 0; i < s.officialCount && i < s.officials.size(); ++i)
        items.push_back({&s.officials[i], int(22 + i), m.lodMetric(s.officials[i], cam, focal)});
    // Slots are pushed in ascending order, so the slot tie-break equals a stable sort (without its temporary buffer).
    std::ranges::sort(items, [](const Impl::Item& a, const Impl::Item& b) { return a.metric != b.metric ? a.metric > b.metric : a.slot < b.slot; });
    static constexpr float kLo[4] = {0, 40, 70, 140}, kHi[4] = {50, 80, 150, 1000};
    static constexpr int kBudget[4] = {23, 23, 8, 4};
    int used[4] = {};
    m.shadowUsed = {};
    m.limbShown = {};
    for (const Impl::Item& it : items) {
        int& L = m.lodState[std::size_t(it.slot)];
        while (L > 0 && it.metric < kLo[L]) --L;
        while (L < 3 && it.metric > kHi[L]) ++L;
        while (L > 0 && used[L] >= kBudget[L]) --L;
        ++used[L];
        int lod = fullDetail ? 3 : L;
        if (it.p->lod >= 0) lod = std::array{3, 3, 2, 1, 0}[std::size_t(std::min<int>(it.p->lod, 4))];
        m.drawPlayer(*it.p, it.slot, lod, it.metric, s.card);
    }
    if (m.litFrame) { // after the players: their limbs and the ball follow this frame's snapshot, then the step
        if (!holdPhysics) {
            using Clock = std::chrono::steady_clock;
            const auto start = physicsMs ? Clock::now() : Clock::time_point{};
            m.stepPhysics(s);
            if (physicsMs) *physicsMs = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        }
        m.drawCloth();
    }
    if (s.aim.on) m.drawAim(s.aim, {s.ball.pos.x, s.ball.pos.z}, 0); // 3darrow after the players (0x412CCC)
    m.drawBall(s.ball, cam, camYaw16);
    m.drawWeather(s, cam, camYaw16, redraw); // 0x403ABF / 0x403B5F after Goal_drawForeground 0x41D9E0
    m.redrawing = redraw;
    m.drawHud(s, cam);
    m.draws.insert(m.draws.end(), m.glows.begin(), m.glows.end());

    // Fog (FUN_00401C50): starts at start/255 of the far plane (60000 render units) and grows with
    // dens^2/255 per 1/255 of depth; the stadium record (+0x8C) is applied to everything.
    std::uint32_t fs = m.rp.u32(0x8C), fd = m.rp.u32(0x90), fc = m.rp.u32(0x94);
    render::Fog fog;
    if (fd && fs < 255) {
        const float far = 15000.0f;
        fog.color = glm::vec3(argbVec(fc));
        fog.start = float(fs) / 255.0f * far;
        fog.end = fog.start + far * 255.0f / float(fd * fd);
    }
    m.frame = {cam, m.draws, &m.ui, argbVec(m.rp.u32(0xE8)), m.joints, &m.world, fog, &m.background,
               std::span<const render::ShadowLight>(m.shadowLights.data(), m.shadowCount)};
    m.frame.clearColor.a = 1;
    if (m.litFrame) {
        const LightingRig& R = m.rig->rig();
        render::Lighting& L = m.frame.lighting;
        L.enabled = true;
        L.lights = m.litLights;
        fillEnvironment(R, L);
        m.frame.post = R.post;
        // Replays and cut-scenes keep every player and the ball in frame sharp (a depth span from the nearest to the
        // farthest of them, not a focus plane), so only the foreground and the stands blur; a celebrating group or a
        // duel partner is never out of focus. Live play stays sharp.
        m.frame.post.dofFocus = 0, m.frame.post.dofRange = 0;
        if (s.hud.replay || s.hud.cutScene) {
            const render::RenderSettings& rs = m.r.settings();
            const float aspect = rs.aspect == render::Aspect::Widescreen ? std::max(m.viewAspect, 4.0f / 3.0f) : 4.0f / 3.0f;
            const glm::mat4 proj = cam.projection(aspect), vp = proj * cam.view();
            float nearZ = 1e9f, farZ = 0;
            auto cover = [&](glm::vec3 p, float r) { // r = body extent: partly visible subjects count too
                const glm::vec4 c = vp * glm::vec4(p, 1);
                if (c.w <= cam.nearZ || std::abs(c.x) > c.w + std::abs(proj[0][0]) * r || std::abs(c.y) > c.w + std::abs(proj[1][1]) * r) return;
                nearZ = std::min(nearZ, c.w), farZ = std::max(farZ, c.w); // clip w = eye depth, as linearDepth in the shaders
            };
            for (const PlayerView& p : s.players)
                if (p.visible) cover(p.pos + glm::vec3(0, 45, 0), 50.0f); // chest
            for (std::size_t i = 0; i < s.officialCount && i < s.officials.size(); ++i)
                if (s.officials[i].visible) cover(s.officials[i].pos + glm::vec3(0, 45, 0), 50.0f);
            if (s.ball.visible) cover(s.ball.pos + glm::vec3(0, 5, 0), 5.0f);
            if (farZ > 0) {
                nearZ = std::max(nearZ - 30.0f, cam.nearZ), farZ += 30.0f;
                // Glide on contraction only; widen at once so a subject is never blurred while the focus catches up.
                if (m.cut || m.dofFar <= 0) m.dofNear = nearZ, m.dofFar = farZ;
                else
                    m.dofNear = std::min(nearZ, m.dofNear + (nearZ - m.dofNear) * 0.2f), m.dofFar = std::max(farZ, m.dofFar + (farZ - m.dofFar) * 0.2f);
                m.frame.post.dofFocus = (m.dofNear + m.dofFar) * 0.5f;
                m.frame.post.dofRange = (m.dofFar - m.dofNear) * 0.5f;
            } else m.dofNear = m.dofFar = 0;
        } else m.dofNear = m.dofFar = 0;
        m.frame.prevJoints = m.prevJoints;
        m.frame.cameraCut = m.cut;
        if (!redraw) m.cut = false;
        m.lastCam = cam, m.lastLitFrame = m.frameNo;
    }
    return m.frame;
}

} // namespace f99::presentation
