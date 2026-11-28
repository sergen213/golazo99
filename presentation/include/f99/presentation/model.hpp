#pragma once
// PCMD models -> renderer meshes (one mesh per material) and player skeleton palettes.
#include "f99/formats/anim.hpp"
#include "f99/formats/pcmd.hpp"
#include "f99/presentation/snapshot.hpp"
#include "f99/renderer/renderer.hpp"
#include "f99/sim/anim.hpp"

#include <array>
#include <functional>
#include <span>
#include <vector>

namespace f99::presentation {

struct ModelPart {
    std::uint32_t material = 0; // PcmdModel::materials index
    render::MeshData mesh;
};

using NodeFilter = std::function<bool(std::size_t node)>;
using CornerColors = std::span<const std::array<std::uint8_t, 4>>; // one per corner in file order
using CornerLights = std::span<const std::array<std::uint32_t, 4>>; // packed RGBA x 4 light directions per corner (.lm)

// Static model: node transforms applied (stadium meshes are already in world space); SOFTIMAGE-exported
// models get v flipped to the FSH top-down convention (their UVs point up). Corner colours
// come from `colors` when given, else the prelit corner RGB (vertexColors polygons) or white.
std::vector<ModelPart> buildStaticParts(const formats::PcmdModel& m, const NodeFilter& filter = {}, CornerColors colors = {});

// Skinned player model: every corner gets a render::SkinVertex whose joint indices are rig joint
// indices (0..14), i.e. palette slots of exePalette().
std::vector<ModelPart> buildSkinnedParts(const formats::PcmdModel& m, const formats::PlayerRig& rig, const NodeFilter& filter = {},
                                         CornerColors colors = {}, CornerLights lights = {});
// Rounds a skinned body (all the nodes drawn together) for the lit close-ups: every triangle becomes 4^levels on
// its PN triangle, taken from the corners and their smooth normals in `pose` (a natural stance; the PCMD node
// transforms stack the limbs). Corners at one place in `pose` are one corner across UV seams, materials and nodes, so the
// surface has no cracks in any pose. The source vertices stay first, with their skin, colours and texture
// coordinates; the new ones follow, and source triangle t becomes triangles t * 4^levels .. of its part. Every
// normal is the stance's (docs/MATCH_RENDERING.md).
void refineSkinnedParts(std::vector<ModelPart>& parts, std::span<const glm::mat4, formats::PlayerRig::kJoints> pose, int levels);

// Render poses come from the exe skeleton code (f99::sim, skeleton.hpp): the 16-slot pose 0x6757FC.
[[nodiscard]] ExePose toExePose(const sim::AnimPose& p);
// 0x416F38 + the model hierarchy: slot s quaternion and position (16.16 -> * 4 / 65536 model units,
// constants 0x56C9C8 / 0x56C9D0) copied to the node of table 0x57C1C0 (flags 0x57C240: slots 6 and 9
// drive nothing; LowerTorso keeps its identity PCMD transform), composed like 0x5032AC. Returns the
// world-from-joint matrices of the 15 rig joints (player model space, before the 0.25 scale).
[[nodiscard]] std::array<glm::mat4, formats::PlayerRig::kJoints> exePalette(const ExePose& pose);
// 0x41287F: the player draw loop's third group (objects 0x5B2E04..0x5B2E10 = 22, the referee) runs
// 0x410040 with table 0x57BA70 on the node world matrices after 0x417FF8 (only while the object's LOD
// word +0x2C is >= 0, i.e. it is drawn). Teams' players are never scaled.
void scaleRefereeBody(std::array<glm::mat4, formats::PlayerRig::kJoints>& palette);
// The 0x6757FC scratch as 0x45F960 leaves it: clip AAAAAA key 0 (slots no MOAI clip writes keep it).
[[nodiscard]] sim::AnimPose basePose(const sim::AnimData& anim);
// One clip at `time` (8.8 frames) like 0x500710 / 0x460854 (fresh key cache, 16-step key fraction),
// placement yaw `angle`, then 0x503220 with `scale`.
[[nodiscard]] sim::AnimPose clipPose(const sim::AnimPose& base, const sim::AnimClip& c, std::int32_t time, bool mirror,
                                     std::int32_t angle, sim::Fixed scale);

class GameData;
// SKIN.SHD curves (identical to exe table 0x57C150): {hueShift, vGamma, vLo, vHi, sGamma, sLo, sHi} per tone.
using SkinCurve = std::array<int, 7>;
// DATA/PLAYER/MODELS/SKIN.SHD: 28 ints from offset 1 = 4 tones x SkinCurve.
[[nodiscard]] std::array<SkinCurve, 4> loadSkinCurves(const GameData& data);
// Lm_adjustColourHsv 0x40DC0C (Rgb_toHsv 0x40D9E0 / Hsv_toRgb 0x40DB28): a .lm corner colour (R,G,B,A after the
// B,G,R,A swap) through the tone's curves and the gamma (235 day / 205 night).
[[nodiscard]] std::array<std::uint8_t, 4> adjustLm(std::array<std::uint8_t, 4> c, const SkinCurve& k, int gamma);

} // namespace f99::presentation
