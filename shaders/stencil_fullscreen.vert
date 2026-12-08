#version 450

// Fullscreen triangle for the captured Lethal Company stencil-only pass. The
// original draw has no vertex buffer and no color RTV; its vertex shader is
// replaced by this equivalent SV_VertexID triangle because the replay validates
// stencil-buffer contents, not color.
void main() {
    vec2 p = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
