#pragma once
// Posed, textured models for the launcher's Models page (its software viewer): the replaceable models as the match
// draws them, in the FSTNDA1 standing pose.
#include "f99/formats/anim.hpp"
#include "f99/presentation/data.hpp"
#include "f99/renderer/renderer.hpp"

#include <array>
#include <filesystem>
#include <string>
#include <vector>

namespace f99::presentation {

struct PreviewPart {
    std::vector<render::Vertex> vertices; // posed: player model space (y up), smooth normals
    std::vector<std::uint32_t> indices;   // triangle list
    render::Image texture;                // uv top-down; empty = black
};

// exePalette of FSTNDA1 key 0 over the AAAAAA base pose (DATA/CMN/AI/MOAI.VIV), as MatchScene's stance.
[[nodiscard]] std::array<glm::mat4, formats::PlayerRig::kJoints> stancePalette(const GameData& data);
struct Preview {
    std::vector<PreviewPart> parts;
    std::vector<std::string> variants; // the model pack's variant names (kits); empty for FIFA 99's model
};
// The referee as a match draws it: FIFA 99's top LOD (shi.xxx) in referee kit 0, or the model pack in `pack`
// (docs/MODELS.md) with its variant `variant` (out of range = the base textures). Throws on bad data.
[[nodiscard]] Preview refereePreview(const GameData& data, const std::filesystem::path& pack = {}, std::size_t variant = 0);

} // namespace f99::presentation
