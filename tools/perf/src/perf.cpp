#include "f99/perf/perf.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <ctime>
#include <new>
#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <malloc.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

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
#ifdef _WIN32
        if (void* p = _aligned_malloc(std::max<std::size_t>(n, 1), a)) return p; // freed by _aligned_free only
#else
        if (void* p = std::aligned_alloc(a, (std::max<std::size_t>(n, 1) + a - 1) / a * a)) return p;
#endif
        if (auto h = std::get_new_handler()) h();
        else throw std::bad_alloc();
    }
}

void freeAligned(void* p) {
#ifdef _WIN32
    _aligned_free(p);
#else
    std::free(p);
#endif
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
void operator delete(void* p, std::align_val_t) noexcept { freeAligned(p); }
void operator delete[](void* p, std::align_val_t) noexcept { freeAligned(p); }
void operator delete(void* p, std::size_t, std::align_val_t) noexcept { freeAligned(p); }
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept { freeAligned(p); }
void operator delete(void* p, std::align_val_t, const std::nothrow_t&) noexcept { freeAligned(p); }
void operator delete[](void* p, std::align_val_t, const std::nothrow_t&) noexcept { freeAligned(p); }

namespace f99::perf {

std::uint64_t threadAllocations() { return tAllocs; }
std::uint64_t threadAllocatedBytes() { return tBytes; }

// ------------------------------------------------------------------ report
#ifdef _WIN32
namespace {
double fileTimeMs(const FILETIME& t) { return double((std::uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime) / 1e4; }
} // namespace

double threadCpuMs() {
    FILETIME c, e, k, u;
    if (!GetThreadTimes(GetCurrentThread(), &c, &e, &k, &u)) return 0;
    return fileTimeMs(k) + fileTimeMs(u);
}

double rssMB() {
    PROCESS_MEMORY_COUNTERS m{};
    m.cb = sizeof m;
    return GetProcessMemoryInfo(GetCurrentProcess(), &m, sizeof m) ? double(m.WorkingSetSize) / 1048576.0 : -1;
}
#else
double threadCpuMs() {
    timespec ts{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return double(ts.tv_sec) * 1e3 + double(ts.tv_nsec) / 1e6;
}

double rssMB() {
    // Sample every frame without reopening procfs or sharing a mutable file offset.
    struct Statm {
        int fd = ::open("/proc/self/statm", O_RDONLY | O_CLOEXEC);
        ~Statm() { if (fd >= 0) ::close(fd); }
    };
    static const Statm statm;
    static const double pageMB = double(::sysconf(_SC_PAGESIZE)) / 1048576.0;
    if (statm.fd < 0) return -1;
    char buf[128];
    const ssize_t n = ::pread(statm.fd, buf, sizeof buf - 1, 0);
    if (n <= 0) return -1;
    buf[n] = 0;
    unsigned long size = 0, resident = 0;
    if (std::sscanf(buf, "%lu %lu", &size, &resident) != 2) return -1;
    return double(resident) * pageMB;
}
#endif

std::string threadCpuTable() {
    struct Row {
        std::string name;
        double ms = 0, lifeMs = 0;
        int n = 0;
    };
    std::vector<Row> rows;
    auto add = [&](std::string name, double cpuMs, double lifeMs) {
        auto it = std::ranges::find(rows, name, &Row::name);
        if (it == rows.end()) rows.push_back({std::move(name)}), it = rows.end() - 1;
        it->ms += cpuMs, ++it->n, it->lifeMs += std::max(0.0, lifeMs);
    };
#ifdef _WIN32
    // GetThreadDescription (Windows 10 1607) is looked up so older systems and Wine without it still list threads.
    using GetDesc = HRESULT(WINAPI*)(HANDLE, PWSTR*);
    const auto getDesc = reinterpret_cast<GetDesc>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetThreadDescription")));
    FILETIME nowFt;
    GetSystemTimeAsFileTime(&nowFt);
    if (HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0); snap != INVALID_HANDLE_VALUE) {
        THREADENTRY32 te{};
        te.dwSize = sizeof te;
        for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) {
            if (te.th32OwnerProcessID != GetCurrentProcessId()) continue;
            HANDLE t = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, te.th32ThreadID);
            if (!t) continue;
            FILETIME c, e, k, u;
            std::string name = std::format("thread {}", te.th32ThreadID);
            if (PWSTR d = nullptr; getDesc && SUCCEEDED(getDesc(t, &d)) && d) {
                if (*d) {
                    const int len = WideCharToMultiByte(CP_UTF8, 0, d, -1, nullptr, 0, nullptr, nullptr);
                    std::string s(std::size_t(std::max(len, 1)), '\0');
                    WideCharToMultiByte(CP_UTF8, 0, d, -1, s.data(), len, nullptr, nullptr);
                    s.resize(std::size_t(std::max(len - 1, 0)));
                    name = std::move(s);
                }
                LocalFree(d);
            }
            if (GetThreadTimes(t, &c, &e, &k, &u)) add(std::move(name), fileTimeMs(k) + fileTimeMs(u), fileTimeMs(nowFt) - fileTimeMs(c));
            CloseHandle(t);
        }
        CloseHandle(snap);
    }
#else
    const double tick = double(::sysconf(_SC_CLK_TCK));
    double uptime = 0;
    if (std::FILE* u = std::fopen("/proc/uptime", "r")) {
        if (std::fscanf(u, "%lf", &uptime) != 1) uptime = 0;
        std::fclose(u);
    }
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator("/proc/self/task", ec)) {
        std::ifstream f(e.path() / "stat");
        std::string s((std::istreambuf_iterator<char>(f)), {});
        const auto l = s.find('('), r = s.rfind(')');
        if (l == std::string::npos || r == std::string::npos) continue;
        // fields after ") ": state(3) .. utime(14) stime(15) .. starttime(22)
        unsigned long ut = 0, st = 0;
        unsigned long long start = 0;
        if (std::sscanf(s.c_str() + r + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %lu %lu %*d %*d %*d %*d %*d %*d %llu", &ut, &st, &start) != 3) continue;
        add(s.substr(l + 1, r - l - 1), double(ut + st) / tick * 1e3, (uptime - double(start) / tick) * 1e3);
    }
#endif
    std::ranges::sort(rows, std::greater{}, &Row::ms);
    std::string out = "thread CPU (live threads, since each started; resolution 1 clock tick):\n\n| thread | count | alive s | CPU s | load % |\n|---|---:|---:|---:|---:|\n";
    for (const Row& r : rows)
        out += std::format("| {} | {} | {:.1f} | {:.2f} | {:.2f} |\n", r.name, r.n, r.lifeMs / 1e3, r.ms / 1e3, r.lifeMs > 0 ? 100.0 * r.ms / r.lifeMs : 0.0);
    return out + "\n";
}
namespace {

constexpr const char* kNames[] = {"frame interval (ms)", "frame CPU (ms)",     "sim ticks / frame",  "sim tick (ms)",       "audio (ms)",
                                  "snapshot + camera (ms)", "scene build (ms)", "present (ms)",       "  record cmds (ms)",  "GPU frame (ms)",
                                  "draw calls",          "pipeline binds",     "descriptor binds",   "heap allocs / frame", "heap KB / frame",
                                  "  allocs in scene build", "  allocs in present",
                                  "streamed KB / frame", "image memory (MB)",  "buffer memory (MB)", "audio latency (ms)",
                                  "  commentary in sim tick (ms)", "  audio player (ms)", "replay record (ms)", "replay step (ms)", "resident memory (MB)",
                                  "net latency submit->exec (ms)", "net queued records", "net stalled ticks", "presented images / frame",
                                  "RT GPU pass (ms)", "scene physics (ms)"};
static_assert(std::size(kNames) == std::size_t(M::Count));

double pct(const std::vector<double>& sorted, double p) {
    if (sorted.empty()) return 0;
    const auto i = std::size_t(std::clamp(p / 100.0 * double(sorted.size() - 1) + 0.5, 0.0, double(sorted.size() - 1)));
    return sorted[i];
}

std::string pacingSummary(const std::vector<double>& sortedMs, std::size_t intervals) {
    std::string out;
    if (sortedMs.size() < intervals)
        out += std::format("\nLows and budgets cover the first {} of {} native intervals.\n", sortedMs.size(), intervals);
    for (const std::size_t divisor : {100, 1000}) {
        const auto count = (sortedMs.size() + divisor - 1) / divisor;
        double elapsed = 0;
        for (std::size_t i = 0; i < count; ++i) elapsed += sortedMs[sortedMs.size() - 1 - i];
        if (elapsed > 0)
            out += std::format("\n{} low: {:.2f} FPS ({} interval{})\n", divisor == 100 ? "1%" : "0.1%", 1000.0 * double(count) / elapsed,
                               count, count == 1 ? "" : "s");
    }
    out += "\n| native target FPS | budget (ms) | over budget | over (%) |\n|---:|---:|---:|---:|\n";
    for (const int fps : {60, 120, 144, 165, 240, 360, 500, 1000}) {
        const double budget = 1000.0 / fps;
        const auto misses = sortedMs.end() - std::ranges::upper_bound(sortedMs, budget);
        out += std::format("| {} | {:.3f} | {} | {:.2f} |\n", fps, budget, misses, 100.0 * double(misses) / double(sortedMs.size()));
    }
    return out;
}

} // namespace

Report::Report(std::string l, std::size_t reserveFrames) : label(std::move(l)) {
    // resize + clear: the pages are touched now, so recording does not grow the resident memory it measures
    for (auto& s : series_) s.resize(reserveFrames), s.clear();
}

void Report::recordRender(double startMs, bool generated) {
    if (renders_ == 0) firstRenderMs_ = startMs;
    else {
        set(M::FrameInterval, startMs - lastRenderMs_);
        // This start closes the preceding frame's interval, not the current one.
        timedGenerated_ += lastGenerated_;
    }
    ++renders_;
    lastRenderMs_ = startMs;
    lastGenerated_ = generated;
}

void Report::endFrame() {
    for (std::size_t i = 0; i < kN; ++i) {
        if (seen_[i] && series_[i].size() < series_[i].capacity()) series_[i].push_back(cur_[i]);
        cur_[i] = 0, seen_[i] = false;
    }
    ++frames_;
}

std::string Report::markdown() const {
    std::string out = std::format("### {}\n\n{}{}frames: {}\n\n| metric | n | sum | mean | p50 | p95 | p99 | max |\n|---|---:|---:|---:|---:|---:|---:|---:|\n",
                                  label, notes, notes.empty() ? "" : "\n\n", frames_);
    std::vector<double> s;
    std::string pacing, spikes;
    for (std::size_t i = 0; i < kN; ++i) {
        if (series_[i].empty()) continue;
        s = series_[i];
        std::ranges::sort(s);
        double sum = 0;
        for (double v : s) sum += v;
        out += std::format("| {} | {} | {:.1f} | {:.3f} | {:.3f} | {:.3f} | {:.3f} | {:.3f} |\n", kNames[i], s.size(), sum, sum / double(s.size()), pct(s, 50),
                           pct(s, 95), pct(s, 99), s.back());
        const M metric = M(i);
        if (metric == M::FrameInterval && renders_ > 1 && sum > 0) pacing = pacingSummary(s, renders_ - 1);
        if (s.size() >= 100 && (metric == M::Sim || metric == M::Audio || metric == M::AudioPlayer || metric == M::Scene || metric == M::FrameCpu)) {
            spikes += std::format("\nlargest {}:", kNames[i]);
            for (std::size_t k = 1; k <= 8; ++k) spikes += std::format(" {:.2f}", s[s.size() - k]);
            spikes += "\n";
        }
    }
    if (renders_) {
        const double elapsed = lastRenderMs_ - firstRenderMs_;
        if (elapsed > 0) {
            out += std::format("\nAverage native FPS: {:.2f} ({} intervals in {:.3f} ms)\n", 1000.0 * double(renders_ - 1) / elapsed, renders_ - 1, elapsed);
            out += std::format("\nAverage generated FPS: {:.2f} ({} interpolated images, excluding reset copies)\n",
                               1000.0 * double(timedGenerated_) / elapsed, timedGenerated_);
            out += pacing;
        } else out += "\nAverage native FPS: unavailable; generated FPS: unavailable (need two distinct render starts).\n";
        out += "\nRender throughput, not scanout. Real input-to-display latency: unavailable (no display timestamp).\n";
    }
    // Memory over the run (leaks / growth): resident MB at every tenth of the recorded frames.
    if (const auto& rss = series_[std::size_t(M::RssMB)]; !rss.empty()) {
        out += "\nresident memory over the run (MB at 0 %, 10 %, .. 100 % of the frames):";
        for (int k = 0; k <= 10; ++k) out += std::format(" {:.1f}", rss[(rss.size() - 1) * std::size_t(k) / 10]);
        out += "\n";
    }
    out += spikes;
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
