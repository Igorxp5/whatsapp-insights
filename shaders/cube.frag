#version 450

layout(location = 1) in vec3 inWorldNormal;
layout(location = 2) in vec3 inColor;

layout(location = 0) out vec4 outColor;

void main() {
    vec3 lightDirection = normalize(vec3(0.5, 0.8, 0.6));
    vec3 normal = normalize(inWorldNormal);
    float diffuse = max(dot(normal, lightDirection), 0.0);
    outColor = vec4(inColor * diffuse, 1.0);
}
