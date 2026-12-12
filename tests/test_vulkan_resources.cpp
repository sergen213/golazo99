// Resource create/destroy cycles, caching by key and 32-bit index meshes under validation.
#include "vk_test.hpp"

#include <vector>

using namespace f99::render;

static Image solid(std::uint32_t w, std::uint32_t h, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    Image img{w, h, std::vector<std::uint8_t>(std::size_t(w) * h * 4)};
    for (std::size_t i = 0; i < img.rgba.size(); i += 4) img.rgba[i] = r, img.rgba[i + 1] = g, img.rgba[i + 2] = b, img.rgba[i + 3] = 255;
    return img;
}

// Full-screen quad at z=0 seen by the default camera, as a grid of n x n cells (n+1)^2 vertices.
static MeshData grid(std::uint32_t n) {
    MeshData m;
    for (std::uint32_t y = 0; y <= n; ++y)
        for (std::uint32_t x = 0; x <= n; ++x) m.vertices.push_back({{-10 + 20.0f * x / n, -10 + 20.0f * y / n, 0}, {0, 0, 1}, {float(x) / n, float(y) / n}});
    for (std::uint32_t y = 0; y < n; ++y)
        for (std::uint32_t x = 0; x < n; ++x) {
            std::uint32_t a = y * (n + 1) + x, b = a + 1, c = a + n + 1, d = c + 1;
            m.indices.insert(m.indices.end(), {a, b, d, a, d, c});
        }
    return m;
}

int main() {
    VkTest t({PresentMode::Enhanced, Aspect::Pillarbox4x3, true});

    // Cache: same key -> same id; after destroy the key creates a fresh resource.
    TextureId a = t.r->createTexture(solid(4, 4, 1, 2, 3), Wrap::Repeat, "k");
    CHECK(a != 0 && t.r->createTexture(solid(8, 8, 9, 9, 9), Wrap::Repeat, "k") == a);
    t.r->destroyTexture(a);
    TextureId b = t.r->createTexture(solid(8, 8, 9, 9, 9), Wrap::Repeat, "k");
    CHECK(b != 0);
    MeshId m1 = t.r->createMesh(grid(1), "g");
    CHECK(t.r->createMesh(grid(2), "g") == m1);
    CHECK_THROWS(t.r->createTexture(Image{2, 2, {1, 2, 3}}, Wrap::Clamp));
    CHECK_THROWS(t.r->createMesh(MeshData{{Vertex{}}, {0, 0, 1}, {}}));
    CHECK_THROWS(t.r->destroyMesh(0));

    // Churn: odd sizes (non-power-of-two mip chains), u16 meshes, renders in between.
    for (std::uint32_t i = 1; i <= 40; ++i) {
        TextureId tex = t.r->createTexture(solid(i * 7 % 300 + 1, i * 13 % 200 + 1, std::uint8_t(i * 6), 100, 50), i % 2 ? Wrap::Repeat : Wrap::Clamp);
        MeshId mesh = t.r->createMesh(grid(i));
        DrawItem d{mesh, {tex}, glm::mat4(1)};
        Frame f{{}, {&d, 1}, nullptr, {0, 0, 0, 1}, {}, nullptr, {}};
        Image img = t.r->renderOffscreen(f, 64, 48);
        CHECK(near(pixel(img, 32, 24), i * 6 % 256, 100, 50, 2));
        t.r->destroyMesh(mesh);
        t.r->destroyTexture(tex);
    }

    // Model_blendCornerColours 0x40E0C8 truncates the tinted weights *before* blending the two .lm bytes.
    MeshData skin = grid(1);
    for (const auto& vertex : skin.vertices) {
        SkinVertex& v = skin.skin.emplace_back();
        v.pos[0] = vertex.pos;
        v.weight.x = 1;
        v.light[0] = packRgba(160, 216, 125);
        v.light[1] = packRgba(125, 74, 202);
    }
    const std::array palette{glm::mat4(1)};
    DrawItem player{t.r->createMesh(skin), {}};
    player.tint = packRgba(178, 232, 150);
    player.lightBlend = {181 / 256.0f, 181 / 256.0f, 0, 0};
    const Image lit = t.r->renderOffscreen(Frame{{}, {&player, 1}, nullptr, {}, palette, nullptr, {}}, 64, 48);
    CHECK(near(pixel(lit, 32, 24), 139, 185, 135, 0));
    t.r->destroyMesh(player.mesh);

    // 300x300 grid = 90601 vertices -> 32-bit indices.
    MeshId big = t.r->createMesh(grid(300));
    TextureId red = t.r->createTexture(solid(2, 2, 255, 0, 0), Wrap::Clamp, "red");
    DrawItem d{big, {red}, glm::mat4(1)};
    Image img = t.r->renderOffscreen(Frame{{}, {&d, 1}, nullptr, {0, 0, 0, 1}, {}, nullptr, {}}, 64, 48);
    CHECK(near(pixel(img, 5, 5), 255, 0, 0, 0));
    t.r->destroyMesh(big);
    t.finish();
    return 0;
}
