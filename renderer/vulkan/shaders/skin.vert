#version 450
#extension GL_GOOGLE_include_directive : require
// PCMD skinned meshes: every influence carries its own position in its joint's frame
// (docs/formats/PCMD.md), position = sum_i w_i * (J[joint_i] * p_i).
#include "common.glsl"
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

layout(location = 0) out vec2 outUv;
layout(location = 1) out vec4 outColor;
layout(location = 2) out float outEyeDist;
layout(location = 3) out vec3 outWorld;

void main() {
    uint base = pc.iparams.x;
    vec3 p = inWeight.x * (joints[base + inJoints.x] * vec4(inP0, 1.0)).xyz
           + inWeight.y * (joints[base + inJoints.y] * vec4(inP1, 1.0)).xyz
           + inWeight.z * (joints[base + inJoints.z] * vec4(inP2, 1.0)).xyz;
    vec4 world = pc.model * vec4(p, 1.0);
    gl_Position = frame.viewProj * world;
    outEyeDist = length((frame.view * world).xyz);
    outWorld = world.xyz;
    outUv = inUv;
    vec4 l = pc.light;
    outColor = inColor;
    if (dot(l, vec4(1.0)) > 0.0) {
        // Model_blendCornerColours 0x40E0C8: truncate each tinted direction weight, then the weighted sum.
        uvec3 tint = pc.iparams.z != 0u ? uvec3(round(unpackUnorm4x8(pc.iparams.z).rgb * 255.0)) : uvec3(256);
        uvec4 weight = uvec4(round(l * 256.0));
        uvec3 sum = ((weight.x * tint) >> 8) * uvec3(round(inLight0.rgb * 255.0))
                  + ((weight.y * tint) >> 8) * uvec3(round(inLight1.rgb * 255.0))
                  + ((weight.z * tint) >> 8) * uvec3(round(inLight2.rgb * 255.0))
                  + ((weight.w * tint) >> 8) * uvec3(round(inLight3.rgb * 255.0));
        outColor.rgb = vec3(min(sum >> 8, uvec3(255))) / 255.0;
    }
}
