#version 450

// Hand translation of the captured 20 Minutes Till Dawn ps_4_0
// 0xd8e97a3256713781. Sample the captured BC3 texture, multiply by the
// interpolated vertex color, then premultiply RGB by alpha. The captured
// blend state is ONE / INV_SRC_ALPHA.
layout(set = 1, binding = 0) uniform sampler2D u_texture;

layout(location = 0) in vec4 v_color;
layout(location = 1) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

void main() {
    vec4 r0 = texture(u_texture, v_uv) * v_color;
    out_color = vec4(r0.rgb * r0.a, r0.a);
}
