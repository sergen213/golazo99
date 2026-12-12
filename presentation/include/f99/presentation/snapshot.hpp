#pragma once
// Render-only view of a match moment. The simulation (fixed point, 60 Hz) fills one snapshot per
// tick; the renderer interpolates two of them with the render alpha. Everything is float and in
// FIFA 99 game units: 1 unit = 1/16 ft, x across the pitch, y up, z along it (docs/reverse/SIMULATION.md).
// Angles use the game's convention: 1024 units per turn, 0 faces +z, direction = (sin a, 0, cos a).
#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace f99::presentation {

// The eight selectable in-game cameras, ids 0..7 = F1..F8 (Match_handleKeys 0x41AF54), plus mode 8,
// the replay orbit camera (OrbitCam_update 0x48D18C). See docs/MATCH_RENDERING.md.
enum class CameraMode : std::uint8_t { Tele, Sideline, Action, End, Stadium, Shoulder, Ball, Tower, Replay };
inline constexpr std::size_t kSelectableCameras = 8;
[[nodiscard]] const char* cameraName(CameraMode m);         // "tele", "sideline", ...
[[nodiscard]] bool parseCameraName(std::string_view s, CameraMode& out);

enum class Role : std::uint8_t { Outfield, Goalkeeper, Referee, Linesman };
enum class TimeOfDay : std::uint8_t { Day, Night };
// Pitch condition letter of the PITCH_<c><t>.FSH / TURFS__<c>.FSH files (docs/formats/STADIUM.md).
enum class Pitch : std::uint8_t { C, H, R, S, W };

// The exe's 16-slot skeleton pose (buffer 0x6757FC as 0x468220 leaves it): per slot the position
// and the quaternion (x, y, z, w) exactly as stored, 16.16 (positions are clip channels << 12).
struct ExePose {
    std::array<glm::vec3, 16> pos{};
    std::array<glm::vec4, 16> rot{};
};

struct PlayerView {
    glm::vec3 pos{};          // feet on the ground: y = 0 when standing
    float facing = 0;         // game angle units
    std::uint8_t team = 0;    // 0 / 1 (officials: ignored)
    Role role = Role::Outfield;
    std::uint8_t shirtNumber = 0; // 0 = the FCDB squad player's number for this slot
    std::int8_t skinTone = -1;    // 0..3; -1 = the FCDB squad player's skin tone
    std::int8_t lod = -1;     // forced model LOD 0..4 (shi, hig, med, low, slo); -1 = by distance
    std::uint16_t clip = 0;   // MOAI.VIV entry index
    float clipTime = 0;       // 60 Hz frames since the clip started (wraps over the clip length)
    bool mirror = false;      // play the clip mirrored left/right
    // Pose evaluated from the engine state (live play: sim::Anim_renderPose; replays: 0x504A18 /
    // 0x504BBC), facing baked in: [0] for LODs 1..3 (0x4609B4, cross-fades + head look), [1] for LOD 0
    // (0x460854, newest clip only), as 0x416FBC chooses. Without it the scene evaluates
    // clip/clipTime/mirror/facing like 0x460854 with `bodyScale` (0x503220).
    bool hasPose = false;
    std::array<ExePose, 2> pose{};
    std::int32_t bodyScale = 0x10000; // 16.16: player +0xB0 when +0xB4 is set, else 1.0 (0x468220)
    // 0x468220's return, render slot +0x304: clip channel 0 at the drawn key (live: 0x460854; replays:
    // record word +4 >> 16). Bits 3..5 / 6..8 hand shapes; 4 on the referee = the card in that hand.
    std::int32_t handFlags = 0;
    bool visible = true;
    // Indicator_drawGroundMarker 0x412D34 inputs: the controller marker's brightness in percent,
    // max(25, 100 - fatigue) with fatigue = attr[0x3E] * 100 / attr[0x3D] (0x478FF8), 25 when injured
    // (attr +0x40 bit 0); `ring` = player +0x22C bit 21 (render flag 0x200: blinking spb0 ring).
    std::uint8_t markerShade = 100;
    bool ring = false;
};

