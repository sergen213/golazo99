#version 450
#extension GL_GOOGLE_include_directive : require
// Shadow-map pass, rigid casters: world position into shadow layer iparams.y (depth only).
#include "common.glsl"

layout(location = 0) in vec3 inPos;

void main() {
    gl_Position = frame.shadowViewProj[pc.iparams.y] * (pc.model * vec4(inPos, 1.0));
}
