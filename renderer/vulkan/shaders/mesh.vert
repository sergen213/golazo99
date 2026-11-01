#version 450
// 3D meshes: world transform from push constants, camera from the per-frame UBO.
layout(set = 0, binding = 0) uniform FrameUbo { mat4 viewProj; mat4 uiProj; } frame;
layout(push_constant) uniform Push { mat4 model; vec4 params; } pc;

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv;
layout(location = 3) in vec4 inColor;

layout(location = 0) out vec2 outUv;
layout(location = 1) out vec4 outColor;

void main() {
    // Unlit for now: inNormal is carried for when the game's lighting model is reversed.
    gl_Position = frame.viewProj * pc.model * vec4(inPos, 1.0);
    outUv = inUv;
    outColor = inColor;
}
