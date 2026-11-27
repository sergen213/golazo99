#pragma once
// Skeleton pose evaluation and forward kinematics of FIFA99.EXE v1.1 (skeleton.cpp), used by the
// instance-level glue in anim.cpp (0x460ACC, 0x4609B4, 0x4CDD54) and by the match renderer
// (presentation evaluates render poses through the same code, 0x468220).
#include <cstdint>
#include <span>

#include "f99/sim/anim.hpp"

namespace f99::sim {

// 0x30-byte bone record written by 0x5032AC: 3x3 rotation (16.16, row-vector convention) and the
// world position at +0x24 (16.16).
struct SkelBone {
    std::int32_t m[9];
    Vec3 pos;
};

// 0x5034F0: decodes channels 9.. of every key of clip data d into c (channels, masks, pose). The
// first key and raw clips (flags 0x8000) are stored whole; other keys are deltas, codec 0x54CEB4
// when ch0 bit 13 is set, else 0x54CDE4. False when the data is too short.
bool Skel_decodeClip(AnimClip& c, std::span<const std::uint8_t> d);

// 0x501B58 (weight null: store) / 0x502338 (blend into the pose by *weight): keys keyA and keyB of
// c (clamped like 0x5034F0) interpolated in 16 steps (frac >> 12; 0 reads keyA alone, which is
// exactly 0x500BB0 / 0x501178), mirrored (slot table 0x58E4D8) and slot 0 turned by -angle.
void Pose_sample(AnimPose& pose, const AnimClip& c, std::int32_t keyA, std::int32_t keyB, std::int32_t frac,
                 bool mirror, std::int32_t angle, const Fixed* weight);
void Pose_normalize(AnimPose& pose);                     // 0x5019F4
void Pose_headYaw(AnimPose& pose, std::int32_t yaw);     // 0x502EDC (slots 1 and 3)
void Pose_headPitch(AnimPose& pose, std::int32_t pitch); // 0x503084 (slots 1 and 3)
// 0x503220 (EAX pose, EDX scale, ref = 0x580A18+0x3C, the AAAAAA key 0 copy of 0x45F960): spine
// (slot 1) and both lower legs (slots 11, 14) x = ref x * scale, root y = y * 0.6 + y * 0.4 * scale.
void Pose_bodyScale(AnimPose& pose, const AnimPose& ref, Fixed scale);
// 0x503430: bone records from the pose, parents 0x58E518, slot -1 parent = identity at root.
void Skel_forward(SkelBone out[16], const AnimPose& pose, const Vec3& root);

} // namespace f99::sim
