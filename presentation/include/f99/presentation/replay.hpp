#pragma once
// Instant replay as the exe does it (docs/REPLAY_CUTSCENES.md):
//  * ReplayRecord: the per-tick record FUN_004688CC builds (0x2F4 bytes, zeroed first by
//    FUN_0044BEC4), which the renderer also reads (Players_draw 0x411F64 via FUN_00468370).
//  * ReplayBuffer: the 64 KiB ring (Match_run 0x40A715 -> 0x44D470(EAX = 0x10000)) of records
//    delta-encoded against the previous one (0x44DFDC / 0x44E0A0), recorded once per game tick by
//    0x44DD44, played back by stepping deltas backwards (0x44D744) and forwards (0x44D8C4).
//  * ReplayDirector: recorder trigger handlers (0x468154), the auto-replay request (0x436490), the
//    playback position/speed (0x4365F8 / 0x436578 / 0x436698) and the tick-mode switch of
//    MatchLoop_selectMode 0x41BA40 (mode 0 play, 2 auto replay).
#include "f99/presentation/snapshot.hpp"
#include "f99/sim/anim.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace f99::presentation {

namespace rec { // record layout (FUN_004688CC)
inline constexpr std::size_t kSize = 0x2F4;
inline constexpr std::size_t kAnimTeam0 = 0x000, kAnimTeam1 = 0x108, kAnimRef = 0x210, kAnimBlock = 0x18;
inline constexpr std::size_t kPosTeam0 = 0x228, kPosTeam1 = 0x280, kPosBlock = 8; // i16 x, y, z, animFacing (+0xC8)
inline constexpr std::size_t kPosRef = 0x2D8;  // i16 x, y, z, animFacing (0x66765C)
inline constexpr std::size_t kBall = 0x2E0;    // i16 x, y, z (0x669148), roll 0x6691DC, heading 0x6691E0
inline constexpr std::size_t kCounts = 0x2EA;  // u16: team0 count | team1 count << 4 | 0x669200 << 8 | 0x669204 << 12
inline constexpr std::size_t kFrame = 0x2EC;   // i32 total frames 0x65F1D4 (negated after a recording break)
inline constexpr std::size_t kDeltaShorts = 0x5E * 4; // 0x44DFDC encodes the first 0x2F0 bytes
} // namespace rec

struct ReplayRecord {
    std::array<std::uint8_t, rec::kSize> b{};

    [[nodiscard]] std::int16_t s16(std::size_t o) const { return std::int16_t(b[o] | b[o + 1] << 8); }
    [[nodiscard]] std::uint16_t u16(std::size_t o) const { return std::uint16_t(b[o] | b[o + 1] << 8); }
    [[nodiscard]] std::uint32_t u32(std::size_t o) const { return b[o] | b[o + 1] << 8 | b[o + 2] << 16 | std::uint32_t(b[o + 3]) << 24; }
    [[nodiscard]] std::int32_t s32(std::size_t o) const { return std::int32_t(u32(o)); }
    void set16(std::size_t o, int v) { b[o] = std::uint8_t(v), b[o + 1] = std::uint8_t(v >> 8); }
    void set32(std::size_t o, std::uint32_t v) { for (int i = 0; i < 4; ++i) b[o + i] = std::uint8_t(v >> (8 * i)); }
    [[nodiscard]] int count(int team) const { return (u16(rec::kCounts) >> (4 * team)) & 0xF; }
    [[nodiscard]] std::int32_t frame() const { return s32(rec::kFrame); }
    bool operator==(const ReplayRecord&) const = default;
};

// One engine instance as FUN_00504730 reads it (instance +0x08/+0x0C head yaw/pitch, +0x20 flags,
// +0x28 time, +0x44 weight, +0x50 angle, +0x94 clip name record (+0x0A index)) plus FUN_00460818 (foot
// flags of the current key).
struct RecordAnimSource {
    std::int32_t headYaw = 0, headPitch = 0;
    std::uint32_t flags = 0;
    std::int32_t time = 0, weight = 0x10000, angle = 0;
    std::uint16_t clip = 0;
    std::int32_t feet = 0;
};
// Writes the 0x18-byte anim block at `off`: no instance -> zero block 0x58E960; one instance
// (kind bits 01, 0x50476A..); a cross-fading pair, newest + its partner +0x04 (kind 10, 0x504859..).
void encodeRecordAnim(ReplayRecord& r, std::size_t off, const RecordAnimSource* newest, const RecordAnimSource* partner);

