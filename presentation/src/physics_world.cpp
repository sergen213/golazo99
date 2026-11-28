// SPDX-License-Identifier: GPL-3.0-or-later
#include "physics_world.hpp"

#include "f99/physics/jolt.hpp"

#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/SoftBody/SoftBodyCreationSettings.h>
#include <Jolt/Physics/SoftBody/SoftBodyMotionProperties.h>
#include <Jolt/Physics/SoftBody/SoftBodySharedSettings.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <thread>

namespace f99::presentation {

namespace {

namespace bp {
constexpr JPH::BroadPhaseLayer kStatic(0), kMoving(1);
constexpr unsigned kCount = 2;
} // namespace bp

class BroadPhaseLayers final : public JPH::BroadPhaseLayerInterface {
public:
    unsigned GetNumBroadPhaseLayers() const override { return bp::kCount; }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer l) const override { return l == layers::kStatic || l == layers::kGround ? bp::kStatic : bp::kMoving; }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer l) const override { return l == bp::kStatic ? "static" : "moving"; }
#endif
};

bool moves(JPH::ObjectLayer l) { return l == layers::kMoving || l == layers::kBall || l == layers::kLegs || l == layers::kFlag; }

class ObjectVsBroadPhase final : public JPH::ObjectVsBroadPhaseLayerFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer o, JPH::BroadPhaseLayer b) const override { return moves(o) || b == bp::kMoving; }
};

class ObjectPairs final : public JPH::ObjectLayerPairFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override {
        const auto skips = [](JPH::ObjectLayer l, JPH::ObjectLayer o) {
            return (l == layers::kBall && (o == layers::kGround || o == layers::kLegs)) ||
                   (l == layers::kFlag && (o == layers::kGround || o == layers::kStatic || o == layers::kFlag));
        };
        return !skips(a, b) && !skips(b, a) && (moves(a) || moves(b));
    }
};

constexpr float kStep = 1.0f / 60.0f;
constexpr float kParkY = -6000; // scene units: hidden limbs wait well below the ground box

// Capsule radius per Limb (scene units): the top model's girth, the thin ones a little fatter (cloth collides per
// vertex, 12 units apart).
constexpr std::array<float, std::size_t(Limb::Count)> kLimbRadius = {8, 9.5f, 9, 4, 3.5f, 4, 3.5f, 6.5f, 4.5f, 3, 6.5f, 4.5f, 3};

JPH::Quat toJolt(const glm::quat& q) { return JPH::Quat(q.x, q.y, q.z, q.w); }
glm::quat fromJolt(JPH::QuatArg q) { return glm::quat(q.GetW(), q.GetX(), q.GetY(), q.GetZ()); }
glm::quat yawQuat(float yaw) { return glm::angleAxis(yaw, glm::vec3(0, 1, 0)); }

// Grid quads as two triangles each, diagonals alternating so the cloth has no preferred shear direction.
void addQuad(ClothMesh& m, std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d, bool flip) {
    if (flip) m.tris.insert(m.tris.end(), {a, b, d, b, c, d});
    else m.tris.insert(m.tris.end(), {a, b, c, a, c, d});
}

} // namespace

