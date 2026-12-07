#version 450

// Hand translation of the captured 20 Minutes Till Dawn pixel shader
// shader_3_ps.dxbc (ps_4_0): mov o0.xyzw, v1.xyzw.
// HLSL "linear" is perspective-correct, which is GLSL's default "smooth"
// interpolation. The harness vertex shader emits the same color at every
// vertex, so the interpolation mode is not observable in this scene.
layout(location = 0) in vec4 v_color;
layout(location = 0) out vec4 out_color;

void main() {
    out_color = v_color;
}
