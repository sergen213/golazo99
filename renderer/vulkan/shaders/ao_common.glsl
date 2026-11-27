// Ambient occlusion pass (vk_ao.cpp): shared declarations of ao_trace.comp and ao_resolve.comp.
// "view" = true view space (y up, camera looks down -z); positions come from the jittered projection the G-buffer
// was rasterised with.
layout(set = 0, binding = 0) uniform AoUbo {
    mat4 proj, invProj;   // jittered projection (Vulkan clip) and its inverse
    mat4 view;            // world -> view (normals)
    mat4 prevClipFromView; // last frame's unjittered view-projection * inverse(view): disocclusion depth
    vec4 size;            // xy G-buffer size, zw 1 / size
    vec4 aoSize;          // xy AO trace size, z = scale (1 or 2), w = frame index
    vec4 params;          // x radius (world units), y mode (0 off, 1 SSAO, 2 GTAO), z = 1: history valid
    vec4 key;             // key light in view space: xyz = direction towards it (w 0) or position (w 1); w < 0: none
    vec4 contact;         // x ray length, y occluder thickness (world units), z strength
    vec4 up;              // world up (+y) in view space
} u;
layout(set = 0, binding = 1) uniform sampler2D gDepth;
layout(set = 0, binding = 2) uniform sampler2D gNormal;
layout(set = 0, binding = 3) uniform sampler2D gMotion;
layout(set = 0, binding = 4) uniform sampler2D rawAo;   // resolve only: ao_trace output
layout(set = 0, binding = 5) uniform sampler2D history; // resolve only: last frame's output
layout(set = 0, binding = 6, rgba16f) uniform writeonly image2D outImg;

const float PI = 3.14159265;

vec2 octEncode(vec3 n) { // lit_common.glsl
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
float depthAt(ivec2 px) { return texelFetch(gDepth, clamp(px, ivec2(0), ivec2(u.size.xy) - 1), 0).r; }
vec3 viewPosAt(vec2 uv, float d) {
    vec4 p = u.invProj * vec4(uv * 2.0 - 1.0, d, 1.0);
    return p.xyz / p.w;
}
vec3 viewPos(ivec2 px) { return viewPosAt((vec2(px) + 0.5) * u.size.zw, depthAt(px)); }
// View normal of a lit pixel, zero for unlit / empty ones.
vec3 viewNormal(ivec2 px) {
    vec4 n = texelFetch(gNormal, clamp(px, ivec2(0), ivec2(u.size.xy) - 1), 0);
    return n.w < 0.0 ? vec3(0.0) : normalize(mat3(u.view) * octDecode(n.xy));
}
// Facet normal from the depth buffer (view space, towards the viewer): matches the depth the horizons and rays are
// traced against, where the smooth G-buffer normals of the low-poly players would self-occlude whole triangles.
// Each axis takes the neighbour with the smaller depth step, so silhouettes do not bend it; `fallback` at the
// screen border.
vec3 geometricNormal(ivec2 px, vec3 P, vec3 fallback) {
    vec3 r = viewPos(px + ivec2(1, 0)) - P, l = P - viewPos(px - ivec2(1, 0));
    vec3 d = viewPos(px + ivec2(0, 1)) - P, t = P - viewPos(px - ivec2(0, 1));
    vec3 dx = dot(l, l) == 0.0 || (dot(r, r) > 0.0 && abs(r.z) < abs(l.z)) ? r : l;
    vec3 dy = dot(t, t) == 0.0 || (dot(d, d) > 0.0 && abs(d.z) < abs(t.z)) ? d : t;
    vec3 n = cross(dy, dx);
    if (dot(n, n) < 1e-12) return fallback;
    n = normalize(n);
    return dot(n, P) > 0.0 ? -n : n;
}
// Interleaved gradient noise, offset per frame (the TAA / temporal accumulation integrates it).
float ign(vec2 p) { return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))); }
