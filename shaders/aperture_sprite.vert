#version 450

// Hand translation of Aperture Desk Job vs_4_0
// 0x6fcd67ae46a8a71f. The captured DXBC is:
//   mov o0.xyzw, v1.xyzw
//   mov o1.xy,   v2.xyxx
//   mul o2.xy,   v0.xyxx, (1.0, -1.0)
//   mov o2.zw,   (0, 0, 1.0, 1.0)
// D3D's SV_Position Y direction is reproduced here; the replay uses a
// negative-height viewport, matching the existing game-draw paths.
layout(location = 0) in vec3 in_position;
layout(location = 1) in vec4 in_color;
layout(location = 2) in vec2 in_texcoord;

layout(location = 0) out vec4 v_color;
layout(location = 1) out vec2 v_texcoord;

void main() {
    v_color = in_color;
    v_texcoord = in_texcoord;
    gl_Position = vec4(in_position.x, -in_position.y, 0.0, 1.0);
}
