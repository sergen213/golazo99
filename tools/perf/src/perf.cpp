#include "f99/perf/perf.hpp"

#include <algorithm>
#include <cstdlib>
#include <format>
#include <ctime>
#include <new>

// ------------------------------------------------------------------ allocation counting
// Replacement global operator new/delete (malloc/free underneath, like libstdc++'s defaults) that
// count per thread. They are part of every binary that links this object (fifa99, test_matchplay).

namespace {
thread_local std::uint64_t tAllocs = 0, tBytes = 0;

void* allocate(std::size_t n) {
    ++tAllocs, tBytes += n;
    for (;;) {
        if (void* p = std::malloc(n ? n : 1)) return p;
        if (auto h = std::get_new_handler()) h();
        else throw std::bad_alloc();
    }
}

void* allocateAligned(std::size_t n, std::align_val_t al) {
    ++tAllocs, tBytes += n;
    const auto a = std::max(std::size_t(al), sizeof(void*));
    for (;;) {
        if (void* p = std::aligned_alloc(a, (std::max<std::size_t>(n, 1) + a - 1) / a * a)) return p;
        if (auto h = std::get_new_handler()) h();
        else throw std::bad_alloc();
    }
}
} // namespace

void* operator new(std::size_t n) { return allocate(n); }
void* operator new[](std::size_t n) { return allocate(n); }
void* operator new(std::size_t n, const std::nothrow_t&) noexcept {
    try {
        return allocate(n);
    } catch (...) {
        return nullptr;
    }
}
void* operator new[](std::size_t n, const std::nothrow_t& t) noexcept { return operator new(n, t); }
void* operator new(std::size_t n, std::align_val_t a) { return allocateAligned(n, a); }
void* operator new[](std::size_t n, std::align_val_t a) { return allocateAligned(n, a); }
void* operator new(std::size_t n, std::align_val_t a, const std::nothrow_t&) noexcept {
    try {
        return allocateAligned(n, a);
    } catch (...) {
        return nullptr;
    }
}
void* operator new[](std::size_t n, std::align_val_t a, const std::nothrow_t& t) noexcept { return operator new(n, a, t); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }
void operator delete(void* p, const std::nothrow_t&) noexcept { std::free(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { std::free(p); }
void operator delete(void* p, std::align_val_t) noexcept { std::free(p); }
void operator delete[](void* p, std::align_val_t) noexcept { std::free(p); }
void operator delete(void* p, std::size_t, std::align_val_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept { std::free(p); }
void operator delete(void* p, std::align_val_t, const std::nothrow_t&) noexcept { std::free(p); }
void operator delete[](void* p, std::align_val_t, const std::nothrow_t&) noexcept { std::free(p); }

namespace f99::perf {

std::uint64_t threadAllocations() { return tAllocs; }
std::uint64_t threadAllocatedBytes() { return tBytes; }

// ------------------------------------------------------------------ report
double threadCpuMs() {
    timespec ts{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return double(ts.tv_sec) * 1e3 + double(ts.tv_nsec) / 1e6;
}

namespace {

constexpr const char* kNames[] = {"frame interval (ms)", "frame CPU (ms)",     "sim ticks / frame",  "sim tick (ms)",       "audio (ms)",
                                  "snapshot + camera (ms)", "scene build (ms)", "present (ms)",       "  record cmds (ms)",  "GPU frame (ms)",
                                  "draw calls",          "pipeline binds",     "descriptor binds",   "heap allocs / frame", "heap KB / frame",
                                  "  allocs in scene build", "  allocs in present",
                                  "streamed KB / frame", "image memory (MB)",  "buffer memory (MB)", "audio latency (ms)"};
static_assert(std::size(kNames) == std::size_t(M::Count));

double pct(const std::vector<double>& sorted, double p) {
    if (sorted.empty()) return 0;
    const auto i = std::size_t(std::clamp(p / 100.0 * double(sorted.size() - 1) + 0.5, 0.0, double(sorted.size() - 1)));
    return sorted[i];
}

} // namespace

Report::Report(std::string l, std::size_t reserveFrames) : label(std::move(l)) {
    for (auto& s : series_) s.reserve(reserveFrames);
}

void Report::endFrame() {
    for (std::size_t i = 0; i < kN; ++i) {
        if (seen_[i] && series_[i].size() < series_[i].capacity()) series_[i].push_back(cur_[i]);
        cur_[i] = 0, seen_[i] = false;
    }
    ++frames_;
}

std::string Report::markdown() const {
    std::string out = std::format("### {}\n\n{}{}frames: {}\n\n| metric | n | mean | p50 | p95 | p99 | max |\n|---|---:|---:|---:|---:|---:|---:|\n",
                                  label, notes, notes.empty() ? "" : "\n\n", frames_);
    for (std::size_t i = 0; i < kN; ++i) {
        if (series_[i].empty()) continue;
        std::vector<double> s = series_[i];
        std::ranges::sort(s);
        double sum = 0;
        for (double v : s) sum += v;
        out += std::format("| {} | {} | {:.3f} | {:.3f} | {:.3f} | {:.3f} | {:.3f} |\n", kNames[i], s.size(), sum / double(s.size()), pct(s, 50), pct(s, 95),
                           pct(s, 99), s.back());
    }
    // Pacing: frame intervals bucketed around common refresh periods.
    const auto& fi = series_[std::size_t(M::FrameInterval)];
    if (!fi.empty()) {
        static constexpr double kEdges[] = {2, 4, 6.5, 8.5, 12, 16, 17.5, 20, 25, 34, 50};
        std::array<std::size_t, std::size(kEdges) + 1> hist{};
        for (double v : fi) hist[std::size_t(std::ranges::upper_bound(kEdges, v) - std::begin(kEdges))]++;
        out += "\nframe interval histogram (ms):\n\n| bucket | frames | % |\n|---|---:|---:|\n";
        for (std::size_t b = 0; b < hist.size(); ++b) {
            if (!hist[b]) continue;
            const std::string name = b == 0 ? std::format("< {}", kEdges[0])
                                     : b == std::size(kEdges) ? std::format(">= {}", kEdges[b - 1])
                                                              : std::format("{} - {}", kEdges[b - 1], kEdges[b]);
            out += std::format("| {} | {} | {:.1f} |\n", name, hist[b], 100.0 * double(hist[b]) / double(fi.size()));
        }
    }
    return out + "\n";
}

} // namespace f99::perf
