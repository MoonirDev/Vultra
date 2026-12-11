#version 450
// Hand-written Vulkan translation of the D3D9 probe's ps_2_0 shader
// (returns the interpolated vertex color).
layout(location = 0) in vec4 color;

layout(location = 0) out vec4 out_color;

void main() {
    out_color = color;
}