struct RecordAnim {
    int kind = 0;          // +4 bits 14..15: 0 none, 1 one instance, 2 cross-fade pair
    bool mirror = false;   // bit 0
    int weight = 0;        // bits 1..7: 7-bit weight (0x20 for one instance)
    std::uint16_t clip = 0; // bits 8..19: clip name record +0x0A index
    std::int32_t time = 0;  // bits 20..31 << 6: 8.8 frames at quarter-frame resolution
    int angle = 0;          // +4 bits 0..13
    int feet = 0;           // +6
    bool mirror2 = false;   // partner (+0x0C dword, +0x10 angle)
    std::uint16_t clip2 = 0;
    std::int32_t time2 = 0;
    int angle2 = 0;
};
[[nodiscard]] RecordAnim decodeRecordAnim(const ReplayRecord& r, std::size_t off);

// Identity of each team list slot (the record stores objects in team-list order; the renderer
// pairs them with the live player objects, so a replay shows today's shirt in that slot).
struct RecordIdentity {
    std::array<std::array<PlayerView, 11>, 2> slot{}; // team, role, shirt number, skin tone; pos/anim ignored
};
// Record(s) -> snapshot, FUN_00468370: positions of `a` interpolated toward `b` by alpha16 when
// `interpolate` (replay playing, both frames >= 0, alpha != 0); anim words and the ball's roll/heading
// from `a`. `clips` maps record clip indices (AISEQS name table) to MOAI.VIV entries (0xFFFF = none).
// With `anim` (the AISEQS clips, decoded) every view also gets the exe's replay pose recordPose().
// Static fields (time of day, pitch, HUD, camera) come from `base`; possessor is -1 in a replay
// (Cam_getPossessor 0x4C2E50 returns 0 while 0x57F5D4 is set).
[[nodiscard]] MatchSnapshot snapshotOfRecord(const ReplayRecord& a, const ReplayRecord& b, int alpha16, bool interpolate,
                                             const RecordIdentity& id, std::span<const std::uint16_t> clips, const MatchSnapshot& base,
                                             const sim::AnimData* anim = nullptr);
// The replay branch of 0x468220 for the anim block at `off`: 0x504A18 (record `a`) or, when
// `interpolate`, 0x504BBC (`a` blended toward `b` by alpha16, head yaw / pitch lerped), on the
// AAAAAA scratch `base`, then 0x503220 with `bodyScale`.
[[nodiscard]] sim::AnimPose recordPose(const sim::AnimPose& base, const sim::AnimData& anim, const ReplayRecord& a,
                                       const ReplayRecord& b, std::size_t off, bool interpolate, int alpha16,
                                       sim::Fixed bodyScale);

// Delta codec 0x44DFDC / 0x44E0A0: entry = u16 BE length, 0x5E flag bytes (2 bits per short:
// 00 same, 01 i8, 10 BE i16; first short in the top bits), then the deltas `cur - prev`.
std::size_t encodeRecordDelta(const ReplayRecord& prev, const ReplayRecord& cur, std::uint8_t* out); // returns length
void applyRecordDelta(ReplayRecord& r, const std::uint8_t* entry, bool forward); // forward: +=, else -=

class ReplayBuffer {
public:
    static constexpr std::size_t kBytes = 0x10000, kGuard = 0x354;

    ReplayBuffer() : ring_(kBytes) { reset(); }
    void reset(); // 0x44D610 (stops playback first, 0x44DBC8)

    // Recording, 0x44DD44: fill the returned (zeroed) record, then commit. While paused (0x57F5D8) the
    // record goes to the spare buffer (shown live, never encoded).
    ReplayRecord& beginRecord();
    void commitRecord();
    void setPaused(bool paused);   // 0x44DE58 (EAX 1 pause / 0 resume: the next record's frame is negated)
    void resetLengthCounter() { lenCounter_ = 0; } // 0x44DEC0
    [[nodiscard]] std::int32_t lengthCounter16() const { return lenCounter_ > 0x7FFF0000 ? 0x7FFF0000 : lenCounter_ << 16; } // 0x44DECC
    [[nodiscard]] bool paused() const { return paused_; }

