// Replaceable models (docs/MODELS.md): glTF reading, joint guessing for common rig namings, the fit onto the FIFA 99
// skeleton, and a model pack read from its model.ini.
#include "check.hpp"
#include "rigged_fixture.hpp"

#include "f99/formats/png.hpp"
#include "f99/presentation/model_pack.hpp"

#include <cmath>
#include <fstream>
#include <glm/gtc/matrix_transform.hpp>

using namespace f99::presentation;
namespace fs = std::filesystem;

namespace {

bool near(glm::vec3 a, glm::vec3 b, float eps = 1e-3f) { return glm::length(a - b) < eps; }

// Fixture bone per FIFA 99 joint (TorsoChn: none).
constexpr JointMap kFixtureJoints = {-1, 0, 1, 2, 3, 4, 5, 7, 8, 13, 14, 15, 10, 11, 12};

RiggedModel named(std::initializer_list<const char*> names) {
    RiggedModel m;
    for (const char* n : names) m.bones.push_back({n, -1, glm::vec3(0.0f)});
    return m;
}

void guessNamings() {
    // Joints 1 2 3 4 5 6 9 10 11 for each naming, in that order.
    static constexpr std::array<std::size_t, 9> kJ = {1, 2, 3, 4, 5, 6, 9, 10, 11};
    for (const RiggedModel& m : {named({"spine", "spine.001", "spine.004", "spine.006", "upper_arm.L", "forearm.L", "thigh.R", "shin.R", "foot.R", "spine.002", "shoulder.L", "hand.L"}),
                                 named({"pelvis", "spine_01", "neck_01", "head", "upperarm_l", "lowerarm_l", "thigh_r", "calf_r", "foot_r", "spine_02", "clavicle_l"}),
                                 named({"Bip01 Pelvis", "Bip01 Spine", "Bip01 Neck", "Bip01 Head", "Bip01 L UpperArm", "Bip01 L Forearm", "Bip01 R Thigh", "Bip01 R Calf", "Bip01 R Foot", "Bip01", "Bip01 Spine1"}),
                                 named({"J_Bip_C_Hips", "J_Bip_C_Spine", "J_Bip_C_Neck", "J_Bip_C_Head", "J_Bip_L_UpperArm", "J_Bip_L_LowerArm", "J_Bip_R_UpperLeg", "J_Bip_R_LowerLeg", "J_Bip_R_Foot", "J_Bip_C_Chest"})}) {
        const JointMap j = guessJoints(m);
        for (std::size_t k = 0; k < kJ.size(); ++k) {
            if (j[kJ[k]] != int(k)) std::fprintf(stderr, "%s: joint %zu -> %d\n", m.bones[0].name.c_str(), kJ[k], j[kJ[k]]);
            CHECK(j[kJ[k]] == int(k));
        }
    }
}

} // namespace

