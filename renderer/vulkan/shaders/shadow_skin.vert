#version 450
#extension GL_GOOGLE_include_directive : require
// Shadow-map pass, skinned casters: the same skinning as skin.vert, so the shadow follows the pose.
#include "common.glsl"
layout(std430, set = 0, binding = 1) readonly buffer Joints { mat4 joints[]; };

layout(location = 4) in vec3 inP0;
layout(location = 5) in vec3 inP1;
layout(location = 6) in vec3 inP2;
layout(location = 7) in vec3 inWeight;
layout(location = 8) in uvec4 inJoints;

void main() {
    uint base = pc.iparams.x;
    vec3 p = inWeight.x * (joints[base + inJoints.x] * vec4(inP0, 1.0)).xyz
           + inWeight.y * (joints[base + inJoints.y] * vec4(inP1, 1.0)).xyz
           + inWeight.z * (joints[base + inJoints.z] * vec4(inP2, 1.0)).xyz;
    gl_Position = frame.shadowViewProj[pc.iparams.y] * (pc.model * vec4(p, 1.0));
}
