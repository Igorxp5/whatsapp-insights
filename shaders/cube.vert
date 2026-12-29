#version 450

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec3 inColor;

layout(push_constant) uniform PushConstants {
    mat4 model;
    mat4 view;
    mat4 proj;
} push;

layout(location = 0) out vec3 outWorldPosition;
layout(location = 1) out vec3 outWorldNormal;
layout(location = 2) out vec3 outColor;

void main() {
    vec4 worldPosition = push.model * vec4(inPosition, 1.0);
    outWorldPosition = worldPosition.xyz;
    outWorldNormal = mat3(push.model) * inNormal;
    outColor = inColor;
    gl_Position = push.proj * push.view * worldPosition;
}
