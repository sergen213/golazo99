#version 450
// Texture * vertex colour with optional alpha test (params.x = cutoff, 0 disables).
layout(set = 1, binding = 0) uniform sampler2D tex;
layout(push_constant) uniform Push { mat4 model; vec4 params; } pc;

layout(location = 0) in vec2 inUv;
layout(location = 1) in vec4 inColor;
layout(location = 0) out vec4 outColor;

void main() {
    vec4 c = texture(tex, inUv) * inColor;
    if (c.a < pc.params.x) discard;
    outColor = c;
}
