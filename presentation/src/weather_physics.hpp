// SPDX-License-Identifier: GPL-3.0-or-later
// Enhanced lit matches: 3D rain and snow (docs/PHYSICS.md "Weather"). Particles fall with gravity, air drag and
// gusting wind in a volume around the view and collide through Jolt with whatever PhysicsWorld holds (posts,
// crossbars, nets, flags, player capsules, ball); the ground is the plane y = 0. Rain splashes, drips off the
// goal frame and wets the pitch; snow settles on top surfaces and covers the pitch, and stamped tracks (feet,
// ball) clear it. Everything is a function of the caller's game time: nothing moves while it stands still.
// Scene/game units throughout. The original 2D screen-space weather (weather.hpp) is untouched.
#pragma once

#include "physics_world.hpp"

#include <Jolt/Physics/Collision/TransformedShape.h>

#include "f99/renderer/renderer.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace f99::presentation {

class WeatherPhysics {
public:
    enum class Kind : std::uint8_t { Rain, Snow };
    struct Config {
        Kind kind = Kind::Rain;
        glm::vec2 pitch{3648, 5088}; // pitch dimensions (x, z)
        std::size_t count = 5000;    // falling particles in the volume (with density: at most)
        float density = 0;           // > 0: particles per square unit of the volume's footprint, so a wider view gets more
        float groundRate = 0;        // > 0 (rain): drops reaching the ground per square unit per second; the count follows the volume
        float wind = 1;              // wind strength scale (0 = still air)
        std::uint32_t seed = 0x9E3779B9u;
    };
    struct Particle {
        glm::vec3 pos{}, vel{};
        float phase = 0;  // snow flutter phase
        float size = 1;   // drop / flake radius
        float life = -1;  // < 0: a primary particle (respawns); >= 0: a droplet, drip or shaken flake (seconds left)
    };
    struct Splash {
        glm::vec3 pos{}, normal{0, 1, 0};
        float age = 0;
        Surface surface = Surface::Ground;
    };
    struct Settled { // snow lying on a body; flakes on a pushed net, a flag or a knocked flag pole are shaken off
        glm::vec3 pos{};
        float size = 1;
        JPH::BodyID body;
    };
    static constexpr float kSplashLife = 0.45f;

    explicit WeatherPhysics(const Config& c);

    // Advances to game time `t` (seconds). The volume is [centre.xz +- half] x [0, top]. A step longer than a
    // quarter second or the start of rewind re-seeds the volume instead of simulating the gap.
    // `world` may be null (ground only).
    void advance(float t, glm::vec2 centre, float half, float top, const PhysicsWorld* world);
    // Rain ripples do not come from the drops (whose volume ends where drops get too small to see): they ring at
    // kRippleRate per square unit per second anywhere in this ground rectangle, the ground in view. Set before
    // advance().
    void setRippleArea(glm::vec2 lo, glm::vec2 hi) { rippleLo_ = lo, rippleHi_ = hi; }
    static constexpr float kRippleRate = 0.0006f; // rings per square unit per second; the match's drops land at the same rate
    // Snow tracks: clears the cover in a disc (feet, the rolling ball); call after advance() each step.
    void stamp(glm::vec2 xz, float radius);
    // Lines stay visible through the snow (groundsmen keep them brushed): cover capped along these polylines.
    void keepVisible(std::span<const std::vector<glm::vec3>> lines);

    [[nodiscard]] Kind kind() const { return cfg_.kind; }
    [[nodiscard]] float time() const { return t_; }
    [[nodiscard]] float cover(glm::vec2 xz) const; // snow 0..1
    [[nodiscard]] float wetness() const;           // rain 0..1, grows with match time
    [[nodiscard]] std::span<const Particle> particles() const { return p_; }
    [[nodiscard]] std::span<const Particle> secondaries() const { return s_; }
    [[nodiscard]] std::span<const Splash> splashes() const { return splash_; }
    [[nodiscard]] std::span<const Settled> settled() const { return settled_; }
    [[nodiscard]] std::uint32_t hits(Surface s) const { return hits_[std::size_t(s)]; }
    glm::vec3 wind() const { return wind_; }

    // Snow map over mapMin..mapMax (x, z; image rows along z): RGBA, alpha = cover. Returns false when unchanged
    // since the last call (game time moved less than kMapInterval).
    bool map(render::Image& out);
    [[nodiscard]] glm::vec2 mapMin() const { return min_; }
    [[nodiscard]] glm::vec2 mapMax() const { return max_; }
    static constexpr int kMapW = 384, kMapH = 512;
    static constexpr float kMargin = 700; // map border beyond the touch and goal lines
    // Standing-water mask over the map rectangle of `pitch` (alpha; the goal mouths and the centre, worn bare,
    // collect more).
    [[nodiscard]] static render::Image puddles(glm::vec2 pitch);

private:
    struct Shape {
        JPH::TransformedShape ts;
        JPH::AABox bounds; // metres
        Surface surface;
    };
    float rand01();
    void prefill(glm::vec2 centre, float half, float top);
    [[nodiscard]] std::size_t count(float half, float top) const; // particles for a volume of this half-size and height
    [[nodiscard]] float rippleArea() const;
    void addRipple(float age); // a ground ripple at a random place in the ripple area
    void respawn(Particle& p, glm::vec2 centre, float half, float top);
    void step(float dt, glm::vec2 centre, float half, float top, const PhysicsWorld* world);
    // Moves p by dt; returns true when it hit something (pos then at the hit) with the hit's normal / surface / body.
    bool move(Particle& p, float dt, glm::vec3& normal, Surface& surface, JPH::BodyID& body) const;
    void hit(Particle& p, bool primary, glm::vec3 normal, Surface surface, JPH::BodyID body);
    void deposit(glm::vec2 xz);
    [[nodiscard]] int texel(glm::vec2 xz) const; // -1 outside the map
    [[nodiscard]] float coverAt(std::size_t i) const;

    Config cfg_;
    std::uint32_t rng_;
    float t_ = 0, mapT_ = -1;
    float half_ = 1, top_ = 1; // the volume the particles fill
    glm::vec2 centre_{};
    glm::vec2 rippleLo_{}, rippleHi_{};
    float rippleDebt_ = 0; // ripples due but not yet whole
    bool started_ = false;
    bool rewinding_ = false;
    glm::vec3 wind_{};
    std::vector<Particle> p_, s_;
    std::vector<Splash> splash_;
    std::vector<Settled> settled_;
    std::size_t settledNext_ = 0;
    struct Drip {
        glm::vec3 pos;
        float delay;
    };
    std::vector<Drip> drips_;
    std::vector<Shape> shapes_; // this step's candidate colliders (bodies overlapping the volume)
    float shapesTop_ = -1;      // their highest point (units); -1: none
    // Coarse xz map over the volume: 1 where a candidate stands within a step's travel of the square.
    std::vector<std::uint8_t> cells_;
    glm::vec2 cellMin_{};
    int cellN_ = 0;
    std::array<std::uint32_t, 9> hits_{};
    // Snow map per texel: cover regrows from clearT at the noise-varied rate, plus landed flakes (extra).
    glm::vec2 min_{}, max_{};
    std::vector<float> clearT_, extra_, rate_, cap_;
    static constexpr float kMapInterval = 0.15f;
};

} // namespace f99::presentation
