#pragma once
// Smooth vertex normals for the enhanced lit pipeline (docs/LIGHTING.md).
#include <glm/glm.hpp>

#include <cstdint>
#include <span>
#include <vector>

namespace f99::presentation {

// Angle-weighted vertex normals of an indexed triangle list. Vertices at the same position (UV seams,
// the per-corner vertices of PCMD meshes) are welded and average every face around them whose normal
// is within `creaseDeg` of the vertex's own face, so hard edges stay hard. Normals point out of the
// front side: front faces wind counter-clockwise, or clockwise when `clockwise` (the match's
// left-handed world, Camera::leftHanded). Vertices of degenerate faces only get {0, 1, 0}.
[[nodiscard]] std::vector<glm::vec3> smoothNormals(std::span<const glm::vec3> pos, std::span<const std::uint32_t> tris, bool clockwise,
                                                   float creaseDeg = 60.0f);

} // namespace f99::presentation
