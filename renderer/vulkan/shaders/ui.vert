#version 450
// 2D UI quads in the virtual 640x480 space.
layout(set = 0, binding = 0) uniform FrameUbo { mat4 viewProj; mat4 uiProj; } frame;

layout(location = 0) in vec3 inPos;
layout(location = 2) in vec2 inUv;
layout(location = 3) in vec4 inColor;

layout(location = 0) out vec2 outUv;
layout(location = 1) out vec4 outColor;

void main() {
    gl_Position = frame.uiProj * vec4(inPos.xy, 0.0, 1.0);
    outUv = inUv;
    outColor = inColor;
}
