// Post chain (vk_post.cpp) shared declarations: one descriptor set layout and one push block for every pass.
//   binding 0..3  sampled inputs (linear clamp sampler; texelFetch where exact texels are needed)
//   binding 4..5  storage outputs (rgba16f intermediates in GENERAL layout)
//   binding 6     exposure state + luminance histogram (persists across frames)
layout(set = 0, binding = 0) uniform sampler2D in0;
layout(set = 0, binding = 1) uniform sampler2D in1;
layout(set = 0, binding = 2) uniform sampler2D in2;
layout(set = 0, binding = 3) uniform sampler2D in3;
#ifdef POST_READONLY
layout(set = 0, binding = 6) readonly buffer Exposure {
#else
layout(set = 0, binding = 6) buffer Exposure {
#endif
    float ev;     // adapted auto-exposure EV (without the bias); manual: 0
    float scale;  // final exposure multiplier 2^(ev + bias)
    float avgLog; // metered log2 luminance of the last frame
    float pad;
    uint hist[256];
} expo;
layout(push_constant) uniform PostPush {
    vec4 a, b, c, d, e;
    ivec4 n;
} pc;

float luminance(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }
// Hardware depth -> eye distance; pc.e.xyz = (B, A, s) of the projection (dist = B / (d + s * A)).
float linearDepth(float d) { return pc.e.x / (d + pc.e.z * pc.e.y); }
// Interleaved gradient noise (Jimenez 2014), per pixel and frame.
float ign(vec2 p) { return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))); }
