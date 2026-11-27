// Ray tracing passes (vk_rt.cpp): one descriptor set for every RT compute shader. The TLAS instances index RtInstance
// records (custom index); each points at its vertex buffer (Vertex layout: the mesh's, or the per-frame compute-skinned
// copy) and index buffer by device address. Every image of the pass is bound twice: sampled (rtImg) and storage (rtOut).
#extension GL_EXT_ray_query : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require
#extension GL_EXT_shader_16bit_storage : require

struct Light { // lit_common.glsl Light
    vec4 posType, dirRange, colorShadow, cone;
};
layout(set = 0, binding = 0) uniform accelerationStructureEXT tlas;
layout(set = 0, binding = 1) uniform RtUbo {
    mat4 invViewProj; // jittered, like the G-buffer
    vec4 eye;         // xyz, w = light count
    vec4 sky;         // rgb = sky * ambientIntensity, w = bakedLightMix
    vec4 ground;      // rgb = ground * ambientIntensity
    vec4 renderSize;  // xy = G-buffer size, zw = 1 / size
    uvec4 frame;      // x = frame counter
    ivec4 chan;       // shadow channel c -> light index (-1 unused)
    Light lights[16];
} rt;
struct RtInstance {
    uint64_t vb, ib;
    uint tex, flags; // flags: 1 = 32-bit indices
    float alphaCutoff, colorScale, emissive, pad;
};
layout(std430, set = 0, binding = 2) readonly buffer Instances { RtInstance inst[]; };
layout(set = 0, binding = 3) uniform sampler2D rtTex[];
layout(set = 0, binding = 4) uniform sampler2D gDepth;
layout(set = 0, binding = 5) uniform sampler2D gNormal;
layout(set = 0, binding = 6) uniform sampler2D gMotion;
layout(set = 0, binding = 7) uniform sampler2D rtImg[16];  // linear clamp
layout(set = 0, binding = 8) writeonly uniform image2D rtOut[16];

layout(buffer_reference, scalar, buffer_reference_align = 4) readonly buffer Floats { float f[]; };
layout(buffer_reference, scalar, buffer_reference_align = 4) readonly buffer Uints { uint u[]; };
layout(buffer_reference, scalar, buffer_reference_align = 2) readonly buffer Ushorts { uint16_t u[]; };

const float PI = 3.14159265;

vec3 srgbToLinear(vec3 c) { return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), greaterThan(c, vec3(0.04045))); }
vec3 octDecode(vec2 p) {
    vec3 n = vec3(p, 1.0 - abs(p.x) - abs(p.y));
    float t = max(-n.z, 0.0);
    n.xy -= vec2(n.x >= 0.0 ? t : -t, n.y >= 0.0 ? t : -t);
    return normalize(n);
}
vec3 worldPos(ivec2 p, float depth) {
    vec4 w = rt.invViewProj * vec4((vec2(p) + 0.5) * rt.renderSize.zw * 2.0 - 1.0, depth, 1.0);
    return w.xyz / w.w;
}
// Trace-resolution texel q <-> its full-resolution G-buffer pixel.
ivec2 fullPixel(ivec2 q, uint scale) { return min(q * int(scale) + int(scale >> 1), ivec2(rt.renderSize.xy) - 1); }

// Interleaved gradient noise (spatially blue-ish) rotated by an R2 sequence over frames.
float ign(vec2 p) { return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))); }
vec2 rand2(ivec2 p, uint n) {
    return fract(vec2(ign(vec2(p)), ign(vec2(p) + vec2(113.0, 71.0))) + vec2(0.7548776662, 0.5698402910) * float(n % 4096u));
}
void basis(vec3 n, out vec3 t, out vec3 b) {
    t = normalize(cross(abs(n.y) < 0.99 ? vec3(0, 1, 0) : vec3(1, 0, 0), n));
    b = cross(n, t);
}
vec2 disk(vec2 u) {
    float r = sqrt(u.x), a = 6.2831853 * u.y;
    return r * vec2(cos(a), sin(a));
}
// Radiance of the environment seen along d: sky above the horizon, ground below (its cosine-weighted mean over a
// hemisphere is the composite's analytic ambient mix(ground, sky, N.y * 0.5 + 0.5)).
vec3 envRadiance(vec3 d) { return mix(rt.ground.rgb, rt.sky.rgb, smoothstep(-0.05, 0.05, d.y)); }
// Irradiance-style hemisphere ambient of a surface with normal n (as the composite).
vec3 hemi(vec3 n) { return mix(rt.ground.rgb, rt.sky.rgb, n.y * 0.5 + 0.5); }

