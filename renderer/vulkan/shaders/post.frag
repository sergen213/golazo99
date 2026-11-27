#version 450
#extension GL_GOOGLE_include_directive : require
// Output pass: scales the scene target into Layout::dest.
//   params.x = 0: area resample (bilinear, box-filtered when downscaling: SSAA resolve)
//              1: FXAA (Lottes' FXAA 3.11 console variant) then area resample
//              2: sharp bilinear (integer-nearest prescale + bilinear for the fractional rest)
//              3: CRT (sharp bilinear + scanlines + aperture mask)
//   params.yz = scene target size in texels, params.w = output pixels per scene texel (vertical)
#include "common.glsl"
layout(set = 1, binding = 0) uniform sampler2D scene; // linear, clamp

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColor;

float luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }

vec3 fxaa(vec2 uv, vec2 px) {
    vec3 rgbNW = texture(scene, uv + vec2(-1, -1) * px).rgb, rgbNE = texture(scene, uv + vec2(1, -1) * px).rgb;
    vec3 rgbSW = texture(scene, uv + vec2(-1, 1) * px).rgb, rgbSE = texture(scene, uv + vec2(1, 1) * px).rgb;
    vec3 rgbM = texture(scene, uv).rgb;
    float lNW = luma(rgbNW), lNE = luma(rgbNE), lSW = luma(rgbSW), lSE = luma(rgbSE), lM = luma(rgbM);
    float lMin = min(lM, min(min(lNW, lNE), min(lSW, lSE))), lMax = max(lM, max(max(lNW, lNE), max(lSW, lSE)));
    if (lMax - lMin < max(0.0312, lMax * 0.125)) return rgbM; // no edge
    vec2 dir = vec2(-((lNW + lNE) - (lSW + lSE)), (lNW + lSW) - (lNE + lSE));
    float reduce = max((lNW + lNE + lSW + lSE) * 0.25 * 0.125, 1.0 / 128.0);
    dir = clamp(dir / (min(abs(dir.x), abs(dir.y)) + reduce), vec2(-8.0), vec2(8.0)) * px;
    vec3 a = 0.5 * (texture(scene, uv + dir * (1.0 / 3.0 - 0.5)).rgb + texture(scene, uv + dir * (2.0 / 3.0 - 0.5)).rgb);
    vec3 b = a * 0.5 + 0.25 * (texture(scene, uv - dir * 0.5).rgb + texture(scene, uv + dir * 0.5).rgb);
    float lB = luma(b);
    return (lB < lMin || lB > lMax) ? a : b;
}

vec3 area(vec2 uv, vec2 src) {
    float ratio = 1.0 / pc.params.w; // scene texels per output pixel
    if (ratio <= 1.0) return texture(scene, uv).rgb;
    // Downscale: average a ceil(ratio)^2 grid of bilinear taps spanning one output pixel.
    int n = int(ceil(ratio));
    vec3 sum = vec3(0.0);
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) sum += texture(scene, uv + ((vec2(x, y) + 0.5) / float(n) - 0.5) * ratio / src).rgb;
    return sum / float(n * n);
}

vec2 sharpUv(vec2 uv, vec2 src) {
    vec2 t = uv * src, f = fract(t) - 0.5;
    float range = 0.5 - 0.5 / pc.params.w;
    vec2 g = (f - clamp(f, -range, range)) * pc.params.w + 0.5;
    return (floor(t) + g) / src;
}

void main() {
    vec2 src = pc.params.yz;
    int mode = int(pc.params.x);
    vec3 c;
    if (mode == 1) c = fxaa(inUv, 1.0 / src);
    else if (mode == 0) c = area(inUv, src);
    else {
        c = texture(scene, sharpUv(inUv, src)).rgb;
        if (mode == 3) {
            // Scanlines: a gaussian beam per source row, wider for brighter pixels; mask: RGB triads per output column.
            float row = fract(inUv.y * src.y) - 0.5;
            float beam = mix(0.30, 0.45, luma(c));
            float scan = exp(-row * row / (2.0 * beam * beam));
            int col = int(gl_FragCoord.x) % 3;
            vec3 mask = vec3(col == 0 ? 1.0 : 0.82, col == 1 ? 1.0 : 0.82, col == 2 ? 1.0 : 0.82);
            c = clamp(c * scan * mask * 1.45, 0.0, 1.0);
        }
    }
    if (pc.light.x > 0.0) c = sdrToPq(c, pc.light.x); // unlit scene on an HDR10 swapchain, at paper white
    outColor = vec4(c, 1.0);
}
