#version 450

// Negative control for the captured two-texture UI draw. It ignores both
// captured textures and writes magenta, so the replay must report a mismatch
// if the comparison harness is observing the rendered output.
layout(location = 1) in vec4 v_color;
layout(location = 2) in vec4 v_uv;

layout(location = 0) out vec4 out_color;

void main() {
    out_color = vec4(1.0, 0.0, 1.0, 1.0);
}
