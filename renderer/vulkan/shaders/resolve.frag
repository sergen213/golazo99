#version 450
// Interim lit-pipeline resolve (vk_post.cpp, replaced in phase 2): exposure, ACES fit tonemap, sRGB encode.
layout(set = 0, binding = 0) uniform sampler2D hdr;
layout(push_constant) uniform Push { vec4 params; } pc; // x = exposure scale (2^exposureEv)

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColor;

vec3 aces(vec3 x) { return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0); }
vec3 linearToSrgb(vec3 c) { return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, greaterThan(c, vec3(0.0031308))); }

void main() { outColor = vec4(linearToSrgb(aces(texture(hdr, inUv).rgb * pc.params.x)), 1.0); }
