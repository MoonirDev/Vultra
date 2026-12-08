#version 450

// Hand translation of ATLYSS character-preview VS 0xac94ec8c5c0ad3a0.
// The shader consumes six VS constant buffers: CB3 world, CB4 view-projection,
// CB5 fog, CB2 spherical-harmonic ambient, CB1 fog scale and CB0 UV transform.
layout(set = 0, binding = 0) uniform Cb0 { vec4 c[8]; } cb0;
layout(set = 0, binding = 1) uniform Cb1 { vec4 c[6]; } cb1;
layout(set = 0, binding = 2) uniform Cb2 { vec4 c[46]; } cb2;
layout(set = 0, binding = 3) uniform Cb3 { vec4 c[7]; } cb3;
layout(set = 0, binding = 4) uniform Cb4 { vec4 c[21]; } cb4;
layout(set = 0, binding = 5) uniform Cb5 { vec4 c[2]; } cb5;

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;
layout(location = 3) in vec4 in_color;

layout(location = 1) out vec3 v_uv_fog;
layout(location = 2) out vec3 v_normal;
layout(location = 4) out vec4 v_color;
layout(location = 5) out vec3 v_ambient;

void main() {
    vec4 v0 = vec4(in_position, 1.0);
    vec4 world = cb3.c[0] * v0.x + cb3.c[1] * v0.y + cb3.c[2] * v0.z;
    vec4 r1 = world + cb3.c[3];
    gl_Position = cb4.c[17] * r1.x + cb4.c[18] * r1.y + cb4.c[19] * r1.z +
                  cb4.c[20] * r1.w;

    float fog = gl_Position.z / cb1.c[5].y;
    fog = 1.0 - fog;
    fog = fog * cb1.c[5].z;
    fog = max(fog, 0.0);
    fog = fog * cb5.c[1].x;
    fog = -fog * fog;
    fog = exp2(fog);
    v_uv_fog = vec3(in_uv * cb0.c[7].xy + cb0.c[7].zw, fog);

    vec3 n = normalize(vec3(dot(in_normal, cb3.c[4].xyz),
                            dot(in_normal, cb3.c[5].xyz),
                            dot(in_normal, cb3.c[6].xyz)));
    v_normal = n;
    v_color = in_color;

    float nx2_minus_ny2 = n.x * n.x - n.y * n.y;
    vec4 sh_arg = vec4(n.x, n.y, n.z, n.z) * vec4(n.y, n.z, n.z, n.x);
    vec3 sh = vec3(dot(cb2.c[42], sh_arg), dot(cb2.c[43], sh_arg),
                   dot(cb2.c[44], sh_arg));
    sh = cb2.c[45].xyz * nx2_minus_ny2 + sh;
    vec3 sh2 = vec3(dot(cb2.c[39], vec4(n, 1.0)),
                    dot(cb2.c[40], vec4(n, 1.0)),
                    dot(cb2.c[41], vec4(n, 1.0)));
    vec3 ambient = max(sh + sh2, vec3(0.0));
    ambient = exp2(log2(max(ambient, vec3(1e-30))) * 0.416667);
    v_ambient = max(ambient * 1.055 - 0.055, vec3(0.0));
}
