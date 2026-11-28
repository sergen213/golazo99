#version 450
#extension GL_GOOGLE_include_directive : require
// Lit pipeline forward shading into the HDR target: alpha-blended draws / world runs.
#define LIT_FRAGMENT
#include "lit_common.glsl"
#include "lit_surface.glsl"

layout(location = 0) out vec4 outColor;

void main() {
    DrawInfo d = draws[pc.iparams.w];
    Surface s = surface(d);
    // RT GI only covers G-buffer pixels: when it replaces the environment's ambient, transparents keep that (as gi).
    vec3 gi = lit.fogRange.z > 0.5 ? envAmbient(s.n) / max(lit.ground.w, 1e-4) : vec3(0.0);
    vec3 c = s.lit ? shade(inWorld, s.n, s.albedo, d.material.x, d.material.y, vec4(1.0), false, 1.0, gi) : s.albedo;
    c += s.albedo * d.material.z;
    c = applyFog(c, inWorld);
    outColor = vec4(c, s.alpha);
}
