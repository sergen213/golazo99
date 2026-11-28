#pragma once
// Jolt Physics gameplay ball contacts, opt-in through Options::ballPhysics (docs/PHYSICS.md "Gameplay ball").
// Ball_collideStep keeps the exe's air model, nets, goal line and event bookkeeping; this module replaces its
// ground, post, crossbar and wall contacts: a Jolt sphere cast finds the contact, the response is fixed point.
#include "f99/sim/world.hpp"

namespace f99::sim {

enum class JoltSurface : std::uint8_t { Ground, Post, Bar, StadiumWall, FunWall };

struct JoltContact {
    Fixed t = 0; // step fraction (16.16) at the contact
    Vec3 n;      // unit contact normal (16.16), from the surface toward the ball
    JoltSurface surface = JoltSurface::Ground;
};

// Magnus curve parameter tspin -> vertical angular velocity (radians per sim frame, 16.16): the exe's curve turns
// the velocity by tspin * 0.15 rad per frame, so a typical kick spin (3..25 x 500) spins at 1..8 rev/s.
inline constexpr Fixed kSpinToOmega = 4;

// Earliest contact the ball (bottom point from -> b.tpos, sphere centre radius above it) makes on that stretch of
// the step with a surface it moves into; out->t is the fraction of the stretch. Ground only when b.tpos.y < 0,
// posts/bar near a goal line outside net contact (the same gates as the exe), stadium walls outside the pitch,
// fun-mode walls with DAT_0065EF55 & 1. `from` is b.tprev for the step's first contact, then the last contact point.
bool BallJolt_sweep(const World& w, const Vec3& from, JoltContact* out);
// Contacts resolved per step: bar then ground, post then post, ground and post at a post's foot, wall and ground.
inline constexpr int kJoltContacts = 4;
// Impulse response of a hollow sphere (I = 2/3 m r^2) at normal n: restitution and Coulomb friction at the
// contact point, which turns tangential slip into spin and spin into tangential velocity (b.tvel, b.tomega).
void BallJolt_respond(BallState& b, const Vec3& n, Fixed restitution, Fixed friction);
// Rolling on the ground: sliding friction (friction * g per frame) until the contact point stops slipping, so
// backspin and topspin shorten or stretch the skid before the exe's rolling decay takes over.
void BallJolt_roll(BallState& b, Fixed friction);
// Angular velocity a kick starts with: rolling for ground balls, light backspin for lofted ones, the kick's curve
// spin about the vertical.
void BallJolt_kickSpin(BallState& b);
// Angular velocity of a ball rolling without slip at b.tvel.
Vec3 BallJolt_rollingOmega(const BallState& b);

} // namespace f99::sim
