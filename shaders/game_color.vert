#version 450

// Hand translation of the captured Aperture Desk Job vertex shader
// (vs_4_0, hash 0xc20a3a62817c1aa5). The captured DXBC is:
//   mov o0.xyzw, v1.xyzw; mov o1.xyz, v0.xyzx; mov o1.w, l(1.0)
// The proxy uses a negative-height viewport to match D3D's Y direction.
layout(location = 0) in vec3 in_position;
layout(location = 1) in vec4 in_color;

layout(location = 0) out vec4 v_color;

void main() {
    gl_Position = vec4(in_position, 1.0);
    v_color = in_color;
}
