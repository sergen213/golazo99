// SPDX-License-Identifier: GPL-3.0-or-later
// Enhanced match scene physics (Jolt): a presentation-only world in metres that never feeds back into the
// simulation. Scene/game units in, scene units out; kMetresPerUnit converts. Owners of the parts:
//   ball visual spin, goal nets (soft-body cloth), corner flags, player limbs     -> physics_world.cpp
//   rain / snow particles and accumulation                                         -> weather_physics.cpp
// Time: the scene steps it by snapshot time only (paused or repeated snapshots never step) and calls reset()
// on cuts and time jumps, so one snapshot always renders the same nets, flags and ball orientation.
#pragma once

#include <Jolt/Jolt.h>

#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Constraints/SwingTwistConstraint.h>
#include <Jolt/Physics/PhysicsSystem.h>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace f99::presentation {

// Goal height 152 units = 2.44 m; also within a few percent of the sim's gravity 0x2F5C/frame^2 at 60 Hz.
inline constexpr float kMetresPerUnit = 2.44f / 152.0f;

inline JPH::Vec3 toJolt(glm::vec3 p) { return JPH::Vec3(p.x, p.y, p.z) * kMetresPerUnit; }
inline glm::vec3 fromJolt(JPH::Vec3Arg p) { return glm::vec3(p.GetX(), p.GetY(), p.GetZ()) / kMetresPerUnit; }

namespace layers {
inline constexpr JPH::ObjectLayer kStatic = 0;  // posts, crossbars
inline constexpr JPH::ObjectLayer kMoving = 1;  // kinematic player limbs from the hips up
inline constexpr JPH::ObjectLayer kGround = 2;  // the pitch (top face y = 0)
inline constexpr JPH::ObjectLayer kBall = 3;    // the ball: never touches kGround (it rolls by rule, its height is the sim's), kLegs nor kNet
inline constexpr JPH::ObjectLayer kLegs = 4;    // kinematic thighs, shins and feet: a dribbled ball's spin stays its roll
inline constexpr JPH::ObjectLayer kFlag = 5;    // corner flags, sprung pole and cloth: only limbs and the ball meet them
inline constexpr JPH::ObjectLayer kNet = 6;     // goal net cloth: the ball takes it along face by face (pushCloth) and is not slowed by it
inline constexpr JPH::ObjectLayer kCount = 7;
} // namespace layers

// Body user data: what a ray or contact hit.
enum class Surface : std::uint64_t { Ground = 1, Post, Crossbar, Net, FlagPole, Flag, Ball, Player };

// A cloth surface in scene units: triangle list over `pos`; pinned vertices never move (inverse mass 0).
struct ClothMesh {
    std::vector<glm::vec3> pos;
    std::vector<glm::vec2> uv;
    std::vector<std::uint8_t> pinned;
    std::vector<std::uint32_t> tris;
};

// Goal net profile in the goal's frame (scene units): mouth on z = 0 between x = +-halfWidth, net behind it (+z).
// The roof runs from the crossbar back to roofDepth, the back drops through (midZ, midY) to baseZ on the ground
// (net.pc's corner vertices). `tile` = scene units per repeat of the net texture.
struct NetShape {
    float halfWidth = 228, height = 152, roofDepth = 76, midY = 66.5f, midZ = 104.5f, baseZ = 142.5f, tile = 95;
};
// Corner flag in the pole's frame: cloth over x0..x1 (x0 on the pole), y0..y1; pole axis at poleX.
struct FlagShape {
    float x0 = 2, x1 = 28, y0 = 71, y1 = 96, poleX = 0.5f, poleRadius = 1.2f, poleHeight = 96;
};

// A player's colliders: one capsule per limb on the segment a..b of his animated skeleton (scene units).
enum class Limb : std::uint8_t { Head, Chest, Hips, LUpperArm, LForearm, RUpperArm, RForearm, LThigh, LShin, LFoot, RThigh, RShin, RFoot, Count };
struct LimbAxis {
    glm::vec3 a{}, b{};
};
using PlayerPose = std::array<LimbAxis, std::size_t(Limb::Count)>;

