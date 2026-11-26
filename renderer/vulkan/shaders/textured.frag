#version 450
#extension GL_GOOGLE_include_directive : require
// Texture * vertex colour * colour scale, optional alpha test, linear eye-distance fog.
#include "common.glsl"
layout(set = 1, binding = 0) uniform sampler2D tex;

layout(location = 0) in vec2 inUv;
layout(location = 1) in vec4 inColor;
layout(location = 2) in float inEyeDist;
layout(location = 0) out vec4 outColor;

const float kBayer4[16] = float[](0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5);

void main() {
    vec4 c = texture(tex, inUv) * inColor;
    if (c.a < pc.params.x) discard;
    c.rgb = min(c.rgb * pc.params.y, vec3(1.0));
    if (frame.fogColor.a > 0.0 && inEyeDist >= 0.0) {
        float f = clamp((frame.fogRange.y - inEyeDist) / (frame.fogRange.y - frame.fogRange.x), 0.0, 1.0);
        c.rgb = mix(frame.fogColor.rgb, c.rgb, f);
    }
    if (frame.fogRange.z > 0.0) {
        // RGB565 target: 4x4 ordered dither, floor(v * levels + threshold) after the target's round-to-nearest.
        // shortcut: applied before blending (D3D dithers the blended result); exact for opaque draws.
        ivec2 p = ivec2(gl_FragCoord.xy) & 3;
        float t = (kBayer4[p.y * 4 + p.x] + 0.5) / 16.0 - 0.5;
        c.rgb = clamp(c.rgb + t / vec3(31.0, 63.0, 31.0), 0.0, 1.0);
    }
    outColor = c;
}
