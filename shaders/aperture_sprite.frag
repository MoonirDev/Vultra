#version 450

// Hand translation of Aperture Desk Job ps_4_0
// 0x919ce09b6e36b718. The captured DXBC samples t0 with s0, applies the
// CB0 texture-fit arithmetic, then multiplies by the interpolated vertex
// color. For the captured CB the aspect is exactly 1, but the arithmetic is
// kept so the translation is not silently specialized.
layout(set = 0, binding = 0) uniform sampler2D u_texture;
layout(set = 0, binding = 1) uniform PsConstants {
    vec4 c0;
    vec4 c1;
} cb;

layout(location = 0) in vec4 v_color;
layout(location = 1) in vec2 v_texcoord;
layout(location = 0) out vec4 out_color;

void main() {
    vec2 ratio = cb.c0.zw / cb.c1.xy;
    float aspect = ratio.x / ratio.y;
    vec2 adjusted = vec2((v_texcoord.x - 0.5) * aspect + 0.5,
                         (v_texcoord.y - 0.5) / aspect + 0.5);
    vec2 uv = aspect > 1.0 ? adjusted : v_texcoord;
    out_color = texture(u_texture, uv) * v_color;
}