ClothMesh goalNetMesh(const NetShape& s) {
    // Main sheet: columns across the mouth; rows down the roof (crossbar first), then down the back to the ground.
    // Sides: depth fraction f x height fraction g, z = f * backZ(y); their top row is the roof edge and their back
    // column the back edge, so those vertices are shared with the main sheet (one connected cloth). About 12 units
    // (19 cm) between vertices: Jolt collides cloth vertices, so the spacing must stay under the ball's diameter.
    constexpr int C = 38, R = 6, G = 13;
    auto backZ = [&](float y) {
        return y >= s.midY ? s.midZ + (s.roofDepth - s.midZ) * (y - s.midY) / (s.height - s.midY) : s.baseZ + (s.midZ - s.baseZ) * y / s.midY;
    };
    ClothMesh m;
    auto add = [&](glm::vec3 p, glm::vec2 uv, bool pin) {
        m.pos.push_back(p), m.uv.push_back(uv / s.tile), m.pinned.push_back(pin);
        return std::uint32_t(m.pos.size() - 1);
    };
    const int rows = R + 1 + G; // roof rows 0..R, then back rows g = (G-1)/G .. 0
    std::vector<std::uint32_t> main(std::size_t(rows * (C + 1)));
    for (int r = 0; r < rows; ++r) {
        float y = s.height, z = s.roofDepth * float(r) / R, v = z;
        if (r > R) { // texture v: arc length down the back's two segments, continued from the roof
            y = s.height * float(rows - 1 - r) / G;
            z = backZ(y);
            const float upper = glm::length(glm::vec2(s.roofDepth - s.midZ, s.height - s.midY)), lower = glm::length(glm::vec2(s.midZ - s.baseZ, s.midY));
            v = s.roofDepth + (y >= s.midY ? upper * (s.height - y) / (s.height - s.midY) : upper + lower * (s.midY - y) / s.midY);
        }
        for (int c = 0; c <= C; ++c) {
            const float x = -s.halfWidth + 2 * s.halfWidth * float(c) / C;
            main[std::size_t(r * (C + 1) + c)] = add({x, y, z}, {x, v}, r == 0 || r == R || r == rows - 1); // crossbar, back stanchion bar, ground
        }
    }
    for (int r = 0; r + 1 < rows; ++r)
        for (int c = 0; c < C; ++c) {
            const auto at = [&](int rr, int cc) { return main[std::size_t(rr * (C + 1) + cc)]; };
            addQuad(m, at(r, c), at(r + 1, c), at(r + 1, c + 1), at(r, c + 1), (r + c) & 1);
        }
    for (int side = 0; side < 2; ++side) {
        const float x = side ? s.halfWidth : -s.halfWidth;
        const int edgeCol = side ? C : 0;
        std::vector<std::uint32_t> grid(std::size_t((R + 1) * (G + 1)));
        for (int k = 0; k <= R; ++k)
            for (int j = 0; j <= G; ++j) {
                std::uint32_t id;
                if (j == G) id = main[std::size_t(k * (C + 1) + edgeCol)];                // roof edge
                else if (k == R) id = main[std::size_t((R + G - j) * (C + 1) + edgeCol)]; // back edge
                else {
                    const float y = s.height * float(j) / G, z = backZ(y) * float(k) / R;
                    id = add({x, y, z}, {z, y}, k == 0 || j == 0); // post line and ground pinned
                }
                grid[std::size_t(k * (G + 1) + j)] = id;
            }
        for (int k = 0; k < R; ++k)
            for (int j = 0; j < G; ++j) {
                const auto at = [&](int kk, int jj) { return grid[std::size_t(kk * (G + 1) + jj)]; };
                addQuad(m, at(k, j), at(k + 1, j), at(k + 1, j + 1), at(k, j + 1), (k + j) & 1);
            }
    }
    return m;
}

ClothMesh flagMesh(const FlagShape& s) {
    constexpr int C = 8, R = 6;
    ClothMesh m;
    for (int r = 0; r <= R; ++r)
        for (int c = 0; c <= C; ++c) {
            const float u = float(c) / C, v = float(r) / R;
            m.pos.push_back({s.x0 + (s.x1 - s.x0) * u, s.y0 + (s.y1 - s.y0) * v, 0});
            m.uv.push_back({u, v}); // cflag.pc: u along the flag from the pole, v up
            m.pinned.push_back(c == 0);
        }
    for (int r = 0; r < R; ++r)
        for (int c = 0; c < C; ++c) {
            const auto at = [&](int rr, int cc) { return std::uint32_t(rr * (C + 1) + cc); };
            addQuad(m, at(r, c), at(r, c + 1), at(r + 1, c + 1), at(r + 1, c), (r + c) & 1);
        }
    return m;
}

struct PhysicsWorld::Layers {
    BroadPhaseLayers broadPhase;
    ObjectVsBroadPhase objectVsBroadPhase;
    ObjectPairs pairs;
};

PhysicsWorld::PhysicsWorld() : layers_(std::make_unique<Layers>()) {
    physics::ensureJolt();
    temp_ = std::make_unique<JPH::TempAllocatorImpl>(16u << 20);
    const int threads = std::clamp(int(std::thread::hardware_concurrency()) - 2, 1, 4);
    jobs_ = std::make_unique<JPH::JobSystemThreadPool>(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, threads);
    system_.Init(8192, 0, 8192, 4096, layers_->broadPhase, layers_->objectVsBroadPhase, layers_->pairs);
    system_.SetGravity(JPH::Vec3(0, -9.81f, 0));
    // Ground: the pitch and surrounds, top face at y = 0.
    JPH::BodyCreationSettings g(new JPH::BoxShape(JPH::Vec3(500, 1, 500)), JPH::Vec3(0, -1, 0), JPH::Quat::sIdentity(), JPH::EMotionType::Static, layers::kGround);
    g.mUserData = std::uint64_t(Surface::Ground);
    system_.GetBodyInterface().CreateAndAddBody(g, JPH::EActivation::DontActivate);
    // Ball: the drag-free sphere the simulation's trajectory is imposed on (gravity is in that trajectory already).
    JPH::BodyCreationSettings b(new JPH::SphereShape(kBallRadius * kMetresPerUnit), JPH::Vec3(0, kBallRadius * kMetresPerUnit, 0), JPH::Quat::sIdentity(),
                                JPH::EMotionType::Dynamic, layers::kBall);
    b.mUserData = std::uint64_t(Surface::Ball);
    b.mGravityFactor = 0;
    b.mMaxAngularVelocity = 600; // rad/s: Jolt's default (47) is a slow roll for a 10 cm ball
    b.mLinearDamping = 0;
    b.mAngularDamping = 0.05f; // air slowly takes spin off a ball in flight
    b.mFriction = 0.6f, b.mRestitution = 0.4f;
    b.mMotionQuality = JPH::EMotionQuality::LinearCast; // shots never tunnel through a post
    b.mAllowSleeping = false;
    b.mAllowDynamicOrKinematic = true; // kinematic while a keeper holds it
    b.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
    b.mMassPropertiesOverride.mMass = 0.43f;
    ball_ = system_.GetBodyInterface().CreateAndAddBody(b, JPH::EActivation::Activate);
}

