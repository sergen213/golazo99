// Jolt Physics gameplay ball contacts (Options::ballPhysics == Jolt). See ball_jolt.hpp, docs/PHYSICS.md.
//
// Determinism: netplay lockstep, replays and the forecast ring the AI reads ahead all need one trajectory step to
// depend on BallState/World alone. So no PhysicsSystem (warm starting, contact caches, sleeping and job threads
// would carry hidden state between steps): every contact is a stateless Jolt shape cast of the ball sphere against
// immutable static shapes built once per goal-frame geometry, and the response is integer 16.16 arithmetic. Jolt
// is built CROSS_PLATFORM_DETERMINISTIC and this file without FP contraction, so the casts are bit-equal everywhere.
#include <Jolt/Jolt.h>

#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/CollisionDispatch.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>

#include "ball_jolt.hpp"

#include "f99/physics/jolt.hpp"

#include <cmath>
#include <memory>
#include <mutex>
#include <vector>

namespace f99::sim {

namespace {

constexpr float kM = 2.44f / 152.0f; // metres per game unit (152-unit crossbar = 2.44 m), Jolt's tolerances are metric
constexpr Fixed sh(std::int32_t v) { return static_cast<Fixed>(static_cast<std::uint32_t>(v) << 16); }

// Goal-frame geometry the shapes depend on (pitch 0x65F340..0x65F37C, ball radius 0x6691D4).
struct Key {
    std::int32_t hl, hw, ghw, gh, post2, bar2, r;
    friend bool operator==(const Key&, const Key&) = default;
};

struct Shapes {
    Key key;
    JPH::RefConst<JPH::Shape> ball, ground, frame, stadium, side, end;
};

JPH::Vec3 units(float x, float y, float z) { return JPH::Vec3(x, y, z) * kM; }

// Slanted stand wall 0x41DF38: inner face through (p0, ground level), tilted back by 20 degrees (normal
// (0, 0x578d, 0xf0a3) / 0x10000 = (0, sin 20, cos 20)), tall enough for a ball whose bottom is below y = 100 (the
// exe ignores steps entirely above 100). `face` = the box's local face normal that turns into the inner face.
void addStand(JPH::StaticCompoundShapeSettings& s, float length, JPH::Vec3 face, JPH::Vec3 axis, float angle, JPH::Vec3 p0, int r) {
    const float ht = 50.0f, hh = float(100 + 2 * r) / std::cos(angle) * 0.5f;
    const JPH::Quat rot = JPH::Quat::sRotation(axis, angle);
    const JPH::Vec3 half = face.GetX() != 0.0f ? units(ht, hh, length) : units(length, hh, ht);
    const JPH::Vec3 n = rot * face, u = rot * JPH::Vec3::sAxisY();
    s.AddShape(p0 + u * (hh * kM) - n * (ht * kM), rot, new JPH::BoxShape(half));
}

std::unique_ptr<Shapes> build(const Key& k) {
    physics::ensureJolt();
    auto out = std::make_unique<Shapes>();
    out->key = k;
    const float r = float(k.r), post = float(k.post2), bar = float(k.bar2);
    out->ball = new JPH::SphereShape(r * kM);
    out->ground = new JPH::BoxShape(units(10000, 100, 10000)); // top face at y = 0 (offset applied in the cast)

    { // posts (x = +-(post2 + ghw), z = +-(hl - post2), up to the crossbar's top) and crossbars (centre y = bar2 + gh)
        JPH::StaticCompoundShapeSettings s;
        const float px = float(k.post2 + k.ghw), pz = float(k.hl - k.post2), postHalf = float(k.gh + 2 * k.bar2) * 0.5f;
        JPH::Ref<JPH::Shape> postShape = new JPH::CylinderShape(postHalf * kM, post * kM, post * 0.5f * kM);
        JPH::Ref<JPH::Shape> barShape = new JPH::CylinderShape(px * kM, bar * kM, bar * 0.5f * kM);
        postShape->SetUserData(std::uint64_t(JoltSurface::Post));
        barShape->SetUserData(std::uint64_t(JoltSurface::Bar));
        const JPH::Quat barRot = JPH::Quat::sRotation(JPH::Vec3::sAxisZ(), JPH::JPH_PI * 0.5f); // cylinder axis y -> x
        for (float sz : {-1.0f, 1.0f}) {
            for (float sx : {-1.0f, 1.0f}) s.AddShape(units(sx * px, postHalf, sz * pz), JPH::Quat::sIdentity(), postShape);
            s.AddShape(units(0, float(k.gh + k.bar2), sz * pz), barRot, barShape);
        }
        out->frame = s.Create().Get();
    }
    { // stand walls at |z| = 3220, |x| = 2400 (0x41DF38); the exe tests the ball centre, the face sits a radius out
        JPH::StaticCompoundShapeSettings s;
        const float zw = 3220.0f + r, xw = 2400.0f + r, a = std::asin(float(0x578d) / 65536.0f);
        addStand(s, xw + 200, JPH::Vec3(0, 0, -1), JPH::Vec3::sAxisX(), a, units(0, 0, zw), k.r);
        addStand(s, xw + 200, JPH::Vec3(0, 0, 1), JPH::Vec3::sAxisX(), -a, units(0, 0, -zw), k.r);
        addStand(s, zw + 200, JPH::Vec3(-1, 0, 0), JPH::Vec3::sAxisZ(), -a, units(xw, 0, 0), k.r);
        addStand(s, zw + 200, JPH::Vec3(1, 0, 0), JPH::Vec3::sAxisZ(), a, units(-xw, 0, 0), k.r);
        out->stadium = s.Create().Get();
    }
    // Fun-mode walls (Ball_collideStep 0x48407C kinds 3/4): the exe stops the centre at hw - r - 1 / hl - r - 1, so
    // the faces are at hw - 1 / hl - 1; the end walls leave the goal mouth open (|x| <= post centre, under the bar).
    constexpr float kT = 50.0f, kH = 1000.0f;
    {
        JPH::StaticCompoundShapeSettings s;
        JPH::Ref<JPH::Shape> wall = new JPH::BoxShape(units(kT, kH, float(k.hl) + 400));
        for (float sx : {-1.0f, 1.0f}) s.AddShape(units(sx * (float(k.hw - 1) + kT), kH, 0), JPH::Quat::sIdentity(), wall);
        out->side = s.Create().Get();
    }
    {
        JPH::StaticCompoundShapeSettings s;
        const float mouth = float(k.post2 + k.ghw), outer = float(k.hw) + 400, top = float(k.bar2 + k.gh);
        JPH::Ref<JPH::Shape> beside = new JPH::BoxShape(units((outer - mouth) * 0.5f, kH, kT));
        JPH::Ref<JPH::Shape> above = new JPH::BoxShape(units(mouth, kH * 0.5f, kT));
        for (float sz : {-1.0f, 1.0f}) {
            const float z = sz * (float(k.hl - 1) + kT);
            for (float sx : {-1.0f, 1.0f}) s.AddShape(units(sx * (mouth + outer) * 0.5f, kH, z), JPH::Quat::sIdentity(), beside);
            s.AddShape(units(0, top + kH * 0.5f, z), JPH::Quat::sIdentity(), above);
        }
        out->end = s.Create().Get();
    }
    return out;
}

// Immutable shapes per geometry; several sims may run on different threads (network tests, offscreen + live).
const Shapes& shapesFor(const World& w) {
    const Key k{w.pitch.halfLength, w.pitch.halfWidth, w.pitch.goalHalfWidth, w.pitch.goalHeight,
                w.pitch.postThickness >> 1, w.pitch.barThickness >> 1, w.ball.radius};
    static std::mutex m;
    static std::vector<std::unique_ptr<Shapes>> cache;
    std::scoped_lock lock(m);
    for (const auto& s : cache)
        if (s->key == k) return *s;
    return *cache.emplace_back(build(k));
}

float toM(Fixed v) { return float(v) * (kM / 65536.0f); }
Fixed toFixed(float v) { return static_cast<Fixed>(std::lround(v * 65536.0f)); }

Vec3 cross(const Vec3& a, const Vec3& b) {
    return {fx(a.y, b.z) - fx(a.z, b.y), fx(a.z, b.x) - fx(a.x, b.z), fx(a.x, b.y) - fx(a.y, b.x)};
}
Fixed dot(const Vec3& a, const Vec3& b) { return fx(a.x, b.x) + fx(a.y, b.y) + fx(a.z, b.z); }
Vec3 scale(const Vec3& a, Fixed s) { return {fx(a.x, s), fx(a.y, s), fx(a.z, s)}; }
Vec3 add(const Vec3& a, const Vec3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Fixed length(const Vec3& a) { return Math_sqrtFx(static_cast<std::uint32_t>(dot(a, a))); }

// Coulomb friction impulse on slip velocity `slip` (tangential, at the contact point), capped at `limit`: a hollow
// sphere stops slipping after removing 0.4 of it (1 / (1 + m r^2 / I)). Returns the linear velocity change; the
// angular change is -(3 / 2r) n x dv.
Vec3 friction(const Vec3& slip, Fixed limit) {
    const Fixed s = length(slip);
    if (s == 0) return {};
    Fixed d = fx(s, 0x6666);
    if (d > limit) d = limit;
    return scale(slip, -fdiv(d, s));
}

void spinFromFriction(BallState& b, const Vec3& n, const Vec3& dv) {
    const Vec3 dw = scale(cross(n, dv), -fdiv(0x18000, sh(b.radius)));
    b.tomega = add(b.tomega, dw);
}

} // namespace

bool BallJolt_sweep(const World& w, const Vec3& from, JoltContact* out) {
    const BallState& b = w.ball;
    const Vec3 d{b.tpos.x - from.x, b.tpos.y - from.y, b.tpos.z - from.z};
    if (d.x == 0 && d.y == 0 && d.z == 0) return false;
    const struct {
        std::int32_t hl, hw, ghw, post, r;
    } g{w.pitch.halfLength, w.pitch.halfWidth, w.pitch.goalHalfWidth, w.pitch.postThickness, b.radius};
    // Gates (a pure function of the step, so skipping a cast never changes a result it could have produced).
    const Fixed absZ = iabs(b.tpos.z), absPZ = iabs(from.z), absX = iabs(b.tpos.x), absPX = iabs(from.x);
    const Fixed z0 = sh(g.hl - (g.post + g.r) - 2), z1 = sh(g.hl + g.r + 2), xo = sh(g.post + g.r + g.ghw + 2);
    const bool nearFrame = b.contactMode != 2 && (z0 <= absZ || z0 <= absPZ) && !(z1 < absZ && z1 < absPZ) && !(xo < absX && xo < absPX);
    const bool stadium = b.stadiumWalls != 0 && (sh(g.hl + g.r) < absZ || sh(g.hw + g.r) < absX);
    const bool funWalls = (w.opt.funModes & 1) != 0;
    if (b.tpos.y >= 0 && !nearFrame && !stadium && !funWalls) return false;
    const Shapes& sh_ = shapesFor(w);
    struct Cast {
        bool on;
        const JPH::Shape* shape;
        JPH::Vec3 offset;
        JoltSurface surface; // FunWall/StadiumWall/Ground for single-kind shapes; the frame reads its leaf user data
    } casts[] = {
        {b.tpos.y < 0, sh_.ground.GetPtr(), JPH::Vec3(0, -100 * kM, 0), JoltSurface::Ground},
        {nearFrame, sh_.frame.GetPtr(), JPH::Vec3::sZero(), JoltSurface::Post},
        {stadium, sh_.stadium.GetPtr(), JPH::Vec3::sZero(), JoltSurface::StadiumWall},
        {funWalls, sh_.side.GetPtr(), JPH::Vec3::sZero(), JoltSurface::FunWall},
        {funWalls && b.stamp[6] == -1, sh_.end.GetPtr(), JPH::Vec3::sZero(), JoltSurface::FunWall},
    };
    const JPH::Vec3 start(toM(from.x), toM(from.y + sh(b.radius)), toM(from.z));
    const JPH::Vec3 dir(toM(d.x), toM(d.y), toM(d.z));
    const JPH::ShapeCast cast(sh_.ball.GetPtr(), JPH::Vec3::sOne(), JPH::Mat44::sTranslation(start), dir);
    JPH::ShapeCastSettings settings;
    bool found = false;
    float bestT = 2.0f;
    for (const Cast& c : casts) {
        if (!c.on) continue;
        JPH::AllHitCollisionCollector<JPH::CastShapeCollector> hits;
        JPH::CollisionDispatch::sCastShapeVsShapeWorldSpace(cast, settings, c.shape, JPH::Vec3::sOne(), JPH::ShapeFilter(),
                                                           JPH::Mat44::sTranslation(c.offset + c.shape->GetCenterOfMass()),
                                                           JPH::SubShapeIDCreator(), JPH::SubShapeIDCreator(), hits);
        for (const JPH::ShapeCastResult& h : hits.mHits) {
            if (h.mPenetrationAxis.IsNearZero()) continue;
            const JPH::Vec3 n = -h.mPenetrationAxis.Normalized();
            if (n.Dot(dir) >= -1.0e-4f * dir.Length()) continue; // grazing or separating: not a contact this step
            if (h.mFraction > bestT) continue;
            JoltSurface s = c.surface;
            if (c.shape == sh_.frame.GetPtr()) s = JoltSurface(c.shape->GetSubShapeUserData(h.mSubShapeID2));
            if (h.mFraction == bestT && int(s) >= int(out->surface)) continue; // equal times: lowest surface id wins
            bestT = h.mFraction;
            *out = {toFixed(h.mFraction), {toFixed(n.GetX()), toFixed(n.GetY()), toFixed(n.GetZ())}, s};
            found = true;
        }
    }
    return found;
}

void BallJolt_respond(BallState& b, const Vec3& n, Fixed restitution, Fixed mu) {
    Vec3& v = b.tvel;
    const Fixed vn = dot(v, n);
    if (vn >= 0) return;
    const Vec3 wn = cross(b.tomega, n);
    const Vec3 vc{v.x - wn.x * b.radius, v.y - wn.y * b.radius, v.z - wn.z * b.radius}; // v + w x (-r n)
    const Fixed vcn = dot(vc, n);
    const Vec3 slip{vc.x - fx(n.x, vcn), vc.y - fx(n.y, vcn), vc.z - fx(n.z, vcn)};
    const Fixed jn = -fx(vn, 0x10000 + restitution);
    v = add(v, scale(n, jn));
    const Vec3 dv = friction(slip, fx(mu, jn));
    v = add(v, dv);
    spinFromFriction(b, n, dv);
}

void BallJolt_roll(BallState& b, Fixed mu) {
    Vec3& v = b.tvel;
    const Vec3 slip{v.x + b.tomega.z * b.radius, 0, v.z - b.tomega.x * b.radius}; // v - r (w x up)
    const Vec3 dv = friction(slip, fx(mu, 0x2f5c)); // gravity 0x2F5C per frame
    v = add(v, dv);
    spinFromFriction(b, {0, kOne, 0}, dv);
}

Vec3 BallJolt_rollingOmega(const BallState& b) {
    const Fixed inv = fdiv(kOne, sh(b.radius));
    return {fx(b.tvel.z, inv), 0, -fx(b.tvel.x, inv)}; // (up x v) / r
}

void BallJolt_kickSpin(BallState& b) {
    Vec3 w = BallJolt_rollingOmega(b);
    if (b.tvel.y > 0) w = scale(w, -0x4000); // lofted: backspin at a quarter of the rolling rate (checks the bounce)
    w.y = b.tspin * kSpinToOmega;
    b.tomega = w;
}

} // namespace f99::sim
