#version 450
#extension GL_GOOGLE_include_directive : require
// 2D UI quads in the virtual 640x480 space. Enhanced widescreen: pos.z moves the vertex with a screen
// edge (uiParams.x virtual pixels beyond 0..640), normal = (pivot.xy, scalable) for the HUD scale.
#include "common.glsl"

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inAnchor;
layout(location = 2) in vec2 inUv;
layout(location = 3) in vec4 inColor;

layout(location = 0) out vec2 outUv;
layout(location = 1) out vec4 outColor;
layout(location = 2) out float outEyeDist;
layout(location = 3) out vec3 outWorld;

void main() {
    vec2 p = inPos.xy;
    if (inAnchor.z > 0.0 && frame.uiParams.y != 1.0) p = inAnchor.xy + (p - inAnchor.xy) * frame.uiParams.y;
    p.x += inPos.z * frame.uiParams.x;
    gl_Position = frame.uiProj * vec4(p, 0.0, 1.0);
    outEyeDist = -1.0; // never fogged
    outWorld = vec3(0.0);
    outUv = inUv;
    outColor = inColor;
}