PhysicsWorld::~PhysicsWorld() = default;

float PhysicsWorld::stepTime(float seconds) const {
    const float a = std::min(accumulator_ + std::max(seconds, 0.0f), 4 * kStep);
    return std::floor(a / kStep) * kStep;
}

void PhysicsWorld::substep() {
    // Wind: quadratic drag on each cloth face against the gusting air (phases from the snapshot clock).
    const float t = clock_;
    const float gust = 0.8f + 0.25f * std::sin(0.9f * t) + 0.12f * std::sin(2.7f * t + 1.0f);
    const glm::vec3 air = glm::vec3(glm::angleAxis(0.3f * std::sin(0.37f * t), glm::vec3(0, 1, 0)) * wind_) * gust;
    // Ball impacts: the simulation stops its ball at the net surface, so a shot's momentum would never reach the
    // cloth; vertices within reach get the ball's velocity component pushing them away (falling off with distance).
    JPH::BodyInterface& bi = system_.GetBodyInterface();
    const JPH::Vec3 ballPos = bi.GetCenterOfMassPosition(ball_), ballVel = bi.GetLinearVelocity(ball_);
    constexpr float kReach = 30 * kMetresPerUnit;
    // Limbs: Jolt collides the cloth's vertices only, and a limb is thinner than the mesh is wide (12..24 units), so it
    // would slip through between them. Vertices within kSlip of a limb's surface take its velocity towards them.
    constexpr float kSlip = 6 * kMetresPerUnit;
    limbPush_.clear();
    for (std::size_t p = 0; p < players_.size(); ++p)
        if (playerShown_[p])
            for (std::size_t l = 0; l < players_[p].size(); ++l) {
                const LimbBody& b = players_[p][l];
                limbPush_.push_back({bi.GetCenterOfMassPosition(b.id), bi.GetRotation(b.id).RotateAxisY() * b.half, bi.GetLinearVelocity(b.id),
                                     bi.GetAngularVelocity(b.id), kLimbRadius[l] * kMetresPerUnit + kSlip});
            }
    for (const Cloth& c : cloths_) {
        const bool blow = c.wind > 0 && glm::dot(air, air) > 0;
        JPH::BodyLockWrite lock(system_.GetBodyLockInterface(), c.body);
        if (!lock.Succeeded()) continue;
        const JPH::AABox bounds = lock.GetBody().GetWorldSpaceBounds();
        const auto near = [&](const LimbPush& l) { return bounds.GetSqDistanceTo(l.centre) < JPH::Square(l.half.Length() + l.reach); };
        const bool limbs = std::ranges::any_of(limbPush_, near);
        if (!blow && !limbs && ballVel.LengthSq() < 1) continue;
        auto& v = static_cast<JPH::SoftBodyMotionProperties*>(lock.GetBody().GetMotionProperties())->GetVertices();
        const JPH::RMat44 local = lock.GetBody().GetCenterOfMassTransform().InversedRotationTranslation(); // a translation: cloth bodies never turn
        const JPH::Vec3 ball = JPH::Vec3(local * ballPos);
        if (limbs)
            for (const LimbPush& l : limbPush_) {
                if (!near(l)) continue;
                const JPH::Vec3 centre = JPH::Vec3(local * l.centre);
                for (JPH::SoftBodyVertex& x : v) {
                    const float along = l.half.LengthSq() > 0 ? std::clamp((x.mPosition - centre).Dot(l.half) / l.half.LengthSq(), -1.0f, 1.0f) : 0;
                    const JPH::Vec3 on = l.half * along, d = x.mPosition - centre - on; // nearest point of the axis, from it to the vertex
                    const float len = d.Length();
                    if (x.mInvMass == 0 || len >= l.reach || len < 1e-6f) continue;
                    const float push = (l.linear + l.angular.Cross(on) - x.mVelocity).Dot(d) / len;
                    if (push > 0) x.mVelocity += d * (push / len);
                }
            }
        if (ballVel.LengthSq() >= 1)
            for (JPH::SoftBodyVertex& x : v) {
                const JPH::Vec3 d = x.mPosition - ball;
                const float len = d.Length();
                if (x.mInvMass == 0 || len >= kReach || len < 1e-6f) continue;
                const JPH::Vec3 dir = d / len;
                const float push = (ballVel - x.mVelocity).Dot(dir);
                const float w = (1 - len / kReach) * (1 - len / kReach);
                if (push > 0) x.mVelocity += dir * (push * w * 0.6f);
            }
        if (!blow) continue;
        for (std::size_t f = 0; f + 2 < c.rest.tris.size(); f += 3) {
            JPH::SoftBodyVertex& a = v[c.rest.tris[f]];
            JPH::SoftBodyVertex& b = v[c.rest.tris[f + 1]];
            JPH::SoftBodyVertex& d = v[c.rest.tris[f + 2]];
            const JPH::Vec3 n = (b.mPosition - a.mPosition).Cross(d.mPosition - a.mPosition); // |n| = 2 * area
            const float len = n.Length();
            if (len < 1e-8f) continue;
            const JPH::Vec3 nh = n / len;
            const JPH::Vec3 rel = JPH::Vec3(air.x, air.y, air.z) - (a.mVelocity + b.mVelocity + d.mVelocity) / 3.0f;
            const float vn = rel.Dot(nh);
            const JPH::Vec3 dv = nh * (c.wind * 0.7f * 0.5f * len * vn * std::abs(vn) * kStep / 3.0f); // 0.7 = rho * Cd / 2
            a.mVelocity += dv * a.mInvMass, b.mVelocity += dv * b.mInvMass, d.mVelocity += dv * d.mInvMass;
        }
    }
    system_.Update(kStep, 1, temp_.get(), jobs_.get());
    carryFlags();
    clock_ += kStep;
}

