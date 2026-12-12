#pragma once
// Backend-neutral renderer interface. See docs/RENDERER.md.
//
// Conventions: right-handed world, +Y up. Units are the caller's (the match uses FIFA 99 game
// units, 1/16 ft). Camera::projection() follows the GL clip convention with depth mapped to [0,1]
// (GLM_FORCE_DEPTH_ZERO_TO_ONE); backends apply their own clip-space Y orientation. Front faces
// wind counter-clockwise.
#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace f99::render {

// RGBA8 image, row-major, top-down.
struct Image {
    std::uint32_t width = 0, height = 0;
    std::vector<std::uint8_t> rgba;
};

enum class Wrap { Repeat, Clamp };

using TextureId = std::uint32_t; // 0 = none (backends substitute opaque white)
using MeshId = std::uint32_t;    // 0 = invalid

struct Vertex {
    glm::vec3 pos{};
    glm::vec3 normal{0, 1, 0};
    glm::vec2 uv{};
    std::uint32_t rgba = 0xFFFFFFFFu; // bytes R,G,B,A in memory order (little-endian 0xAABBGGRR)
};
static_assert(sizeof(Vertex) == 36);

[[nodiscard]] constexpr std::uint32_t packRgba(std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a = 255) {
    return std::uint32_t(r) | std::uint32_t(g) << 8 | std::uint32_t(b) << 16 | std::uint32_t(a) << 24;
}

// Per-vertex skin data, parallel to MeshData::vertices (Vertex::pos is then ignored). PCMD skins
// store every influence as a position in its joint's frame (docs/formats/PCMD.md), so the skinned
// position is sum_i weight[i] * (joint[joint_i] * pos[i]) - up to 3 influences, as in the data.
struct SkinVertex {
    std::array<glm::vec3, 3> pos{};
    glm::vec3 weight{};       // unused influences: weight 0
    std::uint32_t joints = 0; // joint index of influence i in byte i, relative to DrawItem::jointOffset
    // Optional 4-direction prelight (FIFA 99 player .lm colour maps): when DrawItem::lightBlend is
    // non-zero the vertex colour is sum_i lightBlend[i] * light[i] instead of Vertex::rgba.
    std::array<std::uint32_t, 4> light{};
    // Smooth normal of influence i in its joint's frame (like pos[i]); the skinned normal is
    // normalize(sum_i weight[i] * mat3(joint[joint_i]) * normal[i]). All zero = no normals (unlit draw).
    std::array<glm::vec3, 3> normal{};
};
static_assert(sizeof(SkinVertex) == 104);

// Triangle list. Backends store 16-bit indices when every index fits, otherwise 32-bit.
// A non-empty `skin` (same size as `vertices`) makes the mesh GPU-skinned.
struct MeshData {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<SkinVertex> skin;
};

enum class Blend { Opaque, Alpha };

struct Material {
    TextureId texture = 0;
    Blend blend = Blend::Opaque;
    float alphaCutoff = 0.0f; // fragments with alpha below this are discarded (0 = no alpha test)
    bool doubleSided = false;
    float colorScale = 1.0f; // output = texture * vertex colour * colorScale (2 = D3D MODULATE2X)
    bool receiveShadow = false; // darkened by Frame::shadowLights (enhanced shadow maps)
    // false: opaque draws leave the depth buffer untouched (the 1998 pitch is drawn with the z buffer
    // off, FUN_004039B0, so later ground decals below y = 0 still show). Rigid meshes and world runs.
    // Alpha world runs in the lit pipeline: false marks a ground layer, blended before every alpha draw item
    // (transparents never write depth, so a layer drawn after them would paint over a net in front of it).
    bool depthWrite = true;
    // Enhanced lit pipeline (Frame::lighting.enabled) only; ignored otherwise.
    float roughness = 0.9f;  // GGX roughness of the specular lobe (grass/cloth ~0.9, wet pitch / glass lower)
    float specular = 0.04f;  // F0 reflectance
    float emissive = 0.0f;   // albedo * emissive is added unlit (floodlight panels, scoreboards) and feeds bloom
    bool lit = true;         // false: draws its albedo unlit (sky, UI-like decals, the original's fullbright sprites)
    bool operator==(const Material&) const = default;
};

