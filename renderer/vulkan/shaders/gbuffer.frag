#version 450
#extension GL_GOOGLE_include_directive : require
// Lit pipeline G-buffer (encodings: vk_passes.hpp LitFrame).
#include "lit_common.glsl"
#include "lit_surface.glsl"

layout(location = 0) out vec4 outAlbedo;
layout(location = 1) out vec4 outNormal;
layout(location = 2) out vec2 outMotion;

void main() {
    DrawInfo d = draws[pc.iparams.w];
    Surface s = surface(d);
    outAlbedo = vec4(s.albedo, clamp(d.material.z * 0.25, 0.0, 1.0));
    outNormal = s.lit ? vec4(octEncode(s.n), d.material.x, d.material.y) : vec4(0.0, 0.0, 1.0, -1.0);
    outMotion = (inPrev.xy / inPrev.w - inCur.xy / inCur.w) * 0.5;
}
