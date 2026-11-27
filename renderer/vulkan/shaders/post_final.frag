#version 450
#extension GL_GOOGLE_include_directive : require
// Post chain output: chromatic aberration, exposure, energy-conserving bloom, grading (tint, contrast, saturation),
// vignette, tonemap (AgX / ACES / Reinhard / off = clip), film grain, dither, then sRGB (SDR) or BT.2020 PQ (HDR10).
//   in0 = scene (display), in1 = bloom (level 0, sum of all levels)
//   a = (bloom intensity, threshold, knee, 1 / levels), b = (saturation, contrast, vignette, film grain)
//   c = (tint rgb, chromatic aberration), d = (HDR peak / paper white P, HDR midtone scale s, paper white / 10000, aspect)
//   e.x = grain cell size in pixels; n = (tonemapper 0 ACES / 1 AgX / 2 Reinhard / 3 off, 1 = HDR10, frame number, -)
#define POST_READONLY
#include "post_common.glsl"

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColor;

vec3 softThreshold(vec3 c) { // as post_bloom_down.comp
    float br = max(c.r, max(c.g, c.b));
    float k = pc.a.z;
    float rq = clamp(br - pc.a.y + k, 0.0, 2.0 * k);
    rq = rq * rq / (4.0 * k + 1e-5);
    return c * (max(rq, br - pc.a.y) / max(br, 1e-5));
}

vec3 aces(vec3 x) { return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0); } // Narkowicz fit

// AgX (T. Sobotka), base look: inset matrix, log2 encoding over [-12.47, 4.03] EV, the 6th-order sigmoid fit, outset
// matrix and the 2.2 display power undone back to linear (B. Wrensch's reference implementation).
vec3 agx(vec3 c) {
    const mat3 inset = mat3(0.842479062253094, 0.0423282422610123, 0.0423756549057051, 0.0784335999999992, 0.878468636469772,
                            0.0784336, 0.0792237451477643, 0.0791661274605434, 0.879142973793104);
    const mat3 outset = mat3(1.19687900512017, -0.0528968517574562, -0.0529716355144438, -0.0980208811401368, 1.15190312990417,
                             -0.0980434501171241, -0.0990297440797205, -0.0989611768448433, 1.15107367264116);
    const float minEv = -12.47393, maxEv = 4.026069;
    vec3 x = inset * max(c, vec3(1e-10));
    x = clamp((log2(x) - minEv) / (maxEv - minEv), 0.0, 1.0);
    vec3 x2 = x * x, x4 = x2 * x2;
    x = 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4 - 6.868 * x2 * x + 0.4298 * x2 + 0.1191 * x - 0.00232;
    // Look between AgX "base" and "punchy" (ASC CDL power 1.2, saturation 1.2): base alone reads washed out here.
    x = pow(max(x, vec3(0.0)), vec3(1.2));
    float l = dot(x, vec3(0.2126, 0.7152, 0.0722));
    x = l + 1.2 * (x - l);
    return pow(max(outset * x, vec3(0.0)), vec3(2.2));
}

vec3 tonemap(vec3 x) {
    if (pc.n.x == 1) return agx(x);
    if (pc.n.x == 3) return min(x, vec3(1.0)); // off: no curve, only the clip at white
    if (pc.n.x == 2) return x / (1.0 + luminance(x)) ; // luminance Reinhard keeps hue
    return aces(x);
}

vec3 linearToSrgb(vec3 c) { return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, greaterThan(c, vec3(0.0031308))); }
vec3 pq(vec3 y) { // SMPTE ST 2084, y = luminance / 10000 nits
    const float m1 = 0.1593017578125, m2 = 78.84375, c1 = 0.8359375, c2 = 18.8515625, c3 = 18.6875;
    vec3 p = pow(clamp(y, 0.0, 1.0), vec3(m1));
    return pow((c1 + c2 * p) / (1.0 + c3 * p), vec3(m2));
}
const mat3 kBt709To2020 = mat3(0.6274040, 0.0690970, 0.0163916, 0.3292820, 0.9195400, 0.0880132, 0.0433136, 0.0113612, 0.8955950);

float hash(vec3 p) {
    p = fract(p * vec3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return fract((p.x + p.y) * p.z);
}
float grainNoise(vec2 px, float t) { // smooth value noise on grain-sized cells, new pattern every frame
    vec2 q = px / pc.e.x, i = floor(q), f = q - i;
    f = f * f * (3.0 - 2.0 * f);
    float a = hash(vec3(i, t)), b = hash(vec3(i + vec2(1, 0), t)), c = hash(vec3(i + vec2(0, 1), t)), d = hash(vec3(i + 1.0, t));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y) * 2.0 - 1.0;
}

void main() {
    vec2 uv = inUv;
    vec3 c;
    if (pc.c.w > 0.0) { // lateral chromatic aberration: red and blue scaled apart radially
        vec2 o = (uv - 0.5) * pc.c.w * length(uv - 0.5) * 2.0;
        c = vec3(texture(in0, uv + o).r, texture(in0, uv).g, texture(in0, uv - o).b);
    } else c = texture(in0, uv).rgb;
    if (any(isnan(c))) c = vec3(0.0);
    c = max(c, vec3(0.0)) * expo.scale;
    if (pc.a.x > 0.0) c += pc.a.x * (texture(in1, uv).rgb * pc.a.w - softThreshold(c)); // the bright part is spread
    c = max(c, vec3(0.0)) * pc.c.rgb;
    c = 0.18 * pow(c / 0.18 + 1e-7, vec3(pc.b.y)); // contrast around middle grey (log space)
    c = max(mix(vec3(luminance(c)), c, pc.b.x), vec3(0.0));
    if (pc.b.z > 0.0) {
        vec2 r = (uv - 0.5) * vec2(pc.d.w, 1.0) / length(vec2(pc.d.w, 1.0) * 0.5);
        c *= 1.0 - pc.b.z * pow(clamp(dot(r, r), 0.0, 1.0), 1.25);
    }

    bool hdr = pc.n.y == 1;
    vec3 t = hdr ? pc.d.x * tonemap(c / pc.d.y) : tonemap(c); // HDR: paper-white relative, highlights up to P
    vec3 e = hdr ? pq(kBt709To2020 * t * pc.d.z) : linearToSrgb(clamp(t, 0.0, 1.0));
    float l = hdr ? luminance(clamp(t, 0.0, 1.0)) : luminance(e);
    if (pc.b.w > 0.0) // film grain: strongest in shadows and midtones, fading in highlights
        e += grainNoise(gl_FragCoord.xy, float(pc.n.z % 977)) * pc.b.w * (1.0 - 0.75 * l) * (hdr ? 0.5 : 1.0);
    // Triangular dither of one output step against banding in skies and vignettes.
    float q = hdr ? 1023.0 : 255.0;
    e += (hash(vec3(gl_FragCoord.xy, float(pc.n.z % 61))) + hash(vec3(gl_FragCoord.yx + 17.0, float(pc.n.z % 59))) - 1.0) / q;
    outColor = vec4(clamp(e, 0.0, 1.0), 1.0);
}