struct DrawItem {
    MeshId mesh = 0;
    Material material;
    glm::mat4 model{1.0f};
    // Previous frame's model matrix (motion vectors for TAA / FSR / frame generation). All zero (the
    // default) = same as `model`; the scene sets it for items that move.
    glm::mat4 prevModel{0.0f};
    std::uint32_t jointOffset = 0; // skinned meshes: first matrix of this draw in Frame::joints
    glm::vec4 lightBlend{0.0f};    // skinned meshes: weights of SkinVertex::light (all 0 = off)
    // Shadow maps (Frame::shadowLights): kCastShadow renders the item into them; kShadowOnly also skips
    // it in the main pass (invisible casters, e.g. a sphere for the ball sprite).
    static constexpr std::uint8_t kCastShadow = 1, kShadowOnly = 2;
    std::uint8_t shadow = 0;
    // Original skinned prelight: scale each direction weight by its RGB tint byte before the corner sum
    // (Model_setTint 0x40E04C / Model_blendCornerColours 0x40E0C8); packRgba, 0 = none.
    std::uint32_t tint = 0;
};

// Perspective camera. The vertical FOV is fixed; a wider viewport widens the horizontal
// FOV (Hor+), so widescreen shows more of the scene and never stretches it.
struct Camera {
    glm::vec3 eye{0, 0, 5}, target{0, 0, 0}, up{0, 1, 0};
    float verticalFovDeg = 45.0f;
    float nearZ = 0.5f, farZ = 1000.0f;
    // Left-handed view space like Direct3D / the 1998 game: looking along +z with +y up, +x is to the
    // right of the screen. Front faces then wind clockwise in world space (backends flip culling).
    bool leftHanded = false;

    [[nodiscard]] glm::mat4 view() const;
    [[nodiscard]] glm::mat4 projection(float aspect) const;
    [[nodiscard]] float horizontalFovDeg(float aspect) const;
    // World-space right and up axes of the view (for billboards).
    [[nodiscard]] std::pair<glm::vec3, glm::vec3> axes() const;
};

// 2D quads in the virtual 640x480 screen (origin top-left, +Y down), drawn after the 3D scene
// with alpha blending and no depth test. Consecutive quads with the same texture batch together.
//
// Anchors (enhanced widescreen): the backend widens the virtual space to 480 * aspect and keeps
// 0..640 centred. Quads drawn under Anchor::Left/Right move with the left/right screen edge (corner
// HUD elements), Stretch quads span the full width (fades), and with `scalable` they are scaled by
// RenderSettings::hudScale about `pivot`. Encoded per vertex (pos.z = edge side, normal = pivot,
// scalable); in original mode and in 4:3 output it changes nothing.
class SpriteBatch {
public:
    static constexpr float kWidth = 640.0f, kHeight = 480.0f;
    enum class Anchor { Center, Left, Right, Stretch };
    struct Run {
        TextureId texture;
        std::uint32_t firstVertex, vertexCount;
    };

    void clear() { vertices_.clear(), runs_.clear(), setAnchor(Anchor::Center); }
    // Applies to the following draw() calls until changed (clear() resets to Center).
    void setAnchor(Anchor a, glm::vec2 pivot = {}, bool scalable = false) { anchor_ = a, pivot_ = pivot, scalable_ = scalable; }
    // dst = {x, y, w, h} in virtual pixels; uv = {u0, v0, u1, v1}.
    void draw(TextureId tex, glm::vec4 dst, glm::vec4 uv = {0, 0, 1, 1}, std::uint32_t rgba = 0xFFFFFFFFu);
    // Any quad: corners in drawing order (two triangles 0-1-2, 0-2-3) with per-corner uv and colour.
    void quad(TextureId tex, const std::array<glm::vec2, 4>& pos, const std::array<glm::vec2, 4>& uv, const std::array<std::uint32_t, 4>& rgba);
    [[nodiscard]] std::span<const Vertex> vertices() const { return vertices_; }
    [[nodiscard]] std::span<const Run> runs() const { return runs_; }

private:
    std::vector<Vertex> vertices_; // 6 per quad (two triangles)
    std::vector<Run> runs_;
    Anchor anchor_ = Anchor::Center;
    glm::vec2 pivot_{};
    bool scalable_ = false;
};

