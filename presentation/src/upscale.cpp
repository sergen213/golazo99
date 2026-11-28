#include "f99/presentation/upscale.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace f99::presentation {

namespace {


// Premultiplied colour and alpha, 0..255.
struct Plane {
    int w = 0, h = 0;
    std::vector<glm::vec4> px;
    std::vector<float> key; // what edges are measured in: luma + alpha
    Plane(int width, int height) : w(width), h(height), px(std::size_t(width) * std::size_t(height)), key(px.size()) {}
    [[nodiscard]] std::size_t at(int x, int y) const { return std::size_t((y % h + h) % h) * std::size_t(w) + std::size_t((x % w + w) % w); }
    void set(int x, int y, glm::vec4 v) {
        const std::size_t i = at(x, y);
        px[i] = v, key[i] = 0.299f * v.r + 0.587f * v.g + 0.114f * v.b + v.a;
    }
};

// One new texel in the middle of a 4x4 neighbourhood m[row][column] (indices into `p`): the 4-tap filter along
// the diagonal the neighbourhood varies less along, faded into the mean of both diagonals where neither stands
// out. `edge` weighs the differences (Super-xBR's wp), `lobe` is the negative outer tap.
glm::vec4 between(const Plane& p, const std::array<std::array<std::size_t, 4>, 4>& m, const std::array<float, 6>& edge, float lobe) {
    auto d = [&](int a, int b, int c, int e) { return std::abs(p.key[m[std::size_t(a)][std::size_t(b)]] - p.key[m[std::size_t(c)][std::size_t(e)]]); };
    // Variation along the "/" diagonal and along the "\" diagonal.
    const float up = edge[0] * (d(0, 2, 1, 1) + d(1, 1, 2, 0) + d(1, 3, 2, 2) + d(2, 2, 3, 1)) + edge[1] * (d(0, 3, 1, 2) + d(2, 1, 3, 0)) +
                     edge[2] * (d(0, 3, 2, 1) + d(1, 2, 3, 0)) + edge[3] * d(1, 2, 2, 1) + edge[4] * (d(0, 2, 2, 0) + d(1, 3, 3, 1)) +
                     edge[5] * (d(0, 1, 1, 0) + d(2, 3, 3, 2));
    const float down = edge[0] * (d(0, 1, 1, 2) + d(1, 2, 2, 3) + d(1, 0, 2, 1) + d(2, 1, 3, 2)) + edge[1] * (d(0, 0, 1, 1) + d(2, 2, 3, 3)) +
                       edge[2] * (d(0, 0, 2, 2) + d(1, 1, 3, 3)) + edge[3] * d(1, 1, 2, 2) + edge[4] * (d(1, 0, 3, 2) + d(0, 1, 2, 3)) +
                       edge[5] * (d(0, 2, 1, 3) + d(2, 0, 3, 1));
    const glm::vec4 a = p.px[m[1][1]], b = p.px[m[1][2]], c = p.px[m[2][1]], e = p.px[m[2][2]];
    const glm::vec4 alongUp = (0.5f + lobe) * (b + c) - lobe * (p.px[m[0][3]] + p.px[m[3][0]]);
    const glm::vec4 alongDown = (0.5f + lobe) * (a + e) - lobe * (p.px[m[0][0]] + p.px[m[3][3]]);
    // A direction counts when the two variations differ clearly, in absolute terms (palette dither and cloth
    // noise are a few levels; outlines, numbers and stripes are tens) and against their sum.
    const float gap = std::abs(up - down);
    const float sure = glm::smoothstep(100.0f, 400.0f, gap) * glm::smoothstep(0.1f, 0.4f, gap / (std::abs(up) + std::abs(down) + 1.0f));
    const glm::vec4 v = glm::mix(0.5f * (alongUp + alongDown), up <= down ? alongUp : alongDown, sure);
    return glm::clamp(v, glm::min(glm::min(a, b), glm::min(c, e)), glm::max(glm::max(a, b), glm::max(c, e))); // no ringing
}

// Twice the size: texel (x, y) at (2x, 2y), the diagonal neighbours' middles at (2x+1, 2y+1), then the two
// remaining texels from the diamond of those around them.
Plane twice(const Plane& in) {
    Plane out(in.w * 2, in.h * 2);
    for (int y = 0; y < in.h; ++y)
        for (int x = 0; x < in.w; ++x) {
            out.set(2 * x, 2 * y, in.px[in.at(x, y)]);
            std::array<std::array<std::size_t, 4>, 4> m;
            for (int i = 0; i < 4; ++i)
                for (int j = 0; j < 4; ++j) m[std::size_t(i)][std::size_t(j)] = in.at(x - 1 + j, y - 1 + i);
            out.set(2 * x + 1, 2 * y + 1, between(in, m, {2.0f, 1.0f, -1.0f, 4.0f, -1.0f, 1.0f}, 0.129633f));
        }
    for (int y = 0; y < out.h; ++y)
        for (int x = (y + 1) & 1; x < out.w; x += 2) {
            std::array<std::array<std::size_t, 4>, 4> m; // the same neighbourhood turned by 45 degrees
            for (int i = 0; i < 4; ++i)
                for (int j = 0; j < 4; ++j) m[std::size_t(i)][std::size_t(j)] = out.at(x + j - i, y + i + j - 3);
            out.set(x, y, between(out, m, {2.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f}, 0.175068f));
        }
    return out;
}

} // namespace