void PhysicsWorld::carryFlags() {
    for (const Pole& p : poles_) {
        const glm::mat4 lean = flagPole(std::size_t(&p - poles_.data()));
        const Cloth& c = cloths_[p.cloth];
        JPH::BodyLockWrite lock(system_.GetBodyLockInterface(), c.body);
        if (!lock.Succeeded()) continue;
        const JPH::RMat44 inv = lock.GetBody().GetCenterOfMassTransform().InversedRotationTranslation();
        auto& v = static_cast<JPH::SoftBodyMotionProperties*>(lock.GetBody().GetMotionProperties())->GetVertices();
        for (std::size_t i = 0; i < v.size(); ++i)
            if (c.rest.pinned[i]) v[i].mPosition = v[i].mPreviousPosition = inv * presentation::toJolt(glm::vec3(lean * glm::vec4(c.rest.pos[i], 1)));
    }
}

glm::mat4 PhysicsWorld::flagPole(std::size_t flag) const {
    // About the foot exactly: the joint gives a few units under a hard knock, the drawn pole stays planted.
    const Pole& p = poles_[flag];
    return glm::translate(glm::mat4(1.0f), p.foot) * glm::mat4_cast(fromJolt(system_.GetBodyInterface().GetRotation(p.body))) * glm::translate(glm::mat4(1.0f), -p.foot);
}

void PhysicsWorld::step(float seconds) {
    accumulator_ = std::min(accumulator_ + std::max(seconds, 0.0f), 4 * kStep);
    bool ran = false;
    while (accumulator_ >= kStep) {
        substep();
        accumulator_ -= kStep;
        ran = true;
    }
    if (ran) readCloth();
}

