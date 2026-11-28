// Enhanced lit pipeline: declarations and shading shared by the G-buffer, composite and forward-lit shaders.
// Set 0 = FrameUbo (common.glsl: shadow maps, fog in gamma space), set 1 = material texture, set 2 = lit frame data,
// set 3 = composite inputs (G-buffer + pass outputs). See vk_passes.hpp for the target encodings.
#include "common.glsl"

struct Light {
    vec4 posType;     // xyz position, w = type (0 directional, 1 point, 2 spot)
    vec4 dirRange;    // xyz direction the light travels (normalised), w = range
    vec4 colorShadow; // rgb colour (illuminance at 1000 units for point/spot), w = shadow map layer or -1
    vec4 cone;        // x = innerCos, y = outerCos, z = sourceRadius, w = shadowMask channel or -1
};
layout(set = 2, binding = 0) uniform LitUbo {
    mat4 viewProj;         // jittered (rasterisation)
    mat4 invViewProj;      // inverse of viewProj: depth -> world
    mat4 viewProjNoJitter; // motion vectors
    mat4 prevViewProj;     // previous frame, no jitter
    vec4 eye;              // xyz, w = light count
    vec4 sky;              // rgb = sky radiance at the zenith, w = bakedLightMix
    vec4 horizon;          // rgb = sky radiance at the horizon
    vec4 ground;           // rgb = ground radiance, w = giIntensity
    vec4 fogColor;         // linear rgb, a = 1: fog on
    vec4 fogRange;         // x = start, y = end, z = 1: gi replaces the analytic ambient, w = texture LOD bias (upscaling)
    vec4 renderSize;       // xy = G-buffer size, zw = 1 / size
    Light lights[16];
} lit;

struct DrawInfo {
    mat4 prevModel;
    vec4 material; // x = roughness, y = specular F0, z = emissive, w = 1: lit
    uvec4 misc;    // x = joint offset (prevJoints), y = 1: double-sided
};
layout(std430, set = 2, binding = 1) readonly buffer DrawInfos { DrawInfo draws[]; };
layout(std430, set = 2, binding = 2) readonly buffer PrevJoints { mat4 prevJoints[]; };

const float PI = 3.14159265;

#include "sky.glsl"
vec3 envRadiance(vec3 d) { return skyRadiance(d, lit.sky.rgb, lit.horizon.rgb, lit.ground.rgb); }
vec3 envAmbient(vec3 n) { return skyAmbient(n, lit.sky.rgb, lit.horizon.rgb, lit.ground.rgb); }

vec3 srgbToLinear(vec3 c) { return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), greaterThan(c, vec3(0.04045))); }

// Octahedral unit-vector encoding into [-1, 1]^2.
vec2 octEncode(vec3 n) {
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    vec2 p = n.xy;
    if (n.z < 0.0) p = (1.0 - abs(n.yx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    return p;
}
vec3 octDecode(vec2 p) {
    vec3 n = vec3(p, 1.0 - abs(p.x) - abs(p.y));
    float t = max(-n.z, 0.0);
    n.xy -= vec2(n.x >= 0.0 ? t : -t, n.y >= 0.0 ? t : -t);
    return normalize(n);
}

#ifdef LIT_FRAGMENT
layout(set = 0, binding = 2) uniform sampler2DArrayShadow shadowMap;

const vec2 kPoissonLit[16] = vec2[](
    vec2(-0.94201624, -0.39906216), vec2(0.94558609, -0.76890725), vec2(-0.09418410, -0.92938870), vec2(0.34495938, 0.29387760),
    vec2(-0.91588581, 0.45771432), vec2(-0.81544232, -0.87912464), vec2(-0.38277543, 0.27676845), vec2(0.97484398, 0.75648379),
    vec2(0.44323325, -0.97511554), vec2(0.53742981, -0.47373420), vec2(-0.26496911, -0.41893023), vec2(0.79197514, 0.19090188),
    vec2(-0.24188840, 0.99706507), vec2(-0.81409955, 0.91437590), vec2(0.19984126, 0.78641367), vec2(0.14383161, -0.14100790));

// Shadow-map visibility of layer i at P (16-tap rotated Poisson PCF, as textured.frag).
float shadowMapVisibility(int i, vec3 P) {
    vec4 p = frame.shadowViewProj[i] * vec4(P, 1.0);
    if (p.w <= 0.0) return 1.0;
    vec3 q = p.xyz / p.w;
    vec2 uv = q.xy * 0.5 + 0.5;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))) || q.z >= 1.0) return 1.0;
    float radius = frame.shadowParams.w > 0.0 ? frame.shadowParams.w : frame.shadowParams.z * frame.shadowParams.y;
    float a = 6.2831853 * fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    mat2 rot = mat2(cos(a), sin(a), -sin(a), cos(a));
    float v = 0.0;
    for (int k = 0; k < 16; ++k) v += texture(shadowMap, vec4(uv + rot * kPoissonLit[k] * radius, float(i), q.z));
    return v / 16.0;
}

