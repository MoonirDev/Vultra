#version 450

// Matches the synthetic D3D11 probe's PSMain. Pure 0/1 constants are exactly
// representable in UNORM8 on every vendor while still proving both targets are
// written independently.
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 target0;
layout(location = 1) out vec4 target1;

void main() {
    target0 = vec4(1.0, 0.0, 0.0, 1.0);
    target1 = vec4(0.0, 0.0, 1.0, 1.0);
}