void PhysicsWorld::reset(int settleSteps) {
    JPH::BodyInterface& bi = system_.GetBodyInterface();
    for (Cloth& c : cloths_) {
        JPH::BodyLockWrite lock(system_.GetBodyLockInterface(), c.body);
        if (!lock.Succeeded()) continue;
        const JPH::RMat44 inv = lock.GetBody().GetCenterOfMassTransform().InversedRotationTranslation();
        auto& v = static_cast<JPH::SoftBodyMotionProperties*>(lock.GetBody().GetMotionProperties())->GetVertices();
        for (std::size_t i = 0; i < v.size() && i < c.rest.pos.size(); ++i) {
            const JPH::Vec3 p = inv * presentation::toJolt(c.rest.pos[i]);
            v[i].mPosition = v[i].mPreviousPosition = p;
            v[i].mVelocity = JPH::Vec3::sZero();
        }
    }
    for (const Pole& p : poles_) { // upright and asleep: only a knock wakes it
        bi.SetPositionAndRotation(p.body, p.rest, JPH::Quat::sIdentity(), JPH::EActivation::DontActivate);
        bi.SetLinearAndAngularVelocity(p.body, JPH::Vec3::sZero(), JPH::Vec3::sZero());
        bi.DeactivateBody(p.body);
        p.spring->ResetWarmStart();
    }
    bi.SetLinearAndAngularVelocity(ball_, JPH::Vec3::sZero(), JPH::Vec3::sZero());
    bi.SetRotation(ball_, JPH::Quat::sIdentity(), JPH::EActivation::Activate);
    heldRel_ = glm::quat(1, 0, 0, 0), ballHeld_ = false, ballVel_ = JPH::Vec3::sZero();
    bi.SetMotionType(ball_, JPH::EMotionType::Dynamic, JPH::EActivation::Activate);
    for (const auto& limbs : players_)
        for (const LimbBody& l : limbs)
            if (!l.id.IsInvalid()) bi.SetLinearAndAngularVelocity(l.id, JPH::Vec3::sZero(), JPH::Vec3::sZero());
    accumulator_ = 0;
    for (int i = 0; i < settleSteps; ++i) {
        bi.SetLinearAndAngularVelocity(ball_, JPH::Vec3::sZero(), JPH::Vec3::sZero()); // nothing pushes the ball while settling
        substep();
    }
    clock_ -= float(settleSteps) * kStep; // the settle is not snapshot time
    bi.SetLinearAndAngularVelocity(ball_, JPH::Vec3::sZero(), JPH::Vec3::sZero());
    bi.SetRotation(ball_, JPH::Quat::sIdentity(), JPH::EActivation::Activate);
    readCloth();
}

void PhysicsWorld::readCloth() {
    for (Cloth& c : cloths_) {
        JPH::BodyLockRead lock(system_.GetBodyLockInterface(), c.body);
        if (!lock.Succeeded()) continue;
        const JPH::RMat44 com = lock.GetBody().GetCenterOfMassTransform();
        const auto& v = static_cast<const JPH::SoftBodyMotionProperties*>(lock.GetBody().GetMotionProperties())->GetVertices();
        c.pos.resize(v.size());
        for (std::size_t i = 0; i < v.size(); ++i) c.pos[i] = presentation::fromJolt(com * v[i].mPosition);
        c.normal.assign(v.size(), glm::vec3(0));
        for (std::size_t f = 0; f + 2 < c.rest.tris.size(); f += 3) {
            const std::uint32_t a = c.rest.tris[f], b = c.rest.tris[f + 1], d = c.rest.tris[f + 2];
            const glm::vec3 n = glm::cross(c.pos[b] - c.pos[a], c.pos[d] - c.pos[a]); // area weighted
            c.normal[a] += n, c.normal[b] += n, c.normal[d] += n;
        }
        for (glm::vec3& n : c.normal) n = glm::dot(n, n) > 0 ? glm::normalize(n) : glm::vec3(0, 1, 0);
    }
}

bool PhysicsWorld::castRay(glm::vec3 from, glm::vec3 to, Hit* hit) const {
    const JPH::RRayCast ray{presentation::toJolt(from), presentation::toJolt(to) - presentation::toJolt(from)};
    JPH::RayCastResult r;
    if (!system_.GetNarrowPhaseQuery().CastRay(ray, r)) return false;
    if (hit) {
        const JPH::Vec3 p = ray.GetPointOnRay(r.mFraction);
        hit->pos = presentation::fromJolt(p);
        hit->body = r.mBodyID;
        JPH::BodyLockRead lock(system_.GetBodyLockInterface(), r.mBodyID);
        if (lock.Succeeded()) {
            const JPH::Body& b = lock.GetBody();
            const JPH::Vec3 n = b.GetWorldSpaceSurfaceNormal(r.mSubShapeID2, p);
            hit->normal = {n.GetX(), n.GetY(), n.GetZ()};
            hit->surface = Surface(b.GetUserData());
        }
    }
    return true;
}

JPH::BodyID PhysicsWorld::addStatic(const JPH::Shape* shape, glm::vec3 pos, JPH::QuatArg rot, Surface surface) {
    JPH::BodyCreationSettings s(shape, presentation::toJolt(pos), rot, JPH::EMotionType::Static, layers::kStatic);
    s.mUserData = std::uint64_t(surface);
    return system_.GetBodyInterface().CreateAndAddBody(s, JPH::EActivation::DontActivate);
}

