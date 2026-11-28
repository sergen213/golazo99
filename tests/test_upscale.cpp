// upscale4x (the magnified player texture pages of lit frames): size, flat pages, staircase edges, cut-out alpha,
// wrap-around and registration.
#include "check.hpp"

#include "f99/presentation/upscale.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace f99;
using f99::presentation::upscale4x;
using f99::render::Image;

namespace {

template <class F> Image make(std::uint32_t w, std::uint32_t h, F&& texel) {
    Image img{w, h, std::vector<std::uint8_t>(std::size_t(w) * h * 4)};
    for (std::uint32_t y = 0; y < h; ++y)
        for (std::uint32_t x = 0; x < w; ++x) {
            const std::array<int, 4> c = texel(int(x), int(y));
            for (std::size_t k = 0; k < 4; ++k) img.rgba[(std::size_t(y) * w + x) * 4 + k] = std::uint8_t(c[k]);
        }
    return img;
}
int at(const Image& img, int x, int y, int c) {
    const int w = int(img.width), h = int(img.height);
    return img.rgba[(std::size_t((y % h + h) % h) * img.width + std::size_t((x % w + w) % w)) * 4 + std::size_t(c)];
}
Image nearest4x(const Image& src) {
    return make(src.width * 4, src.height * 4, [&](int x, int y) { return std::array{at(src, x / 4, y / 4, 0), at(src, x / 4, y / 4, 1), at(src, x / 4, y / 4, 2), at(src, x / 4, y / 4, 3)}; });
}

// A two-colour edge that runs `run` texels along x per texel down (1 = 45 degrees), 20 below / 230 above it.
// Per output row of the middle of the page: where the value crosses half-way (sub-texel), and the row's values
// around it. Returns {wobble: largest distance of a crossing from the straight line through them, in output
// texels; width: most texels of a row between 10 % and 90 % of the step; monotonic}.
struct Edge {
    float wobble = 0;
    int width = 0;
    bool monotonic = true;
};
Edge measure(const Image& big, int run) {
    Edge e;
    std::vector<float> cross;
    const int rows = int(big.height);
    for (int y = rows / 4; y < rows * 3 / 4; ++y) {
        const int mid = run * y; // the edge x = run * y of the source, at 4x on both axes
        int width = 0;
        float c = -1;
        for (int x = mid - 12 * run; x < mid + 12 * run; ++x) {
            const int a = at(big, x, y, 0), b = at(big, x + 1, y, 0);
            if (b < a) e.monotonic = false;
            if (a < 125 && b >= 125) c = float(x) + float(125 - a) / float(b - a);
            width += a > 41 && a < 209;
        }
        CHECK(c >= 0);
        cross.push_back(c - float(mid));
        e.width = std::max(e.width, width);
    }
    float mean = 0;
    for (float c : cross) mean += c / float(cross.size());
    for (float c : cross) e.wobble = std::max(e.wobble, std::abs(c - mean));
    return e;
}

} // namespace