[[nodiscard]] ClothMesh goalNetMesh(const NetShape& s); // roof, back and both sides; frame edges pinned
[[nodiscard]] ClothMesh flagMesh(const FlagShape& s);   // pole column pinned

class PhysicsWorld {
public:
    PhysicsWorld();
    ~PhysicsWorld();
    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;

    // Fixed 60 Hz substeps for `seconds` of snapshot time (capped, so a hitch never spirals).
    void step(float seconds);
    // Time step(seconds) will simulate (whole substeps): the interval tracked bodies get their velocities for.
    [[nodiscard]] float stepTime(float seconds) const;
    // Snapshot time in seconds at the start of the next step(): the wind gust phase.
    void setClock(float seconds) { clock_ = seconds; }
    // Wind over the cloth, m/s in Jolt axes (gusts vary it with the clock).
    void setWind(glm::vec3 metresPerSecond) { wind_ = metresPerSecond; }
    // Deterministic rest state: cloth back to its rest shape, flag poles upright, ball and limbs stopped (ball
    // orientation identity), then `settleSteps` substeps so the cloth hangs. The accumulator restarts.
    void reset(int settleSteps);

    struct Hit {
        glm::vec3 pos{}, normal{0, 1, 0}; // scene units
        Surface surface = Surface::Ground;
        JPH::BodyID body;
    };
    // First hit on the segment from -> to (scene units); bodies of the moving layer included.
    bool castRay(glm::vec3 from, glm::vec3 to, Hit* hit) const;

    // Static body of `surface` (scene-unit position, shape in metres), added and activated.
    JPH::BodyID addStatic(const JPH::Shape* shape, glm::vec3 pos, JPH::QuatArg rot, Surface surface);

    // Simulated cloth with its current vertices (scene units) and smooth normals, refreshed by step()/reset().
    struct Cloth {
        JPH::BodyID body;
        ClothMesh rest; // world-space rest shape
        std::vector<glm::vec3> pos, normal;
        float wind = 0; // aerodynamic drag scale
        float damping = 0, stirred = 0;              // linear damping at rest; seconds left of the heavier one after a push
        std::vector<float> held;                     // per vertex: its inverse mass while a pusher holds it (it has none then), else 0
        bool holding = false;                        // some vertex is held
        bool pierced = false;                        // a net: the ball went out through its rest surface and is in a pocket (pushCloth)
        bool dented = false;                         // ... or came in through it from outside
    };
    // Goal at `xf` (rigid, scene units): posts and crossbar statics plus the net cloth. Returns the cloth index.
    std::size_t addGoal(const NetShape& s, const glm::mat4& xf);
    // Corner flag with its foot at `base`: a sprung pole (a dynamic capsule that leans about its foot when a limb
    // or the ball knocks it and swings back upright) plus the flag cloth, whose pinned column rides the pole.
    // Returns the cloth index.
    std::size_t addCornerFlag(const FlagShape& s, glm::vec3 base);
    // Where corner flag `flag` (in addCornerFlag order) has its pole: the rigid transform from the upright rest pose
    // (scene units), identity at rest.
    [[nodiscard]] glm::mat4 flagPole(std::size_t flag) const;
    [[nodiscard]] const std::vector<Cloth>& cloths() const { return cloths_; }
    // Whether snow lying on `body` falls off now: a net while and two seconds after the ball or a limb pushes it (its
    // cloth never sleeps, so being awake says nothing), anything else while it is awake (a flag in the wind, a knocked pole).
    [[nodiscard]] bool shaking(JPH::BodyID body) const;

