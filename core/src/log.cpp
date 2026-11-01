#include "f99/log.hpp"
#include <atomic>
#include <cstdio>
#include <mutex>

namespace f99::log {
static std::atomic<Level> g_level{Level::Info};
static std::mutex g_mu;
void setLevel(Level l) { g_level = l; }
void write(Level l, std::string_view msg) {
    if (l < g_level) return;
    static constexpr const char* names[] = {"debug", "info", "warn", "error"};
    std::lock_guard lk(g_mu);
    std::fprintf(stderr, "[%s] %.*s\n", names[int(l)], int(msg.size()), msg.data());
}
}
