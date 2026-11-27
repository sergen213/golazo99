#version 450
#extension GL_GOOGLE_include_directive : require
// Lit pipeline, rigid meshes / world batches: world normal and both clip positions (motion vectors).
#include "lit_common.glsl"

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv;
layout(location = 3) in vec4 inColor;

layout(location = 0) out vec2 outUv;
layout(location = 1) out vec4 outColor;
layout(location = 2) out vec3 outWorld;
layout(location = 3) out vec3 outNormal;
layout(location = 4) out vec4 outCur;
layout(location = 5) out vec4 outPrev;

void main() {
    DrawInfo d = draws[pc.iparams.w];
    vec4 world = pc.model * vec4(inPos, 1.0);
    gl_Position = lit.viewProj * world;
    outCur = lit.viewProjNoJitter * world;
    outPrev = lit.prevViewProj * (d.prevModel * vec4(inPos, 1.0));
    outWorld = world.xyz;
    outUv = inUv;
    outColor = inColor;
    // mat3(model) then normalise: equals the inverse transpose for the uniform / mirrored scales the scenes use.
    outNormal = dot(inNormal, inNormal) > 0.0 ? mat3(pc.model) * inNormal : vec3(0.0);
}