    // The ball follows the simulation: `centre` (scene units) is where it must be after `dt` seconds of step().
    // Free, it is a dynamic sphere whose velocity is set towards the target (contacts with posts and
    // players change its spin; touching the ground it rolls without slipping; a kick, header or throw in the air
    // gives it the matching forward roll). Held by a goalkeeper (`held`) it is
    // kinematic and keeps its orientation relative to his facing `keeperYaw` (radians about +y): no spin.
    // `snap` (or a jump) teleports it without changing the orientation. `spin` (rad/s, world axes): the angular
    // velocity the simulation's own ball physics has for it; a free ball then turns exactly so (in the air at most
    // 50 rad/s, the axis kept) instead of by the rules above.
    void trackBall(glm::vec3 centre, bool held, float keeperYaw, float dt, bool snap, const glm::vec3* spin = nullptr);
    [[nodiscard]] glm::quat ballRotation() const;
    [[nodiscard]] glm::vec3 ballAngularVelocity() const; // rad/s
    static constexpr float kBallRadius = 6; // scene units: the enhanced ball's drawn size at mid range

    // Kinematic limb capsules of draw slot `slot` (0..25): `pose` is where they must be after `dt` seconds of step()
    // (null: hidden, parked below the pitch). `snap`, showing up and jumps teleport them without a velocity. Cloth and
    // weather meet every limb, the ball only those from the hips up (layers::kLegs).
    void trackPlayer(std::size_t slot, const PlayerPose* pose, float dt, bool snap);

    JPH::PhysicsSystem& system() { return system_; }
    const JPH::PhysicsSystem& system() const { return system_; }
    JPH::BodyInterface& bodies() { return system_.GetBodyInterface(); }

private:
    struct Layers;
    void substep();
    void readCloth();
    std::unique_ptr<Layers> layers_;
    std::unique_ptr<JPH::TempAllocatorImpl> temp_;
    std::unique_ptr<JPH::JobSystemThreadPool> jobs_;
    JPH::PhysicsSystem system_;
    float accumulator_ = 0, clock_ = 0;
    glm::vec3 wind_{0};
    std::vector<Cloth> cloths_;
    struct Pole {
        JPH::BodyID body;
        JPH::Ref<JPH::SwingTwistConstraint> spring;
        JPH::RVec3 rest; // the upright capsule's centre (m)
        glm::vec3 foot;  // scene units
        std::size_t cloth;
    };
    std::vector<Pole> poles_;
    void carryFlags(); // pinned flag columns onto their poles
    JPH::BodyID ball_;
    bool ballHeld_ = false;
    glm::quat heldRel_{1, 0, 0, 0}; // ball orientation in the keeper's yaw frame while held
    JPH::Vec3 ballVel_ = JPH::Vec3::sZero(); // last velocity imposed by trackBall (m/s)
    struct LimbBody {
        JPH::BodyID id;
        float half = 0; // half the capsule's axis (m)
    };
    std::array<std::array<LimbBody, std::size_t(Limb::Count)>, 26> players_{};
    std::array<bool, 26> playerShown_{};
    struct Pusher {
        JPH::Vec3 from, to, velocity; // a sphere's centre over the substep (m), m/s
        float radius, give;           // give: how far from its rest place it takes a face (m)
    };
    JPH::Vec3 pushBall_ = JPH::Vec3::sZero(), pushVel_ = JPH::Vec3::sZero(); // the tracked ball for the cloth: on the simulation's path whatever its body meets (m, m/s)
    JPH::Vec3 pushWas_ = JPH::Vec3::sZero();                                 // ... and where pushCloth last had it
    std::vector<Pusher> pushers_;      // substep scratch: the ball and the limbs near a cloth, as spheres
    std::vector<std::size_t> pushEnd_; // ... in groups (the ball, each player's): one past each group's last
    std::vector<std::size_t> pushFaces_; // ... and the faces of a cloth a group can reach
    std::vector<std::uint8_t> pushHeld_; // ... and the vertices of a cloth the pushers hold after this substep
    void pushCloth();             // the cloth's faces out of the pushers' way
};

} // namespace f99::presentation