// World-space triangles rebuilt every frame (billboards, shadows, markers). Drawn after all meshes
// in submission order, depth-tested (opaque materials also write depth); consecutive quads with an
// equal material batch together.
class WorldBatch {
public:
    struct Run {
        Material material;
        std::uint32_t firstVertex, vertexCount;
    };
    void clear() { vertices_.clear(), runs_.clear(), normal_ = {}; }
    // Quads added from now on take this normal instead of their face's ({} = the face's again): a camera-facing
    // particle is lit like the surface it stands for (a snowflake: lit from above), not like a card turned to the eye.
    void setNormal(glm::vec3 n) { normal_ = n; }
    // c = corners top-left, bottom-left, bottom-right, top-right; uv = {u0, v0, u1, v1}.
    void quad(const Material& m, const std::array<glm::vec3, 4>& c, glm::vec4 uv = {0, 0, 1, 1}, std::uint32_t rgba = 0xFFFFFFFFu);
    void quad(const Material& m, const std::array<glm::vec3, 4>& c, glm::vec4 uv, const std::array<std::uint32_t, 4>& rgba); // per corner
    void tri(const Material& m, const std::array<glm::vec3, 3>& c, const std::array<glm::vec2, 3>& uv, std::uint32_t rgba = 0xFFFFFFFFu);
    // Camera-facing quad; `right`/`up` from Camera::axes().
    void billboard(const Material& m, glm::vec3 centre, glm::vec2 halfSize, glm::vec3 right, glm::vec3 up, glm::vec4 uv = {0, 0, 1, 1},
                   std::uint32_t rgba = 0xFFFFFFFFu);
    [[nodiscard]] std::span<const Vertex> vertices() const { return vertices_; }
    [[nodiscard]] std::span<const Run> runs() const { return runs_; }

private:
    std::vector<Vertex> vertices_; // 6 per quad, 3 per triangle
    std::vector<Run> runs_;
    glm::vec3 normal_{};
};

// Linear fog over eye distance; disabled when end <= start.
struct Fog {
    glm::vec3 color{0, 0, 0};
    float start = 0, end = 0;
};

// original: 3D at 640x480, nearest-neighbour upscale, always 4:3 pillarboxed.
// enhanced: native resolution, MSAA when supported, 4:3 pillarbox or Hor+ widescreen.
enum class PresentMode { Original, Enhanced };
enum class Aspect { Pillarbox4x3, Widescreen };
enum class TextureFilter { Nearest, Bilinear, Trilinear };     // enhanced (original always samples nearest)
enum class OutputFilter { Nearest, Integer, SharpBilinear, Crt }; // original: how the 640x480 image is scaled
enum class PostAA { None, Fxaa };                               // enhanced (unlit path)
enum class Upscaler { Off, Taa, FsrNative, FsrQuality, FsrBalanced, FsrPerformance }; // lit path
enum class AmbientOcclusion { Off, Ssao, Gtao };
enum class GlobalIllumination { Off, Ambient, RayTraced }; // Ambient = the analytic environment (Lighting) only
enum class Tonemapper { Aces, Agx, Reinhard, Off }; // Off: exposed linear colour, clipped at white (HDR10: at peak)

