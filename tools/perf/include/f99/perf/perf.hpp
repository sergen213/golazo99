#pragma once
// Frame profiler for `fifa99 --scene match --perf-report FILE` (docs/PERFORMANCE.md): per-frame
// samples of named metrics, summarised as mean / percentiles, plus a frame-interval histogram.
// Recording never allocates once the per-metric storage is reserved.
#include <array>
#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace f99::perf {

// Heap allocations (operator new calls) and bytes requested on the calling thread since start.
[[nodiscard]] std::uint64_t threadAllocations();
[[nodiscard]] std::uint64_t threadAllocatedBytes();
// CPU time consumed by the calling thread (CLOCK_THREAD_CPUTIME_ID), ms.
[[nodiscard]] double threadCpuMs();

[[nodiscard]] inline double nowMs() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

enum class M : int {
    FrameInterval, // wall time between frame starts (pacing)
    FrameCpu,      // main-thread CPU time of the frame (events .. present returned)
    Ticks,         // 30 Hz sim ticks run in the frame
    Sim,           // SimRunner::tick
    Audio,         // director onEvent/update + player advance
    Snapshot,      // World -> MatchSnapshot + camera tick
    Scene,         // interpolate + MatchScene::build (pose sampling, joint palettes, draw list)
    Present,       // Renderer::present / renderOffscreen (incl. fence wait, acquire, readback)
    Record,        // command-buffer recording inside Present
    Gpu,           // GPU time of the latest completed frame (timestamp queries)
    Draws,
    PipelineBinds,
    DescriptorBinds,
    Allocs,        // main-thread heap allocations in the frame
    AllocKB,
    SceneAllocs,   // of which in scene build
    PresentAllocs, // of which in present / renderOffscreen
    StreamKB,      // host -> device bytes streamed for the frame
    ImageMB,       // live device memory: images
    BufferMB,      // live device memory: buffers
    AudioLatency,  // OpenAL device output latency (ALC_SOFT_device_clock), ms
    Count
};

class Report {
public:
    explicit Report(std::string label, std::size_t reserveFrames = 1 << 17);
    void add(M m, double v) {
        cur_[std::size_t(m)] += v;
        seen_[std::size_t(m)] = true;
    }
    void set(M m, double v) {
        cur_[std::size_t(m)] = v;
        seen_[std::size_t(m)] = true;
    }
    // Pushes this frame's values (only the metrics touched in it) and starts the next frame.
    void endFrame();
    [[nodiscard]] std::size_t frames() const { return frames_; }
    [[nodiscard]] const std::vector<double>& series(M m) const { return series_[std::size_t(m)]; }
    // Markdown summary: one row per metric (n, mean, p50, p95, p99, max) and the pacing histogram.
    [[nodiscard]] std::string markdown() const;
    std::string label;
    std::string notes; // free text appended to the summary (configuration)

private:
    static constexpr std::size_t kN = std::size_t(M::Count);
    std::array<std::vector<double>, kN> series_;
    std::array<double, kN> cur_{};
    std::array<bool, kN> seen_{};
    std::size_t frames_ = 0;
};

// Adds the elapsed wall time to `m` when it goes out of scope (no-op with a null report).
class Scope {
public:
    Scope(Report* r, M m) : r_(r), m_(m), t0_(r ? nowMs() : 0) {}
    ~Scope() {
        if (r_) r_->add(m_, nowMs() - t0_);
    }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

private:
    Report* r_;
    M m_;
    double t0_;
};

// Adds the calling thread's heap allocations made during its lifetime to `m` (no-op with a null report).
class AllocScope {
public:
    AllocScope(Report* r, M m) : r_(r), m_(m), a0_(r ? threadAllocations() : 0) {}
    ~AllocScope() {
        if (r_) r_->add(m_, double(threadAllocations() - a0_));
    }
    AllocScope(const AllocScope&) = delete;
    AllocScope& operator=(const AllocScope&) = delete;

private:
    Report* r_;
    M m_;
    std::uint64_t a0_;
};
} // namespace f99::perf
