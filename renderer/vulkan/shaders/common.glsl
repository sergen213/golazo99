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
