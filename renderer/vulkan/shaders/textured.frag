#version 450
#extension GL_GOOGLE_include_directive : require
// Texture * vertex colour * colour scale, optional alpha test, shadow maps (enhanced receivers),
// linear eye-distance fog.
#include "common.glsl"
layout(set = 1, binding = 0) uniform sampler2D tex;
layout(set = 0, binding = 2) uniform sampler2DArrayShadow shadowMap;

layout(location = 0) in vec2 inUv;
layout(location = 1) in vec4 inColor;
layout(location = 2) in float inEyeDist;
layout(location = 3) in vec3 inWorld;
layout(location = 0) out vec4 outColor;

const float kBayer4[16] = float[](0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5);
// 16-tap Poisson disc (unit radius) for percentage-closer filtering.
const vec2 kPoisson[16] = vec2[](
    vec2(-0.94201624, -0.39906216), vec2(0.94558609, -0.76890725), vec2(-0.09418410, -0.92938870), vec2(0.34495938, 0.29387760),
    vec2(-0.91588581, 0.45771432), vec2(-0.81544232, -0.87912464), vec2(-0.38277543, 0.27676845), vec2(0.97484398, 0.75648379),
    vec2(0.44323325, -0.97511554), vec2(0.53742981, -0.47373420), vec2(-0.26496911, -0.41893023), vec2(0.79197514, 0.19090188),
    vec2(-0.24188840, 0.99706507), vec2(-0.81409955, 0.91437590), vec2(0.19984126, 0.78641367), vec2(0.14383161, -0.14100790));

vec3 applyShadows(vec3 c) {
    int n = int(frame.shadowParams.x);
    float radius = frame.shadowParams.w > 0.0 ? frame.shadowParams.w : frame.shadowParams.z * frame.shadowParams.y;
    // Rotate the disc per pixel so the 16 taps blur into noise-free soft edges instead of banding.
    float a = 6.2831853 * fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    mat2 rot = mat2(cos(a), sin(a), -sin(a), cos(a));
    for (int i = 0; i < n; ++i) {
        vec4 p = frame.shadowViewProj[i] * vec4(inWorld, 1.0);
        if (p.w <= 0.0) continue;
        vec3 q = p.xyz / p.w;
        vec2 uv = q.xy * 0.5 + 0.5;
        if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))) || q.z >= 1.0) continue;
        float lit = 0.0;
        for (int k = 0; k < 16; ++k) lit += texture(shadowMap, vec4(uv + rot * kPoisson[k] * radius, float(i), q.z));
        c = mix(c, frame.shadowColor[i].rgb, frame.shadowColor[i].a * (1.0 - lit / 16.0));
    }
    return c;
}

void main() {
    vec4 c = texture(tex, inUv) * inColor;
    if (c.a < pc.params.x) discard;
    c.rgb = min(c.rgb * pc.params.y, vec3(1.0));
    if (pc.params.z > 0.0) c.rgb = applyShadows(c.rgb);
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
    if (pc.params.w > 0.0) c.rgb = sdrToPq(c.rgb, pc.params.w); // UI on an HDR10 swapchain (blends in PQ, like gamma)
    outColor = c;
}
