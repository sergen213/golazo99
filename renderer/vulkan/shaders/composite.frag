#version 450
#extension GL_GOOGLE_include_directive : require
// Lit pipeline composite: G-buffer + shadow mask / AO / GI -> HDR radiance (fullscreen, sky pixels discarded).
#define LIT_FRAGMENT
#include "lit_common.glsl"
layout(set = 3, binding = 0) uniform sampler2D gDepth;
layout(set = 3, binding = 1) uniform sampler2D gAlbedo;
layout(set = 3, binding = 2) uniform sampler2D gNormal;
layout(set = 3, binding = 3) uniform sampler2D shadowMaskTex;
layout(set = 3, binding = 4) uniform sampler2D aoTex;
layout(set = 3, binding = 5) uniform sampler2D giTex;

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColor;

void main() {
    float depth = texture(gDepth, inUv).r;
    if (depth >= 1.0) discard;
    vec4 p = lit.invViewProj * vec4(inUv * 2.0 - 1.0, depth, 1.0);
    vec3 P = p.xyz / p.w;
    vec4 a = texture(gAlbedo, inUv), n = texture(gNormal, inUv);
    vec3 c = a.rgb;
    if (n.w >= 0.0) {
        vec2 ao = texture(aoTex, inUv).rg; // r = ambient occlusion, g = contact shadow of the key light
        gContact = ao.g;
        gContactLight = ao.g < 1.0 ? keyLight() : -1;
        c = shade(P, octDecode(n.xy), a.rgb, n.z, n.w, texture(shadowMaskTex, inUv), true, ao.r, texture(giTex, inUv).rgb);
    }
    c += a.rgb * a.a * 4.0; // emissive
    outColor = vec4(applyFog(c, P), 1.0);
}
