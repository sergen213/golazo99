#version 450
#extension GL_GOOGLE_include_directive : require
// Lit pipeline composite: G-buffer + shadow mask / AO / GI -> HDR radiance (fullscreen); empty pixels show the sky.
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

// The visible sky: the environment plus the sun (the first directional light): its disc when the source is small (a
// wide one is an overcast sky's bright patch) and the forward-scattering aureole around it (Henyey-Greenstein, g = 0.76).
vec3 sky(vec3 d) {
    vec3 c = envRadiance(d);
    for (int i = 0; i < int(lit.eye.w); ++i) {
        Light l = lit.lights[i];
        if (l.posType.w > 0.5) continue;
        float mu = dot(d, -l.dirRange.xyz), r = max(l.cone.z, 1e-3);
        float disc = (1.0 - smoothstep(r, 1.3 * r + 0.002, sqrt(max(2.0 - 2.0 * mu, 0.0)))) * (1.0 - smoothstep(0.009, 0.035, r));
        float aureole = 0.4224 / (4.0 * PI * pow(1.5776 - 1.52 * mu, 1.5));
        return c + l.colorShadow.rgb * (16.0 * disc + 0.07 * aureole) * smoothstep(-0.05, 0.02, d.y);
    }
    return c;
}

void main() {
    float depth = texture(gDepth, inUv).r;
    vec4 p = lit.invViewProj * vec4(inUv * 2.0 - 1.0, depth, 1.0);
    vec3 P = p.xyz / p.w;
    if (depth >= 1.0) {
        outColor = vec4(applyFog(sky(normalize(P - lit.eye.xyz)), P), 1.0); // P on the far plane: fog hides the sky
        return;
    }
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
