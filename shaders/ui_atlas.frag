#version 450

// Hand translation of the captured 20 Minutes Till Dawn ps_4_0
// 0xc0e1e2447ccea77e (two-texture UI text draw). RGB comes from t1 and alpha
// from the single-channel t0 atlas, then both are multiplied by vertex color.
layout(set = 1, binding = 0) uniform sampler2D u_alpha;
layout(set = 1, binding = 1) uniform sampler2D u_color;

layout(location = 1) in vec4 v_color;
layout(location = 2) in vec4 v_uv;

layout(location = 0) out vec4 out_color;

void main() {
    vec4 color_sample = texture(u_color, v_uv.zw);
    vec4 alpha_sample = texture(u_alpha, v_uv.xy);
    out_color = vec4(color_sample.rgb * v_color.rgb, alpha_sample.r * v_color.a);
}
