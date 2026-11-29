#pragma once
// FIFA 2001 skinned model (.RAV, members of DATA/PLAYER/PLAYER.BIG and HEAD.BIG on the FIFA 2001 disc): a
// bone hierarchy and skinned meshes in model space. Read for model packs such as the FIFA 2001 referee
// (docs/MODELS.md). See docs/formats/RAV.md.
#include "f99/formats/anim.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace f99::formats {

struct RavMesh {
    struct Influence {
        std::uint16_t bone = 0;
        float weight = 0; // 0 = unused slot
    };
    struct Group { // triangle list of one material
        std::string texture; // FSH tag, e.g. "hjfr"
        std::vector<std::uint16_t> corners;
    };
    std::string name;
    std::vector<Vec3> positions, normals;               // per vertex, model space
    std::vector<std::array<Influence, 4>> skin;          // per vertex (up to 4 bones)
    std::vector<std::array<float, 2>> uvs;              // per corner, v down (FSH rows)
    std::vector<std::uint32_t> cornerVertex;            // per corner
    std::vector<Group> groups;
};

struct RavModel {
    std::vector<int> parent;   // per bone, -1 = root
    std::vector<Vec3> origin;  // per bone, model space (bind pose)
    std::vector<RavMesh> meshes;

    static RavModel parse(std::span<const std::uint8_t> data); // throws FormatError
    [[nodiscard]] const RavMesh* find(std::string_view mesh) const;
};

} // namespace f99::formats
