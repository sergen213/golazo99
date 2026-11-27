// SPDX-License-Identifier: GPL-3.0-or-later
// Scene physics (presentation/src/physics_world.cpp): cloth frames stay pinned, nets hang behind the goal line,
// a held ball never spins, a rolling ball rolls, a punt out of the hands spins, and a reset reproduces the same state.
#include "check.hpp"
#include "physics_world.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <cstdio>

using namespace f99::presentation;

int main() {
    // Meshes: pinned frame on the posts / crossbar / ground, no stray vertices.
    const NetShape ns;
    const ClothMesh net = goalNetMesh(ns);
    CHECK(net.pos.size() == net.uv.size() && net.pos.size() == net.pinned.size() && net.tris.size() % 3 == 0);
    std::vector<int> used(net.pos.size());
    for (std::uint32_t i : net.tris) {
        CHECK(i < net.pos.size());
        used[i] = 1;
    }
    for (std::size_t i = 0; i < net.pos.size(); ++i) {
        CHECK(used[i]);
        const glm::vec3 p = net.pos[i];
        const bool top = p.y > ns.height - 0.01f && (p.z < 0.01f || std::abs(p.z - ns.roofDepth) < 0.01f); // crossbar, back bar
        const bool frame = top || p.y < 0.01f || (std::abs(std::abs(p.x) - ns.halfWidth) < 0.01f && p.z < 0.01f);
        CHECK(bool(net.pinned[i]) == frame);
    }
    const ClothMesh flag = flagMesh(FlagShape{});
    for (std::size_t i = 0; i < flag.pos.size(); ++i) CHECK(bool(flag.pinned[i]) == (flag.pos[i].x == FlagShape{}.x0));

    PhysicsWorld w;
    const float L = 2544; // half pitch length (size 2)
    const glm::mat4 far = glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, -L)) * glm::rotate(glm::mat4(1.0f), 3.14159265f, glm::vec3(0, 1, 0));
    w.addGoal(ns, glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, L)));
    w.addGoal(ns, far);
    w.addCornerFlag(FlagShape{}, glm::vec3(1824, 0, L));
    w.setWind(glm::vec3(3, 0, 2));
    w.setClock(10);
    w.trackBall(glm::vec3(0, PhysicsWorld::kBallRadius, 0), false, 0, 0, true);
    w.reset(90);
    const auto first = w.cloths();
    for (const PhysicsWorld::Cloth& c : w.cloths())
        for (std::size_t i = 0; i < c.pos.size(); ++i) {
            CHECK(std::isfinite(c.pos[i].x) && std::isfinite(c.pos[i].y) && std::isfinite(c.pos[i].z));
            if (c.rest.pinned[i]) CHECK(glm::length(c.pos[i] - c.rest.pos[i]) < 0.5f); // frame stays put
        }
    // Nets hang behind their goal lines and sag under gravity without the roof caving in (it hangs from the crossbar
    // and the back bar); the flag drops off its horizontal rest shape.
    float sag = 0;
    for (std::size_t g = 0; g < 2; ++g)
        for (std::size_t i = 0; i < first[g].pos.size(); ++i) {
            CHECK((g ? -1 : 1) * (first[g].pos[i].z - (g ? -L : L)) > -3);
            sag = std::max(sag, first[g].rest.pos[i].y - first[g].pos[i].y);
        }
    std::printf("net sag %.1f units\n", sag);
    CHECK(sag > 1 && sag < 20);
    float drop = 0;
    for (std::size_t i = 0; i < first[2].pos.size(); ++i) drop = std::max(drop, first[2].rest.pos[i].y - first[2].pos[i].y);
    std::printf("flag drop %.1f units\n", drop);
    CHECK(drop > 2);
    {
        // A shot into the net (25 m/s at mid height, the simulation stopping it at the back) bulges the back sheet.
        PhysicsWorld g;
        g.addGoal(ns, glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, L)));
        glm::vec3 b(0, 60, L - 100);
        const glm::vec3 aim(0, 60, L + 108); // back sheet at mid height
        g.trackBall(b, false, 0, 0, true);
        g.reset(90);
        const auto rest = g.cloths()[0].pos;
        std::size_t hit = 0;
        for (std::size_t i = 0; i < rest.size(); ++i)
            if (glm::length(rest[i] - aim) < glm::length(rest[hit] - aim)) hit = i;
        float bulge = 0;
        for (int f = 0; f < 30; ++f) {
            if (b.z < L + 105) b.z += 26;
            g.trackBall(b, false, 0, g.stepTime(1.0f / 60), false);
            g.step(1.0f / 60);
            bulge = std::max(bulge, g.cloths()[0].pos[hit].z - rest[hit].z);
        }
        std::printf("net bulge %.1f units\n", bulge);
        CHECK(bulge > 15);
    }

    // Rolling: on the ground, travelling +x, the ball turns about -z at v / r.
    const float dt = w.stepTime(1.0f / 60);
    CHECK(dt > 0);
    glm::vec3 b(0, PhysicsWorld::kBallRadius, 0);
    for (int i = 0; i < 10; ++i) {
        b.x += 6;
        w.trackBall(b, false, 0, w.stepTime(1.0f / 60), false);
        w.step(1.0f / 60);
    }
    const glm::vec3 roll = w.ballAngularVelocity();
    const float want = 6 * 60 / PhysicsWorld::kBallRadius; // rad/s (units cancel)
    std::printf("roll %.2f %.2f %.2f (want 0 0 %.2f)\n", roll.x, roll.y, roll.z, -want);
    CHECK(std::abs(roll.z + want) < 0.05f * want && std::abs(roll.x) < 0.05f * want);

    // Held: a carried ball (walking keeper, constant facing) keeps its orientation and has no spin.
    w.trackBall(b + glm::vec3(0, 40, 0), true, 1.0f, w.stepTime(1.0f / 60), false);
    w.step(1.0f / 60);
    const glm::quat q0 = w.ballRotation();
    for (int i = 0; i < 60; ++i) {
        b.z += 3;
        w.trackBall(b + glm::vec3(0, 40, 0), true, 1.0f, w.stepTime(1.0f / 60), false);
        w.step(1.0f / 60);
        CHECK(glm::length(w.ballAngularVelocity()) < 1e-4f);
    }
    CHECK(std::abs(glm::dot(q0, w.ballRotation())) > 0.9999f);
    // Turning keeper: the ball turns with him about +y only.
    w.trackBall(b + glm::vec3(0, 40, 0), true, 1.5f, w.stepTime(1.0f / 60), false);
    w.step(1.0f / 60);
    const glm::quat turned = w.ballRotation() * glm::inverse(q0);
    CHECK(std::abs(glm::angle(turned) - 0.5f) < 0.01f && std::abs(glm::axis(turned).y) > 0.999f);
    // Kicked out of his hands: the punt flies on with the forward roll of its direction, not the held ball's zero spin.
    for (int i = 0; i < 5; ++i) {
        b += glm::vec3(8, 3, 0);
        w.trackBall(b + glm::vec3(0, 40, 0), false, 1.5f, w.stepTime(1.0f / 60), false);
        w.step(1.0f / 60);
    }
    const glm::vec3 punt = w.ballAngularVelocity();
    const float puntWant = 8 * 60 / PhysicsWorld::kBallRadius;
    std::printf("punt spin %.2f %.2f %.2f (want 0 0 %.2f)\n", punt.x, punt.y, punt.z, -puntWant);
    CHECK(std::abs(punt.z + puntWant) < 0.05f * puntWant && std::abs(punt.x) < 0.05f * puntWant);

    // A reset from a different state reproduces the first settled state exactly.
    w.setClock(10);
    w.trackBall(glm::vec3(0, PhysicsWorld::kBallRadius, 0), false, 0, 0, true);
    w.reset(90);
    for (std::size_t c = 0; c < first.size(); ++c)
        for (std::size_t i = 0; i < first[c].pos.size(); ++i) CHECK(glm::length(w.cloths()[c].pos[i] - first[c].pos[i]) < 0.05f);
    std::puts("ok");
}
