#include "f99/presentation/snapshot.hpp"

#include <cmath>

namespace f99::presentation {

namespace {
constexpr std::array<const char*, 9> kCameraNames = {"tele", "sideline", "action", "end", "stadium", "shoulder", "ball", "tower", "replay"};

PlayerView lerp(const PlayerView& a, const PlayerView& b, float t) {
    PlayerView r = b;
    r.pos = glm::mix(a.pos, b.pos, t);
    r.facing = lerpAngle(a.facing, b.facing, t);
    if (a.clip == b.clip && a.mirror == b.mirror && b.clipTime >= a.clipTime) r.clipTime = a.clipTime + (b.clipTime - a.clipTime) * t;
    if (a.hasPose && b.hasPose) // exact at t = 0 / 1; quaternions taken in b's hemisphere
        for (std::size_t k = 0; k < r.pose.size(); ++k)
            for (std::size_t s = 0; s < 16; ++s) {
                const glm::vec4 qa = glm::dot(a.pose[k].rot[s], b.pose[k].rot[s]) < 0 ? -a.pose[k].rot[s] : a.pose[k].rot[s];
                r.pose[k].pos[s] = glm::mix(a.pose[k].pos[s], b.pose[k].pos[s], t);
                r.pose[k].rot[s] = glm::mix(qa, b.pose[k].rot[s], t);
            }
    return r;
}
} // namespace

const char* cameraName(CameraMode m) { return kCameraNames[std::size_t(m)]; }

bool parseCameraName(std::string_view s, CameraMode& out) {
    for (std::size_t i = 0; i < kCameraNames.size(); ++i)
        if (s == kCameraNames[i]) return out = CameraMode(i), true;
    return false;
}

glm::vec2 pitchDimensions(std::uint8_t idx) {
    switch (idx) { // Pitch_setDimensions 0x455930 (docs/reverse/SIMULATION.md section 5)
    case 0: return {4080, 5664};
    case 1: return {3840, 5376};
    case 3: return {3600, 4800};
    default: return {3648, 5088}; // 2 (default) and 4
    }
}

float lerpAngle(float a, float b, float t) {
    float d = std::remainder(b - a, 1024.0f); // shortest arc in [-512, 512]
    float r = std::fmod(a + d * t, 1024.0f);
    return r < 0 ? r + 1024.0f : r;
}

MatchSnapshot interpolate(const MatchSnapshot& a, const MatchSnapshot& b, float t) {
    MatchSnapshot r = b;
    for (std::size_t i = 0; i < r.players.size(); ++i) r.players[i] = lerp(a.players[i], b.players[i], t);
    for (std::size_t i = 0; i < r.officials.size(); ++i) r.officials[i] = lerp(a.officials[i], b.officials[i], t);
    r.ball.pos = glm::mix(a.ball.pos, b.ball.pos, t);
    r.ball.heading = lerpAngle(a.ball.heading, b.ball.heading, t);
    // A seek or a change of timeline has no intermediate effects samples.
    if (a.hud.replay == b.hud.replay && std::abs(b.effectsSeconds - a.effectsSeconds) <= 0.25)
        r.effectsSeconds = std::lerp(a.effectsSeconds, b.effectsSeconds, double(t));
    if (b.hud.clockSeconds >= a.hud.clockSeconds) r.hud.clockSeconds = a.hud.clockSeconds + (b.hud.clockSeconds - a.hud.clockSeconds) * t;
    return r;
}

} // namespace f99::presentation