struct RenderSettings {
    PresentMode mode = PresentMode::Original;
    Aspect aspect = Aspect::Pillarbox4x3; // enhanced only
    bool msaa = true;                     // enhanced only
    // --- enhanced ---
    std::uint32_t msaaSamples = 4;    // 2, 4 or 8 when msaa; clamped to what the device supports
    TextureFilter filter = TextureFilter::Trilinear;
    std::uint32_t anisotropy = 16;    // 1 = off; clamped to the device limit (Bilinear/Trilinear only)
    float renderScale = 1.0f;         // 3D resolution / output resolution: > 1 supersamples (SSAA), < 1 undersamples
    PostAA postAA = PostAA::None;
    bool shadows = true;              // pose-accurate soft shadow maps instead of the planar blob shadows
    std::uint32_t shadowMapSize = 2048;
    float shadowSoftness = 1.5f;      // PCF radius in shadow-map texels
    float hudScale = 1.0f;            // SpriteBatch quads drawn `scalable`
    bool hudAnchor = true;            // widescreen: SpriteBatch::Anchor::Left/Right follow the screen edges
    bool uiUpscale = true;            // front-end art composited at output resolution (Lanczos, smoothed glyphs)
    // Lit pipeline (used when the frame supplies Frame::lighting.enabled; the front end and unlit
    // scenes keep the forward path). AA there is temporal: MSAA applies to the unlit path only.
    Upscaler upscaler = Upscaler::Taa;  // Taa = native-res TAA; Fsr* = FSR 3 upscaling (renderScale ignored)
    float sharpness = 0.3f;           // CAS / FSR RCAS strength 0..1 (0 = off)
    bool frameGeneration = false;     // FSR 3 frame interpolation (present() only; offscreen renders real frames)
    AmbientOcclusion ao = AmbientOcclusion::Gtao;
    bool contactShadows = true;       // screen-space short rays towards the key light
    bool rtShadows = true;            // ray-query shadows replace the shadow maps (needs VK_KHR_ray_query)
    GlobalIllumination gi = GlobalIllumination::RayTraced;
    bool bloom = true;
    bool autoExposure = true;
    Tonemapper tonemapper = Tonemapper::Agx;
    bool hdrOutput = false;           // HDR10 (ST.2084 / BT.2020) swapchain when the surface offers it
    float hdrPeakNits = 1000.0f, hdrPaperWhiteNits = 200.0f;
    bool filmGrain = false, vignette = true, chromaticAberration = false;
    bool depthOfField = true;         // replays / cut-scenes only (Frame::post.dofFocus > 0)
    bool motionBlur = false;
    // --- original ---
    OutputFilter outputFilter = OutputFilter::Nearest; // post only: the 640x480 image itself is unchanged
    bool operator==(const RenderSettings&) const = default;
};

struct Rect {
    std::int32_t x = 0, y = 0;
    std::uint32_t w = 0, h = 0;
    bool operator==(const Rect&) const = default;
};

// Where things land for an output of outW x outH pixels.
struct Layout {
    std::uint32_t sceneW = 0, sceneH = 0; // internal 3D render target size
    Rect ui;                              // 640x480 virtual UI area inside the scene target
    Rect dest;                            // where the scene target is copied in the output
    Rect uiOut;                           // the 640x480 virtual UI area in output pixels
    // The scene target goes through the output shader (FXAA, SSAA resolve, sharp-bilinear, CRT) instead
    // of a plain blit; in enhanced mode the UI is then drawn after it, at output resolution.
    bool post = false;
};
[[nodiscard]] Rect fit4x3(std::uint32_t w, std::uint32_t h); // largest centred 4:3 rect
[[nodiscard]] Layout computeLayout(const RenderSettings& s, std::uint32_t outW, std::uint32_t outH);
// Integer supersampling factor (1..4) for 640x480 UI art composited for this output (uiUpscale).
[[nodiscard]] int uiSupersample(const RenderSettings& s, std::uint32_t outW, std::uint32_t outH);

// One shadow-casting light (at most ShadowLight::kMax): world -> clip (GL convention, depth [0,1]; the
// backend applies its own Y flip), and the colour/strength the shadowed receivers blend towards.
struct ShadowLight {
    static constexpr std::size_t kMax = 4;
    glm::mat4 viewProj{1.0f};
    glm::vec4 color{0, 0, 0, 0.5f}; // rgb, a = strength
    float softness = 0;             // PCF radius in shadow-map UV, from the first light; 0 = RenderSettings::shadowSoftness texels
};

