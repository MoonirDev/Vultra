#version 450

// Hand translation of the captured Aperture Desk Job pixel shader
// (ps_4_0, hash 0x6da054399edfdc49). The captured DXBC is:
//   mov o0.xyzw, v0.xyzw
layout(location = 0) in vec4 v_color;
layout(location = 0) out vec4 out_color;

void main() {
    out_color = v_color;
}
