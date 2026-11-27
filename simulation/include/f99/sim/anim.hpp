#pragma once
// Animation engine of FIFA99.EXE v1.1 as the match simulation uses it (owner: SpAnim, anim.cpp).
// All player movement is root motion read from MOAI.VIV clips through the AISEQS.TBI sequence
// table. The engine (0x45F000..0x461000, state block 0x65FFAC) plays clip *instances*; a player's
// AnimCtl (player+0x64, player.hpp) owns a short list of them (crossfades). Movement reads key
// channels 0..8 of a clip (stored raw in every key block, compressed or not); the skeleton
// (Anim_evalSkeleton / Anim_poseExtent, skeleton.cpp) also reads the triplet / quaternion channels 9..:
//   ch0 foot flags, ch1 yaw (1024/turn), ch2 gait phase, ch3..5 root x/y/z, ch6..8 ball bone x/y/z.
// Clip header (u16 unless noted): +2 header size, +6 key count, +8/+10/+12 i16 marks (event
// ticks, -1 none), +0xE flags (bit 0: 4 ticks/key else 2, bit 15 raw keys), +0x10 channel count.
// Engine time is 8.8 frames: a key spans 0x200 << (flags & 1); positions are key << 12 (16.16).
#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "f99/sim/fixed.hpp"