namespace {
struct ClothParams {
    float vertexMass, compliance, bendCompliance, slack, damping; // slack: rest length factor along the vertical
    Surface surface;
};
} // namespace

static std::size_t addClothBody(JPH::PhysicsSystem& sys, std::vector<PhysicsWorld::Cloth>& out, ClothMesh mesh, glm::vec3 origin, const ClothParams& p,
                                float wind, JPH::ObjectLayer layer) {
    JPH::Ref<JPH::SoftBodySharedSettings> s = new JPH::SoftBodySharedSettings;
    for (std::size_t i = 0; i < mesh.pos.size(); ++i) {
        const JPH::Vec3 q = presentation::toJolt(mesh.pos[i] - origin);
        s->mVertices.emplace_back(JPH::Float3(q.GetX(), q.GetY(), q.GetZ()), JPH::Float3(0, 0, 0), mesh.pinned[i] ? 0.0f : 1.0f / p.vertexMass);
    }
    for (std::size_t f = 0; f + 2 < mesh.tris.size(); f += 3) s->AddFace(JPH::SoftBodySharedSettings::Face(mesh.tris[f], mesh.tris[f + 1], mesh.tris[f + 2]));
    const JPH::SoftBodySharedSettings::VertexAttributes attr(p.compliance, p.compliance, p.bendCompliance);
    s->CreateConstraints(&attr, 1, JPH::SoftBodySharedSettings::EBendType::Distance);
    // A net hangs a little loose on its frame, but only downwards: slack across the goal or along the depth has nowhere
    // to go but into crumpled waves between the pinned edges.
    for (auto& e : s->mEdgeConstraints) {
        const JPH::Vec3 d = JPH::Vec3(s->mVertices[e.mVertex[1]].mPosition) - JPH::Vec3(s->mVertices[e.mVertex[0]].mPosition);
        const float up = d.LengthSq() > 0 ? d.Normalized().GetY() : 0;
        e.mRestLength *= 1 + (p.slack - 1) * up * up;
    }
    s->Optimize();
    JPH::SoftBodyCreationSettings cs(s, presentation::toJolt(origin), JPH::Quat::sIdentity(), layer);
    cs.mUserData = std::uint64_t(p.surface);
    cs.mUpdatePosition = false; // attached to the static frame
    cs.mAllowSleeping = false;  // wind keeps it moving
    cs.mFacesDoubleSided = true;
    cs.mNumIterations = 8;
    cs.mLinearDamping = p.damping;
    cs.mFriction = 0.5f;
    cs.mVertexRadius = 0.02f;
    PhysicsWorld::Cloth c;
    c.body = sys.GetBodyInterface().CreateAndAddSoftBody(cs, JPH::EActivation::Activate);
    c.rest = std::move(mesh);
    c.pos = c.rest.pos;
    c.normal.assign(c.pos.size(), glm::vec3(0, 1, 0));
    c.wind = wind;
    out.push_back(std::move(c));
    return out.size() - 1;
}

std::size_t PhysicsWorld::addGoal(const NetShape& s, const glm::mat4& xf) {
    const JPH::Quat rot = toJolt(glm::quat_cast(glm::mat3(xf)));
    auto at = [&](glm::vec3 p) { return glm::vec3(xf * glm::vec4(p, 1)); };
    // net.pc's posts are 1/16 of the model's goal height deep, in front of the net line (z < 0).
    const float r = s.height / 32;
    for (float sx : {-1.0f, 1.0f})
        addStatic(new JPH::CylinderShape(s.height / 2 * kMetresPerUnit, r * kMetresPerUnit), at({sx * (s.halfWidth - r), s.height / 2, -r}), rot, Surface::Post);
    addStatic(new JPH::CylinderShape(s.halfWidth * kMetresPerUnit, r * kMetresPerUnit), at({0, s.height - r, -r}),
              rot * JPH::Quat::sRotation(JPH::Vec3::sAxisZ(), 0.5f * JPH::JPH_PI), Surface::Crossbar);
    ClothMesh m = goalNetMesh(s);
    for (glm::vec3& p : m.pos) p = at(p);
    return addClothBody(system_, cloths_, std::move(m), glm::vec3(xf[3]), {0.006f, 1e-2f, 0.05f, 1.03f, 0.4f, Surface::Net}, 0.3f, layers::kMoving);
}

