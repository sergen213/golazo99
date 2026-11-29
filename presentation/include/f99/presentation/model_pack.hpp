#pragma once
// Replaceable models (docs/MODELS.md): a rigged model made in a 3D tool or taken from another game (glTF 2.0,
// FIFA 2001 .rav) in a model pack directory with a model.ini manifest. It is fitted onto the FIFA 99 skeleton, so the
// FIFA 99 animations drive it through the usual skin palette (exePalette) and the simulation never sees it.
#include "f99/formats/anim.hpp"
#include "f99/presentation/model.hpp"
#include "f99/renderer/renderer.hpp"

#include <array>
#include <filesystem>
#include <glm/glm.hpp>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace f99::presentation {

constexpr std::size_t kRigJoints = formats::PlayerRig::kJoints;

// Format-neutral rigged model: bones in the bind pose and skinned triangle meshes, in the source's model space.
struct RiggedModel {
    struct Bone {
        std::string name;
        int parent = -1;
        glm::vec3 origin{0.0f}; // bind pose
    };
    struct Influence {
        std::uint16_t bone = 0;
        float weight = 0; // 0 = unused slot
    };
    struct Mesh {
        std::string texture; // texture name: glTF "mat<material index>" ("" = none), RAV the FSH tag
        std::vector<glm::vec3> positions, normals;
        std::vector<glm::vec2> uvs; // v down (image rows)
        std::vector<std::array<Influence, 4>> skin;
        std::vector<std::uint32_t> indices; // triangle list
    };
    std::vector<Bone> bones;
    std::vector<Mesh> meshes;
    [[nodiscard]] int bone(std::string_view name) const; // -1 when absent
};

// glTF 2.0: .glb, or .gltf with embedded (data:) or relative-file buffers. Reads every triangle mesh: skinned ones by
// their skin, unskinned ones riding the nearest bone above their node (meshes under no bone are left out). Bone origins
// come from the inverse bind matrices. Images are not read: model.ini names the textures. Throws std::runtime_error.
RiggedModel loadGltf(const std::filesystem::path& file);
// FIFA 2001 .rav (docs/formats/RAV.md): the meshes named in `names` (every mesh when empty); bones named "0", "1", ...
RiggedModel loadRav(const std::filesystem::path& file, std::span<const std::string> names = {});

using JointMap = std::array<int, kRigJoints>; // FIFA 99 joint -> source bone, -1 = none (TorsoChn never has one)
// Required joints: all but TorsoChn and Neck.
bool jointRequired(std::size_t joint);
// Guesses the map from common rig naming (Mixamo, Blender/Rigify, Unreal, VRM/humanoid, 3ds Max Biped, ...).
JointMap guessJoints(const RiggedModel& m);

struct FittedModel {
    std::vector<ModelPart> parts;      // one per mesh, skinned on the 15 rig joints; material indexes `textures`
    std::vector<std::string> textures; // texture name per material
};
// `stance` = exePalette of a standing pose (FSTNDA1 key 0). The bind pose is turned and scaled onto it (shoulders over
// ankles, right to left, the joints' spread); each FIFA 99 joint then sits at its bone, the limbs turned along the
// source's bones. Unmapped bones ride the nearest mapped bone above them (else LowerTorso). Throws when a required
// joint is unmapped.
FittedModel fitToRig(const RiggedModel& m, const JointMap& joints, std::span<const glm::mat4, kRigJoints> stance);

struct ModelPackInfo {
    std::string id; // directory name, the value of the [graphics] *_model setting
    std::string name, slot;
    std::filesystem::path dir;
    bool user = false; // in userModelDir() (imported), not shipped with the program
};
std::filesystem::path userModelDir(); // <user data>/models
// Packs for `slot` ("" = all): the program's (share/fifa99-native/models), then the user's; an id in both is the user's.
std::vector<ModelPackInfo> modelPacks(std::string_view slot = {});
std::optional<ModelPackInfo> findModelPack(std::string_view id);

struct ModelPack {
    struct Variant { // alternative texture set, e.g. a kit
        std::string name;
        std::map<std::string, render::Image> images; // overrides ModelPack::images
        std::optional<glm::vec3> colour;              // mean RGB (0..255) of the jersey texture, for the clash choice
    };
    std::string name;
    FittedModel model;
    std::map<std::string, render::Image> images; // textures by name
    std::vector<Variant> variants;
    std::set<std::string> skin, leather; // textures with the skin or boot-leather look in the lit renderer (else cloth)

    [[nodiscard]] const render::Image* image(const std::string& texture, std::size_t variant) const;
    // Reads `dir`/model.ini (docs/MODELS.md) and its files. Throws std::runtime_error naming the problem.
    static ModelPack load(const std::filesystem::path& dir, std::span<const glm::mat4, kRigJoints> stance);
};

} // namespace f99::presentation
