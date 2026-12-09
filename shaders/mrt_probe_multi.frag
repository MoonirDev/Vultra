#version 450

// Matches the synthetic multi-target D3D11 probe's PSMain. Pure 0/1 constants
// are exactly representable in UNORM8 on every vendor while still proving that
// every bound target is written independently. The two-target probe keeps its
// original shader/hash for backward-compatible evidence.
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 target0;
layout(location = 1) out vec4 target1;
layout(location = 2) out vec4 target2;
layout(location = 3) out vec4 target3;

void main() {
    target0 = vec4(1.0, 0.0, 0.0, 1.0);
    target1 = vec4(0.0, 0.0, 1.0, 1.0);
    target2 = vec4(0.0, 1.0, 0.0, 1.0);
    target3 = vec4(1.0, 1.0, 1.0, 1.0);
}
