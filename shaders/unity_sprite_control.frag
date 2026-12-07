#version 450

// Negative control for the captured-draw replay. It deliberately ignores the
// captured texture and vertex color and writes an unmistakable magenta. The
// replay must report a mismatch against the captured D3D11 RTV when this
// shader is used; otherwise the comparison harness is not observing output.
layout(location = 0) in vec4 v_color;
layout(location = 1) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

void main() {
    out_color = vec4(1.0, 0.0, 1.0, 1.0);
}