std::size_t PhysicsWorld::addCornerFlag(const FlagShape& s, glm::vec3 base) {
    // A plastic pole on a sprung foot: free to lean 70 degrees any way, a swing motor holding it upright at 3 Hz with
    // damping 0.5 (set as 6 Hz / 1.0: Jolt tunes the motor to the capsule's inertia about its centre, a quarter of
    // that about the foot), so a knock swings it over and it is back at rest within a second. Weightless in the
    // world's gravity (the spring's rest is exactly upright) and asleep until something touches it.
    const glm::vec3 foot = base + glm::vec3(s.poleX, 0, 0);
    JPH::BodyCreationSettings b(new JPH::CapsuleShape((s.poleHeight / 2 - s.poleRadius) * kMetresPerUnit, s.poleRadius * kMetresPerUnit),
                                presentation::toJolt(foot + glm::vec3(0, s.poleHeight / 2, 0)), JPH::Quat::sIdentity(), JPH::EMotionType::Dynamic, layers::kFlag);
    b.mUserData = std::uint64_t(Surface::FlagPole);
    b.mGravityFactor = 0;
    b.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
    b.mMassPropertiesOverride.mMass = 0.3f;
    JPH::Body* pole = system_.GetBodyInterface().CreateBody(b);
    system_.GetBodyInterface().AddBody(pole->GetID(), JPH::EActivation::DontActivate);
    JPH::SwingTwistConstraintSettings j;
    j.mPosition1 = j.mPosition2 = presentation::toJolt(foot);
    j.mTwistAxis1 = j.mTwistAxis2 = JPH::Vec3::sAxisY();
    j.mPlaneAxis1 = j.mPlaneAxis2 = JPH::Vec3::sAxisX();
    j.mNormalHalfConeAngle = j.mPlaneHalfConeAngle = 1.2f;
    j.mSwingMotorSettings = JPH::MotorSettings(6.0f, 1.0f);
    j.mNumVelocityStepsOverride = 20, j.mNumPositionStepsOverride = 10; // a limb pushing the pole must not drag its foot along
    JPH::Ref<JPH::SwingTwistConstraint> spring = static_cast<JPH::SwingTwistConstraint*>(j.Create(JPH::Body::sFixedToWorld, *pole));
    spring->SetSwingMotorState(JPH::EMotorState::Position);
    spring->SetTargetOrientationCS(JPH::Quat::sIdentity());
    system_.AddConstraint(spring);
    ClothMesh m = flagMesh(s);
    for (glm::vec3& p : m.pos) p += base;
    const std::size_t cloth = addClothBody(system_, cloths_, std::move(m), base, {0.003f, 1e-6f, 2e-3f, 1.0f, 0.2f, Surface::Flag}, 1.0f, layers::kFlag);
    poles_.push_back({pole->GetID(), spring, pole->GetCenterOfMassPosition(), foot, cloth});
    return cloth;
}

void PhysicsWorld::trackBall(glm::vec3 centre, bool held, float keeperYaw, float dt, bool snap) {
    JPH::BodyInterface& bi = system_.GetBodyInterface();
    const JPH::Vec3 target = presentation::toJolt(centre);
    const JPH::Quat rot = bi.GetRotation(ball_);
    if (held != ballHeld_) {
        // The catch fixes the orientation in the keeper's frame; the release hands the ball back to the dynamics.
        if (held) heldRel_ = glm::inverse(yawQuat(keeperYaw)) * fromJolt(rot);
        bi.SetMotionType(ball_, held ? JPH::EMotionType::Kinematic : JPH::EMotionType::Dynamic, JPH::EActivation::Activate);
        bi.SetLinearAndAngularVelocity(ball_, JPH::Vec3::sZero(), JPH::Vec3::sZero());
        ballVel_ = JPH::Vec3::sZero();
        ballHeld_ = held;
    }
    const JPH::Quat want = held ? toJolt(glm::normalize(yawQuat(keeperYaw) * heldRel_)) : rot;
    if (snap || (bi.GetCenterOfMassPosition(ball_) - target).Length() > 200 * kMetresPerUnit || dt <= 0) {
        if (snap || dt > 0) {
            bi.SetPositionAndRotation(ball_, target, want, JPH::EActivation::Activate);
            bi.SetLinearVelocity(ball_, JPH::Vec3::sZero());
            ballVel_ = JPH::Vec3::sZero();
            if (held) bi.SetAngularVelocity(ball_, JPH::Vec3::sZero());
        }
        return;
    }
    if (held) return bi.MoveKinematic(ball_, target, want, dt);
    const JPH::Vec3 v = (target - bi.GetCenterOfMassPosition(ball_)) / dt;
    bi.SetLinearVelocity(ball_, v);
    // A strike in the air (a keeper's goal kick, punt or throw, a volley, a header) starts it moving or turns it
    // sharply; speed changes alone are frame-timing noise. Such a ball would otherwise keep the spin it had (none
    // out of a keeper's hands), so it gets a forward roll in its direction, at most the ~8 rev/s of a real kick: the
    // no-slip rate v / r of a punt (40 rev/s, sampled from a jittery per-frame velocity) strobes at 60 Hz.
    const JPH::Vec3 dv = v - ballVel_ - system_.GetGravity() * dt;
    const float speed = v.Length(), was = ballVel_.Length();
    const bool struck = speed >= 1 && dv.Length() > 3 && (was < 1 || v.Dot(ballVel_) < 0.94f * speed * was); // turned > 20 degrees
    ballVel_ = v;
    // On the ground the turf grips the ball: roll without slipping (w = up x v / r). In the air it keeps its spin.
    const JPH::Vec3 roll = JPH::Vec3(v.GetZ(), 0, -v.GetX()) / (kBallRadius * kMetresPerUnit);
    constexpr float kStrikeSpin = 50; // rad/s
    if (centre.y <= kBallRadius + 1.5f) bi.SetAngularVelocity(ball_, roll);
    else if (struck) bi.SetAngularVelocity(ball_, roll.Length() > kStrikeSpin ? roll.Normalized() * kStrikeSpin : roll);
}