namespace f99::sim {

struct World;
struct MatchData;

// ---- loaded data (MatchData::anim, read-only) ----

// AISEQS.TBI name table entry (0x18 bytes at file +u32[1]: char name[10], u16 index, u8 +0xD
// flags 0x80 = not loaded, i32 +0x10 = -1 not loaded / 0 loaded, +0x14 clip ptr). The clip is the
// MOAI.VIV member of that name (case-insensitive, 10 chars, 0x45F53C / 0x45F8C0).
struct AnimClip {
    std::string name;
    bool loaded = false;           // !(flags & 0x80) && slot != -1  (0x500AAC)
    std::uint16_t keyCount = 0;    // clip +6
    std::uint16_t flags = 0;       // clip +0xE
    std::int16_t marks[3] = {-1, -1, -1}; // clip +8, +10, +12
    std::vector<std::array<std::int16_t, 9>> keys; // channels 0..8 of every key block
    // Skeleton channels (0x5034F0 key decode, all keys up front): clip +0x10 channel count, +0x1C /
    // +0x20 masks of the 16 pose slots that receive a triplet / quaternion, and channels 9.. of every
    // key (keyCount x (channels - 9)), decoded with the exe's 16-bit wrap (codecs 0x54CDE4 / 0x54CEB4).
    std::uint16_t channels = 0;
    std::uint32_t tripletMask = 0, quatMask = 0;
    std::vector<std::int16_t> pose;
};

// AISEQS.TBI record (0x14 bytes from file +8, u32[0] = 0x1C4 records): the "anim id" every
// state handler plays.
struct AnimSeq {
    std::uint16_t id = 0;          // +0x00
    std::uint16_t next = 0;        // +0x02 follow-up anim (0x4CC408)
    std::uint16_t fallback = 0;    // +0x04 used when the clip is missing (0x4CC984)
    std::int16_t angle = 0;        // +0x06 start yaw offset (1024/turn)
    std::int32_t clip = -1;        // +0x08 name ptr -> name entry (index into AnimData::clips), -1 none
    std::uint16_t blendIn = 0;     // +0x0C crossfade frames (lowered at load by 0x4CBDD4)
    std::uint16_t blendOut = 0;    // +0x0E
    std::uint32_t flags = 0;       // +0x10: 1 locomotion (re-selected by 0x4CC028), 2/0x10/1/4 -> ctl +0x37
                                   // bits 0/2/1/3, 8 keep yaw, 0x40 has marks (set at load) / sync callback,
                                   // 0x80 always valid, 0x8000.. >> 15 = instance flags (1 mirror, 4 loop)
};

struct AnimData {
    std::vector<AnimSeq> seqs;      // 0x1C4
    std::vector<AnimClip> clips;    // AISEQS name table order
    // Locomotion tables, exe values resolved at load by 0x4CBEA0 (copied in anim.cpp, exe address there).
    std::uint8_t gaitType[14][18] = {};   // 0x59F81C anim type by speed (rows 11..13: 0x59F8E2/F4/906 turning)
    std::uint16_t loco[6][11][2] = {};    // 0x59F918 {anim id, root speed (16.16 >> 5)}
    std::uint16_t turnL[6][11] = {};      // 0x59FA20 (turnDelta < -0x1C)
    std::uint16_t turnR[6][11] = {};      // 0x59FAA4 (turnDelta > 0x1C)
    std::uint16_t skillA[6][11] = {};     // 0x59FB28 (Anim_trySkill, 0x1C4 none)
    std::uint16_t skillB[6][11] = {};     // 0x59FBAC (req bit 0x800)
};

// Reads DATA/CMN/AI/AISEQS.TBI and MOAI.VIV under gameDir (case-insensitive) into d.anim and runs
// the load-time passes 0x4CBD9C / 0x45F7E8 / 0x45F8C0 / 0x4CBDD4 / 0x4CBEA0. False on failure.
// (AITMPS.TBI has the same layout but is never opened by the exe.)
bool loadMatchAnimData(MatchData& d, const std::filesystem::path& gameDir);
bool parseAnimSeqTable(AnimData& a, const std::vector<std::uint8_t>& tbi); // layout only (no clips)

// ---- engine state (World::anim, hashed) ----

inline constexpr int kAnimInstances = 0x45; // 0x4CC6B0 -> 0x45F710(0x45)

// One slot of the 16-slot pose buffer (0x20 bytes): +0 position (channel << 12, 16.16), +0x10
// quaternion x, y, z, w (channel << 8, 16.16). Filled by 0x500BB0/0x501B58/0x501178/0x502338.
struct PoseSlot {
    Vec3 pos;
    std::int32_t pad;
    std::int32_t q[4];
};
using AnimPose = std::array<PoseSlot, 16>;

// Engine instance (0x438 bytes in the exe pool; only the fields the simulation reads are kept —
// +0xAC..+0x437 is the per-instance key decode cache 0x5034F0 and pose data, results identical).
struct AnimInstance {
    std::int32_t next;      // +0x00 newer instance -> index + 1 (0 none)
    std::int32_t prev;      // +0x04 older (fading out) instance / free list link -> index + 1
    std::int32_t headYaw;   // +0x08 (0x45FB3C, renderer)
    std::int32_t headPitch; // +0x0C (0x45FB40, renderer)
    std::int32_t f10, f14;
    std::uint32_t cache;    // +0x18 1 root, 2 bone, 4 yaw, 8 keys valid
    std::int32_t f1c;       // +0x1C
    std::uint32_t flags;    // +0x20 1 mirror, 4 loop, 0x10 ended, 0x20 fading-out partner, 0x40 fading out,
                            // 0x80 fading in, 0x200/0x400 lock x/z, 0x1000 fixed yaw, 0x2000 no mark snap,
                            // 0x4000|0x10000 mark0 passed, 0x8000|0x40000 mark1 passed, 0x20000 looped,
                            // 0x80000 mark rearm (bit 19)
    std::int32_t savedTime; // +0x24
    std::int32_t time;      // +0x28 8.8 frames
    std::int32_t key;       // +0x2C current key index (-1 none)
    std::int32_t frac;      // +0x30 0..0xFFFF between key and key + 1
    std::int32_t stamp;     // +0x34 engine clock at the last advance
    std::int32_t f38;       // +0x38 = 0x100
    std::int32_t duration;  // +0x3C (keys - 1) << 9|10, scaled by rate at start
    std::int32_t markBase;  // +0x40
    Fixed weight;           // +0x44 crossfade weight
    Fixed weightRate;       // +0x48 per 8.8 frame >> 8
    Fixed rate;             // +0x4C playback rate (0x45FB44)
    std::int32_t angle;     // +0x50 placement yaw
    Fixed cosA, sinA;       // +0x54 cos(-angle), +0x58 sin(-angle)
    std::int32_t f5c;
    std::int32_t yaw;       // +0x60 interpolated ch1 (0x45FC9C)
    Vec3 bone;              // +0x64 ball bone in world (0x45FEBC)
    Vec3 root;              // +0x70 accumulated root position (world)
    Vec3 prevRoot;          // +0x7C last interpolated root (clip space)
    Vec3 curRoot;           // +0x88 interpolated root (clip space)
    std::int32_t clip;      // +0x94 clip entry -> AnimData::clips index, -1 none
    std::int32_t animId;    // +0x98
    std::int32_t pid;       // +0x9C owner ctl -> player id
    std::uint32_t callback; // +0xA0 event callback -> exe address (0x4CC2A4/0x4CC408/0x4CC520/0x4CC608)
    std::int32_t keyA;      // +0xA4 key ptr -> key index
    std::int32_t keyB;      // +0xA8
};

struct AnimShared {
    std::int32_t clock = 0;     // 0x65FFAC+0x1C engine clock (8.8 frames)
    std::int32_t freeCount = 0; // +0x04
    std::int32_t freeHead = 0;  // +0x08 -> index + 1
    std::int32_t aimRate = 0;   // DAT_006757C8 = (simDt >> 16) * 9 (head aim step)
    std::int32_t motionPid = -1; // DAT_006757F8 movement object of the player last animated -> player id
    std::array<AnimInstance, kAnimInstances> inst{};
    // 0x6757FC: the one pose scratch every AnimCtl+0x14 points at. 0x4CC6B0 fills it from clip
    // AAAAAA key 0 (0x45F960); MOAI clips only write their masked slots, the rest keep AAAAAA.
    AnimPose pose{};
};

// ---- engine (instance level, index 0..0x44) ----
void Anim_initEngine(World& w);                       // 0x4CC6B0 state part: 0x45F710 pool, 0x45F7CC clock = 0
void Players_animate(World& w, Fixed simDt);          // 0x4CC8F4 -> 0x45F7D8 (declared in player.hpp too)

// ---- player level (pid; ctl = player+0x64) ----
int Anim_resolveId(const World& w, int animId);                       // 0x4CC984
int Anim_play(World& w, int pid, int animId, std::int32_t ecx, std::uint32_t chooser, std::int32_t angleOfs); // 0x4CC9BC
int Anim_start(World& w, int pid, int animId, std::int32_t ebx, std::int32_t ecx); // 0x4CCCFC (EBX chooser, ECX heading)
int Anim_selectLocomotion(World& w, int pid);                         // 0x4CC028
bool Anim_trySkill(World& w, int pid, int row, std::int32_t heading); // 0x4CCD14 (EDX row, EBX heading)
void Anim_updateScripted(World& w, int pid);                          // 0x4CCFC0 (EDX = M)
bool Anim_setDrift(World& w, int pid, std::int32_t dx, std::int32_t dz, std::int32_t frames); // 0x4CD2F0 (EDX, EBX, ECX)
bool Anim_clipUnavailable(const World& w, int animId);                // 0x4CD384
// 0x4CD3B0: EAX anim, EDX from-time selector, ECX from point (0 root / 1 bone), EBX to-time selector,
// stack s1 to point, out44 distance, out48 angle. Selectors: -100 mark0, -99 mark1 - 2 frames,
// -98 mark2 (else mark0), -97 end, else frames. Returns (to - from) frames, -1 if invalid.
int Anim_contactInfo(const World& w, int anim, int edx, int ecx, int ebx, int s1, std::int32_t* out44,
                     std::int32_t* out48);
Vec3 Anim_predictEndPos(World& w, int pid);                           // 0x4CD60C (integer position)
int Anim_boneHeightAt(const World& w, int animId, int sel);           // 0x4CD70C (-1 invalid)
int Anim_clipFrames(const World& w, int animId);                      // 0x4CD7D8
int Anim_markFrame0(const World& w, int animId);                      // 0x4CD810 (no resolve, -1 none)
int Anim_markFrame1(const World& w, int animId);                      // 0x4CD858 (mark1 - 2)
int Anim_markFrame2(const World& w, int animId);                      // 0x4CD8A4 (mark2, else mark0)
Vec3 Anim_contactPos(World& w, int pid);                              // 0x4CD8F8 (x, max(y - 8, 0), z) ints
int Anim_frame(const World& w, int pid);                              // 0x4CD944
int Anim_lengthFrames(const World& w, int pid);                       // 0x4CD950
int Anim_currentMark2(const World& w, int pid);                       // 0x4CD95C
int Anim_yawAt(const World& w, int animId, int sel);                  // 0x4CD998 (0x400 invalid)
int Anim_playScripted(World& w, int pid, int animId, std::int32_t startFrame, std::int32_t angle,
                      std::int32_t blend, bool mirror);               // 0x4CDB70 (ECX, EBX, stack)
// 0x4CDD54 (EAX anim, EDX dir, EBX/ECX/stack out x/y/z): the skeleton bone nearest the contact
// point at mark 2 (0x4CDA80 -> 0x500AC8 -> 0x500710 -> 0x501B58 + FK 0x503430), then its per-frame
// displacement to the first frame 4, 8, ... later (dir 0) or earlier (dir != 0) where it moved.
void Anim_poseExtent(World& w, int animId, int dir, std::int8_t* outX, std::int8_t* outY, std::int8_t* outZ);
// 0x460ACC (EAX player+0x74 instance, EDX out, EBX player+0x78 = the 0x6757FC scratch): world bone
// positions (record +0x24) of the player's blended pose: 0x4609B4 then FK 0x503430 at root (x, 0, z).
void Anim_evalSkeleton(World& w, int pid, Vec3 bones[16]);
// 0x468220 live branch (the renderer's pose, World untouched): the 0x6757FC scratch, then 0x460854
// (newestOnly: LOD 0 / >= 4, 0x416FBC) or 0x4609B4 (blend + head yaw / pitch) on copies of the
// player's instances, then 0x503220 body scale (ctl +0x4C when ctl +0x50, referee 1.0). In the exe
// 0x503220 also leaves its slot 1/11/14 writes in the shared scratch; that renderer-only side effect
// is not modelled (the oracle runs without the renderer).
// Returns the exe's EAX, the render slot's +0x304 flags: clip channel 0 of the newest instance's key
// (bits 3..5 / 6..8 hand shapes, 4 = holding the referee's card).
std::int32_t Anim_renderPose(const World& w, int pid, bool newestOnly, AnimPose& out);

} // namespace f99::sim
