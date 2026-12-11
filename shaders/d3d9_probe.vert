#version 450
// Hand-written Vulkan translation of the D3D9 probe's vs_2_0 shader
// (float3 position in, green color out).
layout(location = 0) in vec3 position;

layout(location = 0) out vec4 color;

void main() {
    gl_Position = vec4(position, 1.0);
    color = vec4(0.1, 0.9, 0.2, 1.0);
}