glm::quat PhysicsWorld::ballRotation() const { return fromJolt(system_.GetBodyInterface().GetRotation(ball_)); }

glm::vec3 PhysicsWorld::ballAngularVelocity() const {
    const JPH::Vec3 w = system_.GetBodyInterface().GetAngularVelocity(ball_);
    return {w.GetX(), w.GetY(), w.GetZ()};
}

void PhysicsWorld::trackPlayer(std::size_t slot, const PlayerPose* pose, float dt, bool snap) {
    JPH::BodyInterface& bi = system_.GetBodyInterface();
    auto& ids = players_[slot];
    const bool shown = std::exchange(playerShown_[slot], pose != nullptr);
    if (!pose) {
        if (shown)
            for (const LimbBody& l : ids) {
                bi.SetPosition(l.id, presentation::toJolt({0, kParkY, 0}), JPH::EActivation::Activate);
                bi.SetLinearAndAngularVelocity(l.id, JPH::Vec3::sZero(), JPH::Vec3::sZero());
            }
        return;
    }
    const auto centre = [&](Limb l) { return presentation::toJolt(((*pose)[std::size_t(l)].a + (*pose)[std::size_t(l)].b) * 0.5f); };
    const bool jump = snap || !shown || (bi.GetPosition(ids[std::size_t(Limb::Hips)].id) - centre(Limb::Hips)).Length() > 100 * kMetresPerUnit;
    for (std::size_t l = 0; l < ids.size(); ++l) {
        const JPH::Vec3 axis = presentation::toJolt((*pose)[l].b - (*pose)[l].a), at = centre(Limb(l));
        const float len = axis.Length();
        JPH::BodyID& id = ids[l].id;
        if (!shown) { // showing up: the capsule takes this player's limb length (body scale, the referee's build)
            ids[l].half = std::max(0.5f * len, 1e-3f);
            const JPH::RefConst<JPH::Shape> shape = new JPH::CapsuleShape(ids[l].half, kLimbRadius[l] * kMetresPerUnit);
            if (id.IsInvalid()) {
                JPH::BodyCreationSettings s(shape, at, JPH::Quat::sIdentity(), JPH::EMotionType::Kinematic, Limb(l) >= Limb::LThigh ? layers::kLegs : layers::kMoving);
                s.mUserData = std::uint64_t(Surface::Player);
                s.mAllowSleeping = false;
                id = bi.CreateAndAddBody(s, JPH::EActivation::Activate);
            } else bi.SetShape(id, shape, false, JPH::EActivation::Activate);
        }
        // The capsule's axis turns onto the limb by the shortest arc from where it points: no spin about itself, no
        // flip at any pose (a kinematic body's contacts drag cloth and ball along its surface velocity).
        const JPH::Quat was = bi.GetRotation(id);
        const JPH::Quat rot = len > 1e-6f ? (JPH::Quat::sFromTo(was.RotateAxisY(), axis / len) * was).Normalized() : was;
        if (jump) {
            bi.SetPositionAndRotation(id, at, rot, JPH::EActivation::Activate);
            bi.SetLinearAndAngularVelocity(id, JPH::Vec3::sZero(), JPH::Vec3::sZero());
        } else if (dt > 0) bi.MoveKinematic(id, at, rot, dt);
    }
}

} // namespace f99::presentation