render::Image upscale4x(const render::Image& src) {
    const int w = int(src.width), h = int(src.height);
    Plane in(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const std::uint8_t* s = &src.rgba[in.at(x, y) * 4];
            in.set(x, y, glm::vec4(glm::vec3(s[0], s[1], s[2]) * (float(s[3]) / 255.0f), s[3]));
        }
    const Plane big = twice(twice(in));
    // Source texel (x, y) now sits at (4x, 4y): half a texel to the right puts its centre back (4x+1.5), by the
    // Catmull-Rom midpoint of four texels held between the middle two; rows, then columns.
    auto recentre = [](const Plane& p, int dx, int dy) {
        Plane out(p.w, p.h);
        for (int y = 0; y < p.h; ++y)
            for (int x = 0; x < p.w; ++x) {
                const glm::vec4 a = p.px[p.at(x - 3 * dx, y - 3 * dy)], b = p.px[p.at(x - 2 * dx, y - 2 * dy)], c = p.px[p.at(x - dx, y - dy)], e = p.px[p.at(x, y)];
                out.set(x, y, glm::clamp((9.0f * (b + c) - a - e) / 16.0f, glm::min(b, c), glm::max(b, c)));
            }
        return out;
    };
    const Plane fin = recentre(recentre(big, 1, 0), 0, 1);
    render::Image out{src.width * 4, src.height * 4, std::vector<std::uint8_t>(src.rgba.size() * 16)};
    for (int y = 0; y < fin.h; ++y)
        for (int x = 0; x < fin.w; ++x) {
            const glm::vec4 v = fin.px[fin.at(x, y)];
            // The four source texels around this one: the alpha is the nearer of their extremes (opaque stays
            // opaque, clear stays clear, the border between them is the interpolated half-way line).
            const int sx = (x + 2) / 4 - 1, sy = (y + 2) / 4 - 1; // floor((x - 1.5) / 4)
            float lo = 255, hi = 0;
            for (int j = 0; j < 2; ++j)
                for (int i = 0; i < 2; ++i) {
                    const float a = float(src.rgba[in.at(sx + i, sy + j) * 4 + 3]);
                    lo = std::min(lo, a), hi = std::max(hi, a);
                }
            std::uint8_t* o = &out.rgba[fin.at(x, y) * 4];
            // Where nothing opaque reaches, the nearest source colour stays (it is not drawn).
            const std::uint8_t* near = &src.rgba[in.at(x / 4, y / 4) * 4];
            const glm::vec3 rgb = v.a > 0.01f ? glm::clamp(glm::vec3(v) * (255.0f / v.a), 0.0f, 255.0f) : glm::vec3(near[0], near[1], near[2]);
            for (int c = 0; c < 3; ++c) o[c] = std::uint8_t(std::lround(rgb[c]));
            o[3] = std::uint8_t(v.a * 2 >= lo + hi ? hi : lo);
        }
    return out;
}

} // namespace f99::presentation