// Triangle corner indices of primitive `prim` of instance `ii`.
uvec3 triIndices(RtInstance r, uint prim) {
    if ((r.flags & 1u) != 0u) {
        Uints ib = Uints(r.ib);
        return uvec3(ib.u[prim * 3u], ib.u[prim * 3u + 1u], ib.u[prim * 3u + 2u]);
    }
    Ushorts ib = Ushorts(r.ib);
    return uvec3(uint(ib.u[prim * 3u]), uint(ib.u[prim * 3u + 1u]), uint(ib.u[prim * 3u + 2u]));
}
// Vertex layout (f99::render::Vertex, 9 words): pos 0..2, normal 3..5, uv 6..7, rgba 8.
vec2 vtxUv(Floats v, uint i) { return vec2(v.f[i * 9u + 6u], v.f[i * 9u + 7u]); }
vec4 vtxColor(Floats v, uint i) { return unpackUnorm4x8(floatBitsToUint(v.f[i * 9u + 8u])); }
vec3 vtxPos(Floats v, uint i) { return vec3(v.f[i * 9u], v.f[i * 9u + 1u], v.f[i * 9u + 2u]); }
vec3 vtxNormal(Floats v, uint i) { return vec3(v.f[i * 9u + 3u], v.f[i * 9u + 4u], v.f[i * 9u + 5u]); }

// Alpha test of a candidate on an alpha-tested (non-opaque) instance, like the G-buffer: texture alpha * vertex alpha.
bool alphaPass(uint ii, uint prim, vec2 bc) {
    RtInstance r = inst[ii];
    uvec3 i = triIndices(r, prim);
    Floats v = Floats(r.vb);
    vec3 w = vec3(1.0 - bc.x - bc.y, bc);
    vec2 uv = vtxUv(v, i.x) * w.x + vtxUv(v, i.y) * w.y + vtxUv(v, i.z) * w.z;
    float a = vtxColor(v, i.x).a * w.x + vtxColor(v, i.y).a * w.y + vtxColor(v, i.z).a * w.z;
    return textureLod(rtTex[nonuniformEXT(r.tex)], uv, 0.0).a * a >= r.alphaCutoff;
}

// Minimum hit distance of the rays traced next: skips the low-poly facets around a smooth-normal origin (players'
// terminator / self-hits). Set with rayOrigin().
float gTMin = 0.0;

// 1 when nothing (mask) lies between o + d * gTMin and o + d * tmax.
float visibility(vec3 o, vec3 d, float tmax, uint mask) {
    rayQueryEXT q;
    rayQueryInitializeEXT(q, tlas, gl_RayFlagsTerminateOnFirstHitEXT, mask, o, gTMin, d, tmax);
    while (rayQueryProceedEXT(q))
        if (alphaPass(rayQueryGetIntersectionInstanceCustomIndexEXT(q, false), rayQueryGetIntersectionPrimitiveIndexEXT(q, false),
                      rayQueryGetIntersectionBarycentricsEXT(q, false)))
            rayQueryConfirmIntersectionEXT(q);
    return rayQueryGetIntersectionTypeEXT(q, true) == gl_RayQueryCommittedIntersectionNoneEXT ? 1.0 : 0.0;
}

// Direction to light l from P and its unshadowed strength (lit_common.glsl shade()); dist = ray length to the light.
vec3 lightDir(Light l, vec3 P, out float e, out float dist) {
    e = 1.0;
    dist = 1e6;
    if (l.posType.w < 0.5) return -l.dirRange.xyz;
    vec3 d = l.posType.xyz - P;
    dist = max(length(d), 1e-3);
    vec3 L = d / dist;
    float r = dist / max(l.dirRange.w, 1e-3);
    float win = clamp(1.0 - r * r * r * r, 0.0, 1.0);
    e = (1000.0 / dist) * (1000.0 / dist) * win * win;
    if (l.posType.w > 1.5) e *= smoothstep(l.cone.y, l.cone.x, dot(-L, l.dirRange.xyz));
    return L;
}

// Soft-shadow ray towards light l: a cone of half-angle sourceRadius (directional) or a disk of radius sourceRadius
// around the light (point / spot), sampled with u.
float lightVisibility(Light l, vec3 o, vec3 L, float dist, vec2 u, uint mask) {
    vec3 t, b;
    basis(L, t, b);
    vec2 s = disk(u);
    if (l.posType.w < 0.5) return visibility(o, normalize(L + (t * s.x + b * s.y) * tan(l.cone.z)), 1e6, mask);
    vec3 to = l.posType.xyz + (t * s.x + b * s.y) * l.cone.z - o;
    float len = length(to);
    return visibility(o, to / len, len * 0.999, mask);
}

// Ray origin offset off the surface: grows with the distance to the eye (depth reconstruction error); also sets gTMin.
vec3 rayOrigin(vec3 P, vec3 N) {
    float bias = 0.75 + 0.0015 * length(P - rt.eye.xyz);
    gTMin = 1.5 * bias;
    return P + N * bias;
}

const uint kMaskGi = 1u, kMaskShadow = 2u;
