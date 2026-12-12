#include "match_demo.hpp"

#include <cmath>
#include <numbers>

namespace f99::app {

using namespace f99::presentation;

namespace {

// Kick-off line-up of the default friendly (Manchester Utd 4-4-2 kicking off, AC Milan 3-4-3), the settled
// positions and facings (1024/turn) of the ported simulation while it waits at the kick-off (phase 0,
// SimRunner seed 1, tick 600): Formation_kickoffSlotPosition 0x4CFA18 per team formation, the kick-off pair
// at their walk targets (taker State180 0x535F4A, partner State181 0x536088). The demo used to assume 4-4-2
// for both sides, which put AC Milan's back line and forwards off the original capture (cam_5_stadium).
// Order: GK, then outfield players by formation slot.
struct Slot {
    int x, z, facing;
};
constexpr Slot kLineUp[2][11] = {{{0, -2191, 0},
                                  {888, -1271, 925},
                                  {232, -1271, 994},
                                  {-270, -1301, 33},
                                  {-965, -1271, 106},
                                  {1274, -605, 840},
                                  {309, -636, 950},
                                  {-270, -726, 58},
                                  {-1274, -605, 184},
                                  {32, -6, 798},
                                  {-128, -16, 236}},
                                 {{0, 2191, 512},
                                  {-581, 1451, 450},
                                  {-77, 1301, 502},
                                  {537, 1421, 571},
                                  {-966, 664, 354},
                                  {-386, 757, 435},
                                  {193, 726, 554},
                                  {1047, 665, 676},
                                  {-730, 211, 302},
                                  {0, 404, 512},
                                  {653, 302, 698}}};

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
            const Slot& s = kLineUp[t][i];
            PlayerView& p = snapshot.players[std::size_t(t * 11 + i)];
            p.pos = {float(s.x), 0, float(s.z)};
            p.facing = float(s.facing);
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
    snapshot.effectsSeconds += 2.0 / 60;
    for (auto& p : snapshot.players) p.clipTime += 2;
    for (auto& p : snapshot.officials) p.clipTime += 2;
    camera.tick(snapshot, 2);
}

void MatchDemo::settle(int ticks) {
    for (int i = 0; i < ticks; ++i) tick();
}

const render::Frame& MatchDemo::frame(bool enhanced) {
    if (camera.takeCut()) scene->markCut();
    scene->setFrameMs(16); // Original screen-space weather assumes 60 Hz presents; Enhanced uses the demo ticks
    return scene->build(snapshot, camera.camera(), enhanced, camera.yaw());
}

} // namespace f99::app