    // Playback of the live ring (0x44DAB0 with EAX = 0): returns frames available (count + 1) or 0.
    // `snap` is set when the camera reset flags 0x400040 are raised.
    int start();
    bool stop();                       // 0x44DBC8 (EAX = -1); camera reset 0x400002
    int stepBack(std::int32_t amount16);    // 0x44D744: -1 not playing, 1 at the first frame
    int stepForward(std::int32_t amount16); // 0x44D8C4: -1 nothing to do, 1 at the end
    [[nodiscard]] bool playing() const { return playing_; }       // 0x57F5D4
    [[nodiscard]] const ReplayRecord& current() const;            // DAT_00632F4C
    [[nodiscard]] const ReplayRecord& next() const { return next_; } // DAT_00632F58
    [[nodiscard]] std::int32_t alpha16() const { return alpha_; } // DAT_0057F5E4
    [[nodiscard]] bool jumped() const { return (flags_ & 2) != 0; } // 0x57F5E8 bit 1 (camera snap)
    [[nodiscard]] int frames() const { return count_ + 1; }       // 0x44D73C
    [[nodiscard]] int position() const { return pos_; }           // 0x57F5C8
    [[nodiscard]] std::size_t ringBytes() const;                  // bytes between oldest and write
    // Highlight block 0x44DC3C (EAX = frames, EBX = max bytes): u32 n, the latest record (0x2F4), then the
    // newest n delta entries in ring order (0x44DEEC); n shrinks until it fits. Empty when nothing is recorded.
    [[nodiscard]] std::vector<std::uint8_t> exportBlock(int frames, std::size_t maxBytes = kBytes) const;
    // 0x44DAB0 with EAX = a loaded block (highlight type 3): the block's entries replace the ring for
    // playback (table 0x44E1C8). Returns frames available (n + 1) or 0. The block must outlive playback.
    int startBlock(std::span<const std::uint8_t> block);

private:
    std::size_t entrySize(std::size_t off) const { return std::size_t(ring_[off]) << 8 | ring_[off + 1]; }
    void markJump(const ReplayRecord& r) { if (r.frame() < 0) flags_ |= 2; }

    std::vector<std::uint8_t> ring_;
    std::size_t write_ = 0, oldest_ = 0; // 0x632F50 / 0x632F74 (offsets into the ring)
    int count_ = -1;                     // 0x57F5C0
    std::array<ReplayRecord, 2> rec_{};  // 0x632F60[2]
    int cur_ = 0;                        // 0x57F5CC: rec_[cur_] = latest (0x632F70), rec_[cur_ ^ 1] = previous (0x632F54)
    bool paused_ = false;                // 0x57F5D8
    std::uint32_t flags_ = 0;            // 0x57F5E8: 1 next record breaks, 2 jump in playback
    std::int32_t lenCounter_ = 0;        // 0x57F5E0
    // playback
    bool playing_ = false;               // 0x57F5D4
    int total_ = 0, pos_ = 0;            // 0x57F5C4 / 0x57F5C8
    std::int32_t alpha_ = 0;             // 0x57F5E4
    ReplayRecord play_{}, next_{};       // 0x632F6C / 0x632F68
    std::vector<std::size_t> table_;     // 0x632F40: delta k turns frame k into frame k + 1
    const std::uint8_t* src_ = nullptr;  // bytes table_ indexes: the ring or a loaded block
};

// Highlight files user\replay%02.2d.sav: save FUN_004369EC (written by 0x42EDD4), load FUN_00436788.
// Layout: +0x00 the caller's 8-dword header (+0x1C magic 'FIFA' 0x46494641, set by 0x43BA1C), +0x20
// CRC-16 0x4994D0 of the next 0x10AD8 bytes, +0x24 the replay block (0x44DC3C, at most 0x10000
// bytes, zero padded), +0x10024 the 0xAB8-byte match block 0x5A3328 (0x402FEC / restored by 0x403238).
namespace highlight {
inline constexpr std::uint32_t kMagic = 0x46494641;
inline constexpr std::size_t kHeader = 0x20, kData = 0x10000, kExtra = 0xAB8, kFileSize = 0x24 + kData + kExtra;
using Header = std::array<std::uint32_t, 8>;
// 0x4994D0: CRC-16/ARC (table 0x586888 = poly 0xA001 reflected), initial value 0xFBEA.
[[nodiscard]] std::uint32_t checksum(std::span<const std::uint8_t> bytes);
[[nodiscard]] std::vector<std::uint8_t> encode(const Header& header, std::span<const std::uint8_t> block,
                                               std::span<const std::uint8_t> extra);
struct File {
    Header header{};
    std::vector<std::uint8_t> block; // kData bytes: u32 n, record, entries (then padding)
    std::vector<std::uint8_t> extra; // kExtra bytes
};
// 0x436788: -1 unreadable (caller), magic != 'FIFA' -> nullopt, checksum mismatch (-2) -> nullopt.
[[nodiscard]] std::optional<File> decode(std::span<const std::uint8_t> file);
} // namespace highlight

