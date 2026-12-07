#version 450

// Hand translation of the captured 20 Minutes Till Dawn vertex shader
// shader_4_vs.dxbc (vs_4_0):
//   mul/mad position by CB1[0..3], then CB2[17..20]
//   UV = v2.xy * CB0[2].xy + CB0[2].zw
// The UBOs use std140 vec4 arrays, which match the tightly packed D3D11
// constant buffers one vec4 at a time.
layout(location = 0) in vec3 in_position;
layout(location = 1) in vec4 in_color;
layout(location = 2) in vec2 in_texcoord;

layout(set = 0, binding = 0) uniform CB0 { vec4 cb0[3]; };
layout(set = 0, binding = 1) uniform CB1 { vec4 cb1[4]; };
layout(set = 0, binding = 2) uniform CB2 { vec4 cb2[21]; };

layout(location = 0) out vec4 v_color;
layout(location = 1) out vec2 v_uv;

void main() {
    vec4 world = cb1[0] * in_position.x +
                 cb1[1] * in_position.y +
                 cb1[2] * in_position.z +
                 cb1[3];
    vec4 clip = cb2[17] * world.x +
                cb2[18] * world.y +
                cb2[19] * world.z +
                cb2[20] * world.w;
    gl_Position = clip;
    v_color = in_color;
    v_uv = in_texcoord * cb0[2].xy + cb0[2].zw;
}
