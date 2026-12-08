#version 450

// Hand translation of the captured 20 Minutes Till Dawn vs_4_0
// 0x330ecd09407e1d6d (two-texture UI text draw). The captured DXBC snaps the
// transformed position to a half-pixel grid, computes atlas UVs from the
// TEXCOORD1 atlas index, and passes vertex color through.
layout(set = 0, binding = 0) uniform Cb0 { vec4 c[7]; } cb0;
layout(set = 0, binding = 1) uniform Cb1 { vec4 c[7]; } cb1;
layout(set = 0, binding = 2) uniform Cb2 { vec4 c[4]; } cb2;
layout(set = 0, binding = 3) uniform Cb3 { vec4 c[21]; } cb3;

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec4 in_color;
layout(location = 2) in vec2 in_uv0;
layout(location = 3) in vec2 in_uv1;

layout(location = 1) out vec4 v_color;
layout(location = 2) out vec4 v_uv;

void main() {
    vec4 v0 = vec4(in_position, 1.0);
    vec2 r0xy = (v0.w * 0.5) / cb1.c[6].xy + (v0.xy + cb0.c[4].xy);
    vec4 world = cb2.c[0] * r0xy.x + cb2.c[1] * r0xy.y + cb2.c[2] * v0.z +
                 cb2.c[3];
    vec4 clip = cb3.c[17] * world.x + cb3.c[18] * world.y +
                cb3.c[19] * world.z + cb3.c[20] * world.w;
    vec2 half_screen = cb1.c[6].xy * 0.5;
    vec2 snapped = roundEven((clip.xy / clip.w) * half_screen) / half_screen;
    gl_Position = vec4(clip.w * snapped, clip.z, clip.w);
    v_color = in_color * cb0.c[3];
    float index = floor(in_uv1.x * 0.000244140625);
    float offset = in_uv1.x - index * 4096.0;
    vec2 atlas = vec2(index, offset) * cb0.c[2].xy * 0.001953125 + cb0.c[2].zw;
    v_uv = vec4(in_uv0, atlas);
}
