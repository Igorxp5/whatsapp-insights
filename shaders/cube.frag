#version 450

layout(location = 0) in vec3 inColor;
layout(location = 0) out vec4 outColor;

// T0 placeholder: passthrough colour. T2 adds Lambert lighting.
void main() {
    outColor = vec4(inColor, 1.0);
}
