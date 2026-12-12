// SPDX-License-Identifier: GPL-3.0-or-later
#include "weather_physics.hpp"

#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Collision/RayCast.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <numbers>

namespace f99::presentation {

namespace {

constexpr float kGravity = 9.81f / kMetresPerUnit;
constexpr float kRainFall = 7.5f / kMetresPerUnit, kSnowFall = 1.0f / kMetresPerUnit; // terminal speeds
constexpr float kWindSpeed = 2.5f / kMetresPerUnit;
constexpr float kFlutter = 0.4f / kMetresPerUnit;   // snow's sideways sway
constexpr float kSnowRate = 1.0f / 180.0f;         // pitch cover per second of snow (full in about three minutes)
constexpr float kWetTime = 150.0f;                 // seconds of rain to soak the pitch to 1 - 1/e
constexpr float kLineCap = 0.35f;                  // cover over the lines
constexpr float kSubstep = 1.0f / 20.0f; // collision ray casts are bounded even during fast playback
constexpr float kCell = 64, kTravel = 48; // collider map squares; further than wind or spray carries a particle in a step
constexpr std::size_t kMaxSecondary = 12000, kMaxSplash = 8192, kMaxSettled = 4000, kMaxDrips = 256; // a wide view's rain: ~5000 live splashes

std::uint32_t hash(std::uint32_t x) {
    x ^= x >> 16, x *= 0x7FEB352Du, x ^= x >> 15, x *= 0x846CA68Bu, x ^= x >> 16;
    return x;
}
float hash01(std::uint32_t x) { return float(hash(x) >> 8) / float(1u << 24); }
// Smooth value noise on a coarse lattice (cells of `cell` texels).
float valueNoise(float x, float y, std::uint32_t seed) {
    const float fx = std::floor(x), fy = std::floor(y);
    const float tx = x - fx, ty = y - fy, sx = tx * tx * (3 - 2 * tx), sy = ty * ty * (3 - 2 * ty);
    auto v = [&](int i, int j) { return hash01(std::uint32_t(int(fx) + i) * 73856093u ^ std::uint32_t(int(fy) + j) * 19349663u ^ seed); };
    return (v(0, 0) * (1 - sx) + v(1, 0) * sx) * (1 - sy) + (v(0, 1) * (1 - sx) + v(1, 1) * sx) * sy;
}
glm::vec3 glmOf(JPH::Vec3Arg v) { return {v.GetX(), v.GetY(), v.GetZ()}; }
bool frame(Surface s) { return s == Surface::Crossbar || s == Surface::Post || s == Surface::Net; }
bool sheds(Surface s) { return s == Surface::Net || s == Surface::Flag || s == Surface::FlagPole; } // bodies that move under their snow
// r wrapped into [-h, h): a coordinate relative to the volume centre, however far the centre jumped.
float wrap(float r, float h) { return r - 2 * h * std::floor((r + h) / (2 * h)); }
// Vertical speed after dt of falling: gravity, pulled back once past 1.15 x the terminal speed `fall`.
float fallSpeed(float vy, float fall, float dt) {
    vy -= kGravity * dt;
    if (vy < -fall * 1.15f) vy += (-fall * 1.15f - vy) * std::min(1.0f, kGravity / fall * dt);
    return vy;
}

} // namespace

WeatherPhysics::WeatherPhysics(const Config& c) : cfg_(c), rng_(c.seed) {
    const float angle = hash01(c.seed) * 2 * std::numbers::pi_v<float>;
    wind_ = glm::vec3(std::cos(angle), 0, std::sin(angle)) * kWindSpeed * c.wind;
    min_ = -(c.pitch / 2.0f + kMargin), max_ = -min_;
    const std::size_t n = std::size_t(kMapW) * kMapH;
    clearT_.assign(n, 0), extra_.assign(n, 0), cap_.assign(n, 1), rate_.resize(n);
    for (int y = 0; y < kMapH; ++y)
        for (int x = 0; x < kMapW; ++x) // drifts: some areas fill faster than others
            rate_[std::size_t(y) * kMapW + std::size_t(x)] =
                kSnowRate * (0.7f + 0.4f * valueNoise(float(x) / 40, float(y) / 40, c.seed) + 0.2f * valueNoise(float(x) / 9, float(y) / 9, ~c.seed));
}

float WeatherPhysics::rand01() {
    rng_ ^= rng_ << 13, rng_ ^= rng_ >> 17, rng_ ^= rng_ << 5;
    return float(rng_ >> 8) / float(1u << 24);
}

void WeatherPhysics::respawn(Particle& p, glm::vec2 c, float half, float top) {
    const bool rain = cfg_.kind == Kind::Rain;
    p.pos = {c.x + (2 * rand01() - 1) * half, top * (1 - 0.05f * rand01()), c.y + (2 * rand01() - 1) * half};
    p.vel = wind_ + glm::vec3(0, -(rain ? kRainFall : kSnowFall) * (0.85f + 0.3f * rand01()), 0);
    p.phase = rand01() * 2 * std::numbers::pi_v<float>;
    p.size = rain ? 0.3f + 0.25f * rand01() : 1.0f + 1.2f * rand01();
    p.life = -1;
}

void WeatherPhysics::prefill(glm::vec2 c, float half, float top) {
    rng_ = hash(cfg_.seed ^ std::uint32_t(std::llround(t_ * 100))) | 1; // the same time fills the same volume
    p_.resize(count(half, top));
    for (Particle& p : p_) respawn(p, c, half, top), p.pos.y = top * rand01();
    s_.clear(), splash_.clear(), drips_.clear();
    rippleDebt_ = 0;
    if (cfg_.kind == Kind::Rain) // ripples already ringing at every age, as if it had rained before
        for (float n = kRippleRate * rippleArea() * kSplashLife; n >= 1 && splash_.size() < kMaxSplash; n -= 1) addRipple(kSplashLife * rand01());
    centre_ = c, half_ = half, top_ = top;
}

float WeatherPhysics::rippleArea() const {
    const glm::vec2 e = glm::max(rippleHi_ - rippleLo_, glm::vec2(0));
    return e.x * e.y;
}

void WeatherPhysics::addRipple(float age) {
    const glm::vec2 xz = glm::mix(rippleLo_, rippleHi_, glm::vec2(rand01(), rand01()));
    splash_.push_back({{xz.x, 0, xz.y}, {0, 1, 0}, age, Surface::Ground});
}

std::size_t WeatherPhysics::count(float half, float top) const {
    if (cfg_.groundRate > 0) { // a fall's worth of landings is in the air
        float y = top * 0.975f, vy = -kRainFall, fallTime = 0; // a mean new drop (respawn)
        for (constexpr float dt = 1.0f / 60; y > 0; fallTime += dt) vy = fallSpeed(vy, kRainFall, dt), y += vy * dt;
        return std::min(cfg_.count, std::size_t(cfg_.groundRate * 4 * half * half * fallTime));
    }
    return cfg_.density > 0 ? std::min(cfg_.count, std::size_t(cfg_.density * 4 * half * half)) : cfg_.count;
}

void WeatherPhysics::advance(float t, glm::vec2 centre, float half, float top, const PhysicsWorld* world) {
    const float dt = t - t_;
    if (started_ && dt == 0) return;
    const bool startRewind = dt < 0 && !rewinding_;
    rewinding_ = dt < 0;
    if (startRewind && cfg_.kind == Kind::Snow) {
        // Preserve line caps and seeded growth rates, not flakes or tracks from the future.
        settled_.clear();
        settledNext_ = 0;
        std::ranges::fill(clearT_, 0.0f);
        std::ranges::fill(extra_, 0.0f);
        mapT_ = -1;
    }
    if (!started_ || startRewind || std::abs(dt) > 0.25f) {
        started_ = true, t_ = t;
        prefill(centre, half, top);
        return;
    }
    if (half != half_ || top != top_) {
        // The view widened, narrowed or rose (most frames of a zoom). Drops stay where they are, so nothing slides:
        // those outside the new box go, the rest thin to the new density, and new ones fill the part of the new box
        // the old one did not cover. Left alone, the ground outside the old box stayed dry until new drops had
        // fallen all the way from the top.
        auto inBox = [](glm::vec3 p, glm::vec2 c, float h, float y) { return std::abs(p.x - c.x) <= h && std::abs(p.z - c.y) <= h && p.y <= y; };
        const std::size_t want = count(half, top);
        const float keep = (float(want) / (half * half * top)) / (float(std::max<std::size_t>(p_.size(), 1)) / (half_ * half_ * top_));
        std::erase_if(p_, [&](const Particle& p) { return !inBox(p.pos, centre, half, top) || rand01() >= keep; });
        while (p_.size() < want) {
            Particle& p = p_.emplace_back();
            respawn(p, centre, half, top); // velocity and size
            for (int i = 0; i < 16; ++i) { // somewhere the old box did not reach (when there is such a place)
                p.pos = {centre.x + (2 * rand01() - 1) * half, top * rand01(), centre.y + (2 * rand01() - 1) * half};
                if (!inBox(p.pos, centre_, half_, top_)) break;
            }
        }
        half_ = half, top_ = top;
    }
    centre_ = centre;
    if (rewinding_) {
        // The recording has no collision history. Run the seeded fall backwards, without inventing
        // impacts or reshuffling every particle on each frame of a continuous rewind.
        for (Particle& p : p_) {
            p.pos += p.vel * dt;
            p.pos.x = centre.x + wrap(p.pos.x - centre.x, half);
            p.pos.z = centre.y + wrap(p.pos.z - centre.y, half);
            if (p.pos.y >= top) p.pos.y -= top;
        }
        for (Splash& ripple : splash_) {
            ripple.age += dt;
            if (ripple.age < 0) ripple.age += kSplashLife;
        }
        t_ = t;
        return;
    }
    const int n = int(std::ceil(dt / kSubstep));
    for (int i = 1; i <= n; ++i) {
        t_ += dt / float(n);
        step(dt / float(n), centre, half, top, world);
    }
    t_ = t;
}

void WeatherPhysics::step(float dt, glm::vec2 c, float half, float top, const PhysicsWorld* world) {
    const float tt = t_;
    const float gust = 1 + 0.45f * std::sin(tt * 0.31f) + 0.25f * std::sin(tt * 1.13f + 1.7f);
    const float veer = 0.3f * std::sin(tt * 0.17f + 0.4f);
    const glm::vec3 base = cfg_.wind > 0 ? glm::normalize(wind_) : glm::vec3(0);
    const glm::vec3 w = glm::vec3(base.x * std::cos(veer) - base.z * std::sin(veer), 0, base.x * std::sin(veer) + base.z * std::cos(veer)) *
                        kWindSpeed * cfg_.wind * gust;

    shapes_.clear(), shapesTop_ = -1;
    if (world) {
        // One broad-phase query for the whole volume; each particle then only ray-casts the few bodies whose
        // bounds its segment touches (most of the air is empty).
        const JPH::AABox box(toJolt({c.x - half, -1, c.y - half}), toJolt({c.x + half, top + 50, c.y + half}));
        JPH::AllHitCollisionCollector<JPH::TransformedShapeCollector> col;
        world->system().GetNarrowPhaseQuery().CollectTransformedShapes(box, col);
        const JPH::BodyInterface& bi = world->system().GetBodyInterfaceNoLock();
        for (const JPH::TransformedShape& ts : col.mHits) {
            std::uint64_t u = bi.GetUserData(ts.mBodyID);
            const Surface s = u < hits_.size() ? Surface(u) : Surface(0);
            if (s == Surface::Ground) continue; // the plane y = 0 below
            shapes_.push_back({ts, ts.GetWorldSpaceBounds(), s});
            shapesTop_ = std::max(shapesTop_, shapes_.back().bounds.mMax.GetY() / kMetresPerUnit);
        }
        // Tallest first: a drop stops looking at the first body whose top is below it.
        std::ranges::sort(shapes_, std::greater{}, [](const Shape& sh) { return sh.bounds.mMax.GetY(); });
        // Nearly every drop falls where nothing stands: those skip the candidates (a player alone is thirteen bodies).
        cellMin_ = {c.x - half - kCell, c.y - half - kCell}, cellN_ = int(2 * half / kCell) + 3;
        cells_.assign(std::size_t(cellN_) * std::size_t(cellN_), 0);
        const auto cell = [&](float metres, float min) { return std::clamp(int((metres / kMetresPerUnit - min) / kCell), 0, cellN_ - 1); };
        for (const Shape& sh : shapes_)
            for (int z = cell(sh.bounds.mMin.GetZ(), cellMin_.y + kTravel); z <= cell(sh.bounds.mMax.GetZ(), cellMin_.y - kTravel); ++z)
                for (int x = cell(sh.bounds.mMin.GetX(), cellMin_.x + kTravel); x <= cell(sh.bounds.mMax.GetX(), cellMin_.x - kTravel); ++x)
                    cells_[std::size_t(z * cellN_ + x)] = 1;
        // Snow on a net something pushes, on a flag in the wind and on a knocked flag pole is shaken off.
        for (std::size_t i = 0; i < settled_.size();) {
            if (!settled_[i].body.IsInvalid() && world->shaking(settled_[i].body)) {
                if (s_.size() < kMaxSecondary) s_.push_back({settled_[i].pos, glm::vec3(0, -20, 0), 0, settled_[i].size, 4.0f});
                settled_[i] = settled_.back(), settled_.pop_back();
            } else ++i;
        }
        settledNext_ = std::min(settledNext_, settled_.size());
    }

    const bool rain = cfg_.kind == Kind::Rain;
    const float fall = rain ? kRainFall : kSnowFall, k = kGravity / fall;
    auto integrate = [&](Particle& p, bool primary) {
        glm::vec3 target = w;
        if (!rain) target += glm::vec3(std::sin(p.phase + tt * 2.1f), 0, std::cos(p.phase * 1.3f + tt * 1.7f)) * kFlutter;
        if (!primary && rain) target *= 0.3f; // droplets: mostly ballistic
        p.vel += k * (target - glm::vec3(p.vel.x, 0, p.vel.z)) * dt;
        p.vel.y = fallSpeed(p.vel.y, fall, dt);
    };
    glm::vec3 n;
    Surface s;
    JPH::BodyID body;
    for (Particle& p : p_) {
        integrate(p, true);
        if (move(p, dt, n, s, body)) {
            hit(p, true, n, s, body);
            respawn(p, c, half, top);
            continue;
        }
        // Wrap round the volume so it follows the camera without emptying.
        p.pos.x = c.x + wrap(p.pos.x - c.x, half);
        p.pos.z = c.y + wrap(p.pos.z - c.y, half);
        if (p.pos.y > top + 100) respawn(p, c, half, top);
    }
    for (std::size_t i = 0; i < s_.size();) {
        Particle& p = s_[i];
        integrate(p, false);
        p.life -= dt;
        if (move(p, dt, n, s, body)) hit(p, false, n, s, body), p.life = -1;
        if (p.life < 0) s_[i] = s_.back(), s_.pop_back();
        else ++i;
    }
    for (std::size_t i = 0; i < drips_.size();) {
        if ((drips_[i].delay -= dt) > 0) { ++i; continue; }
        if (s_.size() < kMaxSecondary) s_.push_back({drips_[i].pos, glm::vec3(0), 0, 0.5f, 3.0f});
        drips_[i] = drips_.back(), drips_.pop_back();
    }
    for (Splash& sp : splash_) sp.age += dt;
    std::erase_if(splash_, [](const Splash& sp) { return sp.age > kSplashLife; });
    if (rain) // ripples anywhere in the ground in view, not only under the drop volume
        for (rippleDebt_ += kRippleRate * rippleArea() * dt; rippleDebt_ >= 1; rippleDebt_ -= 1)
            if (splash_.size() < kMaxSplash) addRipple(0);
}

bool WeatherPhysics::move(Particle& p, float dt, glm::vec3& normal, Surface& surface, JPH::BodyID& body) const {
    const glm::vec3 next = p.pos + p.vel * dt;
    float best = 2;
    if (next.y <= 0) best = p.pos.y > 0 ? p.pos.y / (p.pos.y - next.y) : 0, normal = {0, 1, 0}, surface = Surface::Ground, body = {};
    const auto cell = [&](float v, float min) { return std::clamp(int((v - min) / kCell), 0, cellN_ - 1); };
    // Most drops are still above every body, most of the rest far from one.
    if (!shapes_.empty() && std::min(p.pos.y, next.y) <= shapesTop_ && cells_[std::size_t(cell(p.pos.z, cellMin_.y) * cellN_ + cell(p.pos.x, cellMin_.x))]) {
        const JPH::Vec3 a = toJolt(p.pos), b = toJolt(next);
        const JPH::AABox seg(JPH::Vec3::sMin(a, b), JPH::Vec3::sMax(a, b));
        const JPH::RRayCast ray(a, b - a);
        for (const Shape& sh : shapes_) {
            if (sh.bounds.mMax.GetY() < seg.mMin.GetY()) break; // this and every later body lie below the drop
            if (!sh.bounds.Overlaps(seg)) continue;
            JPH::RayCastResult r;
            r.mFraction = std::min(best, 1.0f + FLT_EPSILON);
            if (sh.ts.CastRay(ray, r) && r.mFraction < best) {
                best = r.mFraction;
                normal = glmOf(sh.ts.GetWorldSpaceSurfaceNormal(r.mSubShapeID2, ray.GetPointOnRay(r.mFraction)));
                surface = sh.surface, body = sh.ts.mBodyID;
            }
        }
    }
    if (best > 1) {
        p.pos = next;
        return false;
    }
    p.pos += (next - p.pos) * best + normal * 0.2f; // just off the surface, so a bounced droplet starts outside
    return true;
}

void WeatherPhysics::hit(Particle& p, bool primary, glm::vec3 n, Surface surface, JPH::BodyID body) {
    ++hits_[std::size_t(surface)];
    if (cfg_.kind == Kind::Rain) {
        if (surface != Surface::Ground && splash_.size() < kMaxSplash) splash_.push_back({p.pos, n, 0, surface}); // ground: ripples
        if (!primary) return;
        // Splash crown / bounce off the bar and the players: a couple of short-lived droplets.
        for (int i = 0; i < 2 && s_.size() < kMaxSecondary; ++i) {
            const glm::vec3 spray = glm::reflect(p.vel, n) * 0.12f + n * (40 + 60 * rand01()) + glm::vec3(rand01() - 0.5f, 0, rand01() - 0.5f) * 60.0f;
            s_.push_back({p.pos, spray, 0, 0.35f, 0.35f});
        }
        // Water collected on the goal frame drips off its underside a little later.
        if (frame(surface) && drips_.size() < kMaxDrips)
            drips_.push_back({p.pos + n * 1.0f - glm::vec3(0, n.y > 0.5f ? 9.0f : 0.0f, 0), 0.3f + 1.2f * rand01()});
        return;
    }
    if (surface == Surface::Ground) deposit({p.pos.x, p.pos.z});
    else if (primary && n.y > 0.3f && surface != Surface::Player && surface != Surface::Ball) { // players and the ball melt it
        const Settled st{p.pos + n * 0.4f, p.size, sheds(surface) ? body : JPH::BodyID()};
        if (settled_.size() < kMaxSettled) settled_.push_back(st);
        else settled_[settledNext_++ % kMaxSettled] = st;
    }
}

int WeatherPhysics::texel(glm::vec2 xz) const {
    const glm::vec2 f = (xz - min_) / (max_ - min_) * glm::vec2(kMapW, kMapH);
    if (!(f.x >= 0 && f.y >= 0 && f.x < kMapW && f.y < kMapH)) return -1;
    return int(f.y) * kMapW + int(f.x);
}

float WeatherPhysics::coverAt(std::size_t i) const {
    if (cfg_.kind != Kind::Snow) return 0;
    return std::clamp(rate_[i] * (t_ - clearT_[i]) + extra_[i], 0.0f, cap_[i]);
}

float WeatherPhysics::cover(glm::vec2 xz) const {
    const int i = texel(xz);
    return i < 0 ? 0.0f : coverAt(std::size_t(i));
}

float WeatherPhysics::wetness() const { return cfg_.kind == Kind::Rain ? 1 - std::exp(-std::max(t_, 0.0f) / kWetTime) : 0.0f; }

void WeatherPhysics::deposit(glm::vec2 xz) {
    const int i = texel(xz);
    if (i < 0) return;
    const int x = i % kMapW, y = i / kMapW;
    auto add = [&](int px, int py, float v) {
        if (px >= 0 && py >= 0 && px < kMapW && py < kMapH) extra_[std::size_t(py) * kMapW + std::size_t(px)] += v;
    };
    add(x, y, 0.05f), add(x - 1, y, 0.02f), add(x + 1, y, 0.02f), add(x, y - 1, 0.02f), add(x, y + 1, 0.02f);
}

void WeatherPhysics::stamp(glm::vec2 xz, float radius) {
    if (cfg_.kind != Kind::Snow || rewinding_) return;
    const glm::vec2 cell = (max_ - min_) / glm::vec2(kMapW, kMapH);
    const glm::ivec2 lo = glm::ivec2(glm::floor((xz - radius - min_) / cell)), hi = glm::ivec2(glm::floor((xz + radius - min_) / cell));
    for (int y = std::max(lo.y, 0); y <= std::min(hi.y, kMapH - 1); ++y)
        for (int x = std::max(lo.x, 0); x <= std::min(hi.x, kMapW - 1); ++x) {
            const float d = glm::length(min_ + (glm::vec2(x, y) + 0.5f) * cell - xz);
            if (d >= radius) continue;
            const std::size_t i = std::size_t(y) * kMapW + std::size_t(x);
            const float e = d / radius, keep = 0.08f + 0.92f * e * e * e; // trampled flat in the middle
            extra_[i] = coverAt(i) * keep, clearT_[i] = t_;                // regrows from there
        }
}

void WeatherPhysics::keepVisible(std::span<const std::vector<glm::vec3>> lines) {
    const glm::vec2 cell = (max_ - min_) / glm::vec2(kMapW, kMapH);
    for (const std::vector<glm::vec3>& pts : lines)
        for (std::size_t i = 0; i + 1 < pts.size(); ++i) {
            const glm::vec2 a(pts[i].x, pts[i].z), b(pts[i + 1].x, pts[i + 1].z);
            const int steps = int(glm::length(b - a) / (cell.x * 0.5f)) + 1;
            for (int s = 0; s <= steps; ++s)
                if (const int t = texel(a + (b - a) * (float(s) / float(steps))); t >= 0) cap_[std::size_t(t)] = kLineCap;
        }
}

bool WeatherPhysics::map(render::Image& out) {
    if (mapT_ >= 0 && std::abs(t_ - mapT_) < kMapInterval) return false;
    mapT_ = t_;
    out.width = kMapW, out.height = kMapH;
    out.rgba.resize(std::size_t(kMapW) * kMapH * 4);
    constexpr int kFade = 40; // texels: the cover thins out towards the map border instead of ending in a seam
    for (int y = 0; y < kMapH; ++y)
        for (int x = 0; x < kMapW; ++x) {
            const std::size_t i = std::size_t(y) * kMapW + std::size_t(x);
            const float edge = std::clamp(float(std::min({x, y, kMapW - 1 - x, kMapH - 1 - y})) / kFade, 0.0f, 1.0f);
            // Thin snow lies in patches: each texel shows once the cover passes its own threshold.
            const float c = coverAt(i), th = 0.15f + 0.5f * hash01(std::uint32_t(i) * 2654435761u);
            const float a = std::clamp((c - th * (1 - c)) * 1.6f, 0.0f, 1.0f) * edge;
            std::uint8_t* px = &out.rgba[i * 4];
            px[0] = 238, px[1] = 242, px[2] = 250, px[3] = std::uint8_t(std::lround(a * 240));
        }
    return true;
}

render::Image WeatherPhysics::puddles(glm::vec2 pitch) {
    constexpr std::uint32_t kSize = 256;
    render::Image out{kSize, kSize, {}};
    for (std::size_t i = 0; i < std::size_t(kSize) * kSize; ++i) out.rgba.insert(out.rgba.end(), {18, 24, 20, 0}); // dark water: lit albedo comes from the texture
    const glm::vec2 lo = -(pitch / 2.0f + kMargin), span = -2.0f * lo;
    auto worn = [](glm::vec2 d, float r) { return std::exp(-glm::dot(d, d) / (2 * r * r)); };
    for (std::uint32_t y = 0; y < kSize; ++y)
        for (std::uint32_t x = 0; x < kSize; ++x) {
            const glm::vec2 p = lo + (glm::vec2(x, y) + 0.5f) / float(kSize) * span;
            const float wear = std::max({worn(p - glm::vec2(0, pitch.y / 2 - 150), 260), worn(p + glm::vec2(0, pitch.y / 2 - 150), 260), 0.6f * worn(p, 300)});
            const float v = 0.7f * valueNoise(float(x) / 18, float(y) / 18, 0x51u) + 0.3f * valueNoise(float(x) / 6, float(y) / 6, 0xA7u) + 0.3f * wear;
            const bool onPitch = std::abs(p.x) < pitch.x / 2 + 60 && std::abs(p.y) < pitch.y / 2 + 60;
            out.rgba[(std::size_t(y) * kSize + x) * 4 + 3] = std::uint8_t(std::lround(255 * glm::smoothstep(0.70f, 0.80f, v) * onPitch));
        }
    return out;
}

} // namespace f99::presentation
