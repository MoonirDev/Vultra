#version 450

// Hand translation of the captured 20 Minutes Till Dawn vertex shader
// shader_2_vs.dxbc (vs_4_0): POSITION + COLOR through CB0[4] and CB1[17..20].
// The harness sets both matrices to identity; the input color is passed through.
layout(location = 0) in vec3 in_position;
layout(location = 1) in vec4 in_color;
layout(set = 0, binding = 0) uniform Matrices {
    vec4 cb0[4];
    vec4 cb1[21];
} matrices;
layout(location = 0) out vec4 v_color;

void main() {
    vec4 world = matrices.cb0[0] * in_position.x +
                 matrices.cb0[1] * in_position.y +
                 matrices.cb0[2] * in_position.z +
                 matrices.cb0[3];
    vec4 clip = matrices.cb1[17] * world.x +
                matrices.cb1[18] * world.y +
                matrices.cb1[19] * world.z +
                matrices.cb1[20] * world.w;
    gl_Position = clip;
    v_color = in_color;
}