// Enhanced lit pipeline. Units: positions in world units, colours linear RGB with intensity folded in
// (an illuminance-like scale where the sun is ~1..5 and exposure maps the scene to display).
struct LocalLight {
    enum class Type : std::uint8_t { Directional, Point, Spot };
    Type type = Type::Directional;
    glm::vec3 position{};               // point / spot
    glm::vec3 direction{0, -1, 0};      // directional: direction the light travels; spot: cone axis
    glm::vec3 color{1, 1, 1};
    float range = 0;                    // point / spot: zero contribution beyond (smooth falloff)
    float innerCos = 1, outerCos = 0.7f; // spot cone
    float sourceRadius = 0;             // soft-shadow cone (RT shadows) / PCF scale; world units (point/spot), radians (directional)
    std::int32_t shadowMap = -1;        // index into Frame::shadowLights used when RT shadows are off; -1 = unshadowed
    bool castsRtShadow = true;
};

struct Lighting {
    bool enabled = false;
    static constexpr std::size_t kMaxLights = 16;
    std::span<const LocalLight> lights;
    // The environment, as radiance: the sky from skyColor at the zenith to horizonColor at the horizon, groundColor
    // below it. The visible sky shows it (with the first directional light's disc and aureole), the ambient light is
    // its irradiance, GI ray misses see it and smooth surfaces mirror it (sky.glsl).
    glm::vec3 skyColor{0.2f, 0.27f, 0.42f}, horizonColor{0.52f, 0.58f, 0.64f}, groundColor{0.06f, 0.11f, 0.05f};
    // 0 = the 1998 vertex colours / .lm prelight are ignored (albedo = texture), 1 = they multiply the
    // albedo fully (the baked shading stays on top of the dynamic lighting).
    float bakedLightMix = 0.35f;
    float giIntensity = 1.0f;
};

// Look controls (per weather / time of day, from the lighting rig); RenderSettings toggles the effects.
struct PostParams {
    float exposureEv = 0;               // manual exposure, or the bias over auto exposure
    float autoExposureMinEv = -4, autoExposureMaxEv = 4, autoExposureSpeed = 1.5f;
    float bloomIntensity = 0.06f, bloomThreshold = 1.0f;
    float saturation = 1.0f, contrast = 1.0f;
    glm::vec3 tint{1, 1, 1};
    float vignette = 0.25f, filmGrain = 0.04f, chromaticAberration = 0.002f;
    float dofFocus = 0;                 // eye distance in focus; 0 = no depth of field this frame
    float dofRange = 0;                 // half depth around dofFocus kept fully sharp (the featured group)
    float dofAperture = 0.5f;           // circle of confusion scale (0 = no depth of field)
    float motionBlur = 0.5f;            // shutter fraction
};

struct Frame {
    Camera camera;
    std::span<const DrawItem> draws;
    const SpriteBatch* ui = nullptr;
    glm::vec4 clearColor{0, 0, 0, 1}; // scene background; the area outside Layout::dest is black
    std::span<const glm::mat4> joints; // skin palettes (world-from-joint before DrawItem::model)
    const WorldBatch* world = nullptr;
    Fog fog;
    // Drawn first, without depth test or depth write (sky gradients behind everything); unfogged. Not drawn in lit
    // frames: there the empty pixels show Lighting's sky.
    const WorldBatch* background = nullptr;
    // Enhanced shadow maps (ignored when RenderSettings::shadows is off or in original mode).
    std::span<const ShadowLight> shadowLights;
    std::span<const glm::mat4> prevJoints; // last frame's palettes, same layout as `joints` (empty = same)
    bool cameraCut = false;                // history is invalid (camera cut, replay jump): TAA/FSR/GI reset
    Lighting lighting;                     // enabled = the enhanced lit pipeline
    PostParams post;
};

