#include "check.hpp"
#include "f99/perf/perf.hpp"

using namespace f99::perf;

int main() {
    Report match("match", 1001);
    double start = 0;
    for (int i = 0; i <= 1000; ++i) {
        // All pairs queued, but only some contain an interpolated image; first is a reset copy.
        match.set(M::Presented, 2);
        match.recordRender(start, i > 0 && i % 4 == 0);
        match.endFrame();
        start += i < 990 ? 2 : i < 999 ? 10 : 30;
    }
    const auto md = match.markdown();
    CHECK(md.contains("native FPS: 476.19")); // 1000 complete intervals in 2.1 s, not 1001
    CHECK(md.contains("generated FPS: 118.57")); // 249, not the last frame's untimed interpolation
    CHECK(md.contains("1% low: 83.33 FPS")); // 9 x 10 ms + 1 x 30 ms
    CHECK(md.contains("0.1% low: 33.33 FPS"));
    CHECK(md.contains("| 500 | 2.000 | 10 | 1.00 |")); // exactly on budget is not a miss
    CHECK(md.contains("| 1000 | 1.000 | 1000 | 100.00 |"));
    CHECK(md.contains("input-to-display latency: unavailable"));

    Report bounded("bounded", 2);
    for (double ms : {0., 2., 4., 12., 20.}) {
        bounded.recordRender(ms, ms == 2 || ms == 4);
        bounded.endFrame();
        if (ms == 4) bounded.endFrame(); // minimized: no new image or interval
    }
    const auto summary = bounded.markdown();
    CHECK(summary.contains("native FPS: 200.00"));
    CHECK(summary.contains("generated FPS: 100.00"));
    CHECK(summary.contains("first 2 of 4 native intervals"));
    CHECK(summary.contains("0.1% low: 500.00 FPS (1 interval"));

    Report batch("batch", 2);
    batch.set(M::FrameInterval, 4);
    batch.endFrame();
    CHECK(!batch.markdown().contains("native FPS:")); // no rendering in a headless network batch
    Report still("still", 1);
    still.recordRender(10, false);
    still.endFrame();
    CHECK(still.markdown().contains("native FPS: unavailable"));
}
