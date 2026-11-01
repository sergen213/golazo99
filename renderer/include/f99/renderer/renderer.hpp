#pragma once
// Backend-neutral renderer interface. See docs/RENDERER.md.
//
// Conventions: right-handed world, +Y up, metres. Camera::projection() follows the
// GL clip convention with depth mapped to [0,1] (GLM_FORCE_DEPTH_ZERO_TO_ONE); backends
// apply their own clip-space Y orientation. Front faces wind counter-clockwise.
#include <glm/glm.hpp>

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

// Triangle list. Backends store 16-bit indices when every index fits, otherwise 32-bit.
struct MeshData {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
};

enum class Blend { Opaque, Alpha };

struct Material {
    TextureId texture = 0;
    Blend blend = Blend::Opaque;
    float alphaCutoff = 0.0f; // fragments with alpha below this are discarded (0 = no alpha test)
    bool doubleSided = false;
};

struct DrawItem {
    MeshId mesh = 0;
    Material material;
    glm::mat4 model{1.0f};
};

// Perspective camera. The vertical FOV is fixed; a wider viewport widens the horizontal
// FOV (Hor+), so widescreen shows more of the scene and never stretches it.
struct Camera {
    glm::vec3 eye{0, 0, 5}, target{0, 0, 0}, up{0, 1, 0};
    float verticalFovDeg = 45.0f;
    float nearZ = 0.5f, farZ = 1000.0f;

    [[nodiscard]] glm::mat4 view() const;
    [[nodiscard]] glm::mat4 projection(float aspect) const;
    [[nodiscard]] float horizontalFovDeg(float aspect) const;
};

// 2D quads in the virtual 640x480 screen (origin top-left, +Y down), drawn after the 3D scene
// with alpha blending and no depth test. Consecutive quads with the same texture batch together.
class SpriteBatch {
public:
    static constexpr float kWidth = 640.0f, kHeight = 480.0f;
    struct Run {
        TextureId texture;
        std::uint32_t firstVertex, vertexCount;
    };

    void clear() { vertices_.clear(), runs_.clear(); }
    // dst = {x, y, w, h} in virtual pixels; uv = {u0, v0, u1, v1}.
    void draw(TextureId tex, glm::vec4 dst, glm::vec4 uv = {0, 0, 1, 1}, std::uint32_t rgba = 0xFFFFFFFFu);
    [[nodiscard]] std::span<const Vertex> vertices() const { return vertices_; }
    [[nodiscard]] std::span<const Run> runs() const { return runs_; }

private:
    std::vector<Vertex> vertices_; // 6 per quad (two triangles)
    std::vector<Run> runs_;
};

// original: 3D at 640x480, nearest-neighbour upscale, always 4:3 pillarboxed.
// enhanced: native resolution, MSAA when supported, 4:3 pillarbox or Hor+ widescreen.
enum class PresentMode { Original, Enhanced };
enum class Aspect { Pillarbox4x3, Widescreen };

struct RenderSettings {
    PresentMode mode = PresentMode::Original;
    Aspect aspect = Aspect::Pillarbox4x3; // enhanced only
    bool msaa = true;                     // enhanced only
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
};
[[nodiscard]] Rect fit4x3(std::uint32_t w, std::uint32_t h); // largest centred 4:3 rect
[[nodiscard]] Layout computeLayout(const RenderSettings& s, std::uint32_t outW, std::uint32_t outH);

struct Frame {
    Camera camera;
    std::span<const DrawItem> draws;
    const SpriteBatch* ui = nullptr;
    glm::vec4 clearColor{0, 0, 0, 1}; // scene background; the area outside Layout::dest is black
};

class Renderer {
public:
    virtual ~Renderer() = default;
    // A non-empty cacheKey returns the existing resource when one was created with that key.
    virtual TextureId createTexture(const Image& img, Wrap wrap, std::string_view cacheKey = {}) = 0;
    virtual MeshId createMesh(const MeshData& mesh, std::string_view cacheKey = {}) = 0;
    virtual void destroyTexture(TextureId id) = 0;
    virtual void destroyMesh(MeshId id) = 0;
    virtual void setSettings(const RenderSettings& s) = 0;
    [[nodiscard]] virtual const RenderSettings& settings() const = 0;
    // Renders and presents to the window surface. Returns false when no frame was presented
    // (zero-sized/minimised window); swapchain recreation is handled internally.
    virtual bool present(const Frame& frame) = 0;
    // Renders into an offscreen width x height image and reads it back (no surface needed).
    virtual Image renderOffscreen(const Frame& frame, std::uint32_t width, std::uint32_t height) = 0;
    // Validation-layer warnings + errors reported so far (0 when validation is disabled).
    [[nodiscard]] virtual std::uint32_t validationMessageCount() const = 0;
    [[nodiscard]] virtual std::string deviceName() const = 0;
};

} // namespace f99::render
