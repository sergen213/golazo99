#include "f99/presentation/weather.hpp"

#include "f99/sim/ball.hpp" // Math_sin16 0x44F300 / Math_cos16 0x44F370

#include <bit>

namespace f99::presentation {

namespace {

// 0x57D578: per depth layer {dx, dy} speed factors (constant data).
constexpr float kDir[5][2] = {{1, 1}, {1, 2}, {1, 3}, {1, 2}, {1, 3}};
constexpr int kWidth = 640, kX1 = 640; // 0x5B36F4 viewport width, 0x5B3700 = x0 + width

// 0x44B996 + fistp: frndint with the rounding control set to chop.
int chop(float v) { return int(v); }

} // namespace

int Weather::rand() { // 0x48534D
    seed = seed * 0x41C64E6Du + 0x3039u;
    return int(seed >> 16 & 0x7FFF);
}

void Weather::init(int weather, const View& view) {
    left_ = 0, right_ = kWidth, top_ = 0, bottom_ = 480; // 0x421F75: from the viewport
    type_ = 0;
    count_ = 0;
    if (weather == 2) {
        count_ = 0x186; // 0x122 without D3D
        type_ = 1;
        for (int i = 0; i < 500; ++i) spawnStreak(i, 1);
    } else if (weather == 3) {
        count_ = 0x177; // 0x113 without D3D
        type_ = 2;
        for (int i = 0; i < 500; ++i) spawnStreak(i, 2);
    } else if (weather == 4) {
        count_ = 0x37;
        type_ = 3;
        for (int i = 0; i < 500; ++i) spawnFlake(i);
    }
    shift_ = {};
    prev_ = view;
    frameMs_ = 1.0f; // 0x42203A
}

// 0x422CD8(EAX = i, EDX = type).
void Weather::spawnStreak(int i, int type) {
    Particle& q = p_[std::size_t(i)];
    int r = rand() % 100;
    q.layer = r < 40 ? rand() % 2 + 3 : r % 5;
    q.x = float(rand() % (right_ - left_) + left_);
    q.y = 0.0f >= frameMs_ ? float(rand() % (bottom_ - top_) + top_ + 10) : float(top_);
    q.colour = type == 1 ? 0x7C9194u : 0xAEC3C6u; // 0xFF7C9194 / 0xFFAEC3C6 & 0xFFFFFF (D3D)
    q.life = ((rand() % 100) * 16 + 1200) / (q.layer + 1);
    if (type == 1 || bottom_ > 0x1E0) { // 0x422F29
        q.speed = float(rand() % 80) * 0.1f + 5.0f;
        if (std::bit_cast<std::int32_t>(q.speed) < 0x41200000) { // < 10.0
            const int a = chop(q.speed * 190.0f * (1.0f / 13.0f)) & 0xFF;
            q.alpha = rand() % 20 + a - 10;
        } else q.alpha = (chop(q.speed * 225.0f * (1.0f / 13.0f)) & 0xFF) + 30;
        return;
    }
    q.speed = float(rand() % 70) * 0.1f + 4.0f;
    if (std::bit_cast<std::int32_t>(q.speed) < 0x41200000) {
        const int a = chop(q.speed * 160.0f * (1.0f / 11.0f)) & 0xFF;
        q.alpha = rand() % 50 + a - 25;
    } else q.alpha = (chop(q.speed * 225.0f * (1.0f / 11.0f)) & 0xFF) + 30;
    q.life = rand() % 300 + 200; // 0x422E7B
}

// 0x422ADC(EAX = i).
void Weather::spawnFlake(int i) {
    Particle& q = p_[std::size_t(i)];
    int r = rand() % 100;
    q.alpha = rand() % 100 + 0x9C;
    q.layer = r < 0x46 ? rand() % 2 + 3 : r % 5;
    q.x = float(rand() % (right_ - left_) + left_);
    q.y = 0.0f >= frameMs_ ? float(rand() % (bottom_ - top_) + top_ + 10) : float(rand() % 10 + top_);
    const std::uint32_t g = std::uint32_t(rand() % 100 + 0x96) & 0xFF;
    q.colour = g << 8 | g | g << 16 | 0xFF000000u;
    q.life = ((rand() % 100) * 16 + 0x4B0) / (q.layer + 1);
    q.speed = float(float(rand() % 0x5A) * 0.1f) + 2.0f;   // QWORD 0.1 / 2.0, rounded to single
    q.speed = q.speed / float(q.layer + 1) + 1.0f;
}

void Weather::update(const View& view, std::vector<Line>& lines, std::vector<Flake>& flakes) {
    const float scale = float(kWidth) / float(kX1); // 0x57D4DC
    const float dyaw = float(view.yaw - prev_.yaw); // 0x57D5A0 (0x57D5A4 = pitch delta, unused)
    const int ex = view.eyeX - prev_.eyeX, ez = view.eyeZ - prev_.eyeZ;
    const float c = float(sim::Math_cos16(view.yaw)) * (1.0f / 65536.0f);
    const float s = float(sim::Math_sin16(view.yaw)) * (1.0f / 65536.0f);
    const float lateral = float(-ex) * c + float(-ez) * s; // 0x4222D1
    prev_ = view;
    if (type_ < 1 || type_ > 3) return;
    const float sum = lateral + dyaw;
    for (int i = 0; i < 5; ++i) shift_[std::size_t(i)] = sum / (4.0f + float(i) * 0.75f) * scale; // 0x57D4F4 = 4
    const float m = frameMs_ * 0.03125f;
    const float span = float(right_ - left_);
    auto wrap = [&](float& x) {
        while (float(left_) > x) x = x + span;
        while (x > float(right_)) x = x - span;
    };
    auto inside = [&](const Particle& q) { return float(left_) < q.x && q.x < float(right_) && float(top_) < q.y && q.y < float(bottom_); };
    for (int i = 0; i < count_; ++i) {
        Particle& q = p_[std::size_t(i)];
        const std::size_t L = std::size_t(q.layer);
        if (type_ != 3) { // 0x422361
            const float mvx = kDir[L][0] * q.speed * m * scale;
            const float mvy = m * q.speed * scale; // [esp+8]
            q.x = q.x + shift_[L];
            q.x = mvx + q.x;
            q.y = q.y + mvy;
            wrap(q.x);
            if (inside(q)) { // 0x4224A0
                float k = 6.0f / float(q.layer + 1) + 3.0f;
                const float a = k * 0.75f * scale, b = k * 1.25f * scale;
                const float xa = q.x + a, yb = q.y + b;
                const std::uint8_t al = std::uint8_t(q.alpha);
                lines.push_back({chop(q.x), chop(q.y), chop(xa), chop(yb), q.colour, al});
                if (type_ == 2) lines.push_back({chop(1.0f + q.x), chop(q.y), chop(xa + 1.0f), chop(yb), q.colour, al}); // 0x422578
            }
            q.life = chop(float(q.life) - mvy);
            if (q.life < 1 || float(bottom_) < q.y || float(top_) > q.y) spawnStreak(i, type_);
        } else { // 0x4226B6
            const float mvx = kDir[L][0] * q.speed * m * scale;
            const float mvy = m * (kDir[L][1] * q.speed) * scale;
            q.x = q.x + shift_[L];
            q.x = mvx + q.x;
            q.y = mvy + q.y;
            wrap(q.x);
            if (inside(q)) flakes.push_back({q.layer, chop(q.x), chop(q.y), std::uint8_t(q.alpha)}); // 0x422880
            q.life = chop(float(q.life) - frameMs_);
            if (q.life < 1) q.alpha -= 0x19;
            if (float(top_) > q.y || float(bottom_) < q.y || q.alpha < 1) spawnFlake(i);
        }
    }
}

} // namespace f99::presentation