// Replay control (0x436490..0x436698 state 0x62C74E..0x62C768) and the auto-replay part of the match
// tick-mode machine (MatchLoop_selectMode 0x41BA40 / MatchLoop_stepTick 0x41B8AC).
class ReplayDirector {
public:
    enum class Mode { Play = 0, User = 1, Auto = 2 }; // tick modes 0 / 1 / 2 (DAT_0057C618)

    ReplayBuffer buffer;

    // Trigger fired by the simulation (PTR 0x581BB0). `autoReplayOption` = options +0x25 (0x63300F);
    // `gameMode` = 0x65EEC8 (1 = training: no auto replay). Recorder handlers 0x468154 and 0x436490.
    void onTrigger(int id, std::int32_t frame, bool autoReplayOption, int gameMode, int restartType);
    // Ticked recorder handlers (0x474C20): evaluated by SeqTrigger_busy polls; `pollingSeq` tells
    // which trigger the running sequence polls this tick (app::pollingTrigger).
    void pollTicked(int pollingTrigger, std::int32_t frame, int restartType, int gameMode);

    // MatchLoop_selectMode for modes 0/2: call at the start of each tick (`skip` = pad button query
    // 0x460E44(0xD) pressed). Returns the tick mode to run.
    Mode selectMode(bool skip);
    // Replay tick (MatchLoop_stepTick mode 2: 0x436578(0x10000); mode 1: 0x436578(speed)).
    void stepReplay();
    // User replay (pause menu Replay: 0x4365F8 with type 0) and its speed (0x436530, 16.16 records per
    // tick, negative = rewind).
    void startUser();
    void stopUser();
    // Loaded highlight (0x436788 sets type 3; 0x4365F8 plays the block through 0x44DAB0 at the user
    // speed, tick mode 1). Returns false when the block has no frames.
    bool startLoaded(std::vector<std::uint8_t> block);
    void setSpeed(std::int32_t speed16) { speed_ = speed16; }
    [[nodiscard]] std::int32_t speed() const { return speed_; }
    [[nodiscard]] int progressPercent() const; // 0x436540
    [[nodiscard]] Mode mode() const { return mode_; }
    [[nodiscard]] int type() const { return type_; } // 0x62C751: 0 none, 1 auto, 3 loaded
    // Camera dt (16.16 frames) of the last replay tick: frame difference of the interpolated record
    // frame counter (Cam_getFrames16 0x4C2E90 -> 0x468D54 / 0x544630).
    [[nodiscard]] int cameraFrames() const { return camFrames_; }
    // Edge flags for the presentation camera: save/restore the gameplay camera (0x436D00 / 0x436D5C)
    // and snap requests (0x589C50 |= 0x400040 / 0x400002).
    bool startedAuto = false, stoppedAuto = false;
    // True while a tick-mode switch is in progress: the tick runs neither the sim nor a replay step.
    [[nodiscard]] bool holding() const { return hold_ > 0; }

private:
    void begin();           // 0x4365F8
    void end();             // 0x436698
    int advance(std::int32_t step16); // 0x436578

    Mode mode_ = Mode::Play;
    int type_ = 0;          // 0x62C751
    int status_ = 0;        // 0x62C752: 1 end reached, 2 stopped
    bool armed_ = false;    // 0x62C753
    bool active_ = false;   // 0x62C750
    std::int32_t speed_ = 0, autoLen_ = 0, length_ = 0, pos16_ = 0; // 0x62C758 / 0x62C75C / 0x62C760 / 0x62C764
    std::int32_t lastFrame_ = 0, lastFrac_ = 0; int camFrames_ = 0; // 0x6A3AD0 / 0x6A3AD8
    int hold_ = 0; // ticks left in the tick-mode switch (modes 3 / change ticks): nothing runs
    struct Ticked { int id; std::int32_t fired; bool active; };
    std::vector<Ticked> ticked_;
    std::vector<std::uint8_t> loaded_; // 0x62C76C: loaded highlight block (type 3)
};

} // namespace f99::presentation
