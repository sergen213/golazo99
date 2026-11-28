// Jolt gameplay ball physics (simulation/src/ball_jolt.cpp, Options::ballPhysics == Jolt): deterministic
// trajectories (the AI's forecast ring must equal what is played, netplay/replays need bit-equal steps), round
// posts, goals through the exe's net routines, spin-dependent skids, rest, and a full match.
#include "check.hpp"
#include "f99/sim/sim.hpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <thread>

using namespace f99::sim;

namespace {

constexpr Fixed U = 0x10000; // one game unit, 16.16

struct Traj {
    std::array<BallEntry, kRingSize> ring;
    std::array<Vec3, kRingSize> omega;
    friend bool operator==(const Traj& a, const Traj& b) {
        for (int i = 0; i < kRingSize; ++i)
            if (!(a.ring[i].pos == b.ring[i].pos) || a.ring[i].flags != b.ring[i].flags || !(a.omega[i] == b.omega[i])) return false;
        return true;
    }
};

Traj kick(World& w, const Vec3& pos, const Vec3& vel, Fixed spin = 0) {
    w.ball.pos = pos;
    w.ball.lastToucher = -1;
    w.events.clear();
    Ball_kick(w, vel.x, vel.y, vel.z, spin, kRingSize);
    Traj t;
    for (int i = 0; i < kRingSize; ++i) t.ring[i] = w.ball.ring[i], t.omega[i] = w.ball.omegaRing[i];
    return t;
}

int firstFlag(const Traj& t, std::uint32_t mask) {
    for (int i = 0; i < kRingSize; ++i)
        if (t.ring[i].flags & mask) return i;
    return -1;
}

bool hasEvent(const World& w, EventType e) {
    for (const SimEvent& s : w.events)
        if (s.type == e) return true;
    return false;
}

// Shot along +z at a post from in front of it, `dx` units beside the post centre: returns the x velocity after the hit.
Fixed postShot(const World& base, Fixed dx) {
    World w = base;
    const Pitch& p = w.pitch;
    const Fixed px = (p.goalHalfWidth + (p.postThickness >> 1)) * U, pz = (p.halfLength - (p.postThickness >> 1)) * U;
    const Traj t = kick(w, {px + dx, 30 * U, pz - 150 * U}, {0, 0x8000, 20 * U});
    const int k = firstFlag(t, kEntPost);
    CHECK(k > 0 && k + 1 < kRingSize);
    CHECK(w.ball.stamp[8] == k && hasEvent(w, EventType::PostHit));
    const Fixed vzIn = t.ring[k - 1].pos.z - (k > 1 ? t.ring[k - 2].pos.z : w.ball.pos.z);
    const Fixed vzOut = t.ring[k + 1].pos.z - t.ring[k].pos.z;
    CHECK(vzIn > 0 && vzOut < vzIn); // stopped / turned back by the post
    return t.ring[k + 1].pos.x - t.ring[k].pos.x;
}

// Ball dropped from 40 units moving 5 units per frame along +z with a given spin about x (+: topspin): distance along z
// after 100 frames.
Fixed skid(const World& base, Fixed spinX) {
    World w = base;
    kick(w, {0, 40 * U, 0}, {0, 0, 5 * U});
    Ball_kick(w, 0, 0, 5 * U, 0, 0); // no frames yet: set the spin, then integrate from the same start
    w.ball.tomega = {spinX, 0, 0};
    Ball_integrateTrajectory(w, 100);
    return w.ball.ring[99].pos.z;
}

// Twice the kinetic energy per unit mass of the hollow ball (v^2 + 2/3 r^2 w^2), in units^2 per frame^2.
double energy(const BallState& b) {
    const auto sq = [](const Vec3& v) { return (double(v.x) * v.x + double(v.y) * v.y + double(v.z) * v.z) / (65536.0 * 65536.0); };
    return sq(b.tvel) + 2.0 / 3.0 * b.radius * b.radius * sq(b.tomega);
}

// Plays a kick frame by frame until one frame's entry has every flag of `both` (two surfaces met in that one step):
// returns the velocity after that frame. No frame may add energy beyond what gravity gives, the ball never sinks.
Vec3 twoContacts(const World& base, const Vec3& pos, const Vec3& vel, std::uint32_t both, std::uint8_t fun = 0) {
    World w = base;
    w.opt.funModes = fun;
    w.ball.pos = pos;
    w.ball.lastToucher = -1;
    w.events.clear();
    Ball_kick(w, vel.x, vel.y, vel.z, 0, 0);
    for (int f = 0; f < 40; ++f) {
        const double before = energy(w.ball);
        Ball_integrateTrajectory(w, 1);
        const BallEntry& e = w.ball.ring[(w.ball.writeIdx + kRingSize - 1) % kRingSize];
        const double vy = std::abs(w.ball.tvel.y / 65536.0), g = 0x2f5c / 65536.0;
        CHECK(energy(w.ball) <= before + 2 * g * vy + g * g + 1e-3);
        CHECK(e.pos.y >= 0);
        if ((e.flags & both) == both) return w.ball.tvel;
    }
    CHECK(!"the two surfaces were not met in one step");
    return {};
}

} // namespace

