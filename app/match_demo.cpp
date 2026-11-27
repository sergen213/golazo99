#include "match_demo.hpp"

#include <cmath>
#include <numbers>

namespace f99::app {

using namespace f99::presentation;

namespace {

// Kick-off line-up, 4-4-2, pitch size 2, side 0 (defends -z). Computed from G99KO.FMT (GEN4TBLS.T)
// with the exact integer recipe of Formation_kickoffSlotPosition 0x4CFA18 (scales 38.6126 / 30.2632,
// Formation_spread 0x4CE758); see docs/MATCH_RENDERING.md. Side 1 is (-x, -z). Order: GK, D0..D3, M0..M3, F0, F1.
struct Slot {
    int x, z, faceBall; // faceBall: angle (1024/turn) toward the centre spot for side 0
};
// F0/F1 are then replaced by the kick-off pair's walk targets: taker State180 0x535F4A (ball +-0x20 x toward
// his own side, -6 z; the clip-0x151 branch is skipped when that clip exists), partner State181 0x536088
// (x -+0x80 away from the taker's target, -0x10 z). Both face the ball.
constexpr Slot kKicking[11] = {{0, -2300, 0},    {541, -1271, 958}, {232, -1271, 995}, {-270, -1301, 33}, {-618, -1271, 74}, {1081, -605, 851},
                               {309, -636, 950}, {-270, -726, 58},  {-1081, -605, 173}, {32, -6, 798},    {-128, -16, 236}};
constexpr Slot kDefending[11] = {{0, -2361, 0},    {656, -1392, 952}, {232, -1453, 998}, {-193, -1422, 22}, {-618, -1392, 68}, {965, -666, 866},
                                 {386, -757, 947}, {-193, -726, 42},  {-1043, -666, 163}, {348, -212, 857}, {-270, -303, 119}};

} // namespace

MatchDemo::MatchDemo(render::Renderer& r, const std::filesystem::path& gameDir, const MatchSetup& setup, CameraMode mode) : data(gameDir) {
    scene = std::make_unique<MatchScene>(r, data, setup);
    const std::uint16_t idle = scene->clipIndex("FSTNDA1"); // AISEQS 358, Anim_resetToIdle 0x4CC918
    snapshot.time = setup.time;
    snapshot.pitch = setup.pitch;
    snapshot.pitchSize = setup.pitchSize;
    snapshot.attackDir = {1, -1};
    for (int t = 0; t < 2; ++t)
        for (int i = 0; i < 11; ++i) {
            const Slot& s = (t == 0 ? kKicking : kDefending)[i];
            PlayerView& p = snapshot.players[std::size_t(t * 11 + i)];
            float sign = t == 0 ? 1.0f : -1.0f;
            p.pos = {sign * float(s.x), 0, sign * float(s.z)};
            p.facing = float(t == 0 ? s.faceBall : (s.faceBall + 512) & 1023);
            p.team = std::uint8_t(t);
            p.role = i == 0 ? Role::Goalkeeper : Role::Outfield;
            p.clip = idle;
            p.clipTime = float((t * 11 + i) * 7 % 32); // desynchronised idles
        }
    // Referee at his kick-off target (Referee_onPhase 0x470C80 case 0: (goal width 0x65F358 = 384, 0, 0)), facing the ball.
    PlayerView& ref = snapshot.officials[0];
    ref.pos = {384, 0, 0};
    ref.facing = 768;
    ref.role = Role::Referee;
    ref.clip = idle;
    snapshot.officialCount = 1;
    snapshot.ball.pos = {0, 0, 0};
    snapshot.possessor = 9; // the kick-off taker (SetPiece_begin 0x44C3E0 gives him possession)
    snapshot.phase = 0;     // kick-off waiting: Match_resetPhase 0x454CFC via MatchSeq_takeRestart 0x472ED8
    snapshot.hud.controlled = {9, -1};
    snapshot.hud.teamNames = scene->teamNames();
    snapshot.camera.mode = mode;
    camera.setMode(mode);
    // The kick-off wait follows director event 0x14 with restart type 0 (0x467268 -> mode 19, whose init
    // 0x48C334 arms the possession-lead gate); mode 19 runs the selected camera's update.
    camera.onTrigger(0x14, DirectorView{});
}

void MatchDemo::tick() {
    for (auto& p : snapshot.players) p.clipTime += 2;
    for (auto& p : snapshot.officials) p.clipTime += 2;
    camera.tick(snapshot, 2);
}

void MatchDemo::settle(int ticks) {
    for (int i = 0; i < ticks; ++i) tick();
}

const render::Frame& MatchDemo::frame(bool enhanced) {
    scene->setFrameMs(16); // shortcut: assumes 60 Hz presents for the weather particles; the demo has no frame clock
    return scene->build(snapshot, camera.camera(), enhanced, camera.yaw());
}

} // namespace f99::app