struct BallView {
    glm::vec3 pos{};  // centre; radius 5 units (DAT_006691d4)
    int rollPhase = 0; // 0..3, ball+0x94 (DAT_006691DC): (rollAcc >> 16) & 3, Ball_consumeTrajectory 0x47576C
    float heading = 0; // travel direction, game angle units (ball+0x98, DAT_006691E0)
    bool visible = true;
    // In a goalkeeper's hands (caught, carried, about to be thrown or kicked out): the enhanced 3D ball keeps its
    // orientation then instead of spinning. Live: the possessor is a keeper in State201 or holding it off the
    // ground; replays: derived from a keeper's hands being at the ball (no record field).
    bool held = false;
    // Jolt gameplay ball physics: the angular velocity the simulation gave its 5-unit ball (rad/s, about the world
    // axes of `pos`), which the enhanced 3D ball then shows. Not set with the exe's physics, in network games and in
    // replays (the exe's record has no room for it): the scene works a spin out of the ball's motion.
    bool spun = false;
    glm::vec3 spin{};
};

struct CameraView {
    CameraMode mode = CameraMode::Tele;
    // Replay orbit camera (mode 8) around the ball; defaults of Cam_init 0x45A128 (cam+0x6c..0x74).
    int orbitYaw = 0;       // 65536 per turn
    int orbitDist = 1120;   // game units
    int orbitElev = 0x500;  // 65536 per turn (7.03 deg)
};

// Camera director inputs: the match state the director (trigger handler 0x467268) and the automatic
// camera modes 12..24 read, as copied by Director_snapshot 0x467A44 / 0x4679CC into 0x666E24..0x666F48.
// Filled from the simulation by the app; replay snapshots leave `valid` false (no director then).
// Like 0x467A44, the director copies possessor/partner/taker data only while that pointer is set
// (stale otherwise), and the taker's side only when the taker is in slot 0.
struct DirectorView {
    bool valid = false;
    int phase = 9, phaseTeam = 0;     // 0x666EC0 / 0x666EBC (DAT_0065F22C / 0x65F24C)
    int restartType = 0;              // DAT_0065F23C (read directly by 0x467268)
    int gameMode = 0;                 // DAT_0065EEC8
    int phaseTeamHumans = 0;          // team[phaseTeam]+0x34C (0x65A61C + t * 0x3C8)
    int f258 = 0;                     // 0x666E38 (DAT_0065F258)
    glm::ivec3 ball{}, restartPos{}, setPieceAim{}; // 0x666F1C / 0x666F34 / 0x666EDC
    glm::ivec3 focus{};               // *DAT_0065F2B4 (trigger 0x1F, 0x467E5C)
    bool possessorValid = false;      // DAT_00669254 != 0
    glm::ivec3 possessorPos{};        // 0x666EC8 (possessor +0xD4)
    int possessorFacing = 0;          // 0x666ED4 (+0x130)
    int partner = 0;                  // DAT_0065F2D8 set-piece partner, index + 1 (0 = none)
    glm::ivec3 partnerPos{};          // 0x666EEC
    bool takerValid = false;          // DAT_0065F2D4 != 0
    glm::ivec3 takerPos{};            // 0x666F00
    int takerFacing = 0, takerSide = 0, takerSlot = 0; // 0x666F0C / team side / +0xC current slot
    int halfLength = 0, halfWidth = 0; // 0x666E40 / 0x666E44
    glm::ivec3 penSpot[2]{};          // 0x666E5C / 0x666E68 (0x65F398 / 0x65F3A4)
    int frames = 2;                   // DAT_0065F1E0 60 Hz frames of the tick
    int frameCounter = 0;             // DAT_0065F1D4
    int teamSide[2] = {0, 1};         // 0x666E24 / 0x666E28: team +4 attack side (0x65A2D4 / 0x65A69C)
    int possessorSide = 0;            // 0x666ED8: possessor's team side (stale like possessorPos)
    bool lastToucherValid = false;    // 0x666F40: DAT_0066846C != 0
    int lastToucherSide = 0;          // 0x666F44: last toucher's team side
    bool goalState = false;           // 0x46797C: status 0x65F228 & 0x18 and 0x65F279 & 8 (Ball Cam centre reset)
};

