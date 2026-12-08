#version 450

// Fullscreen triangle for the synthetic two-target MRT probe. The D3D11 app
// uses the same SV_VertexID positions and UV, so the interpolated UV matches.
layout(location = 0) out vec2 vUV;

void main() {
    vec2 p = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
    vUV = p;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
