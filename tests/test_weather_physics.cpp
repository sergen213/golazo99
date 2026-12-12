// SPDX-License-Identifier: GPL-3.0-or-later
// 3D weather (presentation/src/weather_physics.cpp): rain collides with a body instead of passing through it,
// snow builds up where flakes land, settles on top of a body but not on a player's limbs, is cleared by a stamped
// track, and nothing moves while the game time stands still.
#include "weather_physics.hpp"

#include <Jolt/Physics/Collision/Shape/BoxShape.h>

#include "check.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

using namespace f99::presentation;

namespace {

// A 80 x 20 x 80 unit slab whose top is at y = 70, over the middle of a 120-unit volume.
constexpr glm::vec3 kBoxCentre{0, 60, 0}, kBoxHalf{40, 10, 40};

void addBox(PhysicsWorld& w) {
    w.addStatic(new JPH::BoxShape(JPH::Vec3(kBoxHalf.x, kBoxHalf.y, kBoxHalf.z) * kMetresPerUnit), kBoxCentre, JPH::Quat::sIdentity(), Surface::Crossbar);
}

bool insideBox(glm::vec3 p) { return glm::all(glm::lessThan(glm::abs(p - kBoxCentre), kBoxHalf)); }

void rainHitsTheBox() {
    PhysicsWorld world;
    addBox(world);
    WeatherPhysics::Config c;
    c.kind = WeatherPhysics::Kind::Rain, c.count = 2000, c.wind = 0;
    WeatherPhysics w(c);
    const glm::vec2 centre{0, 0};
    float t = 10;
    for (int i = 0; i < 300; ++i, t += 1.0f / 60) {
        w.advance(t, centre, 60, 300, &world);
        for (const WeatherPhysics::Particle& p : w.particles()) {
            CHECK(i == 0 || !insideBox(p.pos)); // the prefill may start drops inside it
            // Straight down in still air no falling drop gets under the slab (after the prefilled ones there landed).
            const bool under = std::abs(p.pos.x) < kBoxHalf.x - 2 && std::abs(p.pos.z) < kBoxHalf.z - 2 && p.pos.y < kBoxCentre.y - kBoxHalf.y;
            CHECK(i < 60 || !under);
        }
    }
    std::printf("rain: %u box hits, %u ground hits, %zu splashes, %zu droplets\n", w.hits(Surface::Crossbar), w.hits(Surface::Ground), w.splashes().size(),
                w.secondaries().size());
    CHECK(w.hits(Surface::Crossbar) > 100);
    CHECK(w.wetness() > 0 && w.wetness() < 1);
}

void snowSettlesAndClears() {
    PhysicsWorld world;
    addBox(world);
    WeatherPhysics::Config c;
    c.kind = WeatherPhysics::Kind::Snow, c.count = 150, c.wind = 0; // sparse, so the open ground does not saturate
    WeatherPhysics w(c);
    const glm::vec2 centre{0, 0};
    const glm::vec2 open{52, 52}, sheltered{0, 0}, far{-1500, 2000};
    float t = 0;
    w.advance(t, centre, 60, 200, &world);
    for (int i = 0; i < 300; ++i) w.advance(t += 1.0f / 60, centre, 60, 200, &world); // the prefilled flakes land
    const float open0 = w.cover(open), sheltered0 = w.cover(sheltered), far0 = w.cover(far);
    for (int i = 0; i < 900; ++i) w.advance(t += 1.0f / 60, centre, 60, 200, &world); // 15 s more
    for (const WeatherPhysics::Particle& p : w.particles()) CHECK(!insideBox(p.pos));
    // Flakes land in the open part of the volume; the slab shelters the ground under it and far away none fall.
    const float dOpen = w.cover(open) - open0, dSheltered = w.cover(sheltered) - sheltered0, dFar = w.cover(far) - far0;
    std::printf("snow: cover growth open %.3f sheltered %.3f far %.3f, %zu settled\n", dOpen, dSheltered, dFar, w.settled().size());
    CHECK(dOpen > dFar + 0.1f);
    CHECK(dSheltered < dOpen - 0.1f);
    CHECK(dFar > 0); // the uniform background fall
    // Settled flakes lie on the slab's top.
    std::size_t onTop = 0;
    for (const WeatherPhysics::Settled& s : w.settled()) onTop += std::abs(s.pos.y - (kBoxCentre.y + kBoxHalf.y)) < 1.5f;
    CHECK(onTop > 20);
    // A stamped track clears the cover; the same game time again changes nothing.
    const float before = w.cover(open);
    w.stamp(open, 30);
    const float after = w.cover(open);
    CHECK(after < before * 0.2f);
    const std::size_t settled = w.settled().size();
    const glm::vec3 p0 = w.particles()[0].pos;
    w.advance(t, centre, 60, 200, &world);
    CHECK(w.particles()[0].pos == p0 && w.settled().size() == settled && w.cover(open) == after);
    // The snow map shows it.
    f99::render::Image img;
    CHECK(w.map(img) && img.width == WeatherPhysics::kMapW && img.height == WeatherPhysics::kMapH);
    CHECK(!w.map(img)); // unchanged time: no new map

    // Even a rewind shorter than the upload interval must discard future deposits and the
    // stamped track, including snow which settled on the slab.
    const float rewind = t - 0.02f;
    WeatherPhysics fresh(c);
    fresh.advance(rewind, centre, 60, 200, &world);
    w.advance(rewind, centre, 60, 200, &world);
    CHECK(w.settled().empty() && w.cover(open) == fresh.cover(open));
    f99::render::Image expected;
    CHECK(fresh.map(expected) && w.map(img) && img.rgba == expected.rgba);
    const auto flake = w.particles().front();
    w.advance(rewind - 0.01f, centre, 60, 200, &world);
    const float expectedY = std::fmod(flake.pos.y - flake.vel.y * 0.01f, 200.0f);
    CHECK(std::abs(w.particles().front().pos.y - expectedY) < 0.001f);
    CHECK(!w.map(img)); // continuous rewind keeps the normal upload throttle
}

void weatherMeetsALyingPlayer() { // limb capsules along x, 10 units up: rain splashes on him head to foot, snow melts
    PlayerPose pose;
    for (std::size_t l = 0; l < pose.size(); ++l) pose[l] = {{-52 + 8 * float(l), 10, 0}, {-44 + 8 * float(l), 10, 0}};
    for (const WeatherPhysics::Kind kind : {WeatherPhysics::Kind::Rain, WeatherPhysics::Kind::Snow}) {
        PhysicsWorld world;
        world.trackPlayer(0, &pose, 0, true);
        WeatherPhysics::Config c;
        c.kind = kind, c.count = 2000, c.wind = 0;
        WeatherPhysics w(c);
        float t = 10, lo = 0, hi = 0;
        for (int i = 0; i < 600; ++i) {
            w.advance(t += 1.0f / 60, {0, 0}, 60, 300, &world);
            for (const WeatherPhysics::Splash& s : w.splashes())
                if (s.surface == Surface::Player) lo = std::min(lo, s.pos.x), hi = std::max(hi, s.pos.x);
        }
        std::printf("lying player: %u %s hits over x %.0f..%.0f, %zu settled\n", w.hits(Surface::Player), kind == WeatherPhysics::Kind::Rain ? "rain" : "snow", lo, hi,
                    w.settled().size());
        CHECK(w.hits(Surface::Player) > 50 && w.settled().empty());
        if (kind == WeatherPhysics::Kind::Rain) CHECK(lo < -45 && hi > 45);
    }
}

void snowStaysOnAQuietNet() { // the net's cloth never sleeps: only a push (here a shot into the back) shakes its snow off
    PhysicsWorld world;
    world.addGoal({}, glm::mat4(1.0f));
    world.reset(90);
    WeatherPhysics::Config c;
    c.kind = WeatherPhysics::Kind::Snow, c.count = 2000, c.wind = 0;
    WeatherPhysics w(c);
    const auto onNet = [&] { return std::ranges::count(w.settled(), world.cloths()[0].body, &WeatherPhysics::Settled::body); };
    float t = 0;
    glm::vec3 ball{0, 60, -100};
    world.trackBall(ball, false, 0, 0, true);
    const auto frame = [&](float dz) {
        world.trackBall(ball += glm::vec3(0, 0, dz), false, 0, world.stepTime(1.0f / 60), false);
        world.step(1.0f / 60);
        w.advance(t += 1.0f / 60, {0, 60}, 60, 300, &world);
    };
    for (int i = 0; i < 600; ++i) frame(0);
    const auto quiet = onNet();
    for (int i = 0; i < 40; ++i) frame(ball.z < 136 ? 7 : 0);
    std::printf("net: %td flakes lying on it after 10 s, %td after a shot\n", quiet, onNet());
    CHECK(quiet > 20 && onNet() < quiet / 4);
}

void sameTimeSameVolume() { // a replay jump / fresh scene at time t fills the volume identically
    WeatherPhysics::Config c;
    WeatherPhysics a(c), b(c);
    a.advance(42, {0, 0}, 500, 600, nullptr);
    b.advance(1, {0, 0}, 500, 600, nullptr);
    b.advance(42, {0, 0}, 500, 600, nullptr);
    for (std::size_t i = 0; i < a.particles().size(); ++i) CHECK(a.particles()[i].pos == b.particles()[i].pos);
}

void rainFillsAWiderView() { // the camera pulls back: drops fill the whole new box straight away, and none slide
    WeatherPhysics::Config c;
    c.count = 6000, c.wind = 0;
    WeatherPhysics w(c);
    float t = 0;
    w.advance(t, {0, 0}, 500, 450, nullptr);
    for (int i = 0; i < 300; ++i) w.advance(t += 1.0f / 60, {0, 0}, 500, 450, nullptr);
    std::vector<glm::vec3> before;
    for (const WeatherPhysics::Particle& p : w.particles()) before.push_back(p.pos + p.vel / 60.0f); // where the next step takes it
    w.advance(t += 1.0f / 60, {300, 0}, 1400, 1200, nullptr);
    std::size_t outside = 0, kept = 0;
    for (const WeatherPhysics::Particle& p : w.particles()) {
        outside += std::abs(p.pos.x - 300) > 700 || std::abs(p.pos.z) > 700;
        kept += std::ranges::any_of(before, [&](glm::vec3 b) { return glm::length(b - p.pos) < 0.5f; }); // gravity's share of one step
    }
    // Three quarters of the new box lies outside its middle half; drops kept from the old box did not move.
    std::printf("wider view: %zu of %zu drops outside the middle, %zu kept in place\n", outside, w.particles().size(), kept);
    CHECK(float(outside) > 0.7f * float(w.particles().size()) && kept > 100);
}

void ripplesCoverTheGroundInView() { // ripples ring where the view's ground is, also far beyond the drop volume
    WeatherPhysics::Config c;
    c.count = 2000;
    WeatherPhysics w(c);
    w.setRippleArea({-2000, -1000}, {2000, 3000});
    float t = 0;
    w.advance(t, {0, 0}, 500, 450, nullptr); // the first frame already shows them
    const std::size_t first = w.splashes().size();
    for (int i = 0; i < 60; ++i) w.advance(t += 1.0f / 60, {0, 0}, 500, 450, nullptr);
    std::size_t far = 0, outside = 0;
    for (const WeatherPhysics::Splash& s : w.splashes()) {
        far += s.pos.z > 1000;
        outside += s.pos.x < -2000 || s.pos.x > 2000 || s.pos.z < -1000 || s.pos.z > 3000;
    }
    const float expected = WeatherPhysics::kRippleRate * 4000 * 4000 * WeatherPhysics::kSplashLife; // live at any time
    std::printf("ripples: %zu at first, %zu now (%.0f expected), %zu far\n", first, w.splashes().size(), expected, far);
    CHECK(std::abs(float(w.splashes().size()) - expected) < 0.2f * expected && std::abs(float(first) - expected) < 0.2f * expected);
    CHECK(float(far) > 0.4f * float(w.splashes().size()) && outside == 0);
}

void dropsLandAsOftenAsRipples() { // groundRate: the drops in the air land at the rate the ripples ring, in low and high views
    for (const float top : {450.0f, 1200.0f}) {
        WeatherPhysics::Config c;
        c.count = 100000, c.wind = 0, c.groundRate = WeatherPhysics::kRippleRate;
        WeatherPhysics w(c);
        float t = 0;
        w.advance(t, {0, 0}, 1000, top, nullptr);
        for (int i = 0; i < 300; ++i) w.advance(t += 1.0f / 60, {0, 0}, 1000, top, nullptr); // settle past the first fall
        const std::uint32_t h0 = w.hits(Surface::Ground);
        for (int i = 0; i < 300; ++i) w.advance(t += 1.0f / 60, {0, 0}, 1000, top, nullptr);
        const float rate = float(w.hits(Surface::Ground) - h0) / (2000.0f * 2000.0f * 5.0f);
        std::printf("drops: top %.0f, %zu in the air, %.5f landings per square unit per second\n", top, w.particles().size(), rate);
        CHECK(std::abs(rate - WeatherPhysics::kRippleRate) < 0.2f * WeatherPhysics::kRippleRate);
    }
}

void stepCost() { // informational: the match's rain at its volume size, with the goal-sized slab in it
    PhysicsWorld world;
    addBox(world);
    WeatherPhysics::Config c;
    c.count = 6000;
    WeatherPhysics w(c);
    float t = 0;
    w.advance(t, {0, 0}, 1400, 1200, &world);
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 120; ++i) w.advance(t += 1.0f / 60, {0, 0}, 1400, 1200, &world);
    std::printf("rain step: %.3f ms for %zu drops\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 120,
                w.particles().size());
}

} // namespace

int main() {
    rainHitsTheBox();
    snowSettlesAndClears();
    weatherMeetsALyingPlayer();
    snowStaysOnAQuietNet();
    sameTimeSameVolume();
    rainFillsAWiderView();
    ripplesCoverTheGroundInView();
    dropsLandAsOftenAsRipples();
    stepCost();
    std::puts("weather physics ok");
    return 0;
}
