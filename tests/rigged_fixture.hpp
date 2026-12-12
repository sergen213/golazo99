#pragma once
// A tiny rigged humanoid as glTF 2.0 (.gltf, buffer embedded as base64) with Mixamo bone names, facing +z with its left
// at +x as glTF expects: one triangle per bone, weighted fully to it; one colour-only material. For model pack tests.
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace f99::test {

struct FixtureBone {
    const char* name;
    int parent;
    float x, y, z;
};

inline constexpr std::array<FixtureBone, 17> kFixtureBones = {{
    {"mixamorig:Hips", -1, 0, 100, 0},       {"mixamorig:Spine", 0, 0, 110, 0},        {"mixamorig:Neck", 1, 0, 150, 0},
    {"mixamorig:Head", 2, 0, 160, 0},        {"mixamorig:LeftArm", 1, 18, 145, 0},     {"mixamorig:LeftForeArm", 4, 45, 145, 0},
    {"mixamorig:LeftHand", 5, 70, 145, 0},   {"mixamorig:RightArm", 1, -18, 145, 0},   {"mixamorig:RightForeArm", 7, -45, 145, 0},
    {"mixamorig:RightHand", 8, -70, 145, 0}, {"mixamorig:LeftUpLeg", 0, 10, 95, 0},    {"mixamorig:LeftLeg", 10, 10, 52, 0},
    {"mixamorig:LeftFoot", 11, 10, 8, 3},    {"mixamorig:RightUpLeg", 0, -10, 95, 0},  {"mixamorig:RightLeg", 13, -10, 52, 0},
    {"mixamorig:RightFoot", 14, -10, 8, 3},  {"mixamorig:LeftToeBase", 12, 10, 2, 15},
}};

inline std::string base64(const std::vector<std::uint8_t>& d) {
    static const char* k = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o;
    for (std::size_t i = 0; i < d.size(); i += 3) {
        const unsigned v = unsigned(d[i]) << 16 | (i + 1 < d.size() ? unsigned(d[i + 1]) << 8 : 0) | (i + 2 < d.size() ? d[i + 2] : 0);
        o += k[v >> 18], o += k[(v >> 12) & 63];
        o += i + 1 < d.size() ? k[(v >> 6) & 63] : '=';
        o += i + 2 < d.size() ? k[v & 63] : '=';
    }
    return o;
}

// Writes the fixture to `file` (.gltf). Vertex 3*b..3*b+2 is bone b's triangle around the bone's origin.
inline void writeRiggedFixture(const std::filesystem::path& file, bool byteWeights = false) {
    std::vector<std::uint8_t> buf;
    auto put = [&](const void* p, std::size_t n) { buf.insert(buf.end(), static_cast<const std::uint8_t*>(p), static_cast<const std::uint8_t*>(p) + n); };
    const std::size_t nb = kFixtureBones.size(), nv = nb * 3;
    for (const auto& b : kFixtureBones) // POSITION
        for (const std::array<float, 3> o : {std::array<float, 3>{0, 0, 2}, {2, 0, -1}, {-2, 0, -1}}) {
            const float p[3] = {b.x + o[0], b.y + o[1], b.z + o[2]};
            put(p, sizeof p);
        }
    const std::size_t joints = buf.size();
    for (std::size_t b = 0; b < nb; ++b)
        for (int k = 0; k < 3; ++k) {
            const std::uint8_t j[4] = {std::uint8_t(b), 0, 0, 0};
            put(j, 4);
        }
    const std::size_t weights = buf.size();
    for (std::size_t v = 0; v < nv; ++v) {
        if (byteWeights) {
            const std::uint8_t w[4] = {255, 0, 0, 0};
            put(w, sizeof w);
        } else {
            const float w[4] = {1, 0, 0, 0};
            put(w, sizeof w);
        }
    }
    const std::size_t ibm = buf.size();
    for (const auto& b : kFixtureBones) { // inverse bind = translate(-origin), column-major
        const float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -b.x, -b.y, -b.z, 1};
        put(m, sizeof m);
    }
    std::string nodes, jointList;
    for (std::size_t b = 0; b < nb; ++b) {
        const auto& bone = kFixtureBones[b];
        std::string children;
        for (std::size_t c = 0; c < nb; ++c)
            if (kFixtureBones[c].parent == int(b)) children += (children.empty() ? "" : ",") + std::to_string(c);
        const auto& par = bone.parent >= 0 ? kFixtureBones[std::size_t(bone.parent)] : FixtureBone{"", -1, 0, 0, 0};
        nodes += std::string(b ? "," : "") + "{\"name\":\"" + bone.name + "\",\"translation\":[" + std::to_string(bone.x - par.x) + "," +
                 std::to_string(bone.y - par.y) + "," + std::to_string(bone.z - par.z) + "]" + (children.empty() ? "" : ",\"children\":[" + children + "]") + "}";
        jointList += (b ? "," : "") + std::to_string(b);
    }
    nodes += ",{\"name\":\"Body\",\"mesh\":0,\"skin\":0}";
    const std::string json = "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,\"scenes\":[{\"nodes\":[0," + std::to_string(nb) + "]}],\"nodes\":[" + nodes +
                             "],\"skins\":[{\"joints\":[" + jointList + "],\"inverseBindMatrices\":3}],"
                             "\"materials\":[{\"name\":\"Kit\",\"pbrMetallicRoughness\":{\"baseColorFactor\":[0.8,0.1,0.1,1]}}],"
                             "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"JOINTS_0\":1,\"WEIGHTS_0\":2},\"material\":0}]}],"
                             "\"buffers\":[{\"byteLength\":" + std::to_string(buf.size()) + ",\"uri\":\"data:application/octet-stream;base64," + base64(buf) + "\"}],"
                             "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":" + std::to_string(joints) + "},"
                             "{\"buffer\":0,\"byteOffset\":" + std::to_string(joints) + ",\"byteLength\":" + std::to_string(weights - joints) + "},"
                             "{\"buffer\":0,\"byteOffset\":" + std::to_string(weights) + ",\"byteLength\":" + std::to_string(ibm - weights) + "},"
                             "{\"buffer\":0,\"byteOffset\":" + std::to_string(ibm) + ",\"byteLength\":" + std::to_string(buf.size() - ibm) + "}],"
                             "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,\"count\":" + std::to_string(nv) + ",\"type\":\"VEC3\"},"
                             "{\"bufferView\":1,\"componentType\":5121,\"count\":" + std::to_string(nv) + ",\"type\":\"VEC4\"},"
                             "{\"bufferView\":2,\"componentType\":" + (byteWeights ? "5121,\"normalized\":true" : "5126") +
                             ",\"count\":" + std::to_string(nv) + ",\"type\":\"VEC4\"},"
                             "{\"bufferView\":3,\"componentType\":5126,\"count\":" + std::to_string(nb) + ",\"type\":\"MAT4\"}]}";
    std::ofstream(file, std::ios::binary) << json;
}

} // namespace f99::test
