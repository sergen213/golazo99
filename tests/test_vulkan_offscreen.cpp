// Headless Vulkan render of a synthetic scene, read back and pixel-checked in each mode.
#include "vk_test.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <vector>

using namespace f99::render;

namespace {

MeshData quad(float x0, float y0, float x1, float y1, float z, std::uint32_t rgba, bool facingCamera = true) {
    MeshData m;
    m.vertices = {{{x0, y1, z}, {0, 0, 1}, {0, 0}, rgba}, {{x0, y0, z}, {0, 0, 1}, {0, 1}, rgba},
                  {{x1, y0, z}, {0, 0, 1}, {1, 1}, rgba}, {{x1, y1, z}, {0, 0, 1}, {1, 0}, rgba}};
    m.indices = facingCamera ? std::vector<std::uint32_t>{0, 1, 2, 0, 2, 3} : std::vector<std::uint32_t>{0, 2, 1, 0, 3, 2};
    return m;
}

Image checkerboard() { // 4x4 cells of 16 px, white at (0,0)
    Image img{64, 64, std::vector<std::uint8_t>(64 * 64 * 4)};
    for (std::uint32_t y = 0; y < 64; ++y)
        for (std::uint32_t x = 0; x < 64; ++x) {
            std::uint8_t v = ((x / 16 + y / 16) % 2) ? 0 : 255;
            std::uint8_t* p = &img.rgba[(y * 64 + x) * 4];
            p[0] = p[1] = p[2] = v, p[3] = 255;
        }
    return img;
}

struct Scene {
    Camera cam;
    std::vector<DrawItem> draws;
    SpriteBatch ui;
    Frame frame() const { return {cam, draws, &ui, {0, 0, 0.2f, 1}, {}, nullptr, {}, nullptr, {}}; }
};

Scene build(Renderer& r) {
    Scene s;
    s.cam.eye = {0, 0, 10};
    s.cam.verticalFovDeg = 45;
    TextureId checker = r.createTexture(checkerboard(), Wrap::Clamp, "checker");
    MeshData tri;
    tri.vertices = {{{-4, -1, 0}, {0, 0, 1}, {}, packRgba(255, 0, 0)}, {{-2, -1, 0}, {0, 0, 1}, {}, packRgba(255, 0, 0)},
                    {{-3, 1, 0}, {0, 0, 1}, {}, packRgba(255, 0, 0)}};
    tri.indices = {0, 1, 2};
    s.draws.push_back({r.createMesh(tri), {}, glm::mat4(1)});
    // Near green quad drawn first, larger far blue quad second: depth test must keep green.
    s.draws.push_back({r.createMesh(quad(-1, -1, 1, 1, 1, packRgba(0, 255, 0))), {}, glm::mat4(1)});
    s.draws.push_back({r.createMesh(quad(-0.5f, -1, 2.5f, 1, -1, packRgba(0, 0, 255))), {}, glm::mat4(1)});
    s.draws.push_back({r.createMesh(quad(2.5f, -1, 4.5f, 1, 0, 0xFFFFFFFFu)), {checker}, glm::mat4(1)});
    // Back-facing yellow quad is culled; the same quad double-sided (magenta) is drawn.
    s.draws.push_back({r.createMesh(quad(-1, -3, 1, -2, 0, packRgba(255, 255, 0), false)), {}, glm::mat4(1)});
    Material twoSided;
    twoSided.doubleSided = true;
    s.draws.push_back({r.createMesh(quad(-1, 2, 1, 3, 0, packRgba(255, 0, 255), false)), twoSided, glm::mat4(1)});
    // Alpha blend (50% white over the clear colour) and alpha test (alpha 0.2 < cutoff 0.5).
    Material blend;
    blend.blend = Blend::Alpha;
    s.draws.push_back({r.createMesh(quad(-4, 2, -2, 3, 0, packRgba(255, 255, 255, 128))), blend, glm::mat4(1)});
    Material tested;
    tested.alphaCutoff = 0.5f;
    s.draws.push_back({r.createMesh(quad(2.5f, 2, 4.5f, 3, 0, packRgba(255, 255, 255, 51))), tested, glm::mat4(1)});
    // UI sprite (cyan) in the bottom-right corner of the virtual 640x480 screen.
    s.ui.draw(0, {600, 440, 40, 40}, {0, 0, 1, 1}, packRgba(0, 255, 255));
    return s;
}

// World point -> pixel in a w x h scene rendered with the camera (GL clip, Y up).
glm::ivec2 project(const Camera& c, glm::vec3 p, std::uint32_t w, std::uint32_t h) {
    glm::vec4 clip = c.projection(float(w) / float(h)) * c.view() * glm::vec4(p, 1);
    glm::vec3 ndc = glm::vec3(clip) / clip.w;
    return {int((ndc.x * 0.5f + 0.5f) * w), int((0.5f - ndc.y * 0.5f) * h)};
}

void checkScene(const Image& img, const Scene& s, int tol) {
    auto at = [&](glm::vec3 p) {
        glm::ivec2 q = project(s.cam, p, img.width, img.height);
        return pixel(img, q.x, q.y);
    };
    CHECK(near(at({-3, -0.33f, 0}), 255, 0, 0, tol)); // triangle
    CHECK(near(at({0, 0, 1}), 0, 255, 0, tol));       // near quad wins the depth test
    CHECK(near(at({2, 0, -1}), 0, 0, 255, tol));      // far quad where uncovered
    CHECK(near(at({2.75f, 0.75f, 0}), 255, 255, 255, tol)); // checker cell (0,0) white (v=0 at top)
    CHECK(near(at({3.25f, 0.75f, 0}), 0, 0, 0, tol));       // cell (1,0) black
    CHECK(near(at({2.75f, 0.25f, 0}), 0, 0, 0, tol));       // cell (0,1) black
    CHECK(near(at({0, -2.5f, 0}), 0, 0, 51, tol));          // culled back face -> clear colour
    CHECK(near(at({0, 2.5f, 0}), 255, 0, 255, tol));        // double-sided back face drawn
    CHECK(near(at({-3, 2.5f, 0}), 128, 128, 153, tol + 2)); // 50% white over (0,0,51)
    CHECK(near(at({3.5f, 2.5f, 0}), 0, 0, 51, tol));        // alpha-tested away
    CHECK(near(pixel(img, img.width * 620 / 640, img.height * 460 / 480), 0, 255, 255, tol)); // UI sprite
    CHECK(near(pixel(img, 1, 1), 0, 0, 51, tol));
}

// Height and width in pixels of the green quad along the centre row/column.
glm::ivec2 greenExtent(const Image& img) {
    auto green = [&](std::uint32_t x, std::uint32_t y) { auto c = pixel(img, x, y); return c[1] > 250 && c[0] < 5 && c[2] < 5; };
    glm::ivec2 e{0, 0};
    for (std::uint32_t x = 0; x < img.width; ++x) e.x += green(x, img.height / 2);
    for (std::uint32_t y = 0; y < img.height; ++y) e.y += green(img.width / 2, y);
    return e;
}

} // namespace

