#version 450

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec3 inColor;

layout(push_constant) uniform PushConstants {
    mat4 model;
    mat4 view;
    mat4 proj;
} push;

layout(location = 0) out vec3 outColor;

void main() {
    gl_Position = push.proj * push.view * push.model * vec4(inPosition, 1.0);
    // T0 placeholder: passthrough colour. T2 adds world-space normal/position.
    outColor = inColor;
}