struct HudView {
    std::array<int, 2> score{};
    float clockSeconds = 0;               // game clock shown on the scoreboard
    int period = 0;                       // 0/1 halves ("%d" of period + 1), 2/3 extra time ("ET (1)"/"ET (2)")
    std::array<std::string, 2> teamNames; // short names / abbreviations
    std::array<int, 2> controlled{-1, -1}; // player index controlled by user 1 / 2 (indicator arrows)
    // Options defaults 0x44E294: Radar (+0x2A, 0x633014) and Player Numbers (+0x2B, 0x633015) off.
    bool radar = false, scoreboard = true, numbers = false;
    int openingTick = -1; // PUTEAMS: 30 Hz ticks since the opening kick-off trigger
    // Visual Indicators option (+0x29, 0x633013, default on, 0x44E294): enables the off-ball runner marker.
    bool indicators = true;
    // DAT_0057BA64 (0x411F7C..0x411FA1 / 0x412B1D): ground markers and off-screen arrows are drawn. Cleared by the
    // app while an in-match menu is up (0x43D608: 0x62D4E4 / 0x57EC88 / 0x57EC80) and in replays (0x44D734);
    // the scene also clears it while 0x4172F0(1) holds (cutScene, or the 2-frame tail after cutEnds changes).
    bool markers = true;
    // Trigger handler 0x4172C0: 0x2D (cut-scene start) sets DAT_005B3404 = 1; 0x2E clears it and sets the
    // 2-frame countdown DAT_005B3400 = 2, which Radar_draw 0x417720 runs down once per rendered frame.
    bool cutScene = false;     // DAT_005B3404
    std::uint32_t cutEnds = 0; // number of 0x2E triggers seen (each restarts the countdown)
    bool replay = false;       // 0x44D734: a replay is showing
    bool radarBlocked = false; // Radar_draw 0x417751..0x4177A8 match-state exits (phase / status / mode, set by the app)
    // Blinking main marker (0x412D9F): team+0x1B8 (team 0, else team 1) when that player is human controlled.
    int keyPlayer = -1;
    // spt3 highlight (render flag 0x80): DAT_0065F29C, the IGT off-ball runner (Indicators option only).
    int highlight = -1;
    // 100 Hz timer DAT_0065FAA4 (MatchLoop_tickTimerCallback 0x41B704 counts it): the markers' 20-count blinks.
    std::uint32_t timer100 = 0;
};

// Set-piece aim (block 0x632F20..0x632F30, SetPiece module 0x44C3E0 / 0x44C7F4): SetPiece_drawAimArrow
// 0x4021E8 (shadow arroshad.pc) and 0x402348 (3darrow.pc) draw it while DAT_00632F20 is set; the target
// crosshair tgt<controller> (0x4133D4) marks the aim point 0x65F2C4 while the set-piece mode 0x65F2B8 is 3.
struct AimView {
    bool on = false;          // DAT_00632F20 != 0 (aiming player)
    int angle = 0;            // DAT_00632F24, 1024 per turn
    int spin = 0;             // DAT_00632F28, -0xAB..0xAB
    int loft = 0;             // DAT_00632F2C
    int power = 0;            // DAT_00632F30, 16.16
    bool target = false;      // DAT_0065F2B8 == 3
    glm::ivec3 targetPos{};   // DAT_0065F2C4..CC
    int targetSprite = 0;     // tgt<n>: the ball possessor's controller (4 = remote), else 0
};

struct MatchSnapshot {
    std::array<PlayerView, 22> players{}; // 0..10 team 0, 11..21 team 1
    std::array<PlayerView, 3> officials{};
    std::uint8_t officialCount = 1;
    BallView ball;
    int possessor = -1;                    // player index holding the ball (cameras lead ahead of him)
    std::array<std::int8_t, 2> attackDir{1, -1}; // +1: team attacks +z (DAT_0065F3E4)
    CameraView camera;
    TimeOfDay time = TimeOfDay::Day;
    Pitch pitch = Pitch::C;
    std::uint8_t pitchSize = 2; // Pitch_setDimensions index (0..3; 4 = 2)
    HudView hud;
    int phase = 9; // match phase DAT_0065F22C (0 = kick-off waiting, 9 = in play); gates the camera's possession lead
    int card = 0;  // DAT_0065E01C: 0 none, 1 yellow, 2 red (the referee's card colour, 0x411824)
    DirectorView dir;
    AimView aim;
    double effectsSeconds = 0; // Enhanced presentation only: fractional simulation / replay time, not the HUD timer
};

// Game pitch dimensions for a size index (Pitch_setDimensions 0x455930): {width (x), length (z)}.
[[nodiscard]] glm::vec2 pitchDimensions(std::uint8_t sizeIndex);

// Positions, angles (shortest arc), clip times (same clip) and the camera target are interpolated;
// discrete fields come from `b`, the newer snapshot. alpha 0 = a, 1 = b.
[[nodiscard]] MatchSnapshot interpolate(const MatchSnapshot& a, const MatchSnapshot& b, float alpha);
[[nodiscard]] float lerpAngle(float a, float b, float alpha); // game angle units, result in [0, 1024)

} // namespace f99::presentation
