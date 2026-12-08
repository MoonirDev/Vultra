#version 450

// Negative control for the ATLYSS character-preview replay.
layout(location = 1) in vec3 v_uv_fog;
layout(location = 2) in vec3 v_normal;
layout(location = 4) in vec4 v_color;
layout(location = 5) in vec3 v_ambient;

layout(location = 0) out vec4 out_color;

void main() {
    out_color = vec4(1.0, 0.0, 1.0, 1.0);
}