int main() {
    // 1. Four times the size; a flat page stays flat.
    const Image flat = upscale4x(make(8, 6, [](int, int) { return std::array{37, 120, 200, 255}; }));
    CHECK(flat.width == 32 && flat.height == 24 && flat.rgba.size() == 32u * 24 * 4);
    for (std::size_t i = 0; i < flat.rgba.size(); i += 4)
        CHECK(std::abs(flat.rgba[i] - 37) <= 1 && std::abs(flat.rgba[i + 1] - 120) <= 1 && std::abs(flat.rgba[i + 2] - 200) <= 1 && flat.rgba[i + 3] == 255);

    // 2. Staircase edges become straight lines: the half-way crossing of every row stays within kWobble output
    //    texels of one line (a 4x staircase swings 1.5 at 45 degrees), every row rises monotonically across the
    //    edge (no ringing) and passes from 10 % to 90 % within kWidth texels (the edge stays sharp).
    constexpr float kWobble = 0.5f;
    constexpr int kWidth = 4;
    for (int run : {1, 2}) {
        const Image src = make(32 * std::uint32_t(run), 32, [&](int x, int y) { return x >= run * y ? std::array{230, 230, 230, 255} : std::array{20, 20, 20, 255}; });
        const Edge up = measure(upscale4x(src), run), stairs = measure(nearest4x(src), run);
        std::fprintf(stderr, "edge 1:%d: wobble %.2f texels (nearest %.2f), 10-90 %% width %d texels, %s\n", run, up.wobble, stairs.wobble, up.width,
                     up.monotonic ? "monotonic" : "NOT monotonic");
        CHECK(up.monotonic && up.width <= kWidth * run);
        CHECK(up.wobble <= kWobble && up.wobble * 2 < stairs.wobble);
    }

    // 3. Cut-out alpha: opaque red left of a diagonal, clear magenta (the key colour) right of it.
    const Image cut = make(16, 16, [](int x, int y) { return x + y < 16 ? std::array{200, 30, 0, 255} : std::array{255, 0, 255, 0}; });
    const Image big = upscale4x(cut);
    std::size_t opaque = 0;
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x) {
            const int a = at(big, x, y, 3);
            CHECK(a == 0 || a == 255); // crisp
            // Texels whose source neighbourhood has one alpha keep it.
            int lo = 255, hi = 0;
            for (int j = -1; j <= 1; ++j)
                for (int i = -1; i <= 1; ++i) lo = std::min(lo, at(cut, x / 4 + i, y / 4 + j, 3)), hi = std::max(hi, at(cut, x / 4 + i, y / 4 + j, 3));
            if (lo == hi) CHECK(a == lo);
            if (a == 0) continue;
            ++opaque;
            CHECK(std::abs(at(big, x, y, 0) - 200) <= 1 && std::abs(at(big, x, y, 1) - 30) <= 1 && at(big, x, y, 2) <= 1); // no key colour in what is drawn
        }
    CHECK(std::abs(int(opaque) - 64 * 64 * 136 / 256) < 64); // the cut-out keeps its area (136 of 256 source texels)

    // 4. Wrap-around: the page is a torus, so moving the source moves the result and nothing else.
    const Image noise = make(24, 16, [](int x, int y) {
        const int v = (x * 37 + y * 91 + (x * y) % 7 * 29) % 256;
        return std::array{v, 255 - v, (x / 5 + y / 3) % 2 ? 240 : 15, 255};
    });
    const Image moved = make(24, 16, [&](int x, int y) { return std::array{at(noise, x - 5, y - 3, 0), at(noise, x - 5, y - 3, 1), at(noise, x - 5, y - 3, 2), 255}; });
    const Image a = upscale4x(noise), b = upscale4x(moved);
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 96; ++x)
            for (int c = 0; c < 4; ++c) CHECK(at(b, x, y, c) == at(a, x - 20, y - 12, c));

    // 5. Registration: a smooth page keeps its place (4x4 block means = the source texels).
    const Image wave = make(32, 32, [](int x, int y) {
        const int v = int(std::lround(128 + 60 * std::sin(float(x) * 0.19635f) + 50 * std::cos(float(y) * 0.3927f))); // periods 32 and 16
        return std::array{v, v, v, 255};
    });
    const Image wide = upscale4x(wave);
    float worst = 0;
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 32; ++x) {
            float mean = 0;
            for (int j = 0; j < 4; ++j)
                for (int i = 0; i < 4; ++i) mean += float(at(wide, 4 * x + i, 4 * y + j, 0)) / 16.0f;
            worst = std::max(worst, std::abs(mean - float(at(wave, x, y, 0))));
        }
    std::fprintf(stderr, "registration: block means within %.2f levels of the source\n", worst);
    CHECK(worst < 2.0f);
    return 0;
}
