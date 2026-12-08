#version 450

layout(location = 0) flat out vec3 vColor;

void main() {
    const vec2 corners[6] = vec2[6](
        vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(-1.0, 1.0),
        vec2(-1.0, 1.0), vec2(1.0, -1.0), vec2(1.0, 1.0));
    const vec3 colors[3] = vec3[3](
        vec3(1.0, 0.0, 0.0), vec3(0.0, 1.0, 0.0), vec3(0.0, 0.0, 1.0));
    const vec2 p = corners[gl_VertexIndex % 6];
    const float x = p.x * 0.25 + (float(gl_InstanceIndex) - 1.0) * 0.55;
    gl_Position = vec4(x, p.y * 0.75, 0.0, 1.0);
    vColor = colors[min(gl_InstanceIndex, 2u)];
}
