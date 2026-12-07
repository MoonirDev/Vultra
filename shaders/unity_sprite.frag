#version 450

// Hand translation of the captured 20 Minutes Till Dawn pixel shader
// shader_5_ps.dxbc (ps_4_0):
//   sample r0, v2.xyxx, t0, s0
//   add  r0, r0, r0
//   mul  o0, r0, v1
layout(location = 0) in vec4 v_color;
layout(location = 1) in vec2 v_uv;
layout(set = 1, binding = 0) uniform sampler2D u_texture;
layout(location = 0) out vec4 out_color;

void main() {
    vec4 sampled = texture(u_texture, v_uv);
    out_color = (sampled + sampled) * v_color;
}
