#version 450

layout(location = 0) in vec3 in_position;
layout(set = 0, binding = 0) uniform ColorConstants {
    vec4 color;
} constants;
layout(location = 0) out vec4 v_color;

void main() {
    gl_Position = vec4(in_position, 1.0);
    v_color = constants.color;
}
