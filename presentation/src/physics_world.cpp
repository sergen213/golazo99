// SPDX-License-Identifier: GPL-3.0-or-later
#include "physics_world.hpp"

#include "f99/physics/jolt.hpp"

#include <Jolt/Geometry/ClosestPoint.h>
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
#include <utility>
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

bool moves(JPH::ObjectLayer l) { return l == layers::kMoving || l == layers::kBall || l == layers::kLegs || l == layers::kFlag || l == layers::kNet; }

class ObjectVsBroadPhase final : public JPH::ObjectVsBroadPhaseLayerFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer o, JPH::BroadPhaseLayer b) const override { return moves(o) || b == bp::kMoving; }
};

class ObjectPairs final : public JPH::ObjectLayerPairFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override {
        const auto skips = [](JPH::ObjectLayer l, JPH::ObjectLayer o) {
            return (l == layers::kBall && (o == layers::kGround || o == layers::kLegs || o == layers::kNet)) ||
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
    for (const Cloth& c : cloths_) {
        if (c.wind <= 0) continue;
        JPH::BodyLockWrite lock(system_.GetBodyLockInterface(), c.body);
        if (!lock.Succeeded()) continue;
        auto& v = static_cast<JPH::SoftBodyMotionProperties*>(lock.GetBody().GetMotionProperties())->GetVertices();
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
    pushCloth();
    carryFlags();
    clock_ += kStep;
}

void PhysicsWorld::pushCloth() {
    // Jolt collides a cloth's vertices only, and they are 12..24 units apart: the ball and every limb would slip
    // through between them. So after the step each is a sphere (a limb a row of them) swept along its substep path
    // that moves the faces it touches out of its way. Deep in a pocket the stretched edges would pull such a face
    // back through the sphere within one step, so a net's corners that carry it are held in place through the next
    // step (no inverse mass), and a face that was held follows a sphere that backs off until it is at its rest place
    // again. So the net rides ahead of whatever flies or falls into it, however fast and deep, and comes back with it.
    // The ball's sphere is on the simulation's path, whatever the ball's body meets on its way.
    JPH::BodyInterface& bi = system_.GetBodyInterface();
    constexpr float kNear = 150 * kMetresPerUnit; // a player this far from a cloth's bounds cannot reach it
    constexpr float kGive = 70 * kMetresPerUnit;  // further than this from its rest place a face lets go of a limb: the body passes
    constexpr float kBallGive = 160 * kMetresPerUnit; // ... of the ball: the simulation's sprung net lets a hard shot 60 units past the drawn one
    constexpr float kFace = 36 * kMetresPerUnit;  // longer than any cloth edge plus the largest sphere's radius
    constexpr float kStick = 10 * kMetresPerUnit; // a held face follows a sphere backing off up to this far in a substep (15 m/s)
    pushers_.clear(), pushEnd_.clear();
    const auto add = [&](JPH::Vec3Arg at, JPH::Vec3Arg velocity, float radius, float give) { pushers_.push_back({at - velocity * kStep, at, velocity, radius, give}); };
    pushBall_ += pushVel_ * kStep;
    // Where it was a substep ago, bit for bit (a point on a net's rest surface is on one side of it both times), also
    // over a reset or a snap: a cut or a replay stepping a tick either way moves the ball like any other tick.
    const JPH::Vec3 ballWas = std::exchange(pushWas_, pushBall_);
    add(pushBall_, pushVel_, kBallRadius * kMetresPerUnit, kBallGive);
    pushEnd_.push_back(pushers_.size());
    for (std::size_t p = 0; p < players_.size(); ++p) {
        if (!playerShown_[p]) continue;
        const JPH::Vec3 hips = bi.GetCenterOfMassPosition(players_[p][std::size_t(Limb::Hips)].id);
        if (std::ranges::none_of(cloths_, [&](const Cloth& c) { return bi.GetTransformedShape(c.body).GetWorldSpaceBounds().GetSqDistanceTo(hips) < kNear * kNear; })) continue;
        for (std::size_t l = 0; l < players_[p].size(); ++l) {
            const LimbBody& b = players_[p][l];
            const float radius = kLimbRadius[l] * kMetresPerUnit;
            const JPH::Vec3 centre = bi.GetCenterOfMassPosition(b.id), half = bi.GetRotation(b.id).RotateAxisY() * b.half;
            const JPH::Vec3 linear = bi.GetLinearVelocity(b.id), angular = bi.GetAngularVelocity(b.id);
            const int n = int(std::ceil(2 * b.half / radius)); // spheres a radius apart along the axis
            for (int i = 0; i <= n; ++i) {
                const JPH::Vec3 on = half * (2 * float(i) / float(n) - 1);
                add(centre + on, linear + angular.Cross(on), radius, kGive);
            }
        }
        pushEnd_.push_back(pushers_.size());
    }
    for (Cloth& c : cloths_) {
        JPH::BodyLockWrite lock(system_.GetBodyLockInterface(), c.body);
        if (!lock.Succeeded()) continue;
        const JPH::AABox bounds = lock.GetBody().GetWorldSpaceBounds();
        const JPH::Vec3 origin = JPH::Vec3(lock.GetBody().GetCenterOfMassPosition()); // cloth bodies never turn
        auto& v = static_cast<JPH::SoftBodyMotionProperties*>(lock.GetBody().GetMotionProperties())->GetVertices();
        if (c.holding)
            for (std::size_t i = 0; i < v.size(); ++i)
                if (c.held[i] > 0) v[i].mInvMass = c.held[i];
        pushHeld_.assign(v.size(), 0);
        const bool net = lock.GetBody().GetObjectLayer() == layers::kNet; // a flag is too light to pull back through anything: it just takes the push
        bool pushed = false;
        const auto push = [&](const Pusher& p) {
            const int steps = std::clamp(int(std::ceil((p.to - p.from).Length() / (0.5f * p.radius))), 1, 16); // never over the cloth in one go
            for (int s = 1; s <= steps; ++s) {
                const JPH::Vec3 centre = p.from + (p.to - p.from) * (float(s) / float(steps)) - origin;
                for (const std::size_t f : pushFaces_) {
                    const std::uint32_t index[3] = {c.rest.tris[f], c.rest.tris[f + 1], c.rest.tris[f + 2]};
                    const JPH::Vec3 a = v[index[0]].mPosition - centre, b = v[index[1]].mPosition - centre, d = v[index[2]].mPosition - centre;
                    if (a.LengthSq() > JPH::Square(p.radius + kFace)) continue;
                    std::uint32_t set;
                    const JPH::Vec3 nearest = JPH::ClosestPoint::GetClosestPointOnTriangle(a, b, d, set);
                    const float distance = nearest.Length();
                    if (distance < 1e-6f) continue;
                    const JPH::Vec3 out = nearest / distance;
                    // Not touched: only a face held last step and not yet back at its rest place, brought to the sphere again.
                    if (distance >= p.radius && (!c.holding || (c.held[index[0]] == 0 && c.held[index[1]] == 0 && c.held[index[2]] == 0) || distance >= p.radius + kStick ||
                                                 (presentation::toJolt(c.rest.pos[index[0]]) - origin - v[index[0]].mPosition).LengthSq() < JPH::Square(3 * kMetresPerUnit)))
                        continue;
                    float w[3];
                    JPH::ClosestPoint::GetBaryCentricCoordinates(a - nearest, b - nearest, d - nearest, w[0], w[1], w[2]);
                    float free = 0; // of the face's hold on the point, the part its unpinned corners have
                    for (int k = 0; k < 3; ++k) free += v[index[k]].mInvMass > 0 ? w[k] * w[k] : 0;
                    if (free < 1e-6f) continue;
                    JPH::Vec3 moved[3];
                    bool held = true;
                    float nearer = 0; // squared distance from their rest places the corners lose by the move
                    for (int k = 0; k < 3; ++k) {
                        const JPH::Vec3 rest = presentation::toJolt(c.rest.pos[index[k]]) - origin;
                        moved[k] = v[index[k]].mPosition + out * ((p.radius - distance) * w[k] / free);
                        held = held && (moved[k] - rest).LengthSq() < p.give * p.give;
                        if (v[index[k]].mInvMass > 0) nearer += (v[index[k]].mPosition - rest).LengthSq() - (moved[k] - rest).LengthSq();
                    }
                    // A face follows a sphere only back towards its rest place: one that moves along the net or drops
                    // outside it leaves the face behind, and the faces it touches next carry the pocket on.
                    if (!held || (distance >= p.radius && nearer <= 0)) continue;
                    pushed = true;
                    for (int k = 0; k < 3; ++k) {
                        JPH::SoftBodyVertex& x = v[index[k]];
                        if (x.mInvMass == 0 || w[k] <= 0) continue;
                        x.mPosition = moved[k];
                        if (net) x.mVelocity = JPH::Vec3::sZero(), pushHeld_[index[k]] = 1;
                        else if (const float speed = (p.velocity - x.mVelocity).Dot(out); speed > 0) x.mVelocity += out * (speed * std::min(w[k] / free, 1.0f));
                    }
                }
            }
        };
        // A ball that went out through a net's rest surface is in a pocket: the simulation's sprung net lets a shot a
        // metre through and brings it back. Faces pushed by the ball's own sphere make a spike with the ball at its
        // tip, and a ball that then drops outside the net takes them down with it like a sock. So there the net bulges
        // as a whole instead: every vertex is at least a smooth bump's height beyond its rest place, the bump being as
        // high as the ball's far side, a little wider than high (the cloth stretches by less than half) and centred
        // where the ball is nearest the surface, so it moves along the net with the ball and shrinks as the ball comes
        // back. A ball that came in through the net (a shot against its outside) only pushes it, and is in no pocket
        // when it leaves again; one that goes around the frame (over the bar, wide) never is.
        bool pocket = false;
        if (const Pusher& ball = pushers_.front(); !net || bounds.GetSqDistanceTo(ball.to) > JPH::Square(kBallGive + kFace)) c.pierced = c.dented = false;
        else {
            JPH::Vec3 within = JPH::Vec3::sZero(); // inside the goal: the middle of the net at half its height
            for (const glm::vec3& p : c.rest.pos) within += presentation::toJolt(p);
            within /= float(c.rest.pos.size());
            within.SetY(0.5f * within.GetY());
            within -= origin;
            const JPH::Vec3 from = ballWas - origin, to = ball.to - origin;
            JPH::Vec3 nearest = JPH::Vec3::sZero(); // from the ball to the rest surface
            float least = FLT_MAX;
            bool through = false, beyond = false; // the substep's path crosses the rest surface; the surface is between the goal's inside and the ball
            for (std::size_t f = 0; f + 2 < c.rest.tris.size(); f += 3) {
                JPH::Vec3 t[3];
                for (std::size_t k = 0; k < 3; ++k) t[k] = presentation::toJolt(c.rest.pos[c.rest.tris[f + k]]) - origin;
                const JPH::Vec3 n = (t[1] - t[0]).Cross(t[2] - t[0]);
                const float b = n.Dot(to - t[0]);
                const auto crossed = [&](JPH::Vec3Arg start) { // the path from `start` to the ball goes through the face
                    const float a = n.Dot(start - t[0]);
                    if ((a >= 0) == (b >= 0)) return false;
                    const JPH::Vec3 x = start + (to - start) * (a / (a - b)); // where it meets the face's plane
                    float u, w, z;
                    JPH::ClosestPoint::GetBaryCentricCoordinates(t[0] - x, t[1] - x, t[2] - x, u, w, z);
                    return std::min({u, w, z}) > -0.02f; // an edge between two faces counts for either
                };
                through = through || crossed(from);
                beyond = beyond || crossed(within);
                std::uint32_t set;
                const JPH::Vec3 q = JPH::ClosestPoint::GetClosestPointOnTriangle(t[0] - to, t[1] - to, t[2] - to, set);
                if (q.LengthSq() < least) least = q.LengthSq(), nearest = q;
            }
            if ((to - from).LengthSq() > JPH::Square(120 * kMetresPerUnit)) c.pierced = c.dented = false; // put there: how it got there is not known
            else if (through) {
                if (c.pierced) c.pierced = false;     // back out of the pocket
                else if (c.dented) c.dented = false;  // the one from outside leaves
                else (beyond ? c.pierced : c.dented) = true;
            }
            if (beyond) c.dented = false; // whatever was missed: a pocket is beyond the net, a ball that came in is not
            else c.pierced = false;
            const float depth = nearest.Length();
            pocket = c.pierced && depth > 1e-4f && depth < ball.give;
            if (pocket) {
                const JPH::Vec3 foot = to + nearest;
                const float clear = ball.radius + 2 * kMetresPerUnit, top = ball.radius + 12 * kMetresPerUnit;
                JPH::Vec3 lift = -nearest * ((depth + clear) / depth); // the bump's top: past the ball's far side
                // A panel around a corner from the foot (the side net, for a ball in the back net beside it) goes with
                // the bump in its own plane, through a ball that stands across that plane: the bump leans until every
                // panel at the foot is clear of the ball.
                for (std::size_t f = 0; f + 2 < c.rest.tris.size(); f += 3) {
                    JPH::Vec3 t[3];
                    for (std::size_t k = 0; k < 3; ++k) t[k] = presentation::toJolt(c.rest.pos[c.rest.tris[f + k]]) - origin;
                    if (std::min({(t[0] - foot).LengthSq(), (t[1] - foot).LengthSq(), (t[2] - foot).LengthSq()}) > top * top) continue;
                    JPH::Vec3 n = (t[1] - t[0]).Cross(t[2] - t[0]).NormalizedOr(JPH::Vec3::sZero());
                    if (n.Dot(t[0] - within) < 0) n = -n; // out of the goal
                    if (n.Dot(lift) > 0.9f * lift.Length()) continue; // the foot's own panel
                    if (const float need = n.Dot(to - t[0] - lift) + clear; need > 0) lift += n * need;
                }
                // Flat over the ball and a cell of the net around it (the faces between the vertices are flat), then down
                // over a width of 1.25 heights; by the distance from the foot, so a panel around a corner from it is not
                // carried along its whole length.
                const float height = lift.Length(), wide = std::max(40 * kMetresPerUnit, 1.25f * height);
                const JPH::Vec3 out = lift / height;
                for (std::size_t i = 0; i < v.size(); ++i) {
                    if (v[i].mInvMass == 0) continue; // on the frame
                    const JPH::Vec3 rest = presentation::toJolt(c.rest.pos[i]) - origin;
                    const float across = std::max((rest - foot).Length() - top, 0.0f);
                    if (across >= wide) continue;
                    const float lack = height * 0.5f * (1 + std::cos(JPH::JPH_PI * across / wide)) - (v[i].mPosition - rest).Dot(out);
                    if (lack <= 0) continue;
                    v[i].mPosition += out * lack, v[i].mVelocity = JPH::Vec3::sZero(), pushHeld_[i] = 1, pushed = true;
                }
            }
        }
        for (std::size_t g = pocket ? 1 : 0, first = pocket ? pushEnd_[0] : 0; g < pushEnd_.size(); first = pushEnd_[g++]) { // the pocket is the ball's push
            JPH::AABox reach;
            for (std::size_t i = first; i < pushEnd_[g]; ++i) reach.Encapsulate(pushers_[i].from), reach.Encapsulate(pushers_[i].to);
            reach.ExpandBy(JPH::Vec3::sReplicate(kFace));
            if (!bounds.Overlaps(reach)) continue;
            reach.Translate(-origin);
            pushFaces_.clear(); // the faces with their first corner in the group's reach: few or none for most groups
            for (std::size_t f = 0; f + 2 < c.rest.tris.size(); f += 3)
                if (reach.Contains(v[c.rest.tris[f]].mPosition)) pushFaces_.push_back(f);
            if (!pushFaces_.empty()) std::for_each(pushers_.begin() + std::ptrdiff_t(first), pushers_.begin() + std::ptrdiff_t(pushEnd_[g]), push);
        }
        if (c.holding || pushed) {
            c.holding = pushed;
            for (std::size_t i = 0; i < v.size(); ++i) c.held[i] = pushHeld_[i] ? std::exchange(v[i].mInvMass, 0.0f) : 0.0f;
        }
        // A net that was pushed swings for seconds on its own damping; for two seconds after the last push it gets five
        // times as much.
        if (c.stirred = pushed ? 2.0f : std::max(c.stirred - kStep, 0.0f); pushed || c.stirred > 0 || lock.GetBody().GetMotionProperties()->GetLinearDamping() != c.damping)
            lock.GetBody().GetMotionProperties()->SetLinearDamping(c.stirred > 0 ? 5 * c.damping : c.damping);
    }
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

bool PhysicsWorld::shaking(JPH::BodyID body) const {
    const JPH::BodyInterface& bi = system_.GetBodyInterfaceNoLock();
    if (Surface(bi.GetUserData(body)) != Surface::Net) return bi.IsActive(body);
    return std::ranges::any_of(cloths_, [&](const Cloth& c) { return c.body == body && c.stirred > 0; });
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
            if (c.held[i] > 0) v[i].mInvMass = std::exchange(c.held[i], 0.0f);
        }
        lock.GetBody().GetMotionProperties()->SetLinearDamping(c.damping);
        c.holding = false, c.stirred = 0; // not the ball's side of a net: a cut does not move the ball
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
    pushBall_ = bi.GetCenterOfMassPosition(ball_), pushVel_ = JPH::Vec3::sZero();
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
    c.damping = p.damping;
    c.held.assign(c.pos.size(), 0.0f);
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
    return addClothBody(system_, cloths_, std::move(m), glm::vec3(xf[3]), {0.006f, 1e-2f, 0.05f, 1.03f, 0.4f, Surface::Net}, 0.3f, layers::kNet);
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

void PhysicsWorld::trackBall(glm::vec3 centre, bool held, float keeperYaw, float dt, bool snap, const glm::vec3* spin) {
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
            pushBall_ = target, pushVel_ = JPH::Vec3::sZero();
            if (held) bi.SetAngularVelocity(ball_, JPH::Vec3::sZero());
        }
        return;
    }
    pushVel_ = (target - pushBall_) / dt;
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
    constexpr float kStrikeSpin = 50; // rad/s
    const bool grounded = centre.y <= kBallRadius + 1.5f;
    if (spin) { // the simulation's own: roll, skid, backspin, curl, what a post left of it
        const JPH::Vec3 w(spin->x, spin->y, spin->z);
        return bi.SetAngularVelocity(ball_, !grounded && w.Length() > kStrikeSpin ? w.Normalized() * kStrikeSpin : w);
    }
    // On the ground the turf grips the ball: roll without slipping (w = up x v / r). In the air it keeps its spin.
    const JPH::Vec3 roll = JPH::Vec3(v.GetZ(), 0, -v.GetX()) / (kBallRadius * kMetresPerUnit);
    if (grounded) bi.SetAngularVelocity(ball_, roll);
    else if (struck) bi.SetAngularVelocity(ball_, roll.Length() > kStrikeSpin ? roll.Normalized() * kStrikeSpin : roll);
}

glm::quat PhysicsWorld::ballRotation() const {
    const glm::quat rotation = fromJolt(system_.GetBodyInterface().GetRotation(ball_));
    if (ballHeld_ || accumulator_ <= 0) return rotation;
    // Render the fractional step without changing the ball or advancing contacts.
    const glm::vec3 spin = ballAngularVelocity();
    const float speed = glm::length(spin);
    return speed > 1e-5f ? glm::angleAxis(speed * accumulator_, spin / speed) * rotation : rotation;
}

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