int main() {
    VkTest t;
    std::fprintf(stderr, "device: %s\n", t.r->deviceName().c_str());
    Scene s = build(*t.r);

    // original: scene at 640x480, output 640x480 -> 1:1, nearest sampling.
    t.r->setSettings({PresentMode::Original, Aspect::Pillarbox4x3, false});
    Image orig = t.r->renderOffscreen(s.frame(), 640, 480);
    CHECK(orig.width == 640 && orig.height == 480 && orig.rgba.size() == 640u * 480 * 4);
    checkScene(orig, s, 3);

    // original at 1280x720: 960x720 pillarbox; the 640x480 image is upscaled 1.5x.
    Image origWide = t.r->renderOffscreen(s.frame(), 1280, 720);
    CHECK(near(pixel(origWide, 100, 360), 0, 0, 0, 0));  // left bar
    CHECK(near(pixel(origWide, 1200, 360), 0, 0, 0, 0)); // right bar
    CHECK(near(pixel(origWide, 161, 2), 0, 0, 51, 8));   // inside the 4:3 area (RGB565 target in original mode)
    CHECK(near(pixel(origWide, 640, 360), 0, 255, 0, 0)); // centre green, unfiltered

    // enhanced 4:3 without MSAA at 320x240: same picture at another resolution, linear filtering.
    t.r->setSettings({PresentMode::Enhanced, Aspect::Pillarbox4x3, false});
    checkScene(t.r->renderOffscreen(s.frame(), 320, 240), s, 3);
    // enhanced with MSAA: interiors identical, only edges change.
    t.r->setSettings({PresentMode::Enhanced, Aspect::Pillarbox4x3, true});
    checkScene(t.r->renderOffscreen(s.frame(), 640, 480), s, 3);

    // Widescreen is Hor+: same height -> same object size in pixels (no stretch), wider view.
    t.r->setSettings({PresentMode::Enhanced, Aspect::Widescreen, false});
    Image wide = t.r->renderOffscreen(s.frame(), 854, 480);
    t.r->setSettings({PresentMode::Enhanced, Aspect::Pillarbox4x3, false});
    Image narrow = t.r->renderOffscreen(s.frame(), 640, 480);
    glm::ivec2 ew = greenExtent(wide), en = greenExtent(narrow);
    std::fprintf(stderr, "green quad: wide %dx%d, 4:3 %dx%d\n", ew.x, ew.y, en.x, en.y);
    CHECK(en.x > 50 && std::abs(ew.x - en.x) <= 1 && std::abs(ew.y - en.y) <= 1);
    // UI stays in the centred 4:3 area: the sprite sits at x = 107 + 620.
    CHECK(near(pixel(wide, 107 + 620, 460), 0, 255, 255, 3));
    CHECK(near(pixel(wide, 853, 479), 0, 0, 51, 3)); // scene fills the whole width

    // Enhanced anti-aliasing paths: 8x MSAA, 2x supersampling (+ FXAA) and 0.5x render scale keep interiors.
    for (auto [samples, scale, fxaa] : {std::tuple{8u, 1.0f, false}, {4u, 2.0f, true}, {1u, 0.5f, false}, {4u, 1.0f, true}}) {
        RenderSettings e{PresentMode::Enhanced, Aspect::Pillarbox4x3, samples > 1};
        e.msaaSamples = samples, e.renderScale = scale, e.postAA = fxaa ? PostAA::Fxaa : PostAA::None;
        t.r->setSettings(e);
        checkScene(t.r->renderOffscreen(s.frame(), 640, 480), s, scale < 1 ? 12 : 4);
    }
    // Widescreen HUD anchors: a Right-anchored sprite hugs the right screen edge instead of the 4:3 area.
    {
        RenderSettings e{PresentMode::Enhanced, Aspect::Widescreen, false};
        t.r->setSettings(e);
        Scene a = s;
        a.ui.clear();
        a.ui.setAnchor(SpriteBatch::Anchor::Right, {640, 0}, true);
        a.ui.draw(0, {600, 440, 40, 40}, {0, 0, 1, 1}, packRgba(255, 128, 0));
        Image img = t.r->renderOffscreen(a.frame(), 854, 480);
        CHECK(near(pixel(img, 853 - 20, 460), 255, 128, 0, 3));
        CHECK(pixel(img, 107 + 620, 460)[0] < 100); // not at the 4:3 position
    }
    // Original output filters: integer scaling letterboxes to whole multiples; sharp bilinear and CRT post passes.
    {
        RenderSettings o{PresentMode::Original, Aspect::Pillarbox4x3, false};
        o.outputFilter = OutputFilter::Integer;
        t.r->setSettings(o);
        Image img = t.r->renderOffscreen(s.frame(), 1280, 720); // 1x at (320, 120)
        CHECK(near(pixel(img, 300, 360), 0, 0, 0, 0) && near(pixel(img, 640, 360), 0, 255, 0, 0));
        o.outputFilter = OutputFilter::SharpBilinear;
        t.r->setSettings(o);
        CHECK(near(pixel(t.r->renderOffscreen(s.frame(), 1280, 720), 640, 360), 0, 255, 0, 2));
        o.outputFilter = OutputFilter::Crt;
        t.r->setSettings(o);
        auto c = pixel(t.r->renderOffscreen(s.frame(), 1280, 720), 640, 360);
        CHECK(c[1] > 100 && c[0] < 40 && c[2] < 40);
    }
    // Shadow maps: a shadow-only caster between the light and a receiving quad darkens it by the light strength.
    {
        RenderSettings e{PresentMode::Enhanced, Aspect::Pillarbox4x3, true};
        t.r->setSettings(e);
        Scene sh;
        sh.cam = s.cam;
        Material recv;
        recv.receiveShadow = true;
        sh.draws.push_back({t.r->createMesh(quad(-3, -3, 3, 3, 0, 0xFFFFFFFFu)), recv, glm::mat4(1)});
        DrawItem caster{t.r->createMesh(quad(-0.5f, -0.5f, 0.5f, 0.5f, 2, 0xFFFFFFFFu)), {}, glm::mat4(1)};
        caster.shadow = DrawItem::kCastShadow | DrawItem::kShadowOnly;
        sh.draws.push_back(caster);
        const ShadowLight light{glm::perspectiveRH_ZO(glm::radians(60.0f), 1.0f, 1.0f, 20.0f) * glm::lookAtRH(glm::vec3(0, 0, 10), glm::vec3(0), glm::vec3(0, 1, 0)),
                                {0, 0, 0, 0.5f}};
        Frame f = sh.frame();
        f.shadowLights = {&light, 1};
        Image img = t.r->renderOffscreen(f, 640, 480);
        auto at = [&](glm::vec3 p) { glm::ivec2 q = project(sh.cam, p, img.width, img.height); return pixel(img, q.x, q.y); };
        CHECK(near(at({0, 0, 0}), 128, 128, 128, 6)); // umbra: 50% towards black
        CHECK(near(at({2, 0, 0}), 255, 255, 255, 3)); // lit, and the caster itself is invisible
        f.shadowLights = {};
        CHECK(near(pixel(t.r->renderOffscreen(f, 640, 480), 320, 240), 255, 255, 255, 3)); // no lights: no shadow
    }

    // Lit pipeline (Frame::lighting): shading follows the normal, for rigid and skinned (per-influence normal) meshes,
    // and Material::lit = false draws ignore the lights.
    {
        RenderSettings e{PresentMode::Enhanced, Aspect::Pillarbox4x3, true};
        t.r->setSettings(e);
        MeshData sphere;
        constexpr int kLat = 24, kLon = 48;
        for (int i = 0; i <= kLat; ++i)
            for (int j = 0; j <= kLon; ++j) {
                const float th = 3.14159265f * float(i) / kLat, ph = 6.2831853f * float(j) / kLon;
                const glm::vec3 n{std::sin(th) * std::cos(ph), std::cos(th), -std::sin(th) * std::sin(ph)};
                sphere.vertices.push_back({n * 1.5f, n, {}, 0xFFFFFFFFu});
            }
        for (int i = 0; i < kLat; ++i)
            for (int j = 0; j < kLon; ++j) {
                const std::uint32_t a = std::uint32_t(i * (kLon + 1) + j), b = a + kLon + 1;
                sphere.indices.insert(sphere.indices.end(), {a, b, a + 1, a + 1, b, b + 1});
            }
        MeshData skinned = sphere;
        for (const Vertex& v : sphere.vertices) {
            SkinVertex sv;
            sv.pos[0] = v.pos, sv.normal[0] = v.normal, sv.weight = {1, 0, 0};
            skinned.skin.push_back(sv);
        }
        Scene ls;
        ls.cam = s.cam;
        ls.draws.push_back({t.r->createMesh(sphere), {}, glm::translate(glm::mat4(1), glm::vec3(-2.5f, 0, 0))});
        ls.draws.push_back({t.r->createMesh(skinned), {}, glm::translate(glm::mat4(1), glm::vec3(2.5f, 0, 0))});
        Material unlit;
        unlit.lit = false;
        ls.draws.push_back({t.r->createMesh(quad(-1, 2.2f, 1, 3.2f, 0, packRgba(200, 100, 50))), unlit, glm::mat4(1)});
        // Joint palette: a half turn about y. Skinned normals turn with it, so the +x side stays the lit one.
        const glm::mat4 joint = glm::rotate(glm::mat4(1), glm::radians(180.0f), glm::vec3(0, 1, 0));
        LocalLight sun;
        sun.direction = {-1, 0, 0}; // from +x
        sun.color = {3, 3, 3};
        Frame f = ls.frame();
        f.joints = {&joint, 1};
        f.lighting.enabled = true;
        f.lighting.lights = {&sun, 1};
        f.lighting.skyColor = f.lighting.horizonColor = f.lighting.groundColor = glm::vec3(0.05f);
        auto lum = [](std::array<int, 4> c) { return c[0] + c[1] + c[2]; };
        // Bloom spill from the moving highlight and metered exposure would shift the unlit quad between renders.
        RenderSettings post = t.r->settings();
        post.bloom = false, post.autoExposure = false;
        t.r->setSettings(post);
        Image img = t.r->renderOffscreen(f, 640, 480);
        auto at = [&](glm::vec3 p) { glm::ivec2 q = project(ls.cam, p, img.width, img.height); return pixel(img, q.x, q.y); };
        for (float cx : {-2.5f, 2.5f}) {
            // n.l = 0.73 on the lit side, 0 at the centre and on the dark side (ambient only).
            const int lit = lum(at({cx + 1.1f, 0, 1.0f})), dark = lum(at({cx - 1.1f, 0, 1.0f})), mid = lum(at({cx, 0, 1.5f}));
            std::fprintf(stderr, "lit sphere at x=%g: lit side %d, centre %d, dark side %d\n", cx, lit, mid, dark);
            CHECK(lit > mid + 200 && std::abs(mid - dark) < 30);
        }
        const auto unlitPx = at({0, 2.7f, 0});
        sun.direction = {1, 0, 0}; // from -x: the shading mirrors, the unlit quad does not change
        img = t.r->renderOffscreen(f, 640, 480);
        CHECK(lum(at({-2.5f + 1.1f, 0, 1.0f})) + 30 < lum(at({-2.5f - 1.1f, 0, 1.0f})));
        CHECK(near(at({0, 2.7f, 0}), unlitPx[0], unlitPx[1], unlitPx[2], 1));
        CHECK(unlitPx[0] > unlitPx[1] && unlitPx[1] > unlitPx[2]);

        // Empty pixels show the environment: the zenith colour falling to the horizon colour, the ground's colour
        // below the horizon, and the first directional light's disc where the light comes from.
        f.lighting.skyColor = {0, 0.1f, 1}, f.lighting.horizonColor = {0.5f, 0.1f, 0}, f.lighting.groundColor = {0.05f, 0.4f, 0.05f};
        const glm::vec3 toSun = glm::normalize(glm::vec3(0.45f, 0.3f, -1));
        sun.direction = -toSun, sun.sourceRadius = 0.02f;
        img = t.r->renderOffscreen(f, 640, 480);
        const auto zenith = pixel(img, 20, 4), horizon = pixel(img, 20, 236), ground = pixel(img, 20, 400), disc = at(ls.cam.eye + toSun * 50.0f);
        std::fprintf(stderr, "sky: top %d %d %d, horizon %d %d %d, ground %d %d %d, sun %d %d %d\n", zenith[0], zenith[1], zenith[2], horizon[0], horizon[1],
                     horizon[2], ground[0], ground[1], ground[2], disc[0], disc[1], disc[2]);
        CHECK(zenith[2] > zenith[0] + 40 && horizon[0] > horizon[2] + 100 && ground[1] > 2 * ground[0] && ground[1] > 2 * ground[2]);
        CHECK(lum(disc) > lum(zenith) + 150);
        // Without a settings change, resizing must still look like a fresh cut. Repeat the same two
        // samples after an odd number of frames to exercise both history slots and the noise sequence.
        post.filmGrain = true, post.ao = AmbientOcclusion::Gtao, post.gi = GlobalIllumination::RayTraced;
        sun.castsRtShadow = true;
        for (Upscaler mode : {Upscaler::Taa, Upscaler::Off, Upscaler::FsrQuality}) {
            post.upscaler = mode;
            t.r->setSettings(post);
            t.r->renderOffscreen(f, 320, 240);
            const Image resized = t.r->renderOffscreen(f, 256, 192);
            const Image settled = t.r->renderOffscreen(f, 256, 192);
            t.r->renderOffscreen(f, 256, 192);
            f.cameraCut = true;
            CHECK(t.r->renderOffscreen(f, 256, 192).rgba == resized.rgba);
            f.cameraCut = false;
            CHECK(t.r->renderOffscreen(f, 256, 192).rgba == settled.rgba);
        }
        sun.sourceRadius = 0;

        // Settings changed between frames (the in-game graphics pages): MSAA samples, shadow map size, upscaler / FSR
        // contexts, render scale, AO / GI / RT shadows and the presentation switch rebuild their resources at runtime;
        // VkTest::finish requires the whole sequence to be validation-clean.
        const ShadowLight light{glm::perspectiveRH_ZO(glm::radians(60.0f), 1.0f, 1.0f, 20.0f) * glm::lookAtRH(glm::vec3(0, 0, 10), glm::vec3(0), glm::vec3(0, 1, 0)),
                                {0, 0, 0, 0.5f}};
        sun.shadowMap = 0;
        f.shadowLights = {&light, 1};
        Frame u = s.frame();
        u.shadowLights = {&light, 1};
        struct Step {
            std::uint32_t msaa, shadowMap;
            Upscaler upscaler;
            float scale;
            AmbientOcclusion ao;
            GlobalIllumination gi;
            bool rtShadows;
            PresentMode mode;
        };
        constexpr Step kSteps[] = {
            {4, 2048, Upscaler::Taa, 1.0f, AmbientOcclusion::Gtao, GlobalIllumination::RayTraced, true, PresentMode::Enhanced},
            {8, 1024, Upscaler::FsrQuality, 1.0f, AmbientOcclusion::Ssao, GlobalIllumination::Ambient, false, PresentMode::Enhanced},
            {2, 4096, Upscaler::FsrPerformance, 0.5f, AmbientOcclusion::Off, GlobalIllumination::Off, true, PresentMode::Enhanced},
            {1, 2048, Upscaler::Off, 2.0f, AmbientOcclusion::Gtao, GlobalIllumination::RayTraced, false, PresentMode::Enhanced},
            {4, 1024, Upscaler::FsrNative, 1.5f, AmbientOcclusion::Ssao, GlobalIllumination::RayTraced, true, PresentMode::Original},
            {8, 2048, Upscaler::Taa, 0.75f, AmbientOcclusion::Gtao, GlobalIllumination::Ambient, true, PresentMode::Enhanced},
        };
        for (const Step& st : kSteps) {
            RenderSettings rs = t.r->settings();
            rs.msaa = st.msaa > 1, rs.msaaSamples = st.msaa, rs.shadowMapSize = st.shadowMap, rs.upscaler = st.upscaler, rs.renderScale = st.scale;
            rs.ao = st.ao, rs.gi = st.gi, rs.rtShadows = st.rtShadows, rs.mode = st.mode;
            t.r->setSettings(rs);
            for (int i = 0; i < 2; ++i) CHECK(t.r->renderOffscreen(f, 320, 240).width == 320);
            CHECK(t.r->renderOffscreen(u, 320, 240).width == 320);
        }
        std::fprintf(stderr, "settings changes: %u validation messages\n", t.messages->load());
    }

    t.finish();
    return 0;
}