// Counters of the most recent frame (present / renderOffscreen) and current device memory, for
// profiling (`fifa99 --perf-report`, docs/PERFORMANCE.md). Backends without support return zeros.
struct RenderStats {
    std::uint32_t draws = 0, pipelineBinds = 0, descriptorBinds = 0;
    double recordMs = 0;            // CPU time spent recording the last frame's command buffer
    double gpuMs = -1;              // GPU time of the latest completed frame (timestamp queries); < 0 unknown
    double rayTracingMs = -1;       // RT pass including acceleration structures and filtering
    std::uint64_t streamBytes = 0;  // host -> device bytes streamed for the last frame (vertices, joints, UBO)
    std::uint64_t imageBytes = 0, bufferBytes = 0; // live device memory of images (textures + targets) / buffers
    std::uint32_t textures = 0, meshes = 0;
    std::uint32_t presented = 0;    // swapchain images queued by the last present(): 2 with frame generation, else 1
    bool rayQueriesDispatched = false; // shadow or GI ray-query dispatch recorded, not just requested
    bool generatedFrame = false;     // second image interpolated, not a first-frame or camera-cut copy
};

// Optional device capabilities (UI greys out what is missing; the renderer falls back on its own).
struct RenderCaps {
    bool rayQuery = false;           // VK_KHR_acceleration_structure + ray_query: RenderSettings::rtShadows, gi = RayTraced
    bool rayTracingPipeline = false; // VK_KHR_ray_tracing_pipeline as well
    bool hdrOutput = false;          // the window surface offers HDR10 (ST.2084): RenderSettings::hdrOutput
};

class Renderer {
public:
    virtual ~Renderer() = default;
    // A non-empty cacheKey returns the existing resource when one was created with that key.
    virtual TextureId createTexture(const Image& img, Wrap wrap, std::string_view cacheKey = {}) = 0;
    virtual MeshId createMesh(const MeshData& mesh, std::string_view cacheKey = {}) = 0;
    virtual void destroyTexture(TextureId id) = 0;
    virtual void destroyMesh(MeshId id) = 0;
    // End a scene in one synchronization step. Each nonzero ID must be live and owned exclusively by the caller.
    // Zero slots can be left by an interrupted upload.
    virtual void releaseResources(std::span<const TextureId> textures, std::span<const MeshId> meshes) noexcept = 0;
    // New texels for a texture of the same size (mips rebuilt). Waits until earlier frames stop sampling it, so
    // meant for a few updates per second (a slowly changing map), not per-frame streaming.
    virtual void updateTexture(TextureId id, const Image& img) = 0;
    // Changes apply from the next frame: render targets, shadow maps and upscaler state are rebuilt as needed and
    // temporal history (TAA / FSR / AO / GI / exposure) restarts, so the old look never blends into the new one.
    virtual void setSettings(const RenderSettings& s) = 0;
    [[nodiscard]] virtual const RenderSettings& settings() const = 0;
    // Renders and presents to the window surface. Returns false when no frame was presented
    // (zero-sized/minimised window); swapchain recreation is handled internally.
    virtual bool present(const Frame& frame) = 0;
    // Blocks until the last present()ed frame is on screen (VK_KHR_present_wait), at most 50 ms; returns at once when
    // the device cannot tell or frame generation presents. Reading input right after this instead of right after
    // present() puts that input on screen one refresh sooner (vsync queues a frame ahead otherwise): front-end menus.
    virtual void waitPresented() {}
    // Renders into an offscreen width x height image and reads it back (no surface needed).
    virtual Image renderOffscreen(const Frame& frame, std::uint32_t width, std::uint32_t height) = 0;
    // Validation-layer warnings + errors reported so far (0 when validation is disabled).
    [[nodiscard]] virtual std::uint32_t validationMessageCount() const = 0;
    [[nodiscard]] virtual std::string deviceName() const = 0;
    [[nodiscard]] virtual RenderStats stats() const { return {}; }
    [[nodiscard]] virtual RenderCaps caps() const { return {}; }
    // Swapchain pacing at runtime (VulkanConfig::presentMode / frameLimit): vsync = FIFO, else mailbox (immediate where
    // unavailable); frameLimit fps (0 = off). The swapchain is recreated before the next present.
    virtual void setPresentMode(bool vsync, double frameLimit) { (void)vsync, (void)frameLimit; }
};

} // namespace f99::render
