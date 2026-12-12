// SPDX-License-Identifier: GPL-3.0-or-later
// Scene physics (presentation/src/physics_world.cpp): cloth frames stay pinned, nets hang behind the goal line,
// a held ball never spins, a rolling ball rolls, a punt out of the hands spins, limbs push the nets but only the
// upper body turns the ball, a knocked corner flag pole leans and swings back, and a reset reproduces the same state.
#include "check.hpp"
#include "physics_world.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <cstdio>

using namespace f99::presentation;

namespace {

// A 112-unit player as limb axes: `feet` under him, `up` towards his head, `side` to his left (unit vectors).
PlayerPose body(glm::vec3 feet, glm::vec3 up, glm::vec3 side) {
    const glm::vec3 fwd = glm::cross(side, up);
    const auto at = [&](float h, float s) { return feet + up * h + side * s; };
    PlayerPose p;
    const auto set = [&](Limb l, glm::vec3 a, glm::vec3 b) { p[std::size_t(l)] = {a, b}; };
    set(Limb::Head, at(100, 0), at(105, 0));
    set(Limb::Chest, at(84, 0), at(96, 0));
    set(Limb::Hips, at(68, 0), at(80, 0));
    set(Limb::LUpperArm, at(100, 14), at(80, 14)), set(Limb::LForearm, at(80, 14), at(52, 14));
    set(Limb::RUpperArm, at(100, -14), at(80, -14)), set(Limb::RForearm, at(80, -14), at(52, -14));
    set(Limb::LThigh, at(62, 5), at(34, 5)), set(Limb::LShin, at(34, 5), at(6, 5)), set(Limb::LFoot, at(3, 5), at(3, 5) + fwd * 14.0f);
    set(Limb::RThigh, at(62, -5), at(34, -5)), set(Limb::RShin, at(34, -5), at(6, -5)), set(Limb::RFoot, at(3, -5), at(3, -5) + fwd * 14.0f);
    return p;
}

} // namespace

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

    // Between fixed steps the panel texture must keep turning. At the next
    // boundary the pose must match the 60 Hz render exactly, not turn twice.
    glm::quat fixedEnd{};
    for (int hz : {60, 120, 240}) {
        PhysicsWorld scene;
        const glm::vec3 centre(0, 100, 0), spin(0, 12, 0);
        scene.trackBall(centre, false, 0, 0, true);
        scene.trackBall(centre, false, 0, 1.0f / 60, false, &spin);
        scene.step(1.0f / 60);
        glm::quat last = scene.ballRotation();
        for (int i = 0; i < hz / 60; ++i) {
            const float dt = 1.0f / float(hz);
            scene.trackBall(centre, false, 0, scene.stepTime(dt), false, &spin);
            scene.step(dt);
            const glm::quat current = scene.ballRotation();
            const glm::quat delta = current * glm::inverse(last);
            CHECK(std::abs(2 * std::atan2(delta.y, delta.w) - spin.y * dt) < 0.005f);
            last = current;
        }
        if (hz == 60) fixedEnd = last;
        else CHECK(std::abs(glm::dot(last, fixedEnd)) > 0.999999f);
    }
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
    for (int roof = 0; roof < 2; ++roof) {
        // A 25 m/s shot into the back net at mid height, the way the simulation's sprung net takes it (60 units past the
        // drawn net in six frames, then slowly back), then one rising into the roof by the back bar (24 units past).
        // The cloth goes with the ball into a pocket, is never left behind it on the way in or out, is calm again two
        // seconds after the ball is gone, and a reset hangs it exactly as before.
        PhysicsWorld g;
        g.addGoal(ns, glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, L)));
        const glm::vec3 aim = roof ? glm::vec3(0, 148, L + 40) : glm::vec3(0, 60, L + 106), dir = roof ? glm::normalize(glm::vec3(0, 130, 190)) : glm::vec3(0, 0, 1);
        const glm::vec3 from = aim - dir * (26.0f * 9), away(0, PhysicsWorld::kBallRadius, 0);
        glm::vec3 b = from;
        g.trackBall(b, false, 0, 0, true);
        g.reset(90);
        const auto rest = g.cloths()[0].pos;
        auto last = rest;
        float pocket = 0, inside = 0, ahead = 1e9f, speed = 0;
        for (int f = 0; f < 160; ++f) {
            constexpr float kIn[] = {22, 16, 10, 6, 4, 2};
            b += dir * (f < 9 ? 26.0f : (roof ? 0.4f : 1.0f) * (f < 15 ? kIn[f - 9] : f < 30 ? -2.0f : 0.0f));
            if (f == 40) b = away; // out of the net (a jump: teleported)
            g.trackBall(b, false, 0, g.stepTime(1.0f / 60), false);
            g.step(1.0f / 60);
            float front = -1e9f; // how far ahead of the ball's centre the cloth in its way is
            speed = 0;
            for (std::size_t i = 0; i < rest.size(); ++i) {
                const glm::vec3 p = g.cloths()[0].pos[i], d = p - b;
                pocket = std::max(pocket, glm::dot(p - rest[i], dir));
                const float along = glm::dot(d, dir);
                if (glm::length(d - dir * along) < 14) front = std::max(front, along);
                if (f < 40) inside = std::max(inside, PhysicsWorld::kBallRadius - glm::length(d));
                speed = std::max(speed, glm::length(p - last[i]) * 60);
            }
            if (f >= 9 && f < 40) ahead = std::min(ahead, front);
            last = g.cloths()[0].pos;
        }
        std::printf("%s shot: pocket %.1f units, cloth at least %.1f ahead of the ball's centre and at most %.2f inside it, %.1f units/s two seconds after\n",
                    roof ? "roof" : "back", pocket, ahead, inside, speed);
        CHECK(pocket > (roof ? 20 : 60) && ahead > 0 && inside < 1 && speed < 20);
        g.trackBall(from, false, 0, 0, true);
        g.reset(90);
        for (std::size_t i = 0; i < rest.size(); ++i) CHECK(g.cloths()[0].pos[i] == rest[i]);
    }
    {
        // The simulation's ball does not come straight back out of the net either: 60 units through the back net it
        // drops 36 units there (not to the ground: the net's foot is on the frame). The pocket goes down the net with
        // it and stays over it, and nothing of the net is pulled down after the ball (faces pushed by the ball alone
        // followed it like a sock).
        PhysicsWorld g;
        g.addGoal(ns, glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, L)));
        glm::vec3 b(0, 60, L + 106 - 26.0f * 9);
        g.trackBall(b, false, 0, 0, true);
        g.reset(90);
        const auto rest = g.cloths()[0].pos;
        float ahead = 1e9f, pulled = 0;
        for (int f = 0; f < 27; ++f) {
            constexpr float kIn[] = {22, 16, 10, 6, 4, 2};
            b += f < 9 ? glm::vec3(0, 0, 26) : f < 15 ? glm::vec3(0, 0, kIn[f - 9]) : glm::vec3(0, -3, 0);
            g.trackBall(b, false, 0, g.stepTime(1.0f / 60), false);
            g.step(1.0f / 60);
            float front = -1e9f;
            for (std::size_t i = 0; i < rest.size(); ++i) {
                const glm::vec3 p = g.cloths()[0].pos[i], d = p - b;
                if (glm::length(glm::vec2(d.x, d.y)) < 14) front = std::max(front, d.z);
                pulled = std::max(pulled, rest[i].y - p.y);
            }
            if (f >= 9) ahead = std::min(ahead, front);
        }
        std::printf("drop in the pocket: cloth at least %.1f ahead of the ball's centre, pulled down %.1f units at most\n", ahead, pulled);
        CHECK(ahead > 0 && pulled < 20);
    }
    {
        // Only a ball that went out through the net is in a pocket. One against the outside of the back net goes 20
        // units in and leaves again, one over the bar passes 30 units above the roof: the net reaches after neither.
        // A cut with the ball in a pocket (the ball snapped where it is, a reset) leaves it in the pocket, and when
        // the ball is back inside the net does not come after it.
        const auto bulge = [](const PhysicsWorld& g, const std::vector<glm::vec3>& rest, glm::vec3 dir) {
            float most = 0;
            for (std::size_t i = 0; i < rest.size(); ++i) most = std::max(most, glm::dot(g.cloths()[0].pos[i] - rest[i], dir));
            return most;
        };
        float outside = 0, over = 0, inward = 0, front = -1e9f;
        for (int path = 0; path < 3; ++path) {
            PhysicsWorld g;
            g.addGoal(ns, glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, L)));
            glm::vec3 b = path == 0 ? glm::vec3(0, 60, L + 306) : path == 1 ? glm::vec3(0, 182, L - 200) : glm::vec3(0, 60, L + 106 - 26.0f * 9);
            g.trackBall(b, false, 0, 0, true);
            g.reset(90);
            const auto rest = g.cloths()[0].pos;
            for (int f = 0; f < 45; ++f) {
                constexpr float kIn[] = {22, 16, 10, 6, 4, 2};
                b.z += path == 0 ? (f < 11 ? -20.0f : 10.0f) : path == 1 ? 20.0f : f < 9 ? 26.0f : f < 15 ? kIn[f - 9] : -4.0f;
                g.trackBall(b, false, 0, g.stepTime(1.0f / 60), false);
                g.step(1.0f / 60);
                if (path == 0 && f >= 15) outside = std::max(outside, bulge(g, rest, glm::vec3(0, 0, 1)));
                if (path == 1) over = std::max(over, bulge(g, rest, glm::vec3(0, 1, 0)));
                if (path == 2 && f == 14) { // 60 units through the back net: the cut
                    g.trackBall(b, false, 0, 0, true);
                    g.reset(30);
                    for (std::size_t i = 0; i < rest.size(); ++i)
                        if (const glm::vec3 d = g.cloths()[0].pos[i] - b; glm::length(glm::vec2(d.x, d.y)) < 14) front = std::max(front, d.z);
                }
                if (path == 2 && f >= 35) inward = std::max(inward, bulge(g, rest, glm::vec3(0, 0, -1))); // 20 units inside and further
            }
        }
        std::printf("no pocket: the net goes %.1f units after a ball leaving its outside, %.1f up to one over the bar; a cut in a pocket leaves the cloth %.1f ahead of the ball, and %.1f after it once it is back inside\n",
                    outside, over, front, inward);
        CHECK(outside < 30 && over < 5 && front > 0 && inward < 20);
    }

    {
        // A keeper sliding along the goal line towards the side net: lying (a dive) his head goes 23 units through the
        // net's plane and takes the panel with it all the way; upright with the same feet he stays 80 units short of
        // it and the net hangs as if nobody were there.
        std::vector<glm::vec3> net3[3]; // nobody, upright, dive
        for (int k = 0; k < 3; ++k) {
            PhysicsWorld g;
            g.addGoal(ns, glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, L)));
            const glm::vec3 up = k == 2 ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0), side = k == 2 ? glm::vec3(0, 0, 1) : glm::vec3(1, 0, 0);
            glm::vec3 feet(ns.halfWidth - 180, k == 2 ? 40 : 0, L + 50);
            PlayerPose pose = body(feet, up, side);
            if (k) g.trackPlayer(0, &pose, 0, true);
            g.reset(90);
            for (int f = 0; f < 45; ++f) {
                if (f < 30) feet.x += 3;
                pose = body(feet, up, side);
                if (k) g.trackPlayer(0, &pose, g.stepTime(1.0f / 60), false);
                g.step(1.0f / 60);
            }
            net3[k] = g.cloths()[0].pos;
        }
        const float tip = ns.halfWidth - 180 + 90 + 105 + 8; // feet + head axis end + head radius
        float panel = 0, upright = 0;
        for (std::size_t i = 0; i < net3[0].size(); ++i) {
            upright = std::max(upright, glm::length(net3[1][i] - net3[0][i]));
            if (glm::length(glm::vec2(net3[0][i].y - 40, net3[0][i].z - (L + 50))) < 14 && net3[0][i].x > 200) panel = std::max(panel, net3[2][i].x);
        }
        std::printf("dive: head tip %.1f units past the side net's plane, the panel there %.1f; moved %.3f by an upright keeper\n", tip - ns.halfWidth,
                    panel - ns.halfWidth, upright);
        CHECK(panel > tip - 1 && upright < 0.01f);
    }
    {
        // A ball flying through a standing player: at shin height (the legs' layer) it keeps exactly the spin it has
        // without him; at chest height the contact changes it.
        glm::vec3 spin[3];
        for (int k = 0; k < 3; ++k) { // 0 nobody, 1 through the shins, 2 into the chest
            PhysicsWorld g;
            const PlayerPose pose = body(glm::vec3(0), glm::vec3(0, 1, 0), glm::vec3(1, 0, 0));
            glm::vec3 b(-60, k == 2 ? 90 : 20, 0);
            if (k) g.trackPlayer(0, &pose, 0, true);
            g.trackBall(b, false, 0, 0, true);
            g.reset(0);
            for (int f = 0; f < 20; ++f) {
                b.x += 6;
                if (k) g.trackPlayer(0, &pose, g.stepTime(1.0f / 60), false);
                g.trackBall(b, false, 0, g.stepTime(1.0f / 60), false);
                g.step(1.0f / 60);
            }
            spin[k] = g.ballAngularVelocity();
        }
        std::printf("spin past a player: free %.2f %.2f %.2f, shins %.2f %.2f %.2f, chest %.2f %.2f %.2f\n", spin[0].x, spin[0].y, spin[0].z, spin[1].x, spin[1].y,
                    spin[1].z, spin[2].x, spin[2].y, spin[2].z);
        CHECK(spin[1] == spin[0]);
        CHECK(glm::length(spin[2] - spin[0]) > 5);
    }
    {
        // Corner flag: a player running through it and a shot hitting it lean the sprung pole over, it swings back
        // upright and comes to rest, the flag's pinned column rides the pole all the while, and a reset stands it up.
        PhysicsWorld g;
        const FlagShape fs;
        const glm::vec3 base(1824, 0, L), foot = base + glm::vec3(fs.poleX, 0, 0);
        const PhysicsWorld::Cloth& c = g.cloths()[g.addCornerFlag(fs, base)];
        g.trackBall(glm::vec3(0, PhysicsWorld::kBallRadius, 0), false, 0, 0, true);
        g.reset(90);
        CHECK(g.flagPole(0) == glm::mat4(1.0f));
        const auto settled = c.pos;
        const auto tilt = [&] { return glm::degrees(std::acos(std::clamp(g.flagPole(0)[1].y, -1.0f, 1.0f))); };
        const auto step = [&] {
            g.step(1.0f / 60);
            const glm::mat4 lean = g.flagPole(0);
            const glm::vec3 at = glm::vec3(lean * glm::vec4(foot, 1)), axis = glm::vec3(lean[1]);
            CHECK(glm::length(at - foot) < 0.01f); // it leans about its foot
            for (std::size_t i = 0; i < c.pos.size(); ++i)
                if (c.rest.pinned[i]) {
                    CHECK(std::abs(glm::length(glm::cross(c.pos[i] - at, axis)) - (fs.x0 - fs.poleX)) < 0.01f);
                    CHECK(std::abs(glm::dot(c.pos[i] - at, axis) - c.rest.pos[i].y) < 0.01f);
                }
        };
        float knocked[2];
        for (int shot = 0; shot < 2; ++shot) { // a player at 3.9 m/s, then a 23 m/s shot at half height
            float most = 0;
            for (int f = 0; f < 60; ++f) {
                const float dt = g.stepTime(1.0f / 60);
                if (shot) g.trackBall(foot + glm::vec3(-240 + 24 * float(f), 48, 0), false, 0, dt, f == 0);
                else {
                    const PlayerPose pose = body(foot + glm::vec3(-60 + 4 * float(f), 0, 0), glm::vec3(0, 1, 0), glm::vec3(0, 0, 1));
                    g.trackPlayer(0, &pose, dt, false);
                }
                step();
                most = std::max(most, tilt());
            }
            knocked[shot] = most;
            g.trackPlayer(0, nullptr, 0, false);
            g.trackBall(glm::vec3(0, PhysicsWorld::kBallRadius, 0), false, 0, 0, true);
            for (int f = 0; f < 89; ++f) step();
            const float before = tilt();
            step();
            std::printf("flag pole: %s leans it %.1f degrees; 1.5 s later %.2f degrees, turning %.3f degrees/s\n", shot ? "a shot" : "a player", most, tilt(),
                        std::abs(tilt() - before) * 60);
            CHECK(tilt() < 2 && std::abs(tilt() - before) * 60 < 1);
        }
        CHECK(knocked[0] > 20 && knocked[1] > 5);
        g.reset(90);
        CHECK(g.flagPole(0) == glm::mat4(1.0f));
        for (std::size_t i = 0; i < settled.size(); ++i) CHECK(c.pos[i] == settled[i]);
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
    // Kicked out of his hands (a 19 m/s punt): the ball flies on with a forward roll about its direction at a real
    // kick's rate (50 rad/s), not the held ball's zero spin nor the strobing no-slip rate (200 rad/s here).
    for (int i = 0; i < 5; ++i) {
        b += glm::vec3(20, 6, 0);
        w.trackBall(b + glm::vec3(0, 40, 0), false, 1.5f, w.stepTime(1.0f / 60), false);
        w.step(1.0f / 60);
    }
    const glm::vec3 punt = w.ballAngularVelocity();
    std::printf("punt spin %.2f %.2f %.2f (want 0 0 -50)\n", punt.x, punt.y, punt.z);
    CHECK(std::abs(punt.z + 50) < 2.5f && std::abs(punt.x) < 2.5f);

    // Given the simulation's spin (Jolt gameplay physics) the ball turns by it: a ground pass along +x about -z at
    // any rate, a curled shot about the vertical with the curl's sign and at most 50 rad/s in the air (the axis kept),
    // a held ball still not at all.
    {
        const auto fly = [&](glm::vec3 at, glm::vec3 step, bool held, glm::vec3 spin) {
            w.trackBall(at, held, 0, 0, true);
            for (int i = 0; i < 5; ++i) {
                at += step;
                w.trackBall(at, held, 0, w.stepTime(1.0f / 60), false, &spin);
                w.step(1.0f / 60);
            }
            return w.ballAngularVelocity();
        };
        const glm::vec3 ground = fly({0, PhysicsWorld::kBallRadius, 0}, {6, 0, 0}, false, {0, 0, -72});
        const glm::vec3 curled = fly({0, 60, 0}, {0, 0, 20}, false, {30, -80, 0}), other = fly({0, 60, 0}, {0, 0, 20}, false, {30, 80, 0});
        std::printf("simulation spin: ground %.2f %.2f %.2f, curled %.2f %.2f %.2f\n", ground.x, ground.y, ground.z, curled.x, curled.y, curled.z);
        CHECK(glm::length(ground - glm::vec3(0, 0, -72)) < 0.5f);
        CHECK(std::abs(glm::length(curled) - 50) < 0.5f && glm::length(glm::normalize(curled) - glm::normalize(glm::vec3(30, -80, 0))) < 0.01f);
        CHECK(curled.y < 0 && other.y > 0);
        CHECK(glm::length(fly({0, 60, 0}, {0, 0, 3}, true, {30, -80, 0})) < 1e-4f);
    }

    // A reset from a different state reproduces the first settled state exactly.
    w.setClock(10);
    w.trackBall(glm::vec3(0, PhysicsWorld::kBallRadius, 0), false, 0, 0, true);
    w.reset(90);
    for (std::size_t c = 0; c < first.size(); ++c)
        for (std::size_t i = 0; i < first[c].pos.size(); ++i) CHECK(glm::length(w.cloths()[c].pos[i] - first[c].pos[i]) < 0.05f);
    std::puts("ok");
}
