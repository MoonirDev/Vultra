#version 450

// Hand translation of ATLYSS character-preview PS 0xdf385a048ecae266.
// Samples t0, rotates the sampled color vector through a tangent-space basis,
// applies desaturation/tint/emission and blends the spherical-harmonic ambient
// term.
layout(set = 0, binding = 6) uniform Cb0 { vec4 c[7]; } cb0;
layout(set = 0, binding = 7) uniform Cb1 { vec4 c[1]; } cb1;
layout(set = 0, binding = 8) uniform Cb2 { vec4 c[1]; } cb2;
layout(set = 1, binding = 0) uniform sampler2D u_texture;

layout(location = 1) in vec3 v_uv_fog;
layout(location = 2) in vec3 v_normal;
layout(location = 4) in vec4 v_color;
layout(location = 5) in vec3 v_ambient;

layout(location = 0) out vec4 out_color;

void main() {
    vec4 r0 = texture(u_texture, v_uv_fog.xy);
    vec3 r1 = r0.zxy * 0.577350;
    r1 = r0.zxy * 0.577350 - r1.zxy;
    float angle = cb0.c[6].x * 0.017453;
    float s = sin(angle);
    float c = cos(angle);
    r1 = r1 * s;
    r1 = r0.xyz * c + r1;
    float w = 1.0 - c;
    float d = dot(vec3(0.577350), r0.xyz) * 0.577350;
    vec3 col = d * w + r1;
    col = col - vec3(0.5);
    col = col * cb0.c[6].z + cb0.c[6].y;
    col = col + vec3(0.5);
    float luma = dot(col, vec3(0.299, 0.587, 0.114));
    col = cb0.c[6].w * (col - vec3(luma)) + luma;
    col = col * cb0.c[5].xyz;
    col = col * v_color.xyz;
    vec3 emission = col * cb0.c[2].xyz;
    col = col * v_ambient;
    float ndl = max(dot(v_normal, cb1.c[0].xyz), 0.0);
    col = emission * ndl + col;
    col = col - cb2.c[0].xyz;
    col = clamp(v_uv_fog.z, 0.0, 1.0) * col + cb2.c[0].xyz;
    out_color = vec4(col, 1.0);
}
