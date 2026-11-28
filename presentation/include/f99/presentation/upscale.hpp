#pragma once
// Edge-directed magnification of the 1998 player texture pages for the enhanced lit frames (docs/MATCH_RENDERING.md).
#include "f99/renderer/renderer.hpp"

namespace f99::presentation {

// `src` four times as wide and high, for a texture that repeats (the neighbourhood wraps around). Two 2x passes of
// a Super-xBR style interpolation (Hyllian 2015): every new texel is filtered along the direction its 4x4
// neighbourhood varies least in, so staircase edges come out as straight diagonals, and without a clear
// direction (gradients, dither) along both, so those stay smooth. No value leaves the range of the texels
// around it. Texel (x, y) of `src` stays centred on texels 4x+1.5, 4y+1.5. Alpha is a cut-out: every output alpha
// is one of the four source alphas around it, and colour is filtered alpha-weighted, so a transparent texel's
// colour reaches nothing. Works on the stored (gamma-space) values.
[[nodiscard]] render::Image upscale4x(const render::Image& src);

} // namespace f99::presentation
