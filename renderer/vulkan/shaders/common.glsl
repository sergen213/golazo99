// Shared declarations (included by every shader).
layout(set = 0, binding = 0) uniform FrameUbo {
    mat4 viewProj;
    mat4 uiProj;
    mat4 view;
    vec4 fogColor; // rgb, a = 1 when fog is enabled
    vec4 fogRange; // x = start, y = end (eye distance), z = 1: 16-bit target, ordered dither
    // Enhanced additions (all zero / identity in original mode).
    vec4 uiParams;          // x = widescreen half-extension of the 640 virtual width, y = HUD scale
    mat4 shadowViewProj[4]; // world -> shadow clip (Vulkan Y), per shadow-map layer
    vec4 shadowColor[4];    // rgb, a = strength
    vec4 shadowParams;      // x = light count, y = 1 / map size, z = PCF radius in texels, w > 0: PCF radius in UV (overrides z)
} frame;
// params: x = alpha cutoff, y = colour scale, z = 1: receives shadows; iparams.x = first joint matrix
// (skinned meshes), iparams.y = shadow layer (shadow pass), iparams.z = light tint RGBA8 (skinned, 0 = none)
layout(push_constant) uniform Push { mat4 model; vec4 params; uvec4 iparams; vec4 light; } pc;

// HDR10 swapchain output (vk post pass / UI): display-encoded sRGB art -> BT.2020 PQ at `paper` = paper white / 10000.
vec3 sdrToPq(vec3 c, float paper) {
    c = mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), greaterThan(c, vec3(0.04045)));
    c = mat3(0.6274040, 0.0690970, 0.0163916, 0.3292820, 0.9195400, 0.0880132, 0.0433136, 0.0113612, 0.8955950) * c * paper;
    vec3 p = pow(clamp(c, 0.0, 1.0), vec3(0.1593017578125));
    return pow((0.8359375 + 18.8515625 * p) / (1.0 + 18.6875 * p), vec3(78.84375));
}
