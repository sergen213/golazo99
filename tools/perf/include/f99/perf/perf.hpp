#pragma once
// Frame profiler for `fifa99 --scene match --perf-report FILE` (docs/PERFORMANCE.md): per-frame
// samples of named metrics, summarised as mean / percentiles, plus a frame-interval histogram.
// Recording never allocates once the per-metric storage is reserved.
#include <algorithm>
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
// Resident set size of the process (/proc/self/statm), MB; -1 when unreadable. No allocation.
[[nodiscard]] double rssMB();
// CPU time of each live thread of the process (/proc/self/task/*/stat) as a Markdown table: name, count,
// alive time, CPU time, load (CPU / alive). Audio mixer / stream pump / driver thread load.
[[nodiscard]] std::string threadCpuTable();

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
    Commentary,    // Director work called from inside the sim tick (DirectorSink: detectors' say/pick/frame...), part of Sim
    AudioPlayer,   // of Audio: Player::advance (cues -> Mixer voices, sample decode, OpenAL calls)
    ReplayRecord,  // replay recorder: trigger handling + the tick's record
    ReplayStep,    // one replay playback step (+ replay camera) instead of a sim tick
    RssMB,         // process resident memory
    NetLatency,    // lockstep: local record submitted -> its merged frame executed, ms (per executed tick, frame max)
    NetQueue,      // lockstep: records submitted but not yet executed (after the frame's ticks)
    NetStall,      // lockstep: ticks the sim is behind the 30 Hz clock after the frame (waiting for the host's frames)
    Presented,     // swapchain images presented per rendered frame (2 with frame generation)
    RayTracing,
    ScenePhysics,
    Count
};

class Report {
public:
    // 2^18 frames: a whole 45-minute-half match offscreen (217 602 ticks) or 20 real-time minutes at 200 fps.
    explicit Report(std::string label, std::size_t reserveFrames = 1 << 18);
    void add(M m, double v) {
        cur_[std::size_t(m)] += v;
        seen_[std::size_t(m)] = true;
    }
    void set(M m, double v) {
        cur_[std::size_t(m)] = v;
        seen_[std::size_t(m)] = true;
    }
    void max(M m, double v) {
        auto& c = cur_[std::size_t(m)];
        c = seen_[std::size_t(m)] ? std::max(c, v) : v;
        seen_[std::size_t(m)] = true;
    }
    // Successful native renders only. A duplicated reset image is not an interpolated frame.
    void recordRender(double startMs, bool generated);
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
    std::size_t renders_ = 0, timedGenerated_ = 0;
    double firstRenderMs_ = 0, lastRenderMs_ = 0;
    bool lastGenerated_ = false;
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
