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
    bool visible = true;
};

struct BallView {
    glm::vec3 pos{};  // centre; radius 5 units (DAT_006691d4)
    int rollPhase = 0; // 0..3, ball+0x94 (DAT_006691DC): (rollAcc >> 16) & 3, Ball_consumeTrajectory 0x47576C
    float heading = 0; // travel direction, game angle units (ball+0x98, DAT_006691E0)
    bool visible = true;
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
};

struct HudView {
    std::array<int, 2> score{};
    float clockSeconds = 0;               // game clock shown on the scoreboard
    int period = 0;                       // 0/1 halves ("%d" of period + 1), 2/3 extra time ("ET (1)"/"ET (2)")
    std::array<std::string, 2> teamNames; // short names / abbreviations
    std::array<int, 2> controlled{-1, -1}; // player index controlled by user 1 / 2 (indicator arrows)
    // Options defaults 0x44E294: Radar (+0x2A, 0x633014) and Player Numbers (+0x2B, 0x633015) off.
    bool radar = false, scoreboard = true, numbers = false;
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
    DirectorView dir;
};

// Game pitch dimensions for a size index (Pitch_setDimensions 0x455930): {width (x), length (z)}.
[[nodiscard]] glm::vec2 pitchDimensions(std::uint8_t sizeIndex);

// Positions, angles (shortest arc), clip times (same clip) and the camera target are interpolated;
// discrete fields come from `b`, the newer snapshot. alpha 0 = a, 1 = b.
[[nodiscard]] MatchSnapshot interpolate(const MatchSnapshot& a, const MatchSnapshot& b, float alpha);
[[nodiscard]] float lerpAngle(float a, float b, float alpha); // game angle units, result in [0, 1024)

} // namespace f99::presentation