int main() {
    guessNamings();

    const fs::path dir = fs::temp_directory_path() / "f99-test-model-pack";
    fs::remove_all(dir);
    fs::create_directories(dir / "pack");
    f99::test::writeRiggedFixture(dir / "pack" / "model.gltf");

    // glTF: bones from the skin with their inverse-bind origins and parents, the mesh with its skin and material.
    const RiggedModel m = loadGltf(dir / "pack" / "model.gltf");
    CHECK(m.bones.size() == f99::test::kFixtureBones.size());
    CHECK(m.bone("mixamorig:LeftForeArm") == 5 && m.bones[5].parent == 4);
    CHECK(near(m.bones[5].origin, {45, 145, 0}));
    CHECK(m.meshes.size() == 1 && m.meshes[0].texture == "mat0" && m.meshes[0].positions.size() == 3 * m.bones.size());
    CHECK(m.meshes[0].skin[3 * 5][0].bone == 5 && m.meshes[0].skin[3 * 5][0].weight == 1.0f);
    CHECK(m.meshes[0].normals.size() == m.meshes[0].positions.size()); // computed: the fixture has none
    CHECK(guessJoints(m) == kFixtureJoints);

    // Fit onto a stance that is the fixture turned a quarter about y, halved and moved: skinned in that stance, every
    // vertex lands where the same similarity puts it (the thighs and shins excepted: their limbs are re-aimed along the
    // bone, which this synthetic stance does not do).
    const glm::mat4 sim = glm::translate(glm::mat4(1.0f), {5, 0, 7}) * glm::rotate(glm::mat4(1.0f), glm::radians(90.0f), {0, 1, 0}) * glm::scale(glm::mat4(1.0f), glm::vec3(0.5f));
    std::array<glm::mat4, kRigJoints> stance{};
    for (std::size_t j = 0; j < kRigJoints; ++j) {
        const auto& b = f99::test::kFixtureBones[std::size_t(std::max(0, kFixtureJoints[j]))];
        stance[j] = glm::translate(glm::mat4(1.0f), glm::vec3(sim * glm::vec4(b.x, b.y, b.z, 1))) * glm::rotate(glm::mat4(1.0f), glm::radians(90.0f), {0, 1, 0});
    }
    const FittedModel fit = fitToRig(m, kFixtureJoints, stance);
    CHECK(fit.parts.size() == 1 && fit.textures == std::vector<std::string>{"mat0"});
    const auto& mesh = fit.parts[0].mesh;
    for (std::size_t v = 0; v < mesh.skin.size(); ++v) {
        const std::size_t bone = v / 3;
        if (bone == 10 || bone == 11 || bone == 13 || bone == 14) continue;
        const auto& s = mesh.skin[v];
        CHECK(std::abs(s.weight[0] + s.weight[1] + s.weight[2] - 1.0f) < 1e-5f);
        glm::vec3 p(0.0f);
        for (int i = 0; i < 3; ++i) p += s.weight[i] * glm::vec3(stance[(s.joints >> (8 * i)) & 0xFF] * glm::vec4(s.pos[std::size_t(i)], 1));
        CHECK(near(p, glm::vec3(sim * glm::vec4(m.meshes[0].positions[v], 1))));
    }
    CHECK((mesh.skin[3 * 16].joints & 0xFF) == 14); // LeftToeBase has no joint: it rides LFoot

    JointMap noHead = kFixtureJoints;
    noHead[4] = -1;
    CHECK_THROWS(fitToRig(m, noHead, stance));

    // A pack: model.ini with a manual joint and two variants told apart by their jersey colour.
    std::vector<std::uint8_t> red(4 * 4 * 4, 255), blue(4 * 4 * 4, 255);
    for (std::size_t i = 0; i < red.size(); i += 4) red[i + 1] = red[i + 2] = 0, blue[i] = blue[i + 1] = 0;
    auto png = [&](const char* name, const std::vector<std::uint8_t>& rgba) {
        const auto bytes = f99::formats::encodePng(4, 4, rgba);
        std::ofstream(dir / "pack" / name, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    };
    png("mat0.png", red);
    png("blue.png", blue);
    fs::create_directories(dir / "pack" / "v2");
    fs::copy_file(dir / "pack" / "blue.png", dir / "pack" / "v2" / "mat0.png");
    std::ofstream(dir / "pack" / "model.ini") << "; test pack\n[model]\nname = Test referee\nslot = referee\nsource = model.gltf\n"
                                                 "textures = mat0.png\nskin = mat0\njersey = mat0\n[joints]\nNeck = mixamorig:Neck\n"
                                                 "[variant Red]\ntextures = mat0.png\n[variant Blue]\ntextures = v2/mat0.png\n";
    const ModelPack pack = ModelPack::load(dir / "pack", stance);
    CHECK(pack.name == "Test referee" && pack.skin.contains("mat0") && pack.variants.size() == 2);
    CHECK(pack.variants[1].name == "Blue" && pack.variants[1].colour && near(*pack.variants[1].colour, {0, 0, 255}));
    CHECK(pack.image("mat0", 1)->rgba[2] == 255 && pack.image("mat0", 0)->rgba[0] == 255);
    std::ofstream(dir / "pack" / "model.ini") << "[model]\nsource = model.gltf\n[joints]\nHead = nope\n"; // no such bone
    CHECK_THROWS(ModelPack::load(dir / "pack", stance));

    fs::remove_all(dir);
    std::puts("test_model_pack: ok");
}
