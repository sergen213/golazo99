#version 450
#extension GL_GOOGLE_include_directive : require
// Lit pipeline, PCMD skinned meshes: skin.vert plus per-influence normals and last frame's pose (motion vectors).
#include "lit_common.glsl"
layout(std430, set = 0, binding = 1) readonly buffer Joints { mat4 joints[]; };

layout(location = 2) in vec2 inUv;
layout(location = 3) in vec4 inColor;
layout(location = 4) in vec3 inP0;
layout(location = 5) in vec3 inP1;
layout(location = 6) in vec3 inP2;
layout(location = 7) in vec3 inWeight;
layout(location = 8) in uvec4 inJoints;
layout(location = 9) in vec4 inLight0;
layout(location = 10) in vec4 inLight1;
layout(location = 11) in vec4 inLight2;
layout(location = 12) in vec4 inLight3;
layout(location = 13) in vec3 inN0;
layout(location = 14) in vec3 inN1;
layout(location = 15) in vec3 inN2;

layout(location = 0) out vec2 outUv;
layout(location = 1) out vec4 outColor;
layout(location = 2) out vec3 outWorld;
layout(location = 3) out vec3 outNormal;
layout(location = 4) out vec4 outCur;
layout(location = 5) out vec4 outPrev;

void main() {
    DrawInfo d = draws[pc.iparams.w];
    uint base = pc.iparams.x, prev = d.misc.x;
    mat4 j0 = joints[base + inJoints.x], j1 = joints[base + inJoints.y], j2 = joints[base + inJoints.z];
    vec3 p = inWeight.x * (j0 * vec4(inP0, 1.0)).xyz + inWeight.y * (j1 * vec4(inP1, 1.0)).xyz + inWeight.z * (j2 * vec4(inP2, 1.0)).xyz;
    vec3 pp = inWeight.x * (prevJoints[prev + inJoints.x] * vec4(inP0, 1.0)).xyz + inWeight.y * (prevJoints[prev + inJoints.y] * vec4(inP1, 1.0)).xyz
            + inWeight.z * (prevJoints[prev + inJoints.z] * vec4(inP2, 1.0)).xyz;
    vec3 n = inWeight.x * (mat3(j0) * inN0) + inWeight.y * (mat3(j1) * inN1) + inWeight.z * (mat3(j2) * inN2);
    vec4 world = pc.model * vec4(p, 1.0);
    gl_Position = lit.viewProj * world;
    outCur = lit.viewProjNoJitter * world;
    outPrev = lit.prevViewProj * (d.prevModel * vec4(pp, 1.0));
    outWorld = world.xyz;
    outNormal = dot(n, n) > 0.0 ? mat3(pc.model) * n : vec3(0.0);
    outUv = inUv;
    vec4 l = pc.light;
    vec3 tint = pc.iparams.z != 0u ? unpackUnorm4x8(pc.iparams.z).rgb * (255.0 / 256.0) : vec3(1.0);
    outColor = dot(l, vec4(1.0)) > 0.0
        ? vec4(min(tint * (l.x * inLight0.rgb + l.y * inLight1.rgb + l.z * inLight2.rgb + l.w * inLight3.rgb), vec3(1.0)), inColor.a)
        : inColor;
}
