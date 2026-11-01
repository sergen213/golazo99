#pragma once
// Minimal assertion helpers for test executables (no framework).
#include <cstdio>
#include <cstdlib>
#include <filesystem>

#define CHECK(cond) do { if (!(cond)) { std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); std::exit(1); } } while (0)
#define CHECK_THROWS(expr) do { bool t_ = false; try { (void)(expr); } catch (...) { t_ = true; } CHECK(t_ && "expected throw: " #expr); } while (0)

// Returns the original game root (ISO or install dir) or exits with 77 (CTest skip).
inline std::filesystem::path gameDirOrSkip() {
    const char* d = std::getenv("F99_GAME_DIR");
    if (!d || !*d || !std::filesystem::exists(d)) { std::fprintf(stderr, "F99_GAME_DIR unset: skipping\n"); std::exit(77); }
    return d;
}