int main() {
    const auto game = gameDirOrSkip();
    MatchData data;
    const auto db = loadFcdb(game);
    data.sheets[0] = makeTeamSheet(db, 0);
    data.sheets[1] = makeTeamSheet(db, 1);
    CHECK(loadFormationTables(data, game));
    CHECK(loadMatchAnimData(data, game));

    Options opt;
    opt.halfLengthMinutes = 4;
    opt.ballPhysics = BallPhysics::Jolt;
    SimRunner setup(data, opt, 5);
    const World base = setup.world();
    const Pitch& p = base.pitch;

    // Determinism: a shot is the same after unrelated work (other shots, another thread) as on its own.
    const Vec3 shotPos{40 * U, 10 * U, (p.halfLength - 400) * U}, shotVel{0x18000, 0x30000, 22 * U};
    World a = base;
    const Traj first = kick(a, shotPos, shotVel, 6000);
    World b = base;
    for (int i = 0; i < 5; ++i) kick(b, {(i - 2) * 100 * U, 0, (p.halfLength - 300) * U}, {i * U, (i + 1) * U, 18 * U}, i * 3000);
    b.ball = base.ball;
    CHECK(kick(b, shotPos, shotVel, 6000) == first);
    Traj threaded;
    std::thread([&] { World c = base; threaded = kick(c, shotPos, shotVel, 6000); }).join();
    CHECK(threaded == first);

    // Round posts: the same shot either side of the post centre glances off to that side.
    const Fixed inside = postShot(base, -3 * U), outside = postShot(base, 3 * U);
    std::fprintf(stderr, "post: vx after hit %d (inside) / %d (outside)\n", inside, outside);
    CHECK(inside < 0 && outside > 0);

    // Crossbar: a ball rising into the bar's lower half hits it.
    {
        World w = base;
        const Traj t = kick(w, {0, 140 * U, (p.halfLength - 120) * U}, {0, U, 15 * U}); // top edge level with the bar
        CHECK(firstFlag(t, kEntBar) > 0 && hasEvent(w, EventType::BarHit));
    }

    // Several contacts in one step: the angle of post and bar sends the ball back out and down, a ball landing at the
    // foot of a post comes off both the turf and the post, a fun-mode wall and the turf turn it back and up; a ball
    // rolled into the foot of a post is turned away.
    {
        const Fixed px = (p.goalHalfWidth + (p.postThickness >> 1)) * U, pz = (p.halfLength - (p.postThickness >> 1)) * U;
        const Vec3 angle = twoContacts(base, {px - 8 * U, (p.goalHeight - 22) * U, pz - 100 * U}, {0x4000, 3 * U, 20 * U}, kEntPost | kEntBar);
        const Vec3 foot = twoContacts(base, {px - 8 * U, 7 * U, pz - 60 * U}, {0, -U, 12 * U}, kEntPost | kEntGround);
        const Vec3 wall = twoContacts(base, {(p.halfWidth - 60) * U, 9 * U, 0}, {8 * U, -U, 0}, kEntWall | kEntGround, 1);
        std::fprintf(stderr, "two contacts: angle %d %d %d, foot %d %d %d, wall %d %d %d\n", angle.x, angle.y, angle.z, foot.x, foot.y, foot.z, wall.x, wall.y, wall.z);
        CHECK(angle.x < 0 && angle.y < 0 && angle.z < 20 * U);
        CHECK(foot.x < 0 && foot.y > 0 && foot.z < 12 * U);
        CHECK(wall.x < 0 && wall.y > 0);
        World w = base;
        const Traj t = kick(w, {px - 2 * U, 0, pz - 60 * U}, {0, 0, 6 * U});
        const int k = firstFlag(t, kEntPost);
        CHECK(k > 0 && k + 2 < kRingSize && hasEvent(w, EventType::PostHit) && w.ball.stamp[8] == k);
        CHECK(t.ring[k + 2].pos.z < t.ring[k + 1].pos.z && t.ring[k + 2].pos.x < t.ring[k + 1].pos.x); // back and inwards
    }

    // Goals still go through the exe's goal line and net routines.
    {
        World w = base;
        const Traj t = kick(w, {0, 20 * U, (p.halfLength - 300) * U}, {0x8000, 0x10000, 20 * U});
        CHECK(w.ball.stamp[6] >= 0);
        CHECK((t.ring[w.ball.stamp[6]].flags & kEntGoal) == kEntGoal);
        bool net = false;
        for (const BallEntry& e : t.ring) net = net || ((e.flags >> 16) & 0xff) != 0;
        CHECK(net && firstFlag(t, kEntPost | kEntBar) < 0);
    }

    // Bounces and rest: a ground pass rolls with rolling spin, slows and sets the rest bit inside the ring.
    {
        World w = base;
        const Traj t = kick(w, {0, 0, 0}, {0, 0, 2 * U});
        const int roll = firstFlag(t, kEntRolling);
        CHECK(roll >= 0 && (w.ball.trajFlags & 1) && w.ball.stamp[2] > 0);
        CHECK(t.omega[roll].x > 0 && t.omega[w.ball.stamp[2]] == Vec3{}); // +z roll turns about +x
        World d = base;
        const Traj drop = kick(d, {0, 60 * U, 0}, {0, 0, 4 * U});
        CHECK(firstFlag(drop, kEntGround) > 0 && d.ball.bounceCount > 0 && d.ball.landingFrame > 0);
    }

    // Curl: the spin about the vertical has the sign of the bend (omega x velocity: +y and +z bend to +x).
    for (const Fixed spin : {6000, -6000}) {
        World w = base;
        const Traj t = kick(w, {0, 10 * U, 0}, {0, 0x30000, 20 * U}, spin);
        CHECK(t.omega[0].y != 0 && (t.omega[0].y > 0) == (spin > 0) && (t.ring[30].pos.x > 0) == (spin > 0));
    }

    // Spin: topspin skids on after the bounce, backspin bites.
    {
        const Fixed rollRate = 5 * U / 5; // v / r: rolling spin of the 5 unit/frame ball (radius 5)
        const Fixed top = skid(base, rollRate), back = skid(base, -rollRate);
        std::fprintf(stderr, "skid: topspin %d, backspin %d (units 16.16)\n", top, back);
        CHECK(top > back + 20 * U);
    }

    // Full matches with Jolt ball physics reach full time, identically twice.
    std::uint64_t hash[2] = {};
    for (int run = 0; run < 2; ++run) {
        SimRunner m(data, opt, 11);
        long ticks = 0;
        while (m.tick() && ticks < 30L * 60 * 30) ++ticks;
        CHECK(m.finished() && m.periodIndex() >= 2);
        hash[run] = stateHash(m.world());
        int woodwork = 0, goals = 0;
        for (const SimEvent& e : m.world().events) woodwork += e.type == EventType::PostHit || e.type == EventType::BarHit, goals += e.type == EventType::Goal;
        std::fprintf(stderr, "match %d: %ld ticks, %d goals, %d woodwork, hash %016llx\n", run, ticks, goals, woodwork, (unsigned long long)hash[run]);
    }
    CHECK(hash[0] == hash[1]);
    return 0;
}
