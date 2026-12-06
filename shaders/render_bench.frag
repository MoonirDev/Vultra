#version 450

// Vultra deterministic render benchmark fragment workload.
// Each layer is a fullscreen triangle; the last layer determines the output.
// Integer-only math and an unsigned integer attachment make the result exact
// and comparable across GPU architectures.
layout(push_constant) uniform PushConstants {
    uint row_offset;
    uint layer;
    uint passes;
    uint seed;
} pc;

layout(location = 0) out uvec4 out_color;

uint hash32(uint x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

void main() {
    uvec2 coord = uvec2(gl_FragCoord.xy);
    coord.y += pc.row_offset;

    uint acc = hash32(coord.x * 0x9e3779b9u ^ coord.y * 0x85ebca6bu ^ pc.seed ^ (pc.layer * 0x27d4eb2du));
    for (uint i = 0u; i < pc.passes; ++i) {
        acc = hash32(acc + i * 0x165667b1u + pc.layer * 0x9e3779b9u);
        acc ^= acc >> 13;
        acc *= 0x5bd1e995u;
    }

    // Vary all channels to catch channel-swizzle errors.
    out_color = uvec4(acc & 0xffu, (acc >> 8) & 0xffu, (acc >> 16) & 0xffu, 0xffu);
}
