// Presentation layout (pillarbox / Hor+), camera FOV and sprite batching; no GPU needed.
#include "check.hpp"

#include "f99/renderer/renderer.hpp"

#include <cmath>

using namespace f99::render;

int main() {
    CHECK((fit4x3(1920, 1080) == Rect{240, 0, 1440, 1080}));
    CHECK((fit4x3(1280, 1024) == Rect{0, 32, 1280, 960}));
    CHECK((fit4x3(640, 480) == Rect{0, 0, 640, 480}));

    Layout o = computeLayout({PresentMode::Original, Aspect::Widescreen, true}, 1920, 1080);
    CHECK(o.sceneW == 640 && o.sceneH == 480 && (o.ui == Rect{0, 0, 640, 480}) && (o.dest == Rect{240, 0, 1440, 1080}));
    Layout p = computeLayout({PresentMode::Enhanced, Aspect::Pillarbox4x3, true}, 1920, 1080);
    CHECK(p.sceneW == 1440 && p.sceneH == 1080 && (p.ui == Rect{0, 0, 1440, 1080}) && (p.dest == Rect{240, 0, 1440, 1080}));
    Layout w = computeLayout({PresentMode::Enhanced, Aspect::Widescreen, true}, 1920, 1080);
    CHECK(w.sceneW == 1920 && w.sceneH == 1080 && (w.ui == Rect{240, 0, 1440, 1080}) && (w.dest == Rect{0, 0, 1920, 1080}));

    // Hor+: vertical FOV fixed, horizontal grows with aspect.
    Camera c;
    c.verticalFovDeg = 40;
    CHECK(std::abs(c.horizontalFovDeg(4.0f / 3) - 51.78f) < 0.05f);
    CHECK(c.horizontalFovDeg(16.0f / 9) > c.horizontalFovDeg(4.0f / 3));
    CHECK(std::abs(c.projection(16.0f / 9)[1][1] - c.projection(4.0f / 3)[1][1]) < 1e-6f);

    // Original-mode output filters only change how the 640x480 image is enlarged.
    RenderSettings s{PresentMode::Original, Aspect::Widescreen, true};
    s.outputFilter = OutputFilter::Integer;
    Layout oi = computeLayout(s, 1920, 1080);
    CHECK(oi.sceneW == 640 && (oi.dest == Rect{320, 60, 1280, 960}) && !oi.post);
    CHECK((computeLayout(s, 600, 400).dest == fit4x3(600, 400))); // smaller than 1x: falls back to fit
    s.outputFilter = OutputFilter::SharpBilinear;
    CHECK(computeLayout(s, 1920, 1080).post && (computeLayout(s, 1920, 1080).dest == Rect{240, 0, 1440, 1080}));
    s.outputFilter = OutputFilter::Nearest;
    CHECK(!computeLayout(s, 1920, 1080).post && uiSupersample(s, 3840, 2160) == 1);
    // Enhanced: render scale (SSAA / undersampling) and FXAA go through the post pass; UI composited at output size.
    RenderSettings e{PresentMode::Enhanced, Aspect::Widescreen, true};
    CHECK(!computeLayout(e, 1920, 1080).post);
    e.renderScale = 2.0f;
    Layout ss = computeLayout(e, 1920, 1080);
    CHECK(ss.sceneW == 3840 && ss.sceneH == 2160 && ss.post && (ss.uiOut == Rect{240, 0, 1440, 1080}) && (ss.dest == Rect{0, 0, 1920, 1080}));
    e.renderScale = 1.0f, e.postAA = PostAA::Fxaa;
    CHECK(computeLayout(e, 1920, 1080).post);
    CHECK(uiSupersample(e, 1920, 1080) == 3 && uiSupersample(e, 3840, 2160) == 4 && uiSupersample(e, 640, 480) == 1);
    e.uiUpscale = false;
    CHECK(uiSupersample(e, 3840, 2160) == 1);

    SpriteBatch b;
    b.draw(1, {0, 0, 10, 10});
    b.draw(1, {10, 0, 10, 10});
    b.draw(2, {20, 0, 10, 10});
    CHECK(b.vertices().size() == 18 && b.runs().size() == 2);
    CHECK(b.runs()[0].vertexCount == 12 && b.runs()[1].firstVertex == 12);
    return 0;
}