// Contact shadow (composite only): visibility of light gContactLight, multiplying its direct term (ao pass, ao.g).
float gContact = 1.0;
int gContactLight = -1;
// The key light of the contact shadows: first directional light, else the strongest spot (vk_ao.cpp keyLight()).
int keyLight() {
    int best = -1;
    float bestLum = -1.0;
    for (int i = 0; i < int(lit.eye.w); ++i) {
        if (lit.lights[i].posType.w < 0.5) return i;
        float lum = dot(lit.lights[i].colorShadow.rgb, vec3(0.2126, 0.7152, 0.0722));
        if (lit.lights[i].posType.w > 1.5 && lum > bestLum) best = i, bestLum = lum;
    }
    return best;
}

// Linear radiance of a lit surface. mask: shadowMask texel (channels per vk_passes.hpp; useMask false = none),
// ao occludes the ambient light, gi is the traced irradiance / pi (zero without it).
vec3 shade(vec3 P, vec3 N, vec3 albedo, float rough, float f0, vec4 mask, bool useMask, float ao, vec3 gi) {
    vec3 V = normalize(lit.eye.xyz - P);
    float NdV = max(dot(N, V), 1e-4);
    float a = max(rough * rough, 0.002), a2 = a * a, k = (rough + 1.0) * (rough + 1.0) / 8.0;
    float f90 = min(50.0 * f0, 1.0); // a material with almost no specular (F0 under 0.02) loses its grazing reflection too
    vec3 c = vec3(0.0);
    int n = int(lit.eye.w);
    for (int i = 0; i < n; ++i) {
        Light l = lit.lights[i];
        vec3 L;
        float e = 1.0;
        if (l.posType.w < 0.5) L = -l.dirRange.xyz;
        else {
            vec3 d = l.posType.xyz - P;
            float dist = max(length(d), 1e-3);
            L = d / dist;
            float r = dist / max(l.dirRange.w, 1e-3);
            float win = clamp(1.0 - r * r * r * r, 0.0, 1.0);
            e = (1000.0 / dist) * (1000.0 / dist) * win * win;
            if (l.posType.w > 1.5) e *= smoothstep(l.cone.y, l.cone.x, dot(-L, l.dirRange.xyz));
        }
        float NdL = dot(N, L);
        if (NdL <= 0.0 || e <= 0.0) continue;
        int ch = int(l.cone.w), layer = int(l.colorShadow.w);
        if (useMask && ch >= 0) e *= mask[ch];
        else if (layer >= 0) e *= shadowMapVisibility(layer, P + N * 2.0);
        if (i == gContactLight) e *= gContact;
        if (e <= 0.0) continue;
        vec3 H = normalize(L + V);
        float NdH = max(dot(N, H), 0.0), VdH = max(dot(V, H), 0.0);
        float D = a2 / (PI * pow(NdH * NdH * (a2 - 1.0) + 1.0, 2.0));
        float G = NdV / (NdV * (1.0 - k) + k) * NdL / (NdL * (1.0 - k) + k);
        float F = f0 + (f90 - f0) * pow(1.0 - VdH, 5.0);
        vec3 spec = vec3(D * G * F / (4.0 * NdV * NdL));
        c += (albedo * (1.0 - F) / PI + spec) * l.colorShadow.rgb * e * NdL;
    }
    // Ambient. Diffuse: the environment's light (or the traced GI that replaces it) under multi-bounce AO (Jimenez et
    // al. 2016: a bright crease relights itself). Specular, for glossy materials only (roughness under 0.8: a matte
    // 1998 texture already carries its dull reflection of the sky): the split-sum BRDF (Karis's fit) of what the
    // reflection sees, the sky above the stands (its mean for a rough lobe) and the ground's radiance up to their
    // height (a stadium has no horizon), under Lagarde's specular occlusion.
    vec3 diffuse = (lit.fogRange.z > 0.5 ? vec3(0.0) : envAmbient(N)) + gi * lit.ground.w;
    vec3 aoMb = max(vec3(ao), ((ao * (2.0404 * albedo - 0.3324) + 0.6417 - 4.7951 * albedo) * ao + 2.7552 * albedo + 0.6903) * ao);
    vec3 R = reflect(-V, N);
    vec3 mirror = mix(lit.ground.rgb, mix(envAmbient(vec3(0.0, 1.0, 0.0)), envRadiance(R), (1.0 - rough) * (1.0 - rough)), smoothstep(0.1, 0.5, R.y));
    vec4 r = rough * vec4(-1.0, -0.0275, -0.572, 0.022) + vec4(1.0, 0.0425, 1.04, -0.04);
    vec2 ab = vec2(-1.04, 1.04) * (min(r.x * r.x, exp2(-9.28 * NdV)) * r.x + r.y) + r.zw;
    float so = clamp(pow(NdV + ao, exp2(-16.0 * rough - 1.0)) - 1.0 + ao, 0.0, 1.0) * clamp(2.0 - 2.5 * rough, 0.0, 1.0);
    return c + albedo * diffuse * aoMb + mirror * (f0 * ab.x + f90 * ab.y) * so;
}

vec3 applyFog(vec3 c, vec3 P) {
    if (lit.fogColor.a <= 0.0) return c;
    float f = clamp((lit.fogRange.y - length(P - lit.eye.xyz)) / (lit.fogRange.y - lit.fogRange.x), 0.0, 1.0);
    return mix(lit.fogColor.rgb, c, f);
}
#endif
