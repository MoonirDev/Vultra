#version 450

// Hand translation of the captured 20 Minutes Till Dawn vs_4_0
// 0x9d5a11256c26965a. The captured DXBC applies cb3[1].xy to the input XY,
// transforms by cb1 rows 0..3, then by cb2 rows 17..20. Color and UV pass
// through; color is scaled by cb0[2] and cb3[0].
layout(set = 0, binding = 0) uniform Cb0 { vec4 c[3]; } cb0;
layout(set = 0, binding = 1) uniform Cb1 { vec4 c[4]; } cb1;
layout(set = 0, binding = 2) uniform Cb2 { vec4 c[21]; } cb2;
layout(set = 0, binding = 3) uniform Cb3 { vec4 c[2]; } cb3;

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec4 in_color;
layout(location = 2) in vec2 in_uv;

layout(location = 0) out vec4 v_color;
layout(location = 1) out vec2 v_uv;

void main() {
    vec2 xy = in_position.xy * cb3.c[1].xy;
    vec4 r0 = cb1.c[0] * xy.x + cb1.c[1] * xy.y + cb1.c[2] * in_position.z + cb1.c[3];
    gl_Position = cb2.c[17] * r0.x + cb2.c[18] * r0.y + cb2.c[19] * r0.z + cb2.c[20] * r0.w;
    v_uv = in_uv;
    v_color = in_color * cb0.c[2] * cb3.c[0];
}
